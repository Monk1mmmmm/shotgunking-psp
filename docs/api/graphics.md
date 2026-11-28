# Sugar graphics API: draw state and primitives

Scope: camera, tcamera, clip, color, pal, palt, palette, rgb, hsv, blend, fillp, sfillp, cls, pset, pget,
line, rect, rectfill, circ, circfill, oval, ovalfill, rrect, rrectfill, tri, trifill.

Sources: `extracted/api_bindings.c`, plus Ghidra and objdump of `shotgun_king.exe` (image base 0x400000).
Addresses are VAs. "GUESS" marks anything I inferred and did not read directly from code.

---

## 0. Argument conversion (applies to every binding below)

* `lua_tonumber` returns 0 for nil or a non-number, so a **missing argument reads as 0**.
* Most numeric arguments go through `F(x)` = `thunk_FUN_00418510` = **`floor(x)`**. The disassembly at
  0x418510 sets the x87 rounding control to RC=01 (round down) and then runs FRNDINT. (0x418550 is the
  matching `ceil`.)
* After that, every `ROUND(...)` in the decompile is a C cast: `fistp` with RC=11, which **truncates toward 0**.
  Arguments that skip `F()` are therefore truncated, not floored. These are: the `tcamera` x/y, the
  `clip` w/h, the `circ`/`circfill` radius (it stays a double), the `fillp` pattern, the `sfillp` pattern,
  and the `rectfill` 5-arg color.
* `(char)(short)ROUND(v)` takes a 16-bit `fistp` and keeps the low byte, so the value wraps mod 256. A value
  outside the int16 range becomes 0x8000, so the byte is 0.
* A color argument is `(int)v & 0xffff`: a 16-bit "color pair" (see 1.3).

## 1. Pixel model

### 1.1 Framebuffer
* **8-bit indexed.** Every surface (the screen and off-screen `newsrf` surfaces) is a `w*h` byte array with no
  padding, `pixel(x,y) = buf[y*w + x]`. `cls` is a plain `memset(buf, c, w*h)`.
* Surface struct, partial: `+0x18` int w, `+0x1c` int h, `+0x20` -> pointer to the pixel-buffer pointer
  (`**(u8***)(s+0x20)`).
* Native screen size is 320x180. That comes from game code (`MCW/MCH`), not from this module.

### 1.2 Palette: global, RGB, at most 256 entries
* `u32 PAL_RGB[256]` @ 0x7efd60 holds ARGB, and alpha is always forced to 0xff. `u16 PAL_N` @ 0x7efd40 is the
  number of user colors.
* Setting a palette of `n` colors (FUN_00418cb0): clamp `n` to 256. Then for every `i` in 0..255:
  `PAL_RGB[i] = src[i % n] | 0xff000000`. **The palette repeats mod n across all 256 indices.** `n == 0`
  raises the error "Cannot use empty palette." and changes nothing.
* The same call also finds the darkest index (@0x7efd1c) and the brightest index (@0x7efd1d) among the first
  `n` entries. It uses an OKLab-style L computed on raw `c/255`, with no sRGB linearisation:
  `l=.4122r+.5363g+.0515b, m=.2119r+.6807g+.1074b, s=.0883r+.2818g+.6303b`, then
  `L=.2104542553*cbrt(l)+.7936177850*cbrt(m)-.0040720468*cbrt(s)`. The comparisons are strict, so on a tie
  the first index wins. These values are read by FUN_004197e0, which belongs to another API (not in scope).
  After the palette changes, every window's shader `palette` uniform is refreshed (FUN_00428d50 ->
  FUN_00491da0).
* **Boot palette.** At gfx init (FUN_0041b1d0) the palette is set to 34 colors copied from 0x701040, in
  order 0..33:
  `000000 4c006b 1600ff 0000e2 002429 002000 2d0400 830000 8d0000 ea0bff 004bff 00b7ff 00eb52 2cae00 ff3a00
  ff0000 ff009e edc2ff 07ffff 00ffff 1fff6b ffff00 ffaa01 ff7690 ff84ff ccfcff 84ffff 83ffff cdffa3 fffa80
  ffd8a1 ffcdfc ffdbff ffffff`
