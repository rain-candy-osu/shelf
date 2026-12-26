//! The computer's side of Shelf's USB protocol (backend.hpp).
use crate::queue::Shared;
use rusb::{Device, DeviceHandle, Direction, GlobalContext, TransferType};
use std::io::{self, Read, Seek, SeekFrom};
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::time::Duration;

const EXIT: u32 = 0;
const FILE_RANGE: u32 = 2;
const LIST: u32 = 3;
const REPORT: u32 = 4;
const REQUEST: u32 = 0;
const RESPONSE: u32 = 1;
const ACK: u32 = 2;
const CHUNK: usize = 0x100000;

/// One read or write is one USB transfer.
pub trait Link {
    fn read(&mut self, n: usize) -> io::Result<Vec<u8>>;
    fn write(&mut self, data: &[u8]) -> io::Result<()>;
}

fn header(link: &mut dyn Link, kind: u32, command: u32, size: u32) -> io::Result<()> {
    let mut h = *b"DBI0............";
    h[4..8].copy_from_slice(&kind.to_le_bytes());
    h[8..12].copy_from_slice(&command.to_le_bytes());
    h[12..].copy_from_slice(&size.to_le_bytes());
    link.write(&h)
}

fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

fn invalid(why: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, why)
}

/// Answers the console until it says goodbye.
pub fn serve(link: &mut dyn Link, shared: &Shared) -> io::Result<()> {
    loop {
        let h = link.read(16)?;
        if h.len() != 16 || &h[..4] != b"DBI0" || u32_at(&h, 4) != REQUEST {
            continue;
        }
        let (command, size) = (u32_at(&h, 8), u32_at(&h, 12));
        match command {
            EXIT => return header(link, RESPONSE, EXIT, 0),
            LIST => {
                let (names, count) = {
                    let q = shared.lock();
                    (q.offered().map(|i| i.name.clone() + "\n").collect::<String>(), q.offered().count())
                };
                shared.log(format!("The console asked for the list: {count} packages"));
                header(link, RESPONSE, LIST, names.len() as u32)?;
                if !names.is_empty() {
                    link.read(16)?;
                    link.write(names.as_bytes())?;
                }
            }
            REPORT => {
                if !(1..=0x10000).contains(&size) {
                    return Err(invalid("bad report"));
                }
                header(link, ACK, REPORT, size)?;
                let text = link.read(size as usize)?;
                header(link, RESPONSE, REPORT, 0)?;
                shared.report(&String::from_utf8_lossy(&text));
            }
            FILE_RANGE => send_range(link, shared, size)?,
            _ => shared.log(format!("Unknown command {command} from the console")),
        }
    }
}

fn send_range(link: &mut dyn Link, shared: &Shared, size: u32) -> io::Result<()> {
    if !(17..=0x10000).contains(&size) {
        return Err(invalid("bad file request"));
    }
    header(link, ACK, FILE_RANGE, size)?;
    let request = link.read(size as usize)?;
    if request.len() < 17 {
        return Err(invalid("short file request"));
    }
    let length = u32_at(&request, 0);
    let offset = u64::from_le_bytes(request[4..12].try_into().unwrap());
    let name = request.get(16..16usize.saturating_add(u32_at(&request, 12) as usize));
    let name = String::from_utf8_lossy(name.ok_or_else(|| invalid("bad file name"))?).into_owned();

    let file = shared.open(&name).and_then(|mut f| f.seek(SeekFrom::Start(offset)).map(|_| f));
    let Ok(mut file) = file else {
        return header(link, RESPONSE, FILE_RANGE, 0); // the console gives up on this package only
    };
    header(link, RESPONSE, FILE_RANGE, length)?;
    link.read(16)?;
    let mut buf = vec![0; CHUNK.min(length as usize)];
    let mut at = 0;
    while at < length as usize {
        let part = &mut buf[..CHUNK.min(length as usize - at)];
        let got = read_full(&mut file, part).unwrap_or_else(|e| {
            shared.log(format!("Cannot read {name}: {e}"));
            0
        });
        // The length is promised by now. Zeros past a broken file's end fail its check but keep the connection.
        part[got..].fill(0);
        link.write(part)?;
        shared.sent(&name, offset.saturating_add(at as u64), got as u64);
        at += part.len();
    }
    Ok(())
}

