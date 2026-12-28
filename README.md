# Shelf

<img width="1280" height="720" alt="2026122721260600-01E920B8E5210000" src="https://github.com/user-attachments/assets/eb05719e-635f-44fa-aa32-e7f1e7764e07" />

A free, open-source package installer and file manager for Nintendo Switch consoles running Atmosphère, with
**Librarian**, its companion app for your computer.

Shelf is an early release, so expect some bugs! Shelf is not affiliated with Nintendo or DBI. 

## What it does

- Installs NSP, NSZ, XCI and XCZ packages from the SD card, a game card, a computer (Librarian) or a
  network source
- Browses the SD card: copy, move, rename, delete, extract archives, view text, hex and images, start NRO files
- Searches a folder or your installed games by name: press **(-)**
- Adds NRO files to the Home Menu: press **Y** on one in the file browser. Needs signature patches, like other
  homebrew titles, and Atmosphère 1.8 or newer
- Manages installed games: move, delete, check files, dump to SD
- Backs up and restores saves, one at a time or all at once
- Connects to a computer over MTP, or runs an FTP server or a read-only HTTP server
- Tickets, unused content cleanup, game update check, activity log
- Tools: delete a user, a Wi-Fi network or parental controls, start a random game, system information, clock sync,
  empty title entries, title names from [titledb](https://github.com/blawar/titledb), fill free space with zeros

## Languages

English, Italiano, Deutsch, Français, Español, Português (Brasil) and Русский. Choose yours under
**Languages** in the main menu.

The translations are in [`languages.hpp`](languages.hpp), one message after another with every language side by side.
Corrections are welcome. `make test` checks that each line fits on the screen.

## Install

1. Download `shelf.nro` from the [latest release](../../releases/latest).
2. Copy it to the `switch` folder on your SD card.
3. Start it from the Homebrew Menu. Opening the Homebrew Menu by holding **R** while launching a game gives
   homebrew more memory than the album does, and launching a title from Shelf needs it.

When it starts, Shelf asks GitHub whether there is a newer release and offers to update itself. You can skip a
version, and it will not ask again until the next one, or turn the check off in Shelf Settings. You then have to get
new features and bug fixes, critical ones included, by hand.

## Install from your computer with Librarian

Download Librarian from the same release.

**Windows:** run `librarian-windows-x64.exe`. The build is unsigned, so SmartScreen may warn you.

**Linux** (x86_64):

    tar xzf librarian-linux-x86_64.tar.gz
    ./librarian

Then:

1. Add files or folders in Librarian and tick the ones to offer.
2. **USB:** connect the cable and choose **Librarian** in Shelf's main menu.
3. **Network:** turn on HTTP or FTP in Librarian, and type the address it shows into Shelf under
   **Install from network or card**.
4. Press **X** on the console, choose where to install and press **Start install**.

The first run may ask to set up a USB driver or rule and a firewall opening. See the
[Librarian notes](librarian/README.md) for what each does and how to do it by hand. On Windows, the driver and
firewall setup have not been tried on a real PC yet. Reports are welcome.

## Coming from DBI

Shelf can sit next to DBI; you do not have to remove anything first.

| In DBI | In Shelf |
|---|---|
| `dbibackend` on the computer | Librarian. Use it, not `dbibackend`. |
| Network sources in `dbi.config` | Read from `/switch/DBI/dbi.config` as they are |
| Local sources | Also read; press **(-)** in the file browser |
| MTP custom storages | Also read |
| Save backups | DBI's backup zips show up for restoring |
| Saves and dumps folders, version list URL | Taken from `dbi.config` if set |
| MTP install drive | **Run MTP responder**: copy an NSP to the **Install** drive |

Not every DBI feature is here, and settings other than the ones above are not imported.

If you plan to remove DBI, move what you still need out of `/switch/DBI` first, including `dbi.config` and the
`saves` folder.

### Without DBI

Put your own sources in `/shelf/sources.ini`:

    [Network sources]
    My PC=ApacheHTTP|http://192.168.1.10/games/
    NAS=FTP|ftp://192.168.1.20/switch/

    [Local sources]
    Backups=sdmc:/backups/

The source types are `ApacheHTTP` (a web folder listing), `FTP` and `URLList` (a text file of links).

## Build from source

Shelf needs [devkitPro](https://devkitpro.org) with `switch-dev` and these packages: `switch-curl`,
`switch-libarchive`, `switch-mbedtls`, `switch-libjpeg-turbo`, `switch-libpng`, `switch-bzip2`,
`switch-liblzma`, `switch-lz4`, `switch-zstd`, `switch-zlib` and `switch-libexpat`.

    make
    make test    # runs on the PC

Librarian needs Rust: `cargo build --release` in `librarian/`.

## Licence

GPL-2.0; see [LICENSE](LICENSE). The MTP code in `libhaze/` comes from Atmosphère's libhaze and has its own
licence file. The loader in `hbl/` is nx-hbloader with small changes, under the ISC licence in that folder.
