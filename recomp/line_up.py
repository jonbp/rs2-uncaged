#!/usr/bin/env python3
"""Find where things in the European version's code are in another version's.

usage: python3 recomp/line_up.py <config/images.json> <folder of the European disc> <folder of the other disc>

The runtime and mods name functions and variables by their addresses on the European disc. The
versions were made from nearly the same source, so the code is the same but for a few functions,
and whatever comes after one of those has moved. This walks through the code of both, pairs
up the instructions, and writes what it finds to the file that is called "moved" in the config: from each
address on, how much further things are in the other version, or null where there is no counterpart. Inside
a function that is not the same there is none, except for its start. The config must have the rest of both versions.
"""
import collections
import json
import os
import sys

from recomp import find_disc, load_images

SAME = 8                                                    # so many instructions alike, and the two are in step again


def shape(w):
    """An instruction without the part that is different when things have moved."""
    op = w >> 26
    return w & 0xFC000000 if op in (2, 3) else w & 0xFFFF0000 if 8 <= op <= 15 or 32 <= op <= 58 else w


def signed(k):
    return k - 0x10000 if k & 0x8000 else k


def word(im, a):
    return im.W[(a - im.base) >> 2]


def pair_up(a, b):
    """Addresses of instructions that are the same in both."""
    x, y = ([shape(word(im, p)) for p in range(im.t0, im.t1, 4)] for im in (a, b))
    i = j = 0
    while i < len(x) and j < len(y):
        if x[i] == y[j]:
            yield a.t0 + i * 4, b.t0 + j * 4
            i, j = i + 1, j + 1
            continue
        for skip in range(1, 1500):
            d = next((d for d in range(skip + 1) if i + d + SAME <= len(x) and x[i + d:i + d + SAME] == y[j + skip - d:j + skip - d + SAME]), None)
            if d is not None:
                break
        else:
            return
        i, j = i + d, j + skip - d


def addresses(a, b, pairs):
    """What the paired instructions name: functions that they call, and data whose address they put together in two halves."""
    calls, data = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)
    high, last = {}, 0
    for p, q in pairs:
        if p != last + 4:
            high.clear()
        last, w, v = p, word(a, p), word(b, q)
        op, rs, rt = w >> 26, w >> 21 & 31, w >> 16 & 31
        if op == 3:
            calls[0x80000000 | (w & 0x3FFFFFF) << 2][0x80000000 | (v & 0x3FFFFFF) << 2] += 1
        elif op == 15:
            high[rt] = (w & 0xFFFF) << 16, (v & 0xFFFF) << 16
        elif op in (8, 9) or 32 <= op <= 58:
            if rs in high and a.base <= high[rs][0] + signed(w & 0xFFFF) < 0x80200000:
                data[high[rs][0] + signed(w & 0xFFFF)][high[rs][1] + signed(v & 0xFFFF)] += 1
            if op < 40:
                high.pop(rt, None)
        elif op == 0:
            high.pop(w >> 11 & 31, None)
    return calls, data


def line_up(a, b):
    pairs = list(pair_up(a, b))
    calls, data = addresses(a, b, pairs)
    at, fa, fb = dict(pairs), sorted(a.funcs), sorted(b.funcs)
    in_order = dict(zip(fa, fb)) if len(fa) == len(fb) else {}
    rows = [(a.base, 0)]
    def add(p, by):
        if rows[-1][1] != by:
            rows.append((p, by))
    def variables(lo, hi):
        """Numbers can look like addresses. Those are the same in both, where variables have moved, or do not follow their neighbours."""
        known = [(p, data[p].most_common(1)[0][0] - p) for p in sorted(data) if lo <= p < hi]
        known = [(p, by) for p, by in known if by or not rows[-1][1]]
        for k, (p, by) in enumerate(known):
            if by == rows[-1][1] or by in (known[k - 1][1] if k else None, known[k + 1][1] if k + 1 < len(known) else None):
                add(p, by)
    variables(a.base, a.t0)
    for f, end in zip(fa, fa[1:] + [a.t1]):
        seen = calls[f] + data[f]
        g = in_order.get(f) or (seen.most_common(1)[0][0] if seen else at.get(f))
        if g is None:
            add(f, None)
            continue
        add(f, g - f)
        n = end - f
        if g + n > b.t1 or any(shape(word(a, f + k)) != shape(word(b, g + k)) for k in range(0, n, 4)):
            add(f + 4, None)
    add(a.t1, b.t1 - a.t1)
    variables(a.t1, 0x80200000)
    return rows


def main():
    path, folders = sys.argv[1], sys.argv[2:4]
    config = json.load(open(path))
    ours, other = (find_disc(config, f) for f in folders)
    parts = []
    for a, b in zip(load_images(ours, folders[0]), load_images(other, folders[1])):
        a.analyse()
        b.analyse()
        rows = line_up(a, b)
        cells = [json.dumps([f"0x{p:08X}", by]) for p, by in rows]
        parts.append(f'  "{a.name}": [\n' + ",\n".join("    " + ", ".join(cells[k:k + 6]) for k in range(0, len(cells), 6)) + "\n  ]")
        print(f"{a.name:8s} {len(rows):3d} places where the distance changes, {sum(by is None for _, by in rows)} of them without a counterpart")
    with open(os.path.join(os.path.dirname(path), other["moved"]), "w") as f:
        f.write("{\n" + ",\n".join(parts) + "\n}\n")


if __name__ == "__main__":
    main()