* **What the game actually uses.** `code.lua:49` calls `palette("assets/gfx/gfx.png")`. That PNG gives 6
  colors: **0=#000000 1=#0e1529 2=#1d2b53 3=#83769c 4=#ffccaa 5=#ff004d**. Through the mod-6 repeat, index
  6 is #000000 again, index 7 is #0e1529, and so on. The punkcake intro temporarily switches to 3- or
  4-color palettes and restores the 6-color one afterwards.

### 1.3 Draw state struct (one per "state", current state pointer `ST` = `*(void**)0x7ef440`)
There are up to 8 states, each 0x670 bytes, at `0x7ec0c0 + i*0x670`, with an in-use flag at `0x7ec0a4[i]`.
Creating a new state (FUN_00403fe0) **copies the current state**, then mallocs a new 64 KiB blend table
without initialising it. Offsets:

| off | type | meaning |
|---|---|---|
| +0x000 | Window* | current window (NULL = none). Window: `+0x28` screen Surface*, `+0x2c` overlay Surface*, `+0x34` overlay transparent index, `+0x58` s16 border color index (<0 = black), `+0x60` GL shader (0 = shaderless SDL path), `+100` **u8 display palette[256]** |
| +0x004 | Surface* | current render target |
| +0x008/+0x00c | int | camera x / y |
| +0x010/+0x014 | int | clip x0 / **x1 (inclusive)** |
| +0x018/+0x01c | int | clip y0 / **y1 (inclusive)** |
| +0x020 | u8 | color 1 (primary), the low byte of the color pair |
| +0x021 | u8 | color 2 (fill-pattern secondary), the high byte |
| +0x022 | u8[256] | **draw palette** (`pal(a,b)`) |
| +0x122 | u16 | fillp pattern |
| +0x124 | u8 | fillp two-color flag: 1 = bits set draw color 2, 0 = bits set are skipped |
| +0x12c..+0x163 | | GUESS: current/default font descriptors (7 dwords each, written by gfx init). Not part of graphics. |
| +0x164 | u8[256] | palt: 1 = transparent. Sprites only, see 1.6 |
| +0x264 | u32[256] | sfillp table: `hi16 = pattern`, `lo16 = color pair` |
| +0x664 | u8* | blend table, 65536 bytes |

Initial values from gfx init: camera (0,0); clip = full target; `pal()` reset (see `pal`); `fillp(0)`
(pattern 0, two-color); `sfillp()` reset; blend = identity. The color starts as 0 (zeroed .bss, GUESS
nothing sets it). The target is the window's screen surface. With no window it is a 1x1 placeholder surface.

### 1.4 The per-pixel write (`plot`, FUN_00420bd0; hline FUN_004202a0 and vline FUN_00420ab0 inline the same thing)
Coordinates here are **target coordinates**, meaning camera already applied, and each caller has already
clipped them.
```c
u8 plot_color(int x, int y) { /* returns -1 when skipped */
    int bit = (ST->fillp >> (((y & 3) << 2) | (x & 3))) & 1;   // bit0 = (0,0), bit3 = (3,0), bit4 = (0,1) ... bit15 = (3,3)
    if (ST->fillp_twocolor) return bit ? ST->drawpal[ST->col2] : ST->drawpal[ST->col1];
    else                    return bit ? -1                    : ST->drawpal[ST->col1];
}
void plot(int x, int y) {
    int c = plot_color(x, y); if (c < 0) return;
    u8 *p = &TARGET[y*W + x];
    *p = ST->blend[(*p << 8) | c];   // blend: index = dst<<8 | src
}
```
* **The fillp bit order is NOT PICO-8's.** Here bit 0 is the top-left pixel (PICO-8 uses bit 15). The
  pattern is anchored to target pixels (after camera), not to the shape.
* The draw palette is applied to the source color. **palt does not affect primitives.**
* The blend table always runs. Its identity value is `blend[i] = i & 0xff`, which means "write src".
* Clipping is done by each primitive (bbox reject, span clamp, or a per-pixel test). The pixel write
  itself does not check bounds.

