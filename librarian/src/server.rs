//! Read-only HTTP and FTP servers for Shelf's "Install from the network". Both offer the ticked packages.
use crate::queue::Shared;
use std::io::{self, BufRead, BufReader, Read, Seek, SeekFrom, Write};
use std::net::{IpAddr, Ipv4Addr, SocketAddr, TcpListener, TcpStream, UdpSocket};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::thread;
use std::time::{Duration, Instant};

pub const HTTP_PORT: u16 = 8080;
pub const FTP_PORT: u16 = 2121;
/// FTP data ports. Fixed, so that a firewall can let them in.
pub const PASSIVE: std::ops::RangeInclusive<u16> = 2122..=2141;
const IDLE: Duration = Duration::from_secs(300);

#[derive(Clone, Copy, PartialEq)]
pub enum Kind {
    Http,
    Ftp,
}

impl Kind {
    pub fn port(self) -> u16 {
        match self { Kind::Http => HTTP_PORT, Kind::Ftp => FTP_PORT }
    }

    pub fn url(self) -> String {
        let scheme = match self { Kind::Http => "http", Kind::Ftp => "ftp" };
        format!("{scheme}://{}:{}/", local_ip(), self.port())
    }
}

/// The address other devices on the network reach this computer at. Nothing is sent.
pub fn local_ip() -> IpAddr {
    let ask = || -> io::Result<IpAddr> {
        let socket = UdpSocket::bind("0.0.0.0:0")?;
        socket.connect("192.0.2.1:9")?;
        Ok(socket.local_addr()?.ip())
    };
    ask().unwrap_or(IpAddr::V4(Ipv4Addr::LOCALHOST))
}

/// A running server. Dropping it stops it.
pub struct Server {
    stop: Arc<AtomicBool>,
    thread: Option<thread::JoinHandle<()>>,
}

impl Server {
    pub fn start(kind: Kind, address: SocketAddr, shared: Shared) -> io::Result<(Server, SocketAddr)> {
        let listener = TcpListener::bind(address)?;
        listener.set_nonblocking(true)?;
        let bound = listener.local_addr()?;
        let stop = Arc::new(AtomicBool::new(false));
        let stopped = stop.clone();
        let thread = thread::spawn(move || {
            while !stopped.load(Relaxed) {
                match listener.accept() {
                    Ok((stream, _)) => {
                        let (shared, stopped) = (shared.clone(), stopped.clone());
                        thread::spawn(move || {
                            let ready = stream.set_nonblocking(false)
                                .and_then(|_| stream.set_read_timeout(Some(IDLE)))
                                .and_then(|_| stream.set_write_timeout(Some(IDLE)));
                            // A client that hangs up early is normal here.
                            let _ = ready.and_then(|_| match kind {
                                Kind::Http => http(stream, &shared, &stopped),
                                Kind::Ftp => ftp(stream, &shared, &stopped),
                            });
                        });
                    }
                    Err(_) => thread::sleep(Duration::from_millis(100)),
                }
            }
        });
        Ok((Server { stop, thread: Some(thread) }, bound))
    }
}

impl Drop for Server {
    fn drop(&mut self) {
        self.stop.store(true, Relaxed);
        if let Some(t) = self.thread.take() {
            let _ = t.join(); // the port is free again once this returns
        }
    }
}

fn offered(shared: &Shared) -> Vec<(String, u64)> {
    shared.lock().offered().map(|i| (i.name.clone(), i.size)).collect()
}

/// The size of a package on offer. Nothing else on this computer can be asked for.
fn size_of(shared: &Shared, name: &str) -> Option<u64> {
    shared.lock().offered().find(|i| i.name == name).map(|i| i.size)
}

fn send(out: &mut TcpStream, shared: &Shared, stop: &AtomicBool, name: &str, offset: u64, length: u64) -> io::Result<()> {
    let mut file = shared.open(name)?;
    file.seek(SeekFrom::Start(offset))?;
    let mut buf = vec![0; 0x40000];
    let mut at = 0;
    while at < length && !stop.load(Relaxed) {
        let want = buf.len().min((length - at) as usize);
        let got = file.read(&mut buf[..want])?;
        if got == 0 {
            break;
        }
        out.write_all(&buf[..got])?;
        shared.sent(name, offset + at, got as u64);
        at += got as u64;
    }
    Ok(())
}

fn encode(name: &str) -> String {
    name.bytes().map(|b| if b.is_ascii_alphanumeric() || b"-._~".contains(&b) { (b as char).to_string() } else { format!("%{b:02X}") }).collect()
}

fn decode(path: &str) -> String {
    let (b, mut out, mut i) = (path.as_bytes(), Vec::new(), 0);
    while i < b.len() {
        let hex = (b[i] == b'%').then(|| b.get(i + 1..i + 3)).flatten()
            .and_then(|h| u8::from_str_radix(std::str::from_utf8(h).ok()?, 16).ok());
        out.push(hex.unwrap_or(b[i]));
        i += if hex.is_some() { 3 } else { 1 };
    }
    String::from_utf8_lossy(&out).into_owned()
}

