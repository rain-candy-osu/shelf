#!/usr/bin/env python3
"""Serves packages to Shelf's "Install title from USB" over USB. Needs PyUSB: pip install pyusb

usage: shelfbackend.py FILE_OR_FOLDER...
"""
import pathlib
import struct
import sys
import time

EXIT, FILE_RANGE, LIST, REPORT = 0, 2, 3, 4
REQUEST, RESPONSE, ACK = 0, 1, 2
TYPES = {'.nsp', '.nsz', '.xci', '.xcz'}


def collect(paths):
    files = {}
    for path in map(pathlib.Path, paths):
        for f in sorted(path.iterdir()) if path.is_dir() else [path]:
            if f.is_file() and f.suffix.lower() in TYPES:
                files[f.name] = f
    return files


def serve(files, read, write):
    """read(n) returns n bytes from the console, write(bytes) sends to it."""
    def header(kind, command, size):
        write(struct.pack('<4sIII', b'DBI0', kind, command, size))

    while True:
        magic, _, command, size = struct.unpack('<4sIII', read(16))
        if magic != b'DBI0':
            continue
        if command == EXIT:
            header(RESPONSE, EXIT, 0)
            return
        if command == LIST:
            names = ''.join(n + '\n' for n in files).encode()
            header(RESPONSE, LIST, len(names))
            if names:
                read(16)
                write(names)
        elif command == REPORT:
            header(ACK, REPORT, size)
            print(read(size).decode(errors='replace').replace('\n', ' '))
            header(RESPONSE, REPORT, 0)
        elif command == FILE_RANGE:
            header(ACK, FILE_RANGE, size)
            request = read(size)
            length, offset, name_length = struct.unpack('<IQI', request[:16])
            name = request[16:16 + name_length].decode()
            header(RESPONSE, FILE_RANGE, length)
            read(16)
            with open(files[name], 'rb') as f:  # only names that were listed
                f.seek(offset)
                while length:
                    chunk = f.read(min(length, 0x100000))
                    if not chunk:  # a short or broken package: send zeros, which the console rejects, and carry on
                        chunk = bytes(min(length, 0x100000))
                    write(chunk)
                    length -= len(chunk)


def main():
    files = collect(sys.argv[1:])
    if not files:
        sys.exit(__doc__)
    import usb.core
    print(f'{len(files)} packages. Waiting for the console...')
    while (dev := usb.core.find(idVendor=0x057E, idProduct=0x3000)) is None:
        time.sleep(1)
    dev.set_configuration()
    print('Connected.')
    serve(files, lambda n: bytes(dev.read(0x81, n, timeout=0)), lambda data: dev.write(0x01, data, timeout=0))


if __name__ == '__main__':
    main()