### 1.5 Presentation: display palette
At flip, `rgb = PAL_RGB[ win->disppal[ fb[i] ] ]`, written to an ARGB8888 texture. This happens in
FUN_004288a0 (shaderless SDL path). The GL path does the same thing in a shader, with the uniform
`palette[256]` (vec3) = `PAL_RGB[disppal[i]]/255` (FUN_00491da0). The border/clear color is
`PAL_RGB[disppal[win+0x58]]`. So there are two remap stages:
**draw palette** (applied when drawing, baked into the indices) and **display palette** (applied at
present, `pal(a,b,true)`).

### 1.6 Sprite path (for context; the sprite APIs belong to another spec)
For each source pixel `s`: `e = sfillp[s]`, `bit = (e>>16 >> (((dy&3)<<2)|(dx&3))) & 1` with `dx,dy` =
destination target coordinates, `c = bit ? (e>>8)&0xff : e&0xff`. Then `if (palt[c]) skip`, and finally
`dst = blend[dst<<8 | drawpal[c]]` (code at 0x42de50). So palt is tested on the color **after** the sfillp
substitution. The fillp pattern does not apply to sprites.

---

## 2. Functions

### camera([x, y]) -> nothing
* `camera()` (0 args) sets cam = (0,0). Otherwise `cam.x = floor(x)`, `cam.y = floor(y)`. A missing y reads 0.
* Every primitive **subtracts** the camera: `tx = x - cam.x`.
* Game: `camera()` and `camera(x,y)`. `libs/hdtext.lua` wraps `camera`/`tcamera` to mirror the values in
  Lua. The wrapper still calls the native one.

### tcamera(dx, dy) -> nothing
`cam.x += (int)dx; cam.y += (int)dy` (truncated, not floored). The game uses it 37 times, always with
integer offsets, in pairs that undo each other (e.g. the outline trick in `brd()`).

### clip([x, y, w, h [, rel]]) -> nothing
* `clip()`: if a target exists, clip = {0, 0, W-1, H-1}.
* Otherwise (any argument count from 1 to 4 reads missing args as 0, and `rel` only counts when there are 5
  or more args):
```c
x = floor(x); y = floor(y); w = (int)w; h = (int)h;     // w,h truncated
if (rel) { x -= cam.x; y -= cam.y; }                     // rel=true: rect given in camera space
clip.x0 = max(x, 0);           clip.y0 = max(y, 0);
clip.x1 = min(x + w, W) - 1;   clip.y1 = min(y + h, H) - 1;   // W,H = current target size
```
  Both bounds are inclusive. There is no intersection with the previous clip, and no check that x0 <= x1:
  an empty or inverted rect simply draws nothing.
* `target(...)` resets the clip to the full new surface (FUN_0041bbb0 / FUN_0041a210). It does **not**
  reset the camera.
* Game: 20x `clip()`, 11x 4-arg, 13x with `true`.

### color([c] | a, b) -> nothing
* 0 args: color pair = 0.
* 1 arg: pair = `floor(c) & 0xffff`, so c1 = low byte and c2 = high byte. `color(5)` sets c2 = 0.
* 2 args: c1 = `a & 0xff`, c2 = `b & 0xff`.
* Every primitive that takes an optional color argument **writes it into this state permanently**, the
  same way PICO-8 does. Game: `color(3)`, `color(3,4)`.

### pal() / pal(a, b [, disp]) / pal(tbl [, disp]) -> nothing
* `pal()` (FUN_00418a30): display palette = identity (only if a window exists), draw palette = identity,
  **palt reset: palt[0]=1, palt[1..255]=0.** It does not touch the fillp or sfillp tables.
* `pal(a,b)`: `drawpal[a&0xff] = b&0xff` (floored, wraps mod 256). `pal(a)` means `pal(a,0)`.
* `pal(a,b,disp)`: when `lua_toboolean(disp)` is true it writes `win->disppal[a] = b` instead (nothing
  happens if there is no window). The game passes `1` or `true` (`pal(i,i,1)` in `pal_rst`).
* `pal(tbl [,disp])`: for each `k,v` in tbl (lua_next), the same as `pal(k,v[,disp])`. Not used by the game.
* Game: 144x 2-arg, 28x 0-arg, 5x 3-arg. `code.lua` sometimes replaces the global `pal` with a no-op Lua
  function, which is harmless.

