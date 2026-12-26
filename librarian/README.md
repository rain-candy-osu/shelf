# Librarian

Serves packages from a computer to [Shelf](..) on the Switch: over USB, HTTP or FTP.

## Build and run

    cargo build --release
    target/release/librarian [FILE_OR_FOLDER_OR_PRESET...]

`--cli` runs without a window; add `--http` or `--ftp` to serve over the network.

- USB: on the Switch, choose "Librarian" in the main menu.
- Network: turn on HTTP or FTP and type the address Librarian shows into Shelf under "Install from network or card".

Only ticked packages are offered. HTTP and FTP have no password: anyone on your network can
download what is ticked while they are on.

## Setup

Librarian asks before changing anything, and only when something is missing. The system then asks for your
password or confirmation.

- **Linux USB:** adds the udev rule (`70-librarian.rules`). By hand:
  `sudo cp 70-librarian.rules /etc/udev/rules.d/ && sudo udevadm control --reload && sudo udevadm trigger`
- **Linux firewall** (ufw or firewalld), when you turn on HTTP or FTP. HTTP uses TCP 8080; FTP uses 2121, and
  2122 to 2141 for data. A 192.168.1.x network by hand, with ufw:
  `sudo ufw allow from 192.168.1.0/24 to any port 2121:2141 proto tcp`
- **Windows USB:** installs Windows' own WinUSB driver for the console. That needs a certificate, made on your
  PC and added to its trusted list; the private key is deleted right after signing.
- **Windows firewall:** adds an inbound rule for your local network.

With `--cli` on Linux the questions are asked in the terminal; on Windows, use the window for them.

**Windows and macOS are untested.** If the driver step fails on Windows, [Zadig](https://zadig.akeo.ie) can
install WinUSB for device 057E:3000 while Shelf is on its Librarian screen.
