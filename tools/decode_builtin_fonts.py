#!/usr/bin/env python3
"""Decode the Sugar engine's built-in bitmap fonts embedded in shotgun_king.exe.

Format (one NUL-terminated ASCII string per font, see docs/api/text_fonts.md):

    <space>|<cp>=<WW><HH><XX><YY><AA><OFF>|<cp>=...|...|<HEXBITMAP>

  space   : hex, space/tab advance in px (font+0x18)
  cp      : hex codepoint (UTF-16 code unit, BMP only)
  WW HH   : glyph bitmap width / height, 2 hex digits each
  XX YY   : x / y draw offset, 2 hex digits, biased by 0x80 (signed = v-0x80)
  AA      : advance, 2 hex digits, biased by 0x80
  OFF     : remaining hex digits = BYTE offset of the glyph in the bitmap blob
  last    : the blob, hex bytes. Each glyph = W*H bits, row-major, LSB-first
            inside each byte, rows NOT padded; a glyph starts on a byte boundary.

Usage:
    decode_builtin_fonts.py [exe] [outdir]        -> one <name>.png atlas per font
    decode_builtin_fonts.py --hex [exe] [outdir]  -> raw strings as <name>.txt (runtime input)
    decode_builtin_fonts.py --png-font <png> <chars> [outdir]
        -> parse a PNG font with the engine's column-scan algorithm and render it
"""
import os
import re
import struct
import sys
import zlib

# Order of the 5 strings in .rdata == order of registration in the static
# initializer FUN_006e3320 (names are the engine font names).
BUILTIN_NAMES = ["big", "console", "icons", "old_console", "thin"]


# ---------------------------------------------------------------- PNG I/O
def write_png(path, w, h, rows):
    """rows: list of bytes objects, RGB 8-bit, len 3*w each."""
    raw = b"".join(b"\0" + r for r in rows)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def read_png_rgba(path):
    """Minimal non-interlaced PNG reader -> (w, h, list of rows of RGBA tuples)."""
    d = open(path, "rb").read()
    i, idat, plte, trns = 8, b"", None, None
    while i < len(d):
        n, t = struct.unpack(">I4s", d[i:i + 8])
        c = d[i + 8:i + 8 + n]
        i += 12 + n
        if t == b"IHDR":
            w, h, bd, ct, _, _, il = struct.unpack(">IIBBBBB", c)
        elif t == b"IDAT":
            idat += c
        elif t == b"PLTE":
            plte = c
        elif t == b"tRNS":
            trns = c
    assert bd == 8 and il == 0, "only 8-bit non-interlaced PNGs supported"
    raw = zlib.decompress(idat)
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct]
    bpp, stride = ch, w * ch
    out, prev, o = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[o]
        line = bytearray(raw[o + 1:o + 1 + stride])
        o += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        row = []
        for x in range(w):
            px = line[x * ch:(x + 1) * ch]
            if ct == 6:
                row.append(tuple(px))
            elif ct == 2:
                row.append(tuple(px) + (255,))
            elif ct == 0:
                row.append((px[0],) * 3 + (255,))
            elif ct == 4:
                row.append((px[0],) * 3 + (px[1],))
            else:
                k = px[0]
                a = trns[k] if trns and k < len(trns) else 255
                row.append(tuple(plte[k * 3:k * 3 + 3]) + (a,))
        out.append(row)
    return w, h, out


# ---------------------------------------------------------------- decoding
def find_builtin_strings(exe):
    found = []
    for m in re.finditer(rb"(?<![0-9A-Za-z|=])[0-9A-F]{1,2}\|[0-9A-F]+=[0-9A-F]{10,}\|", exe):
        s = m.start()
        e = exe.index(b"\0", s)
        found.append((s, exe[s:e].decode("ascii")))
    return found


def parse_font_string(s):
    """Return dict(space=int, glyphs={cp: dict(w,h,x,y,adv,off)}, blob=bytes)."""
    parts = s.split("|")
    space = int(parts[0], 16)
    blob = bytes.fromhex(parts[-1])
    glyphs = {}
    for p in parts[1:-1]:
        k, v = p.split("=")
        glyphs[int(k, 16)] = dict(
            w=int(v[0:2], 16), h=int(v[2:4], 16),
            x=int(v[4:6], 16) - 0x80, y=int(v[6:8], 16) - 0x80,
            adv=int(v[8:10], 16) - 0x80, off=int(v[10:], 16))
    return dict(space=space, glyphs=glyphs, blob=blob)


def glyph_pixels(g, blob):
    """Yield (col,row) of set pixels: bits LSB-first, row-major, unpadded rows."""
    base = g["off"] * 8
    for r in range(g["h"]):
        for c in range(g["w"]):
            bit = base + r * g["w"] + c
            if (blob[bit >> 3] >> (bit & 7)) & 1:
                yield c, r


def font_metrics(f):
    gl = f["glyphs"].values()
    maxw = max(g["w"] for g in gl)
    bottom = max(g["y"] + g["h"] for g in gl)
    return dict(space=f["space"], maxw_plus1=maxw + 1, bottom=bottom, line_h=bottom + 2)