### palt(c [, t]) -> nothing
* `palt[floor(c)&0xff] = toboolean(t)`. If there are fewer than 2 args, t = **false**.
* **`palt()` is NOT a reset.** It is `palt(0,false)`: color 0 becomes opaque and nothing else changes.
  The disassembly at 0x45e890 confirms there is no 0-arg branch. The game calls `palt()` twice, at
  code.lua:5538 and code.lua:8591. A full reset needs `pal()`. `pal_rst()` does it by hand.
* It only affects sprite drawing.

### palette() / palette(tbl) / palette(name) -> table | count
* `palette()` returns the Lua table `{[1]=rgb(index 0), ..., [PAL_N]=rgb(PAL_N-1)}`, each entry `& 0xffffff`.
* `palette(tbl)`: reads `tbl[1..#tbl]`, truncates each to an integer (0xRRGGBB, alpha ignored, negative
  values allowed), installs them as described in 1.2, and returns the new PAL_N.
* `palette(str)`:
  * If `#str >= 5` and it ends with `.png`, the image goes through the asset system (type 0x71, reloads on
    file watch) and is decoded to RGB24 (alpha and tRNS are ignored). **The palette is the unique colors in
    raster-scan order of first appearance, up to 256. The PLTE order is not used.** For gfx.png the two
    orders happen to match. Returns PAL_N.
  * Otherwise it looks up a built-in preset: `kirokaze_gb(4) gb_chocolate(4) black_zero_gb(4) pokemon_gb(4)
    blessing(5) oil6(6) nyx8(8) equpix15(15) pico8(16) sweetie16(16) grunge_shift(16) bubblegum16(16)
    mail24(24) arcade29(29) pico8+(32) ufo50(32) famicube(64) aap_splendor128(128)`. These are registered in
    FUN_006e1950. I did not extract the RGB values because the game uses no preset. An unknown name raises
    the error `'<name>' isn't a preset palette.` and returns 0.

### rgb(r, g, b) -> int
Returns `0xff000000 | (r&255)<<16 | (g&255)<<8 | (b&255)` through `lua_pushinteger` (32-bit), so the result
is **negative** (rgb(255,255,255) == -1). The arguments are floored. Not used by the game.

### hsv(h, s, v) -> int
All three are bytes (`floor(x) & 255`). h runs 0..255 for the full hue circle.
```c
V = v/255.0; C = s*V/255.0;
hp = fmodpos((float)h*6.0f*(1/256.f), 2.0);  X = (1 - fabs(hp - 1)) * C;
sector = (h*3) >> 7;                           // 0..5
(r,g,b) = {(C,X,0),(X,C,0),(0,C,X),(0,X,C),(X,0,C),(C,0,X)}[sector];
m = V - C;  out = 0xff000000 | (u8)(int)((r+m)*255)<<16 | (u8)(int)((g+m)*255)<<8 | (u8)(int)((b+m)*255);
```
Not used by the game.

### blend() / blend(src, dst, out) -> nothing
* `blend()`: `table[i] = i & 0xff` for all 65536 entries (identity = write src).
* `blend(a,b,c)`: `table[(b&255)<<8 | (a&255)] = c&255`. **a = the color being drawn** (after the draw
  palette), **b = the existing pixel**, c = the result.
* Applies to every primitive pixel and every sprite pixel. It does not apply to `cls`.
* Game: `blend(1, i, bright(i,n))` turns color 1 into a "lighten" brush, `blend(5, cl, ...)`, and `blend()`
  resets.

### fillp([pat [, transparent]]) -> nothing
* `fillp()`: pattern 0, two-color mode, so it is a no-op pattern.
* `fillp(p)`: pattern = `(int)p & 0xffff` (truncated), **two-color mode**: bit=1 pixels draw `drawpal[c2]`.
  With a single-byte color, c2 = 0.
* `fillp(p, true)`: transparent mode, bit=1 pixels are skipped. The second argument is `lua_toboolean`.
* Bit layout: see 1.4 (bit `(y&3)*4 + (x&3)`, LSB = top-left).
* Game: 13x `fillp()`, 9x `fillp(pat,true)` with constants like 0xC639 and 0x7D7D, 1x `fillp(pat[8])`.