fn read_full(file: &mut impl Read, buf: &mut [u8]) -> io::Result<usize> {
    let mut at = 0;
    while at < buf.len() {
        match file.read(&mut buf[at..]) {
            Ok(0) => break,
            Ok(n) => at += n,
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            Err(e) => return Err(e),
        }
    }
    Ok(at)
}

struct UsbLink<'a> {
    handle: DeviceHandle<GlobalContext>,
    input: u8,
    output: u8,
    packet: usize,
    stop: &'a AtomicBool,
}

/// How often a waiting transfer looks at the stop flag.
const TICK: Duration = Duration::from_millis(500);

impl UsbLink<'_> {
    fn check(&self) -> io::Result<()> {
        if self.stop.load(Relaxed) { Err(io::ErrorKind::Interrupted.into()) } else { Ok(()) }
    }
}

impl Link for UsbLink<'_> {
    fn read(&mut self, n: usize) -> io::Result<Vec<u8>> {
        // Room for whole packets, or a longer one than expected is an error.
        let mut buf = vec![0; n.next_multiple_of(self.packet)];
        let mut at = 0;
        while at < n {
            self.check()?;
            match self.handle.read_bulk(self.input, &mut buf[at..], TICK) {
                Ok(got) => {
                    at += got;
                    if got % self.packet != 0 || got == 0 {
                        break;
                    }
                }
                Err(rusb::Error::Timeout) => {}
                Err(e) => return Err(io::Error::other(e)),
            }
        }
        buf.truncate(at);
        Ok(buf)
    }

    fn write(&mut self, mut data: &[u8]) -> io::Result<()> {
        while !data.is_empty() {
            self.check()?;
            match self.handle.write_bulk(self.output, data, TICK) {
                Ok(n) => data = &data[n..],
                Err(rusb::Error::Timeout) => {}
                Err(e) => return Err(io::Error::other(e)),
            }
        }
        Ok(())
    }
}

fn find() -> Option<Device<GlobalContext>> {
    rusb::devices().ok()?.iter().find(|d| {
        d.device_descriptor().is_ok_and(|x| (x.vendor_id(), x.product_id()) == (0x057E, 0x3000))
    })
}

fn open<'a>(device: &Device<GlobalContext>, stop: &'a AtomicBool) -> rusb::Result<UsbLink<'a>> {
    let handle = device.open()?;
    let config = device.active_config_descriptor()?;
    for interface in config.interfaces().flat_map(|i| i.descriptors()) {
        let bulk = |way| {
            interface.endpoint_descriptors().find(|e| e.transfer_type() == TransferType::Bulk && e.direction() == way)
        };
        if let (Some(input), Some(output)) = (bulk(Direction::In), bulk(Direction::Out)) {
            handle.claim_interface(interface.interface_number())?;
            return Ok(UsbLink {
                handle, stop,
                input: input.address(),
                output: output.address(),
                packet: input.max_packet_size().max(1) as usize,
            });
        }
    }
    Err(rusb::Error::NotFound)
}