# ---------------------------------------------------------------- rendering
def render_atlas(f, path, scale=4, cols=16, pad=2):
    gl = sorted(f["glyphs"].items())
    cw = max(max(g["adv"], g["x"] + g["w"]) for _, g in gl) + pad
    top = min(min(g["y"] for _, g in gl), 0)
    bot = max(g["y"] + g["h"] for _, g in gl)
    ch = bot - top + pad
    nrows = (len(gl) + cols - 1) // cols
    W, H = cols * cw * scale, nrows * ch * scale
    img = [bytearray(b"\x20\x20\x30" * W) for _ in range(H)]

    def put(x, y, rgb):
        for yy in range(y * scale, y * scale + scale):
            for xx in range(x * scale, x * scale + scale):
                img[yy][xx * 3:xx * 3 + 3] = rgb

    for i, (cp, g) in enumerate(gl):
        ox, oy = (i % cols) * cw, (i // cols) * ch - top
        for a in range(g["adv"]):            # advance box (dark blue)
            for b in range(bot - top):
                put(ox + a, oy + top + b, b"\x30\x30\x60")
        for c, r in glyph_pixels(g, f["blob"]):
            put(ox + g["x"] + c, oy + g["y"] + r, b"\xff\xff\xff")
    write_png(path, W, H, [bytes(r) for r in img])


# ---------------------------------------------------------------- PNG fonts
def parse_png_font(path, chars, spacing=1):
    """Engine algorithm FUN_0043d370 (newfnt(name, path.png, chars[, spacing]))."""
    w, h, px = read_png_rgba(path)
    bg = px[0][0]
    glyphs, blob = {}, bytearray()
    start, ci = 0, 0
    space = 0
    minink, lastink, top, bottom = w, 0, h - 1, 0
    for x in range(w):
        if ci >= len(chars):
            break
        any_px = ink = False
        ctop, cbot, inrun = 0, 0, False
        for y in range(h):
            nonbg = px[y][x] != bg
            if y == h - 1:                      # last row = width-marker row
                if inrun:
                    cbot = h - 1
                    inrun = False
                if nonbg:
                    if not any_px:
                        ctop = y
                    any_px = inrun = True
            elif nonbg:
                ink = True
                if not any_px:
                    ctop = y
                any_px = inrun = True
            elif inrun:
                inrun = False
                cbot = y
        if any_px:
            if ink:
                lastink = x
                minink = min(minink, x)
            top = min(top, ctop)
            bottom = max(bottom, cbot)
            continue
        if x == start:                          # empty column, no glyph open
            start = x + 1
            continue
        cell = x - start
        gw, gh = lastink + 1 - minink, bottom - top
        cp = ord(chars[ci])
        ci += 1
        g = dict(w=gw & 255, h=gh & 255, x=minink - start, y=top, adv=cell + spacing, off=len(blob))
        bits = bytearray((gw * gh + 7) // 8) if gw > 0 and gh > 0 else bytearray()
        for r in range(max(gh, 0)):
            for c in range(max(gw, 0)):
                if px[top + r][minink + c] != bg:
                    b = r * gw + c
                    bits[b >> 3] |= 1 << (b & 7)
        blob += bits
        glyphs[cp] = g
        if cp == 0x20 or space == 0:
            space = cell + 1
        start = x + 1
        minink, lastink, top, bottom = w, 0, h - 1, 0
    return dict(space=space, glyphs=glyphs, blob=bytes(blob)), ci


def main(argv):
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.dirname(here)
    if len(argv) > 1 and argv[1] == "--png-font":
        png, chars = argv[2], argv[3]
        outdir = argv[4] if len(argv) > 4 else "."
        os.makedirs(outdir, exist_ok=True)
        f, used = parse_png_font(png, chars)
        print("%s: %d glyphs parsed, %d chars given; metrics %s"
              % (png, len(f["glyphs"]), len(chars), font_metrics(f)))
        for cp, g in sorted(f["glyphs"].items()):
            print("  U+%04X %r %s" % (cp, chr(cp), g))
        out = os.path.join(outdir, os.path.splitext(os.path.basename(png))[0] + "_parsed.png")
        render_atlas(f, out)
        print("wrote", out)
        return
    if len(argv) > 1 and argv[1] == "--hex":
        # raw font strings for the runtime: <outdir>/<name>.txt
        exe = argv[2] if len(argv) > 2 else os.path.join(root, "extracted/bin/shotgun_king.exe")
        outdir = argv[3] if len(argv) > 3 else os.path.join(root, "extracted/builtin_fonts")
        os.makedirs(outdir, exist_ok=True)
        for i, (off, s) in enumerate(find_builtin_strings(open(exe, "rb").read())):
            with open(os.path.join(outdir, BUILTIN_NAMES[i] + ".txt"), "w") as f:
                f.write(s if isinstance(s, str) else s.decode("ascii"))
        print("wrote", outdir)
        return
    exe = argv[1] if len(argv) > 1 else os.path.join(root, "extracted/bin/shotgun_king.exe")
    outdir = argv[2] if len(argv) > 2 else "."
    os.makedirs(outdir, exist_ok=True)
    data = open(exe, "rb").read()
    strs = find_builtin_strings(data)
    if len(strs) != len(BUILTIN_NAMES):
        print("warning: found %d font strings, expected %d" % (len(strs), len(BUILTIN_NAMES)))
    for i, (off, s) in enumerate(strs):
        name = BUILTIN_NAMES[i] if i < len(BUILTIN_NAMES) else "font%d" % i
        f = parse_font_string(s)
        m = font_metrics(f)
        cps = sorted(f["glyphs"])
        print("%-12s file+0x%06x len=%d glyphs=%d %s" % (name, off, len(s), len(cps), m))
        print("             codepoints: " + " ".join("%X" % c for c in cps))
        out = os.path.join(outdir, name + ".png")
        render_atlas(f, out)
        print("             wrote", out)


if __name__ == "__main__":
    main(sys.argv)