### sfillp() / sfillp(c, pat, pair) -> nothing
* `sfillp()`: `sfillp[i] = i` for every i (pattern 0, both colors = i).
* `sfillp(c, pat, pair)`: `sfillp[floor(c)&255] = ((int)pat & 0xffff) << 16 | (floor(pair) & 0xffff)`.
  `pair` low byte = the color used where the pattern bit is 0, high byte = the color where the bit is 1.
* Affects sprites only (1.6). Example: `sfillp(5, pat, 5*256)` maps sprite color 5 to 0 (low byte) where the
  bit is 0 and to 5 where the bit is 1. Combined with palt[0], that gives a dithered fade-out.
  `sfillp(1,0,1)` restores the default for color 1.

### cls([c]) -> nothing
`memset(target, floor(c) & 0xff, W*H)`. c defaults to 0. It ignores clip, camera, fillp, the draw palette and
blend.

### pset(x, y [, c]) -> nothing
If c is given, color = `c & 0xffff` (persistent). Then `tx=floor(x)-cam.x, ty=floor(y)-cam.y`. If the point is
inside the clip it calls `plot(tx,ty)`. Game: always 3 args.

### pget(x, y) -> int
`tx=floor(x)-cam.x, ty=...`. If the point is inside the clip it returns the raw byte `target[ty*W+tx]`, and
**0 otherwise** (outside the clip, not just outside the surface). No palette is applied.

### line(x0, y0, x1, y1 [, c]) -> nothing
FUN_00426160 / FUN_004261e0 -> FUN_00421500. Steps: apply the camera, then do a bbox reject against the clip.
```c
dx = x1-x0; dy = y1-y0;
if (dx == 0)            vline(x0, max(min(y0,y1),cy0), min(max(y0,y1),cy1))  if cx0<=x0<=cx1;
else if (dy == 0)       hline(y0, max(min(x0,x1),cx0), min(max(x0,x1),cx1))  if cy0<=y0<=cy1;
else if (dx == dy)      start at the endpoint with the smaller x, step (+1,+1) up to the larger x, plotting each pixel that is inside the clip;
else if (dx == -dy)     the same, stepping (+1,-1);
else if (|dy| < |dx|) { // x-major
    start = the endpoint with the smaller x; s = sign(yend - ystart) (sign(0) = +1); e = |dx| >> 1;
    for (x = xs; x <= xe; x++) { if in clip: plot(x,y); e += |dy|; if (e >= |dx|) { e -= |dx|; y += s; } }
} else {                // y-major, the same with the axes swapped: start = smaller y, e = |dy|>>1, e += |dx|, e >= |dy|
}
```
Both endpoints are always drawn, and the drawing direction does not depend on the argument order (because of
the endpoint swap). Game: 41x 5-arg, 12x 4-arg.

### rect(x0, y0, x1, y1 [, c]) -> nothing (FUN_00421af0)
Apply the camera and sort the corners. Reject if the rect is entirely outside the clip. Then:
```c
xl = max(minx, cx0); xr = min(maxx, cx1);
if (miny >= cy0) hline(miny, xl, xr);
if (maxy <= cy1) hline(maxy, xl, xr);
ya = max(miny, cy0) + 1; yb = min(maxy, cy1) - 1;
if (minx >= cx0) vline(minx, ya, yb);
if (maxx <= cx1) vline(maxx, ya, yb);
```
Quirk to keep: when the rect's top is above clip.y0, the side columns start at `cy0+1`, so the pixel on the
clip.y0 row is missing. The bottom has the same issue. When the rect is 1 pixel tall or wide, rows or columns
are drawn twice, which matters only with a non-idempotent blend. Game: always 5 args.

### rectfill(x0, y0, x1, y1 [, c]) -> nothing (FUN_00421a30)
Apply the camera, sort, clamp all four edges to the clip, then `for y in y0..y1: hline(y, x0, x1)`.
Inclusive. Game: 56x, always 5 args.

