#!/usr/bin/env python3
"""Auto-generate 1.5x versions of the game's sprite sheets for the PSP hi-res render path.

Default: Scale3x (see below). --smart: nearest 1.5x where, per 16x16 tile, each pair of rows/cols becomes 3 by duplicating the
line with fewer thin features (pixels differing from both neighbours). Exact palette, shapes kept, 1-px lines stay
1 px where possible, but merges small separate details within a tile.
Scale3x then 2x2 majority: smoother diagonals; tiny (2-3 px) details can turn into blobs -> hand-fix those.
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


def smart15(px, w, h, tile=16):
    """1.5x by choosing, per 16x16 tile and per pair of lines, which line of the pair to duplicate:
    the one with fewer pixels that differ from both neighbours (thin features stay thin)."""
    def thin_rows(y0, y1, x0, x1):
        cost = {}
        for y in range(y0, y1):
            up = px[y - 1] if y > 0 else None
            dn = px[y + 1] if y + 1 < h else None
            c = 0
            for x in range(x0, x1):
                v = px[y][x]
                if (up is None or up[x] != v) and (dn is None or dn[x] != v):
                    c += 1
            cost[y] = c
        return cost

    def thin_cols(y0, y1, x0, x1):
        cost = {}
        for x in range(x0, x1):
            c = 0
            for y in range(y0, y1):
                v = px[y][x]
                l = px[y][x - 1] if x > 0 else None
                r = px[y][x + 1] if x + 1 < w else None
                if (l is None or l != v) and (r is None or r != v):
                    c += 1
            cost[x] = c
        return cost

    W, H = w * 3 // 2, h * 3 // 2
    out = [[None] * W for _ in range(H)]
    for ty in range(0, h, tile):
        for tx in range(0, w, tile):
            y1, x1 = min(ty + tile, h), min(tx + tile, w)
            rc, cc = thin_rows(ty, y1, tx, x1), thin_cols(ty, y1, tx, x1)
            ys = []
            for y in range(ty, y1, 2):
                if y + 1 < y1:
                    ys += [y, y, y + 1] if rc[y] <= rc[y + 1] else [y, y + 1, y + 1]
                else:
                    ys += [y]
            xs = []
            for x in range(tx, x1, 2):
                if x + 1 < x1:
                    xs += [x, x, x + 1] if cc[x] <= cc[x + 1] else [x, x + 1, x + 1]
                else:
                    xs += [x]
            oy, ox = ty * 3 // 2, tx * 3 // 2
            for j, sy in enumerate(ys):
                if oy + j >= H:
                    break
                for i, sx in enumerate(xs):
                    if ox + i < W:
                        out[oy + j][ox + i] = px[sy][sx]
    return out, W, H


def convert(name, force=False):
    src = os.path.join(SRC, name + ".png")
    dst = os.path.join(OUT, name + ".png")
    if os.path.exists(dst) and not force:
        print("keep", dst)
        return
    w, h, px = read_png_rgba(src)
    px = [[tuple(p[:3]) for p in row] for row in px]  # runtime maps RGB only (alpha ignored)
    if METHOD == "scale3x":
        out, W, H = down2(scale3x(px, w, h), px, w, h)
    elif METHOD == "near":
        out, W, H = down2([[p for p in row for _ in range(3)] for row in px for _ in range(3)], px, w, h)
    else:
        out, W, H = smart15(px, w, h)
    os.makedirs(OUT, exist_ok=True)
    write_png(dst, W, H, [bytes(v for p in row for v in p) for row in out])
    print("wrote %s %dx%d" % (dst, W, H))


METHOD = "scale3x"


def main(argv):
    global METHOD, OUT
    force = "--force" in argv
    if "--smart" in argv:
        METHOD = "smart"
    if "--near" in argv:
        METHOD = "near"
    for a in argv:
        if a.startswith("--out="):
            OUT = a[6:]
    names = [a for a in argv[1:] if not a.startswith("--")]
    if not names:
        names = sorted(f[:-4] for f in os.listdir(SRC)
                       if f.endswith(".png") and not f.startswith(("icon", "*")))
    for n in names:
        convert(n, force)


if __name__ == "__main__":
    main(sys.argv)