fn read_line(from: &mut impl BufRead) -> io::Result<String> {
    let mut line = String::new();
    if from.take(8192).read_line(&mut line)? == 0 || !line.ends_with('\n') {
        return Err(io::ErrorKind::UnexpectedEof.into());
    }
    line.truncate(line.trim_end_matches(['\r', '\n']).len());
    Ok(line)
}

/// "bytes=a-b" within a file of this size, as start and length.
fn byte_range(value: &str, size: u64) -> Option<(u64, u64)> {
    let (from, to) = value.strip_prefix("bytes=")?.split_once('-')?;
    let (start, end) = match (from.parse::<u64>().ok(), to.parse::<u64>().ok()) {
        (Some(a), b) => (a, b.unwrap_or(u64::MAX).min(size.checked_sub(1)?)),
        (None, Some(last)) => (size.saturating_sub(last), size.checked_sub(1)?),
        _ => return None,
    };
    (start <= end).then(|| (start, end - start + 1))
}

/// One request per connection.
fn http(mut stream: TcpStream, shared: &Shared, stop: &AtomicBool) -> io::Result<()> {
    let mut reader = BufReader::new(stream.try_clone()?);
    let request = read_line(&mut reader)?;
    let mut parts = request.split(' ');
    let (method, path) = (parts.next().unwrap_or_default(), parts.next().unwrap_or_default());
    let mut range = None;
    for _ in 0..100 {
        let line = read_line(&mut reader)?;
        if line.is_empty() {
            break;
        }
        if let Some((key, value)) = line.split_once(':')
            && key.eq_ignore_ascii_case("range") {
                range = Some(value.trim().to_owned());
            }
    }
    let head = |out: &mut TcpStream, status: &str, length: u64, extra: &str| {
        write!(out, "HTTP/1.1 {status}\r\nContent-Length: {length}\r\nConnection: close\r\n{extra}\r\n")
    };
    if method != "GET" && method != "HEAD" {
        return head(&mut stream, "405 Method Not Allowed", 0, "");
    }
    let path = path.split('?').next().unwrap_or_default();
    if path == "/" {
        let links: String = offered(shared).iter()
            .map(|(name, size)| {
                let shown = name.replace('&', "&amp;").replace('<', "&lt;");
                format!("<a href=\"{}\">{shown}</a> {size}\n", encode(name))
            })
            .collect();
        let page = format!("<!DOCTYPE html><meta charset=utf-8><title>Librarian</title><pre>\n{links}</pre>\n");
        head(&mut stream, "200 OK", page.len() as u64, "Content-Type: text/html; charset=utf-8\r\n")?;
        return if method == "GET" { stream.write_all(page.as_bytes()) } else { Ok(()) };
    }
    let name = decode(path.strip_prefix('/').unwrap_or(path));
    let Some(size) = size_of(shared, &name) else {
        return head(&mut stream, "404 Not Found", 0, "");
    };
    let (status, start, length, extra) = match range.as_deref().map(|r| byte_range(r, size)) {
        None => ("200 OK", 0, size, String::new()),
        Some(Some((start, length))) => {
            ("206 Partial Content", start, length, format!("Content-Range: bytes {start}-{}/{size}\r\n", start + length - 1))
        }
        Some(None) => return head(&mut stream, "416 Range Not Satisfiable", 0, &format!("Content-Range: bytes */{size}\r\n")),
    };
    head(&mut stream, status, length, &format!("Accept-Ranges: bytes\r\n{extra}"))?;
    if method == "GET" {
        send(&mut stream, shared, stop, &name, start, length)?;
    }
    Ok(())
}

/// The data connection the client makes to a passive port. Only the client itself may take it.
fn data_connection(listener: Option<TcpListener>, client: IpAddr) -> io::Result<TcpStream> {
    let listener = listener.ok_or(io::ErrorKind::NotConnected)?;
    listener.set_nonblocking(true)?;
    let start = Instant::now();
    while start.elapsed() < Duration::from_secs(10) {
        match listener.accept() {
            Ok((data, from)) if from.ip() == client => {
                data.set_nonblocking(false)?;
                data.set_write_timeout(Some(IDLE))?;
                return Ok(data);
            }
            Ok(_) => {}
            Err(_) => thread::sleep(Duration::from_millis(10)),
        }
    }
    Err(io::ErrorKind::TimedOut.into())
}