### circ(x, y, r [, c]) / circfill(x, y, r [, c])
x and y are floored, **r stays a double**. `d = (int)(r + r)`. If `d < 0` nothing is drawn. Let `R = d >> 1`.
**Even d** gives a circle centred on pixel (cx,cy) with radius R. **Odd d** gives a half-pixel-centred circle
spanning `cx-1-R .. cx+R` (a "radius R+0.5" circle centred at cx-0.5, cy-0.5). Coordinates below are after
the camera. `H(y,a,b)` = hline clamped to the clip (skipped if y is outside the clip). `P(x,y)` = plot if inside
the clip.

circfill, even (FUN_00421ca0):
```c
H(cy, cx-R, cx+R);
if (R < 2) { if (R == 1) { P(cx,cy-1); P(cx,cy+1); } return; }
err = 4-2R; k = 1; x = R; y = 1;
for (;;) {
    H(cy+y, cx-x, cx+x); H(cy-y, cx-x, cx+x);
    err += 2y+1;
    if (err < 0) { if (y+1 >= x) break; }
    else { H(cy+x, cx-y, cx+y); H(cy-x, cx-y, cx+y); k += 2; x--; err += k-(2R+2); if (x <= y+1) break; }
    y++;
}
y++; if (x == y) { H(cy+y, cx-y, cx+y); H(cy-y, cx-y, cx+y); }
```
circfill, odd (FUN_00421f80): rows `cy+j` and `cy-1-j`, spans `[cx-1-w, cx+w]`:
```c
err = 1-2R; k = 1; x = R; j = 0;
if (R > 0) for (;;) {
    H(cy+j, cx-1-x, cx+x); H(cy-1-j, cx-1-x, cx+x);
    err += 2j+1;
    if (err < 0) { if (x <= j+1) break; }
    else { H(cy+x, cx-1-j, cx+j); H(cy-1-x, cx-1-j, cx+j); k += 2; x--; err += k-(2R+2); if (x <= j+1) break; }
    j++;
}
if (R > 0) j++;
if (x == j) { H(cy+j, cx-1-j, cx+j); H(cy-1-j, cx-1-j, cx+j); }      // R==0 -> 2x2 block
```
circ, even (FUN_004222e0):
```c
P(cx+R,cy); P(cx-R,cy); P(cx,cy-R); P(cx,cy+R);          // R==0 plots the same pixel 4 times
if (R < 2) { if (R == 1) { P(cx,cy-1); P(cx,cy+1); } return; }   // drawn twice
y = 1; x = R; err = 4-2R; k = 1;
for (;;) {
    P(cx±x, cy±y) [4 pts]; P(cx±y, cy±x) [4 pts];
    err += 2y+1; y++;
    if (err >= 0) { k += 2; x--; err += k-(2R+2); }
    if (x <= y) break;
}
if (x == y) P(cx±x, cy±x) [4 pts];
```
circ, odd (FUN_00422960): the same as even, with these changes. It starts at `j=0` and has no axis
pre-plot. The point set is `(cx+x | cx-1-x, cy+j | cy-1-j)` and `(cx+j | cx-1-j, cy+x | cy-1-x)`.
`err = 1-2R`, `err += 2j+1`, `j++`, then the same decrement step, and the loop breaks when `x <= j`. The
tail runs `if (x == j)`: it plots the 4 points `(cx+x | cx-1-x, cy+x | cy-1-x)`. For R=0 the result is a 2x2
ring.
I checked shapes for R=2..5 by simulation: they come out as normal midpoint circles, and the fill covers
exactly the outline.
Game: `circ` 12x, 4 args, with fractional radii such as 1.5. `circfill` 42x 4-arg and 2x 3-arg, also with
fractional radii and centres (`x+.5+cos()`).