/// Waits for a console, serves it, and waits for the next one until told to stop.
pub fn run(shared: &Shared, stop: &AtomicBool) {
    let status = |text: String| {
        let mut q = shared.lock();
        if q.usb != text {
            q.log(format!("USB: {text}"));
            q.usb = text;
        }
    };
    while !stop.load(Relaxed) {
        match find().map(|d| open(&d, stop)) {
            None => status("waiting for the console".into()),
            Some(Ok(mut link)) => {
                shared.lock().no_access = false;
                status("connected".into());
                match serve(&mut link, shared) {
                    Ok(()) => status("the console is finished".into()),
                    Err(_) if stop.load(Relaxed) => {}
                    Err(e) => status(format!("connection lost ({e})")),
                }
                shared.lock().current = None;
            }
            Some(Err(rusb::Error::Access)) => {
                shared.lock().no_access = true;
                status("found the console, but this user may not open it".into());
            }
            Some(Err(rusb::Error::NotSupported)) => {
                shared.lock().no_access = true;
                status("found the console, but it has no WinUSB driver".into());
            }
            Some(Err(e)) => status(format!("cannot open the console: {e}")),
        }
        std::thread::sleep(TICK);
    }
    status("stopped".into());
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Write;
    use std::process::{Child, Command, Stdio};

    /// Shelf's own client on the other end. It puts its length in front of every write.
    struct Console(Child);
    impl Link for Console {
        fn read(&mut self, n: usize) -> io::Result<Vec<u8>> {
            let out = self.0.stdout.as_mut().unwrap();
            let mut size = [0; 4];
            out.read_exact(&mut size)?;
            let mut data = vec![0; u32::from_le_bytes(size) as usize];
            assert!(data.len() == n || n == 16);
            out.read_exact(&mut data)?;
            Ok(data)
        }
        fn write(&mut self, data: &[u8]) -> io::Result<()> {
            self.0.stdin.as_mut().unwrap().write_all(data)
        }
    }

    #[test]
    fn serves_shelf() {
        let dir = std::env::temp_dir().join(format!("librarian-usb-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("x y.nsp"), "0123456789").unwrap();
        let shared = Shared::default();
        shared.add(std::slice::from_ref(&dir));
        let child = Command::new(concat!(env!("CARGO_MANIFEST_DIR"), "/../test_paths")).arg("backend")
            .stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().expect("run `make test` in Shelf's folder");
        let mut console = Console(child);
        serve(&mut console, &shared).unwrap();
        assert!(console.0.wait().unwrap().success());
        let q = shared.lock();
        assert_eq!((q.free, q.items[0].result.as_deref()), (Some((1000, 2000)), Some("Installed.")));
        assert!(q.items[0].sent > 0);
        drop(q);
        std::fs::remove_dir_all(dir).unwrap();
    }

    /// A console that sends fixed transfers and keeps what it gets.
    struct Script(Vec<Vec<u8>>, Vec<Vec<u8>>);
    impl Link for Script {
        fn read(&mut self, _: usize) -> io::Result<Vec<u8>> {
            if self.0.is_empty() { Err(io::ErrorKind::UnexpectedEof.into()) } else { Ok(self.0.remove(0)) }
        }
        fn write(&mut self, data: &[u8]) -> io::Result<()> {
            self.1.push(data.to_vec());
            Ok(())
        }
    }

    #[test]
    fn only_listed_files_leave_the_computer() {
        let h = |command: u32, size: u32| {
            let mut s = Script(vec![], vec![]);
            header(&mut s, REQUEST, command, size).unwrap();
            s.1.remove(0)
        };
        let mut request = [4u32, 0, 0, 11].map(u32::to_le_bytes).concat();
        request.extend(b"/etc/passwd");
        let mut link = Script(vec![b"junk".to_vec(), h(FILE_RANGE, 27), request, h(EXIT, 0)], vec![]);
        serve(&mut link, &Shared::default()).unwrap();
        let sizes: Vec<_> = link.1.iter().map(|m| (u32_at(m, 4), u32_at(m, 8), u32_at(m, 12))).collect();
        assert_eq!(sizes, [(ACK, FILE_RANGE, 27), (RESPONSE, FILE_RANGE, 0), (RESPONSE, EXIT, 0)]);

        // Lengths that do not fit end the connection instead of the program.
        for bad in [[4u32, 0, 0, 50], [4, 0, 0, u32::MAX]] {
            let mut request = bad.map(u32::to_le_bytes).concat();
            request.push(b'x');
            assert!(serve(&mut Script(vec![h(FILE_RANGE, 17), request], vec![]), &Shared::default()).is_err());
        }
        assert!(serve(&mut Script(vec![h(FILE_RANGE, u32::MAX)], vec![]), &Shared::default()).is_err());
    }
}
