#!/usr/bin/env python3
"""Hand-made 1.5x art for small / odd-sized sprites (port's own pixel art, not game data).

Each entry replaces one exact source rect of a sheet in the PSP hi-res path:
  extracted/psp/hires/<sheet>/<x>_<y>_<w>_<h>.png
Art is text; legend maps chars to RGB (must be colours of the game palette). '.' = transparent (black, palt 0).
The runtime stretches the image over the 1.5x dest rect (floor(1.5*x0) .. ceil(1.5*x1)), so aim for
round-up sizes: 3 px -> 5, 5 px -> 8, 7 px -> 11.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from decode_builtin_fonts import write_png  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "extracted/psp/hires")

PAL = {".": (0, 0, 0), "1": (14, 21, 41), "2": (29, 43, 83), "3": (131, 118, 156), "4": (255, 204, 170), "5": (255, 0, 77)}

ART = {
    # info panel hit points: full heart (red) / lost heart (dark blue), native 3x3 at gfx (8,56) / (11,56)
    ("gfx", 8, 56, 3, 3): """
55.55
55555
55555
.555.
..5..""",
    ("gfx", 11, 56, 3, 3): """
22.22
22222
22222
.222.
..2..""",
}


def main():
    for (sheet, x, y, w, h), art in ART.items():
        rows = [r for r in art.strip("\n").split("\n")]
        d = os.path.join(OUT, sheet)
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, "%d_%d_%d_%d.png" % (x, y, w, h))
        write_png(p, len(rows[0]), len(rows), [bytes(v for ch in r for v in PAL[ch]) for r in rows])
        print("wrote", p)


if __name__ == "__main__":
    main()