### rrect(x, y, w, h, r [, c]) / rrectfill(x, y, w, h, r [, c])
**These take width and height, not two corners.** If `w==0 || h==0` nothing is drawn. The color argument is
applied before that check.
```c
x0 = x-cam.x; y0 = y-cam.y; x1 = x0 + w - sgn(w); y1 = y0 + h - sgn(h);   // sgn(0)=+1; sort; reject if outside clip
rr = min(r+1, (x1-x0)>>1, (y1-y0)>>1);           // corner circles have radius rr-1, centres inset by rr-1
```
* rrectfill (FUN_004203a0): rows `y0+rr .. y1-rr` span `[x0, x1]`. If rr < 1, stop there. Then for i in
  0..rr-1, rows `y0+i` and `y1-i` span `[x0+rr, x1-rr]`. The corners are quarter discs: with
  `L=x0+rr-1, R=x1-rr+1, T=y0+rr-1, B=y1-rr+1, Rc=rr-1`, they use the circfill-even recurrence
  (`err=4-2rr`, `err+=2j+3`, decrement uses `err += k-(2rr+2)`, starting at j=0, x=Rc). Each step draws rows
  `T-j` and `B+j` with spans `[L-x, L]` and `[R, R+x]`. On an x-step it also draws rows `T-x` and `B+x` with
  spans `[L-j, L]` and `[R, R+j]`. The tail, when `x == j`, is the same as circfill. When Rc==0 only the
  4 corner pixels are plotted.
* rrect (FUN_00420c90): edges are the columns x0 and x1 over `[y0+rr, y1-rr]` and the rows y0 and y1 over
  `[x0+rr, x1-rr]` (all clipped). The corner arcs use radius `Rc=rr-1` around the same L/R/T/B centres, with
  `err=4-2rr`. For each j from 0 while `j < x`, it plots `(L-x,T-j) (R+x,T-j) (R+x,B+j) (L-x,B+j)` and
  `(L-j,T-x) (R+j,T-x) (R+j,B+x) (L-j,B+x)`, then `err += 2j+3; j++`, and on `err>=0` runs
  `k+=2; x--; err+=k-(2rr+2)`. The tail, `if (j==x)`, plots the 4 diagonal points. When r=0 the arcs
  degenerate to the 4 corner pixels, so the result is a plain rect.
* Game: only `rrectfill(x-1,y-1,#str*4+1,7,2,3)` in menu.lua. rrect is unused.

### trifill(x0,y0,x1,y1,x2,y2 [, c]) (FUN_00424370) / tri(...) (FUN_00424c90)
Apply the camera, then do a bbox reject against the clip. If `miny == maxy`, draw
`hline(y, max(minx,cx0), min(maxx,cx1))` (when y is in the clip) and stop. Otherwise this is an edge walker
with integer Bresenham steps that **covers every pixel the edges touch on each row** (fill plus outline,
conservative). Transcription:
```c
// sort: P = lower-y of (v0,v1) (v0 on tie); T = lower-y of (P,v2) (P on tie); of the remaining two,
// Bt = the one with larger y (the later one on tie), M = the other.   T=top, M=mid, Bt=bottom
init(adx,dy,sx) = adx < dy ? -(dy&1)-(dy>>1) : (adx>>1) - dy - ((adx&1)==0 && sx==1 ? 1 : 0);
A: T->M (dxA,dyA,sxA=sgn(dxA),eA=init)   B: T->Bt (dxB,dyB,sxB,eB=init)   C: M->Bt (later)
Aright = dxB*dyA < dxA*dyB;
// each edge keeps [start,end] x for the current row; left/right pick min/max by direction:
if (Aright) { left = (T.x<=Bt.x)? &Bs : &Be;  right = (M.x<=T.x)? &As : &Ae; }
else        { left = (T.x<=M.x)?  &As : &Ae;  right = (T.x<Bt.x)? &Be : &Bs; }
xa = xb = Ae = Be = T.x;
for (y = T.y; y < M.y; ) {                                        // top half
    As = xa; Bs = xb;
    while (eA >= 0 && xa != M.x)  { xa += sxA; eA -= dyA; }  Ae = xa;
    while (eB >= 0 && xb != Bt.x) { xb += sxB; eB -= dyB; }  Be = xb;
    if (y in clip) hline(y, max(*left,cx0), min(*right,cx1));
    y++; eA += |dxA|; eB += |dxB|;
    if (eA >= 0) { xa += sxA; eA -= dyA; Ae = xa; }
    if (eB >= 0) { xb += sxB; eB -= dyB; Be = xb; }
}
// mid row y == M.y
C: dxC = Bt.x-M.x, dyC = Bt.y-M.y, sxC, eC = init;  As = xa; Bs = xb; Ce = M.x;
while (eB >= 0 && xb != Bt.x) { xb += sxB; eB -= dyB; }  Be = xb;
if (Aright) { if (Bt.x < M.x) { span [*left, max(xa,M.x)]; right=&Cs; } else { span [*left, M.x]; right=&Ce; } }
else        { if (M.x < Bt.x) { span [min(xa,M.x), *right]; left=&Cs;  } else { span [M.x, *right];  left=&Ce; } }
// (span drawn only if y in clip; clamped to clip x)
eB += |dxB|; eC += |dxC|; if (eC >= 0) { Ce = M.x + sxC; eC -= dyC; }
Cs = Ce; Bs = Be; if (eB >= 0) { Bs = Be + sxB; eB -= dyB; }
for (y++; y <= Bt.y; y++) {                                       // bottom half
    Ce = Cs; while (eC >= 0 && Ce != Bt.x) { Ce += sxC; eC -= dyC; }
    Be = Bs; while (eB >= 0 && Be != Bt.x) { Be += sxB; eB -= dyB; }
    if (y in clip) hline(y, max(*left,cx0), min(*right,cx1));
    eB += |dxB|; eC += |dxC|;
    if (eC >= 0) { Ce += sxC; eC -= dyC; }  Cs = Ce;
    Bs = Be; if (eB >= 0) { Bs = Be + sxB; eB -= dyB; }
}
```
(Here `|dxA|` means `sxA*dxA`, and sgn(0)=+1.) This is transcribed from the decompile and has not been
checked against the real game. Game: 4x 6-arg and 10x 7-arg, all small triangles (arrow heads, diamond
halves). **tri** is a separate 850-line edge walker that draws only the boundary pixels. It is unused, so I
did not transcribe it. GUESS: it draws the same edge pixel sets as trifill's spans. A good substitute is three
`line()` calls.

