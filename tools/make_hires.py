#!/usr/bin/env python3
"""Auto-generate 1.5x versions of the game's sprite sheets for the PSP hi-res render path.

Method: Scale3x (AdvMAME3x, edge-aware, no new colors) then 2x2 downsample by majority. Ties go to the
color that is rarer in the 3x3 source neighbourhood, so 1-px details (outlines, eyes) survive.
Output is RGB with only colors from the source, so the runtime maps it to the same palette indices.
Hand-edited files can replace any output: the runtime only needs <name>.png at exactly 1.5x size.

Usage: make_hires.py [names...]   (default: every assets/gfx/*.png except icon)
       output: extracted/psp/hires/<name>.png ; existing files are kept unless --force
"""
import os
import sys
import zlib
import struct
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "extracted/data/assets/gfx")
OUT = os.path.join(ROOT, "extracted/psp/hires")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from decode_builtin_fonts import read_png_rgba, write_png  # noqa: E402


def scale3x(px, w, h):
    def P(x, y):
        return px[min(max(y, 0), h - 1)][min(max(x, 0), w - 1)]
    out = [[None] * (w * 3) for _ in range(h * 3)]
    for y in range(h):
        for x in range(w):
            A, B, C = P(x - 1, y - 1), P(x, y - 1), P(x + 1, y - 1)
            D, E, F = P(x - 1, y), P(x, y), P(x + 1, y)
            G, H, I = P(x - 1, y + 1), P(x, y + 1), P(x + 1, y + 1)
            e = [E] * 9
            if B != H and D != F:
                e[0] = D if D == B else E
                e[1] = B if (D == B and E != C) or (B == F and E != A) else E
                e[2] = F if B == F else E
                e[3] = D if (D == B and E != G) or (D == H and E != A) else E
                e[5] = F if (B == F and E != I) or (H == F and E != C) else E
                e[6] = D if D == H else E
                e[7] = H if (D == H and E != I) or (H == F and E != G) else E
                e[8] = F if H == F else E
            for k in range(9):
                out[y * 3 + k // 3][x * 3 + k % 3] = e[k]
    return out


def down2(big, src, w, h):
    W, H = w * 3 // 2, h * 3 // 2
    out = []
    for y in range(H):
        row = []
        for x in range(W):
            blk = [big[y * 2][x * 2], big[y * 2][x * 2 + 1], big[y * 2 + 1][x * 2], big[y * 2 + 1][x * 2 + 1]]
            cnt = Counter(blk).most_common()
            if len(cnt) > 1 and cnt[0][1] == cnt[1][1]:
                # tie: prefer the color that is rarer around the source pixel (keeps thin details)
                sx, sy = (x * 2) // 3, (y * 2) // 3
                around = Counter(src[min(max(sy + j, 0), h - 1)][min(max(sx + i, 0), w - 1)]
                                 for j in (-1, 0, 1) for i in (-1, 0, 1))
                tied = [c for c, n in cnt if n == cnt[0][1]]
                row.append(min(tied, key=lambda c: around[c]))
            else:
                row.append(cnt[0][0])
        out.append(row)
    return out, W, H


def convert(name, force=False):
    src = os.path.join(SRC, name + ".png")
    dst = os.path.join(OUT, name + ".png")
    if os.path.exists(dst) and not force:
        print("keep", dst)
        return
    w, h, px = read_png_rgba(src)
    px = [[tuple(p[:3]) for p in row] for row in px]  # runtime maps RGB only (alpha ignored)
    big = scale3x(px, w, h)
    out, W, H = down2(big, px, w, h)
    os.makedirs(OUT, exist_ok=True)
    write_png(dst, W, H, [bytes(v for p in row for v in p) for row in out])
    print("wrote %s %dx%d" % (dst, W, H))


def main(argv):
    force = "--force" in argv
    names = [a for a in argv[1:] if not a.startswith("--")]
    if not names:
        names = sorted(f[:-4] for f in os.listdir(SRC)
                       if f.endswith(".png") and not f.startswith(("icon", "*")))
    for n in names:
        convert(n, force)


if __name__ == "__main__":
    main(sys.argv)
