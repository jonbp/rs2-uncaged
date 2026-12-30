#!/usr/bin/env python3
"""List / extract files from a PlayStation MODE2/2352 (or MODE1/2048) disc image.

usage: psxiso.py list    <track01.bin>
       psxiso.py extract <track01.bin> <outdir>
"""
import os, struct, sys


class Disc:
    def __init__(self, path):
        self.f = open(path, "rb")
        head = self.f.read(12)
        self.raw = head == b"\x00" + b"\xff" * 10 + b"\x00"
        self.ssize = 2352 if self.raw else 2048
        self.f.seek(0, 2)
        self.nsectors = self.f.tell() // self.ssize

    def sector(self, lba):
        """Return (submode, 2048-byte user data)."""
        self.f.seek(lba * self.ssize)
        s = self.f.read(self.ssize)
        if not self.raw:
            return 0, s
        if s[15] == 2:
            return s[18], s[24:24 + 2048]
        return 0, s[16:16 + 2048]

    def raw_sector(self, lba):
        self.f.seek(lba * self.ssize)
        return self.f.read(self.ssize)

    def read(self, lba, size):
        out = bytearray()
        while len(out) < size:
            out += self.sector(lba)[1]
            lba += 1
        return bytes(out[:size])

    def pvd(self):
        p = self.sector(16)[1]
        assert p[1:6] == b"CD001", "no ISO9660 volume descriptor"
        return p

    def walk(self):
        root = self.pvd()[156:156 + 34]
        yield from self._dir(struct.unpack_from("<I", root, 2)[0],
                             struct.unpack_from("<I", root, 10)[0], "")

    def _dir(self, lba, size, prefix):
        data = self.read(lba, size)
        o = 0
        while o < len(data):
            n = data[o]
            if n == 0:
                o = (o // 2048 + 1) * 2048
                continue
            r = data[o:o + n]
            ext, = struct.unpack_from("<I", r, 2)
            sz, = struct.unpack_from("<I", r, 10)
            flags = r[25]
            name = r[33:33 + r[32]]
            o += n
            if name in (b"\0", b"\1"):
                continue
            name = name.decode("latin1")
            if flags & 2:
                yield (prefix + name + "/", ext, sz, True)
                yield from self._dir(ext, sz, prefix + name + "/")
            else:
                yield (prefix + name.split(";")[0], ext, sz, False)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    d = Disc(sys.argv[2])
    if sys.argv[1] == "list":
        p = d.pvd()
        print("volume:", p[40:72].decode().strip(), " sectors:", d.nsectors)
        for name, lba, size, isdir in d.walk():
            print(f"{lba:7d} {size:10d}  {name}")
    elif sys.argv[1] == "extract":
        out = os.path.realpath(sys.argv[3])
        for name, lba, size, isdir in d.walk():
            p = os.path.realpath(os.path.join(out, name))
            assert p.startswith(out + os.sep), name
            if isdir:
                os.makedirs(p, exist_ok=True)
            elif lba >= d.nsectors:
                print("skip (CD audio track):", name)
            elif name.endswith(".STR") and d.raw:
                # Mode 2 stream: keep the 8-byte subheader (2336 bytes/sector)
                with open(p, "wb") as f:
                    for i in range((size + 2047) // 2048):
                        f.write(d.raw_sector(lba + i)[16:])
            else:
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "wb") as f:
                    f.write(d.read(lba, size))
        print("extracted to", out)


main()
