//! The one-time system setup Librarian offers to do itself: USB access and firewall openings.
//! Windows paths are chosen with cfg!() so that they type-check on every system.
use crate::server::{Kind, local_ip};
use std::net::IpAddr;
use std::path::Path;
use std::process::Command;

const UDEV_RULE: &str = include_str!("../70-librarian.rules");
const UDEV_PATH: &str = "/etc/udev/rules.d/70-librarian.rules";

/// Something to ask the user about, and what runs with administrator rights if they agree.
pub struct Fix {
    pub question: String,
    pub script: String,
}

/// The udev rule on Linux, the WinUSB driver on Windows. `refused` is whether opening the console failed.
pub fn usb(refused: bool) -> Option<Fix> {
    if cfg!(windows) {
        return refused.then(|| Fix {
            question: "Windows has no driver for the console yet. Install WinUSB for it?\n\n\
                       This also adds a certificate, made just now on this PC, to the trusted list so \
                       that Windows accepts the driver. Its private key is deleted straight away."
                .into(),
            script: include_str!("winusb.ps1").into(),
        });
    }
    let installed = Path::new(UDEV_PATH).exists() || Path::new("/usr/lib/udev/rules.d/70-librarian.rules").exists();
    (cfg!(target_os = "linux") && !installed).then(|| Fix {
        question: format!("Linux needs a udev rule before you can reach the console over USB. Add {UDEV_PATH}?"),
        script: format!("printf '%s\\n' '{}' > {UDEV_PATH} && udevadm control --reload && udevadm trigger", UDEV_RULE.trim()),
    })
}

/// The first and last TCP port a server needs.
fn ports(kind: Kind) -> (u16, u16) {
    match kind {
        Kind::Http => (kind.port(), kind.port()),
        Kind::Ftp => (kind.port(), *crate::server::PASSIVE.end()),
    }
}

fn succeeds(program: &str, args: &[&str]) -> Option<bool> {
    quiet(Command::new(program).args(args)).output().ok().map(|o| o.status.success())
}

/// Keeps console windows from flashing up on Windows.
fn quiet(command: &mut Command) -> &mut Command {
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(command, 0x0800_0000);
    command
}

/// Whether ufw's saved rules already let `from` (or anyone) reach all of these ports.
fn ufw_allows(rules: &str, (first, last): (u16, u16), from: &str) -> bool {
    let covers = |spec: &str, port: u16| {
        spec == "any" || spec.split(',').any(|part| {
            let (a, b) = part.split_once(':').unwrap_or((part, part));
            matches!((a.parse::<u16>(), b.parse::<u16>()), (Ok(a), Ok(b)) if (a..=b).contains(&port))
        })
    };
    (first..=last).all(|port| {
        rules.lines().filter_map(|l| l.strip_prefix("### tuple ### ")).any(|rule| {
            let f: Vec<&str> = rule.split(' ').collect();
            f.len() >= 7 && f[0] == "allow" && (f[1] == "tcp" || f[1] == "any")
                && covers(f[2], port) && (f[5] == "0.0.0.0/0" || f[5] == from) && f[6] == "in"
        })
    })
}

