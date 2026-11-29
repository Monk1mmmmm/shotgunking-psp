#!/usr/bin/env python3
"""Build the PSP 1.5x text font: pico's charset/metrics x1.5, drawn on the hdtext overlay (480x270).

Glyphs: engine built-in `console` font (5x7, adv 6 = pico adv 4 * 1.5). pico is all-caps, so lowercase uses
console's capitals. Chars console lacks (°, button icons ⓵⓶⓷⓸éèêôû) = pico glyph scaled 1.5x (nearest).
Output: Sugar hex font string (docs/api/text_fonts.md §8), loaded by runtime/lua/psp.lua.

Usage: make_psp_font.py [outfile]   (default extracted/psp/pico15.hexfnt; needs extracted/builtin_fonts, game data)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decode_builtin_fonts as d  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PICO_CHARS = ("!\"#°%&'()*+,-./0123456789:;<=>?ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`@"
              "abcdefghijklmnopqrstuvwxyz{|}~⓵⓶⓷⓸éèêôû")
SCALE = 1.5


def bitmap(f, cp):
    g = f["glyphs"][cp]
    b = f["blob"]
    return g, [[(b[g["off"] + ((r * g["w"] + c) >> 3)] >> ((r * g["w"] + c) & 7)) & 1
                for c in range(g["w"])] for r in range(g["h"])]


def scaled(g, rows):
    w, h = round(g["w"] * SCALE), round(g["h"] * SCALE)
    out = [[rows[y * g["h"] // h][x * g["w"] // w] for x in range(w)] for y in range(h)]
    return dict(w=w, h=h, x=round(g["x"] * SCALE), y=round(g["y"] * SCALE), adv=round(g["adv"] * SCALE)), out


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "extracted/psp/pico15.hexfnt")
    pico, _ = d.parse_png_font(os.path.join(ROOT, "extracted/data/assets/fonts/pico_font.png"), PICO_CHARS)
    con = d.parse_font_string(open(os.path.join(ROOT, "extracted/builtin_fonts/console.txt")).read())
    glyphs, blob = [], bytearray()
    for ch in PICO_CHARS + "⬜":
        cp = ord(ch)
        src = ord(ch.upper()) if "a" <= ch <= "z" else cp
        if src in con["glyphs"] and cp < 0x80 or (cp == 0x2b1c and cp in con["glyphs"]):
            g, rows = bitmap(con, src)
            g = dict(w=g["w"], h=g["h"], x=g["x"], y=g["y"], adv=g["adv"])
        elif cp in pico["glyphs"]:
            g, rows = scaled(*bitmap(pico, cp))
        else:
            continue
        bits = bytearray((g["w"] * g["h"] + 7) // 8)
        for r, row in enumerate(rows):
            for c, v in enumerate(row):
                if v:
                    i = r * g["w"] + c
                    bits[i >> 3] |= 1 << (i & 7)
        glyphs.append("%X=%02X%02X%02X%02X%02X%X" % (cp, g["w"], g["h"], (g["x"] + 0x80) & 255,
                                                   (g["y"] + 0x80) & 255, (g["adv"] + 0x80) & 255, len(blob)))
        blob += bits
    space = round(pico["space"] * SCALE)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w") as fp:
        fp.write("%X|" % space + "|".join(glyphs) + "|" + blob.hex().upper())
    print("wrote %s: %d glyphs, space %d" % (out, len(glyphs), space))


if __name__ == "__main__":
    main()
