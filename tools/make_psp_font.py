#!/usr/bin/env python3
"""Build the PSP 1.5x text fonts from the game's pico font (drawn on the hdtext overlay at 480x270).

pico glyph cells (3x5 for text, 5x5 icons; adv = cell+1) are stretched to 1.5x by repeating INTERIOR rows/columns
only, so strokes stay 1 px and the square pico look is kept:  3 cols -> 5 (middle x3), 5 rows -> 7 (rows 1,3 x2),
5 cols -> 7, adv 4 -> 6, adv 6 -> 9, line height 6 -> 9.  Layout widths are exactly pico x1.5.

Outputs (Sugar hex font strings, docs/api/text_fonts.md §8):
  pico15.hexfnt     the text font
  pico15box.hexfnt  every glyph replaced by its solid ink box: used to draw outlines (see runtime/lua/psp.lua),
                    reproducing the native look of a 1-px outline around 3x5 pico glyphs (a solid badge).
Usage: make_psp_font.py [outdir]   (default extracted/psp)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decode_builtin_fonts as d  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PICO_CHARS = ("!\"#°%&'()*+,-./0123456789:;<=>?ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`@"
              "abcdefghijklmnopqrstuvwxyz{|}~⓵⓶⓷⓸éèêôû")
CELL_H = 5


def stretch_map(n):
    """index map n -> round(n*1.5): first/last kept single, extra copies go to interior indices."""
    m = {1: [0], 2: [0, 1, 1], 3: [0, 1, 1, 1, 2], 4: [0, 1, 1, 2, 2, 3], 5: [0, 1, 1, 2, 3, 3, 4]}
    if n in m:
        return m[n]
    out = []
    for i in range(n):
        out += [i] * (2 if 0 < i < n - 1 and i % 2 == 1 else 1)
    while len(out) < round(n * 1.5):
        out.insert(len(out) // 2, out[len(out) // 2])
    return out


def best_map(cell, n, axis):
    """per-glyph stretch: of the candidate maps for n -> round(1.5n), pick the one whose duplicated
    rows/cols carry the least ink (gaps stretch, 1-px strokes stay 1 px); ties -> first (symmetric) one."""
    cands = {3: [[0, 1, 1, 1, 2], [0, 0, 1, 2, 2]],
             5: [[0, 1, 1, 2, 3, 3, 4], [0, 1, 2, 2, 2, 3, 4], [0, 1, 1, 2, 2, 3, 4], [0, 1, 2, 2, 3, 3, 4],
                 [0, 1, 1, 1, 2, 3, 4], [0, 1, 2, 3, 3, 3, 4]]}.get(n, [stretch_map(n)])
    ink = [sum(cell[i]) for i in range(n)] if axis == 0 else [sum(row[i] for row in cell) for i in range(n)]
    def cost(m):
        return sum(ink[i] * (m.count(i) - 1) for i in range(n))
    return min(cands, key=cost)


def bitmap(f, cp):
    g = f["glyphs"][cp]
    b = f["blob"]
    return g, [[(b[g["off"] + ((r * g["w"] + c) >> 3)] >> ((r * g["w"] + c) & 7)) & 1
                for c in range(g["w"])] for r in range(g["h"])]


def stretched(g, rows):
    """place glyph in its pico cell, stretch the cell, crop back to ink."""
    cw = g["adv"] - 1
    cell = [[0] * cw for _ in range(CELL_H)]
    for r, row in enumerate(rows):
        for c, v in enumerate(row):
            y, x = g["y"] + r, g["x"] + c
            if 0 <= y < CELL_H and 0 <= x < cw:
                cell[y][x] = v
    mx, my = best_map(cell, cw, axis=1), best_map(cell, CELL_H, axis=0)
    big = [[cell[sy][sx] for sx in mx] for sy in my]
    ys = [y for y, row in enumerate(big) if any(row)]
    xs = [x for x in range(len(mx)) if any(row[x] for row in big)]
    adv = round(g["adv"] * 1.5)   # layout must stay exactly pico x1.5
    if not ys:
        return dict(w=0, h=0, x=0, y=0, adv=adv), []
    x0, x1, y0, y1 = xs[0], xs[-1], ys[0], ys[-1]
    return dict(w=x1 - x0 + 1, h=y1 - y0 + 1, x=x0, y=y0, adv=adv), [row[x0:x1 + 1] for row in big[y0:y1 + 1]]


def encode(glyphs, space):
    parts, blob = [], bytearray()
    for cp, g, rows in glyphs:
        bits = bytearray((g["w"] * g["h"] + 7) // 8)
        for r, row in enumerate(rows):
            for c, v in enumerate(row):
                if v:
                    i = r * g["w"] + c
                    bits[i >> 3] |= 1 << (i & 7)
        parts.append("%X=%02X%02X%02X%02X%02X%X" % (cp, g["w"], g["h"], (g["x"] + 0x80) & 255,
                                                  (g["y"] + 0x80) & 255, (g["adv"] + 0x80) & 255, len(blob)))
        blob += bits
    return "%X|" % space + "|".join(parts) + "|" + blob.hex().upper()


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "extracted/psp")
    pico, _ = d.parse_png_font(os.path.join(ROOT, "extracted/data/assets/fonts/pico_font.png"), PICO_CHARS)
    text, box = [], []
    for ch in PICO_CHARS:
        cp = ord(ch)
        if cp not in pico["glyphs"]:
            continue
        g, rows = stretched(*bitmap(pico, cp))
        text.append((cp, g, rows))
        box.append((cp, g, [[1] * g["w"] for _ in range(g["h"])]))
    space = round(pico["space"] * 1.5)
    os.makedirs(outdir, exist_ok=True)
    for name, gl in (("pico15", text), ("pico15box", box)):
        p = os.path.join(outdir, name + ".hexfnt")
        with open(p, "w") as fp:
            fp.write(encode(gl, space))
        print("wrote %s: %d glyphs, space %d" % (p, len(gl), space))
    # preview of a few glyphs
    for ch in "1:T=AI":
        for cp, g, rows in text:
            if cp == ord(ch):
                print(ch, g)
                print("\n".join("".join("#" if v else "." for v in r) for r in rows))


if __name__ == "__main__":
    main()