### oval(x0,y0,x1,y1 [,c]) / ovalfill(...) (FUN_00423840 / FUN_004230b0)
Bounding-box form with inclusive corners: sort, apply the camera, and reject against the clip. For ovalfill,
`if (x1-x0 < 2 || y1-y0 < 2)` it falls back to rectfill. Otherwise it runs an integer midpoint-ellipse walker
with `a = x1-x0+1`, `b = y1-y0+1` (diameters), which handles odd and even diameters separately. **The game
never calls these.** GUESS: a standard midpoint ellipse inscribed in the inclusive bbox is acceptable.

---

## 3. Notes for the reimplementation
* Keep 8-bit indexed buffers. On PSP, convert once per frame with a 256-entry `PAL_RGB[disppal[i]]` LUT
  (that is exactly the shaderless path).
* Hot paths are hline and plot. Fast-path them when `blend` is identity and the fillp pattern is 0 (track a
  dirty flag).
* Render-target dependence: `W/H` (clip reset, `cls`) and the buffer come from `ST->target`. Camera, colors,
  palettes, fillp and blend all live in the state, not on the surface.

## 4. Open questions
1. `palt()` sets color 0 opaque instead of resetting. That is confirmed in the binary. Is it intended in the
   game at code.lua:8591 (palt 1 and 2 stay transparent afterwards)? Reproduce it as-is.
2. Does the GL path re-upload the `palette` uniform every frame, or only on palette change? `pal(a,b,true)`
   writes `win+100` directly, so the frame flip (FUN_004973f0, not decompiled) probably calls FUN_00491da0.
   Either way the result is "display palette applied at present". Double-check that a mid-frame
   `pal(...,true)` behaves the same.
3. The window overlay surface (`win+0x2c`, transparent index `win+0x34`) gets composited over the screen,
   which is how hdtext's 2x overlay works. That belongs to the window/surface spec.
4. Preset palette RGB values were not extracted. The game does not use presets.
5. tri, oval and ovalfill are not transcribed exactly. All three are unused.
6. The initial color pair after boot is assumed to be 0 (zeroed .bss). Not verified.
7. The trifill transcription needs a pixel test against screenshots, because the small arrow/diamond
   triangles in the UI are sensitive to it.