fn ftp(mut control: TcpStream, shared: &Shared, stop: &AtomicBool) -> io::Result<()> {
    let mut reader = BufReader::new(control.try_clone()?);
    let (here, client) = (control.local_addr()?.ip(), control.peer_addr()?.ip());
    let mut passive = None;
    let mut rest = 0;
    write!(control, "220 Librarian, read only\r\n")?;
    while !stop.load(Relaxed) {
        let line = read_line(&mut reader)?;
        let (command, argument) = line.split_once(' ').unwrap_or((&line, ""));
        let name = argument.trim_start_matches('/');
        let mut reply = |text: &str| write!(control, "{text}\r\n");
        match command.to_ascii_uppercase().as_str() {
            "USER" => reply("331 Any password")?,
            "PASS" => reply("230 Logged in")?,
            "SYST" => reply("215 UNIX Type: L8")?,
            "PWD" | "XPWD" => reply("257 \"/\"")?,
            "CWD" if name.is_empty() => reply("250 OK")?,
            "CWD" => reply("550 No folders here")?,
            "TYPE" | "NOOP" | "OPTS" => reply("200 OK")?,
            "EPSV" | "PASV" => {
                let Some(listener) = PASSIVE.into_iter().find_map(|p| TcpListener::bind((here, p)).ok()) else {
                    reply("425 No free data port")?;
                    continue;
                };
                let port = listener.local_addr()?.port();
                if command.eq_ignore_ascii_case("EPSV") {
                    reply(&format!("229 Entering Extended Passive Mode (|||{port}|)"))?;
                } else if let IpAddr::V4(ip) = here {
                    let [a, b, c, d] = ip.octets();
                    reply(&format!("227 Entering Passive Mode ({a},{b},{c},{d},{},{})", port >> 8, port & 255))?;
                } else {
                    reply("522 Use EPSV")?;
                }
                passive = Some(listener);
            }
            "LIST" | "NLST" => {
                reply("150 Listing")?;
                let long = command.eq_ignore_ascii_case("LIST");
                let text: String = offered(shared).iter()
                    .map(|(n, size)| if long { format!("-r--r--r-- 1 ftp ftp {size} Jan 01 00:00 {n}\r\n") } else { format!("{n}\r\n") })
                    .collect();
                let done = data_connection(passive.take(), client).and_then(|mut d| d.write_all(text.as_bytes()));
                reply(if done.is_ok() { "226 Done" } else { "425 No data connection" })?;
            }
            "SIZE" => match size_of(shared, name) {
                Some(size) => reply(&format!("213 {size}"))?,
                None => reply("550 No such file")?,
            },
            "REST" => match argument.parse() {
                Ok(at) => {
                    rest = at;
                    reply("350 OK")?;
                }
                Err(_) => reply("501 Bad offset")?,
            },
            "RETR" => {
                let offset = std::mem::take(&mut rest);
                let Some(size) = size_of(shared, name) else {
                    reply("550 No such file")?;
                    continue;
                };
                reply("150 Sending")?;
                // The client closes the data connection when it has the range it wanted.
                let done = data_connection(passive.take(), client)
                    .and_then(|mut d| send(&mut d, shared, stop, name, offset.min(size), size.saturating_sub(offset)));
                reply(if done.is_ok() { "226 Done" } else { "426 Transfer stopped" })?;
            }
            "ABOR" => reply("226 OK")?,
            "QUIT" => return reply("221 Bye"),
            _ => reply("502 Not supported")?,
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::Command;

    /// Shelf's own network client (net.hpp) reads from both servers.
    #[test]
    fn shelf_reads_over_http_and_ftp() {
        let dir = std::env::temp_dir().join(format!("librarian-net-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("x y [1]#.nsp"), "0123456789").unwrap();
        std::fs::write(dir.join("hidden.nsp"), "secret").unwrap();
        let shared = Shared::default();
        shared.add(std::slice::from_ref(&dir));
        shared.lock().find("hidden.nsp").unwrap().checked = false;
        for (kind, scheme) in [(Kind::Http, "http"), (Kind::Ftp, "ftp")] {
            let (_server, address) = Server::start(kind, "127.0.0.1:0".parse().unwrap(), shared.clone()).unwrap();
            let status = Command::new(concat!(env!("CARGO_MANIFEST_DIR"), "/../test_paths"))
                .args(["net", &format!("{scheme}://{address}/")])
                .env("no_proxy", "*").status().expect("run `make test` in Shelf's folder");
            assert!(status.success(), "{scheme}");
        }
        // Bytes 3 to 7 over HTTP; FTP has no end offset, so it sends the rest too until the client hangs up.
        assert_eq!(shared.lock().find("x y [1]#.nsp").unwrap().sent, 7);
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn ranges_and_names() {
        assert_eq!(byte_range("bytes=2-4", 10), Some((2, 3)));
        assert_eq!(byte_range("bytes=8-99", 10), Some((8, 2)));
        assert_eq!(byte_range("bytes=-3", 10), Some((7, 3)));
        assert_eq!(byte_range("bytes=10-", 10), None);
        assert_eq!(byte_range("bytes=0-", 0), None);
        assert_eq!(decode(&encode("a b/ é%.nsp")), "a b/ é%.nsp");
        assert_eq!(decode("%zz%2"), "%zz%2");
    }
}
