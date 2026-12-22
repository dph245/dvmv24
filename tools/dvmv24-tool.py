#!/usr/bin/env python3
"""Read-only DVM-V24 V2 diagnostics for Linux. Optional hardware reset via RTS/DTR."""
import argparse
import contextlib
import fcntl
import hashlib
import os
from pathlib import Path
import re
import select
import struct
import subprocess
import sys
import tempfile
import termios as t
import time

BASE = 0x08000000
SIZE = 64 * 1024


@contextlib.contextmanager
def port(path, boot):
    busy = subprocess.run(['fuser', path], capture_output=True)
    if busy.returncode != 1 or busy.stderr:
        raise ValueError('Port belegt oder nicht prüfbar. P25Link vorher stoppen.')
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        fcntl.ioctl(fd, t.TIOCEXCL)
        old = t.tcgetattr(fd)
        cfg = t.tcgetattr(fd)
        cfg[:4] = [0, 0, t.CS8 | t.CLOCAL | t.CREAD | (t.PARENB if boot else 0), 0]
        cfg[4] = cfg[5] = t.B57600 if boot else t.B115200
        cfg[6][t.VMIN], cfg[6][t.VTIME] = 1, 0
        t.tcsetattr(fd, t.TCSAFLUSH, cfg)
        try:
            yield fd
        finally:
            t.tcsetattr(fd, t.TCSANOW, old)
            fcntl.ioctl(fd, t.TIOCNXCL)
    finally:
        os.close(fd)


def reset_v2(fd, rom):
    # CP2102N active-low outputs. Set BOOT0 before the falling DTR edge.
    # Leave DTR asserted after the pulse (capacitive reset on the V2).
    def line(bit, asserted):
        op = t.TIOCMBIS if asserted else t.TIOCMBIC
        fcntl.ioctl(fd, op, struct.pack('i', bit))

    line(t.TIOCM_DTR, False)
    line(t.TIOCM_RTS, rom)
    time.sleep(0.1)
    line(t.TIOCM_DTR, True)
    time.sleep(0.25)
    line(t.TIOCM_RTS, False)


@contextlib.contextmanager
def auto_rom(fd):
    try:
        reset_v2(fd, True)
        t.tcflush(fd, t.TCIFLUSH)
        yield
    finally:
        # Also try normal boot on timeout, NACK, file error or Ctrl-C.
        reset_v2(fd, False)


def read(fd, n, deadline):
    buf = bytearray()
    while len(buf) < n:
        left = deadline - time.monotonic()
        if left <= 0 or not select.select([fd], [], [], left)[0]:
            raise TimeoutError('Keine vollständige Antwort innerhalb der Frist')
        part = os.read(fd, n - len(buf))
        if not part:
            raise OSError('Serielle Verbindung getrennt')
        buf.extend(part)
    return bytes(buf)


def send(fd, data):
    if os.write(fd, data) != len(data):
        raise OSError('Unvollständige serielle Anfrage')


def version(fd):
    deadline = time.monotonic() + 4
    send(fd, b'\xfe\x03\x00')
    while True:
        if read(fd, 1, deadline) != b'\xfe':
            continue
        size = read(fd, 1, deadline)[0]
        if size < 3:
            continue
        frame = read(fd, size - 2, deadline)
        if frame[0] != 0:
            continue
        if len(frame) < 20 or frame[2] != 2:
            raise ValueError('Unbekanntes Versionsformat')
        # Skip the 16-byte identifier; never print it.
        desc = frame[19:].rstrip(b'\0').decode('ascii')
        if not re.fullmatch(r'DVM-V24[ -]V2[ -~]+', desc):
            raise ValueError('Unerwartete Gerätekennung')
        return f'{desc} (Protokoll {frame[1]})'


def ack(fd, request):
    send(fd, request)
    if read(fd, 1, time.monotonic() + 2) != b'\x79':
        raise ValueError('STM32 ohne ACK. Bootmodus oder Leseschutz prüfen. Abbruch.')


def identify(fd):
    # ST AN3155: synchronization, Get ID. Only medium-density STM32F1.
    ack(fd, b'\x7f')
    ack(fd, b'\x02\xfd')
    if read(fd, 4, time.monotonic() + 2) != b'\x01\x04\x10\x79':
        raise ValueError('STM32-ID 0x410 nicht bestätigt')


def image(fd):
    data = bytearray()
    for addr in range(BASE, BASE + SIZE, 256):
        ack(fd, b'\x11\xee')  # Read Memory
        a = addr.to_bytes(4, 'big')
        ack(fd, a + bytes([a[0] ^ a[1] ^ a[2] ^ a[3]]))
        ack(fd, b'\xff\x00')
        data.extend(read(fd, 256, time.monotonic() + 2))
    sp, pc = struct.unpack_from('<II', data)
    if not (len(data) == SIZE and 0x20000000 < sp <= 0x20005000
            and sp % 4 == 0 and pc & 1 and BASE < pc < BASE + SIZE):
        raise ValueError('Unplausible Größe oder Startvektoren')
    return bytes(data)


def backup(fd, out):
    identify(fd)
    data = image(fd)
    if data != image(fd):
        raise ValueError('Die beiden Auslesevorgänge unterscheiden sich')
    digest = hashlib.sha256(data).hexdigest()
    directory = Path(tempfile.mkdtemp(prefix='dvm-original-', dir=out))
    target = directory / 'firmware.bin'
    with target.open('xb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    if target.read_bytes() != data:
        raise OSError('Fehler beim Speichern')
    (directory / 'SHA256SUMS').write_text(f'{digest}  firmware.bin\n')
    print(directory, digest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', default='/dev/ttyUSB0')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--version', action='store_true', help='DVM-Firmwareversion lesen')
    mode.add_argument('--backup', type=Path, metavar='ORDNER', help='64 KiB doppelt lesen')
    boot = parser.add_mutually_exclusive_group()
    boot.add_argument('--auto-boot', action='store_true',
                      help='V2 mit UBT0 und URST: Hardware-Reset vor und nach Backup')
    boot.add_argument('--rom-active', action='store_true', help='STM32-ROM-Bootloader ist bereits aktiv')
    args = parser.parse_args()
    if (args.rom_active or args.auto_boot) != bool(args.backup):
        parser.error('Für --backup genau eine Option wählen: --auto-boot oder --rom-active')
    os.umask(0o077)
    if args.backup:
        args.backup.mkdir(mode=0o700, parents=True, exist_ok=True)
    with port(args.port, bool(args.backup)) as fd:
        if args.version:
            print(version(fd))
        elif args.auto_boot:
            with auto_rom(fd):
                backup(fd, args.backup)
        else:
            backup(fd, args.backup)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, t.error) as error:
        sys.exit(f'Abbruch: {error}')
