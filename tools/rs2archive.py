#!/usr/bin/env python3
"""Rollcage Stage II SPEED.IDX / SPEED.IMG archive reader.

SPEED.IDX is an array of 16-byte little-endian records:
    u32 offset      byte offset in SPEED.IMG (2048-byte aligned)
    u32 stored      bytes to read from disc (sector-rounded when packed)
    u32 size        unpacked size; equal to stored when the entry is not packed
    u32 margin      spare bytes needed past the end to unpack in place; 0 if not packed

GT20 block:
    0x00 'GT20'   0x04 u32 unpacked size   0x08 u32 margin (same as index)
    0x0C u32 pad  number of padding bytes between this header and the stream

GT20 stream: LZ77, flag bits come from 32-bit LE words, LSB first.
    0                literal byte
    1 0  <d8>        copy 2 (+2 if next bit set) (+1 if next bit set) from -(256-d8)
    1 1  <w16>       distance 8192-(w>>3); low 3 bits n: n!=0 -> length n+2
         n==0 <b8>   b&0x80 -> distance += 8192; m=b&0x7f:
                     m==0 -> length = next u16;  m==1 -> end;  else length m+2

usage: rs2archive.py list    <SPEED.IDX> <SPEED.IMG>
       rs2archive.py extract <SPEED.IDX> <SPEED.IMG> <outdir>
       rs2archive.py one     <SPEED.IDX> <SPEED.IMG> <index> <outfile>
"""
import os, struct, sys


def gt20_unpack(b):
    if b[:4] != b"GT20":
        raise ValueError("not a GT20 block")
    size, _type, pad = struct.unpack_from("<3I", b, 4)
    p = 16 + pad
    out = bytearray()
    bits, left = struct.unpack_from("<I", b, p)[0], 32
    p += 4

    def bit():
        # A new flag word is fetched as soon as the previous one is used up,
        # i.e. before any payload bytes that follow the last flag bit.
        nonlocal bits, left, p
        v = bits & 1
        bits >>= 1
        left -= 1
        if left == 0:
            pending[0] = True
        return v

    def refill():
        nonlocal bits, left, p
        if pending[0]:
            bits, left = struct.unpack_from("<I", b, p)[0], 32
            p += 4
            pending[0] = False

    pending = [False]

    def copy(dist, n):
        if dist > len(out):
            raise ValueError(f"bad distance {dist} at output {len(out):#x}")
        s = len(out) - dist
        if dist >= n:
            out.extend(out[s:s + n])
        else:
            for i in range(n):
                out.append(out[s + i])

    while True:
        if not bit():
            out.append(b[p]); p += 1        # payload precedes the refill here
            refill()
            continue
        refill()
        if bit():
            w = b[p] | b[p + 1] << 8
            p += 2
            dist, n = 0x2000 - (w >> 3), w & 7
            if n:
                n += 2
            else:
                c = b[p]; p += 1
                if c & 0x80:
                    dist += 0x2000
                m = c & 0x7f
                if m == 1:
                    break
                if m == 0:
                    n = b[p] | b[p + 1] << 8
                    p += 2
                else:
                    n = m + 2
            copy(dist, n)
            refill()
        else:
            dist = 0x100 - b[p]; p += 1
            n = 2
            # Source pointer carries on, so the pieces form one longer copy.
            refill()
            if bit():
                n += 2
            refill()
            if bit():
                n += 1
            copy(dist, n)
            refill()
    if len(out) != size:
        raise ValueError(f"unpacked {len(out):#x}, header says {size:#x}")
    return bytes(out)


class Archive:
    def __init__(self, idx, img):
        raw = open(idx, "rb").read()
        self.entries = [struct.unpack_from("<4I", raw, i)
                        for i in range(0, len(raw) - 15, 16)]
        self.img = open(img, "rb")

    def __len__(self):
        return len(self.entries)

    def stored(self, i):
        off, stored, _size, _t = self.entries[i]
        self.img.seek(off)
        return self.img.read(stored)

    def read(self, i):
        b = self.stored(i)
        return gt20_unpack(b) if self.entries[i][3] else b[:self.entries[i][2]]


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    a = Archive(sys.argv[2], sys.argv[3])
    if sys.argv[1] == "list":
        for i, (o, s, u, t) in enumerate(a.entries):
            print(f"{i:4d} off={o:#010x} stored={s:#8x} size={u:#8x} margin={t}")
    elif sys.argv[1] == "extract":
        os.makedirs(sys.argv[4], exist_ok=True)
        bad = 0
        for i in range(len(a)):
            try:
                d = a.read(i)
            except (ValueError, IndexError) as e:
                print(f"entry {i}: {e}"); bad += 1
                continue
            with open(os.path.join(sys.argv[4], f"{i:03d}.dat"), "wb") as f:
                f.write(d)
        print(f"{len(a) - bad}/{len(a)} entries unpacked")
        sys.exit(bad != 0)
    elif sys.argv[1] == "one":
        open(sys.argv[5], "wb").write(a.read(int(sys.argv[4], 0)))


if __name__ == "__main__":
    main()
