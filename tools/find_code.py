#!/usr/bin/env python3
"""Find MIPS code among unpacked archive entries and estimate each load address.

For each file, collect stack-frame prologues (addiu $sp,$sp,-N) and `jal`
targets. The load address is the offset that lands the most jal targets on
prologues.   usage: find_code.py <dir-of-.dat> [min_jals]
"""
import collections, glob, os, struct, sys

def analyse(d):
    n = len(d) // 4
    W = struct.unpack(f"<{n}I", d[:n * 4])
    pro = [i * 4 for i, w in enumerate(W) if (w >> 16) == 0x27BD and w & 0x8000]
    ret = sum(1 for w in W if w == 0x03E00008)
    jal = collections.Counter(0x80000000 | (w & 0x3FFFFFF) << 2 for w in W if w >> 26 == 3)
    jal = {t: c for t, c in jal.items() if 0x80010000 <= t < 0x80200000}
    H = collections.Counter()
    for t in jal:
        for p in pro:
            H[t - p] += 1
    best = H.most_common(2)
    return len(pro), ret, len(jal), best

if __name__ == "__main__":
    minj = int(sys.argv[2]) if len(sys.argv) > 2 else 8
    for f in sorted(glob.glob(os.path.join(sys.argv[1], "*.dat"))):
        d = open(f, "rb").read()
        pro, ret, jal, best = analyse(d)
        if ret >= 4 and jal >= minj and pro >= 4:
            b = " ".join(f"{a:#x}(x{c})" for a, c in best)
            print(f"{os.path.basename(f)} size={len(d):#x} prologues={pro} jr_ra={ret} jal_targets={jal} base: {b}")