/// None when no firewall is on, or the ports are already open.
pub fn firewall(kind: Kind) -> Option<Fix> {
    let (first, last) = ports(kind);
    let name = match kind { Kind::Http => "Librarian HTTP", Kind::Ftp => "Librarian FTP" };
    let range = |sep: &str| if first == last { first.to_string() } else { format!("{first}{sep}{last}") };
    let question = |from: &str| format!("Your firewall blocks the console. Open TCP {} to {from}?", range(" to "));
    if cfg!(windows) {
        if succeeds("netsh", &["advfirewall", "firewall", "show", "rule", &format!("name={name}")])? {
            return None;
        }
        let exe = std::env::current_exe().ok()?.display().to_string().replace('\'', "''");
        return Some(Fix {
            question: question("your local network"),
            script: format!(
                "netsh advfirewall firewall add rule 'name={name}' dir=in action=allow protocol=TCP \
                 localport={} remoteip=localsubnet 'program={exe}'\nexit $LASTEXITCODE",
                range("-")
            ),
        });
    }
    // shortcut: assumes a /24 home network; read the interface's netmask if that turns out wrong.
    let IpAddr::V4(ip) = local_ip() else { return None };
    if ip.is_loopback() {
        return None;
    }
    let [a, b, c, _] = ip.octets();
    let subnet = format!("{a}.{b}.{c}.0/24");
    if std::fs::read_to_string("/etc/ufw/ufw.conf").is_ok_and(|t| t.lines().any(|l| l.trim() == "ENABLED=yes")) {
        // Some systems let only root read the rules. Asking again is harmless: ufw skips duplicates.
        let rules = std::fs::read_to_string("/etc/ufw/user.rules").unwrap_or_default();
        return (!ufw_allows(&rules, (first, last), &subnet)).then(|| Fix {
            question: question(&subnet),
            script: format!("ufw allow from {subnet} to any port {} proto tcp", range(":")),
        });
    }
    let port = format!("{}/tcp", range("-"));
    let blocked = succeeds("firewall-cmd", &["--state"])? && !succeeds("firewall-cmd", &[&format!("--query-port={port}")])?;
    blocked.then(|| Fix {
        question: question("your network"),
        script: format!("firewall-cmd --permanent --add-port={port} && firewall-cmd --reload"),
    })
}

fn base64(bytes: &[u8]) -> String {
    const ABC: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::new();
    for chunk in bytes.chunks(3) {
        let n = (0..3).fold(0u32, |n, i| n << 8 | u32::from(*chunk.get(i).unwrap_or(&0)));
        for i in 0..4 {
            out.push(if i <= chunk.len() { ABC[(n >> (18 - 6 * i) & 63) as usize] as char } else { '=' });
        }
    }
    out
}

/// Runs the script as administrator: the system asks for the password or confirmation.
/// `terminal` uses sudo, so that the password can be typed where Librarian runs.
pub fn apply(script: &str, terminal: bool) -> Result<(), String> {
    let status = if cfg!(windows) {
        // Passed inline, so nothing on disk can be swapped before it runs elevated.
        let utf16: Vec<u8> = script.encode_utf16().flat_map(u16::to_le_bytes).collect();
        let outer = format!(
            "$p = Start-Process powershell -Verb RunAs -Wait -PassThru -WindowStyle Hidden \
             -ArgumentList '-NoProfile -EncodedCommand {}'; exit $p.ExitCode",
            base64(&utf16)
        );
        quiet(Command::new("powershell").args(["-NoProfile", "-Command", &outer])).status()
    } else {
        Command::new(if terminal { "sudo" } else { "pkexec" }).args(["sh", "-c", script]).status()
    };
    match status {
        Ok(s) if s.success() => Ok(()),
        Ok(s) => Err(format!("it was refused or failed ({s})")),
        Err(e) => Err(e.to_string()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn firewall_rules_and_encoding() {
        let rules = "### tuple ### allow tcp 8080 0.0.0.0/0 any 0.0.0.0/0 in\n\
                     ### tuple ### allow tcp 2121:2141 0.0.0.0/0 any 192.168.1.0/24 in\n\
                     ### tuple ### allow any any 0.0.0.0/0 any 192.168.1.213 in\n";
        assert!(ufw_allows(rules, (8080, 8080), "192.168.1.0/24"));
        assert!(ufw_allows(rules, (2121, 2141), "192.168.1.0/24"));
        assert!(!ufw_allows(rules, (2121, 2141), "10.0.0.0/24"));
        assert!(!ufw_allows(rules, (2121, 2142), "192.168.1.0/24"));
        assert_eq!(base64(b"Man"), "TWFu");
        assert_eq!(base64(b"Ma"), "TWE=");
        assert_eq!(base64(b"M"), "TQ==");
        assert!(!UDEV_RULE.contains('\'')); // it is quoted with ' in the setup script
    }
}
