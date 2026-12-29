#!/usr/bin/env python3
"""Makes a GD-ROM as files of a folder with IP.BIN and what belongs on the disc: makedisc.py FOLDER OUT.gdi [2352]
For tests, and for one's own discs that were taken apart. The third track has the files; 2352: with whole sectors, as they are often kept."""
import os, struct, sys

SECTOR, DENSE = 2048, 45000
folder, out = sys.argv[1], sys.argv[2]
size = int(sys.argv[3]) if len(sys.argv) > 3 else SECTOR
both = lambda n: struct.pack("<I", n) + struct.pack(">I", n)
both2 = lambda n: struct.pack("<H", n) + struct.pack(">H", n)
pad = lambda b: b + bytes(-len(b) % SECTOR)
def entry(name, sector, count, isFolder=False):
    length = 33 + len(name) + (len(name) + 1) % 2
    return (bytes([length, 0]) + both(sector) + both(count) + bytes([99, 12, 19, 0, 0, 0, 0, 2 if isFolder else 0, 0, 0]) + both2(1) + bytes([len(name)]) + name).ljust(length, b"\0")

names = sorted(n for n in os.listdir(folder) if n.upper() != "IP.BIN" and n != "manifest.json" and not n.startswith(".") and os.path.isfile(os.path.join(folder, n)))
head = open(os.path.join(folder, "IP.BIN"), "rb").read().ljust(16 * SECTOR, b"\0")[:16 * SECTOR]
at, places = DENSE + 24, {}
for n in names: places[n] = at; at += (os.path.getsize(os.path.join(folder, n)) + SECTOR - 1) // SECTOR
rows, sector = [b""], DENSE + 20
listed = [entry(b"\0", sector, 0, True), entry(b"\1", sector, 0, True)] + [entry(n.upper().encode() + b";1", places[n], os.path.getsize(os.path.join(folder, n))) for n in names]
for one in listed:
    if len(rows[-1]) + len(one) > SECTOR: rows.append(b"")
    rows[-1] += one
if len(rows) > 4: sys.exit("too many files")
directory = b"".join(pad(r) for r in rows)
root = entry(b"\0", sector, len(directory), True)
directory = root + entry(b"\1", sector, len(directory), True) + directory[68:]
table = struct.pack("<BBIH", 1, 0, sector, 1) + b"\0\0"
volume = bytearray(SECTOR)
volume[0:8] = b"\1CD001\1\0"; volume[8:40] = b" " * 32; volume[40:72] = b"DISC".ljust(32); volume[80:88] = both(at - DENSE); volume[120:132] = both2(1) + both2(1) + both2(SECTOR)
volume[132:140] = both(len(table)); volume[140:144] = struct.pack("<I", DENSE + 18); volume[148:152] = struct.pack(">I", DENSE + 19); volume[156:190] = root
base = os.path.splitext(out)[0]
def write(path, chunks, first):
    lba = first
    with open(path, "wb") as file:
        for chunk in chunks:
            for start in range(0, len(chunk), SECTOR):
                data = chunk[start:start + SECTOR].ljust(SECTOR, b"\0")
                if size == SECTOR: file.write(data)
                else:
                    f = lba + 150; bcd = lambda n: n // 10 << 4 | n % 10
                    file.write(b"\0" + b"\xff" * 10 + b"\0" + bytes([bcd(f // 4500 % 100), bcd(f // 75 % 60), bcd(f % 75), 1]) + data + bytes(288))
                lba += 1
def dense():
    yield head; yield bytes(volume); yield b"\xffCD001\1".ljust(SECTOR, b"\0"); yield pad(table); yield pad(struct.pack(">BBIH", 1, 0, sector, 1)); yield directory.ljust(4 * SECTOR, b"\0")
    for n in names:
        with open(os.path.join(folder, n), "rb") as file: yield file.read()
write(base + "-1.bin", [bytes(SECTOR * 300)], 0)
with open(base + "-2.raw", "wb") as file: file.write(bytes(2352 * 300))
write(base + "-3.bin", dense(), DENSE)
name = os.path.basename(base)
with open(out, "w") as file: file.write(f'3\n1 0 4 {size} "{name}-1.bin" 0\n2 600 0 2352 "{name}-2.raw" 0\n3 {DENSE} 4 {size} "{name}-3.bin" 0\n')
