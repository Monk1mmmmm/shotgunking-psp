# Sugar API spec: sprites, surfaces, window/present, shaders

Source: Ghidra decompiles of `shotgun_king.exe` (MinGW PE32, x87 code), the bindings in `extracted/api_bindings.c`,
and the game Lua. Addresses are VAs in the exe. Anything not read directly from code is marked **GUESS**.

## 0. Conventions that apply to every function below

* **Number → int conversion.** Most integer args go through `thunk_FUN_00418510` = **floor()** (x87 RC=down),
  then a C `(int)` cast. So `spr(n, 10.7, -0.5)` → `x=10, y=-1`. Args that are *not* floored: `aspr`/`asspr`
  angle/scale/pivot, the `w,h` multipliers of `spr`/`aspr`, `newsrf` w/h (plain trunc `(int)`), `srfshot` w/h
  (trunc), `sprgrid`/`spritesheet` grid numbers (trunc).
* **Every internal `ROUND(...)` that Ghidra prints inside blitters is a truncating `(int)` cast** (each `fistp` is wrapped
  in `fldcw` with RC=0b11, verified in `0042f050`, `0042e9f0`, `0042e250`, `00430520`). Use C `(int)` (toward zero).
* **Colors** are 8-bit palette indices. Colors passed as numbers are floored then truncated to `uint8` (wrap mod 256).
* Angles are in **turns** (1.0 = 360°). Internal `cos_t(a)` = `FUN_00417d10`, `sin_t(a)` = `FUN_00417d50`
  (see §3.6). Note `sin_t` is **+sin** (not PICO-8's inverted sin); y axis points down, so a positive angle rotates
  clockwise on screen.
* Errors are logged (`FUN_00404b60` = warning / `FUN_004054e0` = error log) and the call becomes a no-op; nothing throws
  to Lua.

### Draw-state struct (`DAT_007ef440` points to the current one)
Up to 8 states (`DAT_007ec0c0 + i*0x670`, created by `FUN_00403fe0`, which copies the current state). Offsets used
by this scope:

| off | type | meaning |
|---|---|---|
| +0x000 | Window* | current window (`window()`), NULL if none |
| +0x004 | Surface* | current render **target** |
| +0x008/+0x00c | int | camera x / y (subtracted from dest coords) |
| +0x010/+0x014 | int | clip x0 / x1 (**inclusive**) |
| +0x018/+0x01c | int | clip y0 / y1 (inclusive) |
| +0x022 | u8[256] | final color remap applied at write time (`draw pal`; owned by `pal()` spec) |
| +0x128 | Surface* | current **spritesheet** |
| +0x12c..+0x144 | Grid | "sheet grid" (copy of the sheet's stored grid) |
| +0x148..+0x160 | Grid | **active grid** used by spr/aspr (`cw,ch,ox,oy,cols,rows,count`) |
| +0x164 | u8[256] | transparency flags (`palt`) |
| +0x264 | u32[256] | per-color draw entry: `lo8 = color, bits8-15 = alt color, bits16-31 = 4x4 fill pattern` (owned by `pal`/`fillp` spec) |
| +0x664 | u8* | 64 KiB blend table, `out = tbl[(dst<<8) | src]` (owned by `blend` spec) |

`Grid` = 7 × u32: `{cw, ch, ox, oy, cols, rows, count}` (count = cols*rows).

### Common pixel write ("plot") used by ALL sprite blits (spr, sspr, aspr, asspr)
For a source index `s` and destination pixel `(dx,dy)` in target coords (after camera):
```c
uint32_t e  = st->drawent[s];                 // +0x264
uint8_t  c  = e & 0xff;
if ((e >> 16) >> ((dx & 3) | ((dy & 3) << 2)) & 1)   // 4x4 pattern bit -> alt color
    c = (e >> 8) & 0xff;
if (st->transp[c]) return;                    // +0x164, tested on the MAPPED color, not on s
uint8_t *p = &target->pix[dy * target->w + dx];
*p = st->blend[(*p << 8) | st->pal2[c]];      // +0x664 table, +0x22 remap
```
Important consequence: **transparency is evaluated after `pal()` mapping** (pal(5,0) with palt(0,true) makes 5
transparent).

## 1. Surface model

* A **surface** is an 8-bit indexed pixel buffer (`w*h` bytes, row-major, stride = w, no padding). Values are palette
  indices 0..255.
* Surfaces are **identified by string names** in a global hash map (`FUN_00681a40` = lookup, map at
  `DAT_007efd24/28/2c/30`). Every API takes/returns names. Creating a surface with an existing name logs
  `Surface '<n>' already exists, deleting it.` and replaces it.
* The pixel memory is allocated inside Sugar's **virtual memory** system (`FUN_00455330(size, name.."_srf", &addr)`), so
  each surface has a numeric *address* usable with `peek/poke/memcpy` (see `srfmem`). Optional 4th arg of `newsrf`
  forces the address. The block is named `<surface>_srf`.
* No size limit besides w,h ≠ 0 and memory allocation (`Could not create surface '<n>': memory req failed.`);
  `Cannot create a surface with width or height 0.` on 0.
* Struct (100 bytes, `FUN_004199b0`):

| off | meaning |
|---|---|
| +0x00 | std::string name |
| +0x18 / +0x1c | w / h (u32) |
| +0x20 | ptr to memory block; `**(+0x20)` = pixel pointer |
| +0x24 | std::string memory-block name (`<name>_srf`) |
| +0x3c | virtual memory address |
| +0x40 | u8 "has been targeted" flag (set by `target(name)`) |
| +0x44..+0x5f | Grid stored with this surface (default: `cw,ch` = current sheet-grid cw/ch, origin 0, cols/rows derived) |
| +0x60 | u8 protected (window overlay/screen surfaces; `delsrf` refuses) |

* Each window owns a **screen surface** named `<window title>_screen` (protected). `target()` with no arg selects it.
  Without a window, a default surface `DAT_007efd20` is used.
* PNG loading: lodepng decode to **RGB8 (alpha ignored)**, then **nearest-color match** of each pixel against the
  *current* global palette (`DAT_007efd60[]` = 0x00RRGGBB, count `DAT_007efd40`), squared RGB distance, first minimum
  wins, early-out on exact match (`FUN_0041d230`). The PNG's own palette indices are **not** used. Hence
  `palette("assets/gfx/gfx.png")` must run before `newsrf` (the game does). If palette count is 0, pixels stay 0
  (GUESS: buffer is zeroed).
  * `palette(png)` (other spec, `FUN_00418e70`) builds the palette from the **unique RGB colors in raster scan order**
    (max 256). For gfx.png that gives 6 colors: `0:(0,0,0) 1:(14,21,41) 2:(29,43,83) 3:(131,118,156)
    4:(255,204,170) 5:(255,0,77)` (= gfx.png PLTE order).
  * All shipped PNGs use exactly these 6 RGBs except `console_*.png`/`tutorial.png` (extra shades → nearest) and
    `icon.png` (RGBA, window icon).
* PNG surfaces are registered with the asset watcher (type `'p'`, `FUN_004b1580(path.."|"..name,'p',2,1)`), i.e. they
  hot-reload when the file changes (desktop dev feature; a port can load once).

## 2. Surface API

### newsrf
Binding `api_newsrf`. Return value is the surface name string (empty string on failure), except the glob form.

| call | impl | semantics |
|---|---|---|
| `newsrf(pattern)` | `FUN_00419fd0` → `FUN_004b1580(pattern,'p',2,1)` | glob load. `"assets/gfx/<*>.png"` loads every match; surface name = the text matched by `<*>` (e.g. `gfx`, `cards`, `weapons`). Returns **integer** count of matched files (GUESS: count). |
| `newsrf(name, path [, addr])` (arg2 is a string) | `FUN_0041e770(name,path,addr=-1)` | if `path` ends in `.png`: load PNG as above, return `name` (or `""` if load failed). Otherwise `path` is a **data string** `"[h]<width>:<data>"` (`FUN_0041e300`): optional leading `h` = hex encoding; height = len(data)/width; pixels decoded by `FUN_00451bb0` (GUESS: raw bytes, or 2 hex digits per pixel with `h`). |
| `newsrf(name, w, h [, addr])` | `FUN_0041ee10` → `FUN_0041c810` | blank `w×h` surface (contents GUESS: zero). Logs "Created the <w>x<h> surface". |
| `newsrf(w, h)` | `FUN_0041f1b0` | auto-named surface (`FUN_0041b5f0`: first unused name built from a counter, GUESS format `"srf1"`/`"1"`), returns the name. |

Dispatch is by `lua_gettop` and `lua_type(2)==string`. Note the 3-arg form always treats arg1 as the *name*:
`punkcake_intro.lua:326 newsrf(w, h, "ok")` therefore creates a surface named `tostring(w)` of size `h × 0`
→ fails (`width or height 0`) — that intro then uses `target("ok")` which errors harmlessly. Replicate (no-op).

Game usage: `newsrf("assets/gfx/<*>.png")`; `newsrf("weapons","assets/gfx/weapons.png")`,
`newsrf("charnier", ...)`, `spritesheet(newsrf("pcd_sheet","../../punkcake/punkcake_sheet.png"))`;
blank: `"playground"(320x180)`, `"achievements_pane"(190 x ceil(n/5)*38-1)`, `"big_achievement"/"icon"(64x64)`,
`"grenade"(frames*2r x 2r)`, `"mini_xpl"(192x16)`, `"spiral"(64x64)`, `"hdtext"(640x360)`; mods.lua forwards
`newsrf(name, path, ...)`.

### delsrf(name)
`FUN_0041bec0`. Not found → error `Could not delete inexistant surface '<n>'`. Protected (+0x60) → `Cannot delete
protected surface '<n>'`. Else frees memory block (`FUN_0041a040`; if it was the current target the target falls back
to `DAT_007efd20`, GUESS), removes from map, unregisters watcher, logs `Deleted surface '<n>'`.
**Does not clear `st->sheet` if it pointed to it** (GUESS: dangling; game never deletes its sheet).

### target([name])
* `target()` or `target(nil)` → `FUN_0041a210`: target = current window's screen surface (`win+0x28`), or
  `DAT_007efd20` if no window. **Clip reset to the full surface** (`0,0,w-1,h-1`). **Camera is NOT changed.**
* `target(name)` → `FUN_0041bbb0`: target = that surface, sets its +0x40 flag, clip reset to full surface. Unknown
  name → error `Cannot target inexistant surface '<n>'` and target unchanged.
* All drawing (cls/pset/print/spr...) goes to the target. Spritesheet is independent of target (you can blit the sheet
  into another surface, or even into itself).

Game: 38 calls; pattern `target("x") cls(0) ...draw... target()`; hdtext lib targets `"hdtext"` for every HD print.
Codex does `tcamera(-cx,-cy) target("playground") ... target() clip(...)` (clip must be re-set after target()).

### srfname([name])
* no arg: returns current target name, or **nil if the target is the window screen** (`FUN_0041a3f0` tests
  `target == win->screen`).
* `srfname(name)` → boolean "surface exists". Unused by game.

### srfsize([name]) → w, h
No arg: current target size. With name: that surface (unknown name → returns garbage/uninit, GUESS 0,0).
Game: `srfsize()` (= 320,180 or the "ok" case), `srfsize("achievements_pane")`.

### srfmem([name]) → addr, len, blockname
`FUN_0041a340` / `FUN_0041bde0`: returns `surf+0x3c` (virtual address int), `w*h`, and the memory-block name
string (`"<name>_srf"`). Used only by toolkit `crop_to()` with `memcpy(to_adr+y*bw, from_adr+..., bw)` (crop_to is
not called by the game). Port: implement if you implement the virtual memory API; otherwise rarely needed.

### expsrf() → string
`FUN_0041a410`: serialises the current target's memory to a string (GUESS: same `"[h]<w>:<data>"` format that
`newsrf(name, datastring)` accepts). Unused.

### srfshot
Saves the **current target** as a PNG (indices → palette RGB; index taken `% palette_count`), scaled
**nearest-neighbour** to the requested size: `dst(x,y) = src(x*W/w, y*H/h)` (integer division). File path:
`FUN_004799a0(name..".png")` (GUESS: relative to the writable/save directory; subfolders like `achievements/` are
created). Logs `Saved srfshot at <path>`.
* `srfshot(name)` → if a window exists: size = window size ("lay" w,h) and uses the shader if the window has one;
  else `srfshot(name, 1.0)` (`_DAT_00706594`, GUESS 1.0).
* `srfshot(name, scale [, useshader])` → size = `(int)(W*scale) × (int)(H*scale)`; ignored if scale<=0.
* `srfshot(name, w, h [, useshader])` (arg3 number).
* `useshader=true` and window has GL shader → render through the shader (`FUN_00497ce0`) and save that (RGB).
Game: achievements.lua `srfshot("achievements/"..name, 4, true)` (dev tool), gifkey/autosnaps (dev). A port can stub.

## 3. Spritesheet & sprite API

### spritesheet([name, ...])
* `spritesheet()` → name of current sheet or nil.
* `spritesheet(name)` → `FUN_0042d810`: sheet = surface `name` (error `Cannot set inexistent surface '<n>' as
  spritesheet.`, sheet unchanged). Then `FUN_0042d6b0`: active grid = sheet grid = **the grid stored in that surface**
  (so each sheet remembers its own `sprgrid`).
* Extra args after the name are forwarded exactly like `sprgrid` with the same arg count minus one:
  `(name,n)` → `sprgrid(n)`; `(name,w,h[,cols])`; `(name,ox,oy,w,h[,cols])`.
Game: 131 calls, always `spritesheet("gfx"|"cards"|"weapons"|"charnier"|"codex"|...)` (1 arg), often switching
per draw call; `spritesheet()` once (punkcake) to get the name.

### sprgrid(...)
Grid computation `FUN_0042d590(W,H, ox,oy, cw,ch, cols)`:
```c
if (cw == 0) { warn("sprgrid cell width cannot be 0.");  cw = 8; }
if (ch == 0) { warn("sprgrid cell height cannot be 0."); ch = cw; }
if (cols < 1) cols = (W - ox) / cw;      // unsigned int division
rows  = (H - oy) / ch;
count = rows * cols;
```
| call | impl | effect |
|---|---|---|
| `sprgrid()` | `FUN_0042d6b0` | active grid ← sheet's stored grid (undo a temporary grid). Error if no sheet. |
| `sprgrid(n)` | `FUN_0042dd00` | = `sprgrid(n,n)` |
| `sprgrid(cw,ch[,cols])` | `FUN_0042db10` | origin (0,0). **Stored into the sheet surface (+0x44)**, and copied to both state grids. With no sheet, computed against a 1×1 surface and stored only in the state. |
| `sprgrid(ox,oy,cw,ch[,cols])` | `FUN_0042dd20` | **temporary**: sets only the active grid (+0x148); requires a sheet. |

Sprite numbering: `n` row-major, `col = n % cols`, `row = n / cols`; pixel origin
`sx = col*cw + ox`, `sy = row*ch + oy`. `n` is unsigned: negative n becomes huge and fails the range check.
Range check everywhere is **`n <= count`** (off-by-one: n == count is accepted and reads the row below the grid,
clamped to the surface only in `spr` w/h form).
Game: `sprgrid(16,16)` normally; `sprgrid(64,64)`/`sprgrid(16,16)` (achievements), `sprgrid(8,8)` (punkcake),
ents.lua `sprgrid(gw,gh)`.

### spr(n, x, y [, w [, h [, flipx [, flipy]]]])
* 3 args → `FUN_0042dff0(n,x,y)`: one cell, no flip.
* 4+ args → `FUN_0042e250(n, x, y, w, h, flipx, flipy)`; `w,h` are **cell multipliers (doubles, not floored)**,
  defaults `h=1` when 4 args, flips default false (arg6 = flipx, arg7 = flipy, truthiness via lua_toboolean).
```c
// FUN_0042e250
if (!sheet) { warn("Attempting to draw from inexistant spritesheet."); return; }
if (!(w > 0 && h > 0) || n > G.count) return;
x -= camx; y -= camy;
if (x > clip.x1 || y > clip.y1) return;
sx = (n % G.cols)*G.cw + G.ox;  sy = G.oy + (n / G.cols)*G.ch;
pw = (int)(G.cw * w);  ph = (int)(G.ch * h);
if (sx + pw > sheet->w) pw = sheet->w - sx;     // clamp to sheet surface, not grid
if (sy + ph > sheet->h) ph = sheet->h - sy;
if (pw <= 0 || ph <= 0) return;
if (x + pw <= clip.x0 || y + ph <= clip.y0) return;
if (x < clip.x0) { pw -= clip.x0 - x; if (!flipx) sx += clip.x0 - x; x = clip.x0; }
if (y < clip.y0) { ph -= clip.y0 - y; if (!flipy) sy += clip.y0 - y; y = clip.y0; }
if (x + pw > clip.x1 + 1) { if (flipx) sx += (x + pw) - (clip.x1 + 1); pw = clip.x1 + 1 - x; }
if (y + ph > clip.y1 + 1) { if (flipy) sy += (y + pw) - (clip.y1 + 1);   // NOTE: uses pw (width) — original bug
                            ph = clip.y1 + 1 - y; }
for (j = 0; j < ph; j++) {
    int srow = flipy ? sy + ph - 1 - j : sy + j;
    for (i = 0; i < pw; i++) {
        int scol = flipx ? sx + pw - 1 - i : sx + i;
        plot(sheet->pix[srow*sheet->w + scol], x + i, y + j);
    }
}
```
3-arg version is the same with w=h=1, no flips, and it clamps the width/height only against the clip rect (no sheet
clamp). Bug note: flipy + bottom clip offsets the source by the *width* overflow; replicate for pixel parity (only
visible when a flipped non-square sprite is cut by the bottom clip edge).
Game: 62 calls: `spr(n,x,y)`, `spr(fr,x,y,1,1+3/16)` (fractional heights!), `spr(fr,x,y,1,1,false,e.c_flip)`.

### sspr(sx, sy, sw, sh, dx, dy [, dw, dh])
All 8 args floored. Unlike spr there is **no** `n` and the grid is ignored.
* 6 args → `FUN_0042e7a0`: 1:1 copy.
```c
dx -= camx; dy -= camy;
if (dx > clip.x1 || dy > clip.y1 || dx + sw <= clip.x0 || dy + sh <= clip.y0) return;
w = min(sw, sheet->w - sx, clip.x1 - dx + 1);
h = min(sh, sheet->h - sy, clip.y1 - dy + 1);
if (w <= 0 || h <= 0) return;
if (dx < clip.x0) { sx += clip.x0 - dx; w -= clip.x0 - dx; dx = clip.x0; }
if (dy < clip.y0) { sy += clip.y0 - dy; h -= clip.y0 - dy; dy = clip.y0; }
if (sx < 0) { w += sx; dx -= sx; sx = 0; }
if (sy < 0) { h += sy; dy -= sy; sy = 0; }
if (w > 0 && h > 0) for (j..h) for (i..w) plot(src(sx+i, sy+j), dx+i, dy+j);
```
* 7+ args → `FUN_0042e9f0`: stretched, **negative dw/dh mirror**. Nearest sampling with accumulated float step.
```c
if (sw < 1 || sh < 1 || dw == 0 || dh == 0) return;
if (sx > SW || sy > SH || sx + sw < 1 || sy + sh < 1) return;   // SW,SH = sheet size
dx -= camx;
if (sx < 0) { int k = (dw*sx)/sw; dw += k; dx -= k; sw += sx; sx = 0; }   // C int division
dy -= camy;
if (sy < 0) { int k = (dh*sy)/sh; dh += k; dy -= k; sh += sy; sy = 0; }
if (sx + sw > SW) { int o = sx + sw - SW; dw -= (dw*o)/sw; sw -= o; }
if (sy + sh > SH) { int o = sy + sh - SH; dh -= (dh*o)/sh; sh -= o; }
int nx = abs(dw), ny = abs(dh), i0, j0;
if (dw < 0) { i0 = dx > clip.x1 ? dx - clip.x1 : 0; if (dx - nx < clip.x0) nx = dx - clip.x0 + 1; }
else        { i0 = dx < clip.x0 ? clip.x0 - dx : 0; if (dx + nx > clip.x1) nx = clip.x1 - dx + 1; }
if (dh < 0) { j0 = dy > clip.y1 ? dy - clip.y1 : 0; if (dy - ny < clip.y0) ny = dy - clip.y0 + 1; }
else        { j0 = dy < clip.y0 ? clip.y0 - dy : 0; if (dy + ny > clip.y1) ny = clip.y1 - dy + 1; }
double stx = fabs((double)sw/dw), sty = fabs((double)sh/dh);
int    gx = dw < 0 ? -1 : 1, gy = dh < 0 ? -1 : 1;
double fy = sy + j0*sty;
for (j = j0; j < ny; j++, fy += sty) {
    int ty = dy + gy*j;
    double fx = sx + i0*stx;
    for (i = i0; i < nx; i++, fx += stx)
        plot(sheet->pix[(int)fy*SW + (int)fx], dx + gx*i, ty);
}
```
So with negative `dw`, pixels go from `dx` **leftwards** (`dx, dx-1, ... dx-|dw|+1`), i.e. `dx` is the right edge.
Game example `sspr(192,160,8,24,x+i*8,y,8*(1-i*2),24)` relies on this. (No per-pixel source bounds check; source is
pre-clamped.) Game: 239×6-arg, 36×8-arg.

### aspr(n, x, y, a [, w, h, sx, sy, px, py])
Rotated/scaled grid sprite. Binding builds `FUN_00430390(n,x,y,a,w=1,h=1,sx=1,sy=1)` for 4–8 args (defaults 1),
which calls `FUN_0042f050(n,x,y,a,w,h,sx,sy, px = G.cw*w*0.5, py = G.ch*h*0.5)` (pivot = sprite center);
9+ args → `FUN_0042f050` with explicit `px,py` (pixels, relative to the sprite's top-left, unscaled).
n,x,y floored; a,w,h,sx,sy,px,py raw doubles.
```c
if (n > G.count || sx == 0 || sy == 0 || !(w > 0) || !(h > 0)) return;
col = n % G.cols; row = n / G.cols;
if (col + w > G.cols) w -= (col + w) - G.cols;      // clamp multiplier to grid
if (row + h >= G.rows) h -= (row + h) - G.rows;
ssx = col*G.cw + G.ox;  ssy = row*G.ch + G.oy;
W = G.cw*w;  H = G.ch*h;  iw = (int)W;  ih = (int)H;
if (a == 0) {   // tail-call to stretched sspr (FUN_0042e9f0), all (int) truncations
    sspr8(ssx, ssy, iw, ih, (int)(x - px*sx), (int)(y - py*sy), (int)(iw*sx), (int)(ih*sy));  // GUESS on exact
    return;                                                                                   // operand order of the 4 casts
}
rotated_blit(ssx, ssy, W, H, iw, ih, x, y, a, sx, sy, px, py);   // §3.5
```
Note with `a == 0` the result is a plain stretched blit (negative sx/sy mirror; camera applied by sspr).
Game: `aspr(n,x,y,a)` (charnier), `aspr(6,x,y+..,an,1,.25,spd/16,.5,0,2)`, `aspr(14+4*16,x,y,a+.5,cle,5/16,1,1,8*cle,2)`.

### asspr(ssx, ssy, sw, sh, x, y, a [, sx, sy [, px, py]])
Rotated/scaled arbitrary rectangle. First 6 args floored (ints), rest doubles. 7–9 args →
`FUN_00431830` → `FUN_00430520(..., px = sw*0.5f, py = sh*0.5f)`; 10+ → explicit `px,py`. Defaults `sx=sy=1`.
```c
if (sw <= 0 || sh <= 0 || ssx > SW || ssy > SH || ssx + sw <= 0 || ssy + sh <= 0) return;
if (a == 0) { sspr8(...same as aspr...); return; }
if (ssx < 0) { px += ssx; sw += ssx; ssx = 0; }        // keep the pivot on the same source pixel
if (ssy < 0) { py += ssy; sh += ssy; ssy = 0; }
if (ssx + sw > SW) sw = SW - ssx;   if (ssy + sh > SH) sh = SH - ssy;
rotated_blit(ssx, ssy, sw, sh, sw, sh, x, y, a, sx, sy, px, py);
```
(In asspr the corner box uses the integer `sw,sh`; in aspr the float `W,H` — that is the only difference.)
Game: 10 calls, e.g. `asspr(spx,spy,16,16,x+8,y+2,a,1,1,8,8)`, `asspr(192,0,11,11,x,y,e.an)`,
`asspr(8-cyc(8,3),254,d,1,a.x+7,a.y+7,atan2(dx,dy),1,1,0,0)` (stretched beam, pivot 0,0),
`asspr(0,gun*24,96,24,x+32,y+32,-.125,sc,sc)`.

### 3.5 rotated_blit (shared by aspr/asspr; `FUN_0042f050` / `FUN_00430520`)
Inverse-mapped nearest-neighbour, destination scan of the rotated quad.
```c
const double h = 0.5;
double c = cos_t(a), s = sin_t(a);
double ox = (x - camx) - h, oy = (y - camy) - h;      // x,y are the (floored) screen position of the pivot
// local source-space extents (pixel-center convention):
double u0 = -(px - h)*sx, u1 = (BW - px)*sx;          // BW,BH = W,H (aspr) or sw,sh (asspr)
double v0 = -(py - h)*sy, v1 = (BH - py)*sy;
// corners: X = c*u - s*v + ox,  Y = s*u + c*v + oy  for (u0,v1),(u1,v1),(u1,v0),(u0,v0)
// Raster: rows y from (int)(ymin+0.5) to (int)(ymax), three trapezoid bands between the sorted corner ys;
// per row the span is xs=max(clip.x0,(int)(xl+0.5)) .. xe=min(clip.x1,(int)(xr+0.25)), rows clipped to clip.y0..y1.
for each covered (X,Y):
    double du = X - ox, dv = Y - oy;
    int lx = (int)((c*du + s*dv)/sx + px + 0.25);      // 0.25 = (px-0.5)+0.75
    int ly = (int)((c*dv - s*du)/sy + py + 0.25);
    if (lx >= 0 && lx < iw && ly >= 0 && ly < ih)       // (int) truncates toward 0: -0.9 -> 0 passes
        plot(sheet->pix[(ssy+ly)*SW + ssx + lx], X, Y);
```
Implementation advice: scanning the bounding box of the four corners (clipped) and keeping the inverse-map test gives
the same pixels except possibly a 1-px fringe on some edges; for exact parity replicate the 3-band scan
(bands: `[ (int)(y0+.5) .. (int)(y1-.5) ]`, `[ max(clip.y0,(int)(y1+.5)) .. min(clip.y1,(int)y2) ]`,
`[ max(clip.y0,(int)y2) .. min(clip.y1,(int)y3) ]` — note band 2 and 3 can share row `(int)y2`, which is then drawn
twice; only matters with non-idempotent blend tables).

### 3.6 cos_t / sin_t (`FUN_004183d0` polynomial, used by aspr/asspr; GUESS: also by Lua `cos`/`sin`)
```c
static double cos_t(double a) {
    float f = fabsf((float)a);
    float fr = (f < 16777216.0f) ? f - (float)(int)f : 0.0f;   // NaN/inf -> -2 path, ignore
    float t = fabsf(4.0f*fr - 2.0f) - 1.0f;                     // [-1,1], t=1 at a=0
    double r = t*1.5707963267948966 - t*0.6458141179187321*t*t
             + t*0.07923925545277477*t*t*t*t - t*0.004221464328939106*t*t*t*t*t*t;
    return r < -1 ? -1 : r > 1 ? 1 : r;                          // FUN_00417d10 clamps to [-1,1]
}
static double sin_t(double a) { return cos_t(0.25 - a); }       // FUN_00417d50: 0.25 constant @0x705fe4
```
(Single-precision intermediates; for a port `cos(2πa)`/`sin(2πa)` are within ~1e-4.)

### sget(x, y) / sset(x, y, c)
Operate on the **spritesheet** surface (not the target), raw pixel indices, no camera, no palette.
Coordinates floored; bounds check is unsigned (`x < w && y < h`). `sget` returns 0 if out of range or no sheet;
`sset` ignores. Game: `sget` 15× to read color ramps from the sheet, e.g. `pal(i, sget(16+i, mid(1,4+k,8)))`.

### palt(c [, t])  (sprite transparency)
`FUN_0042ddd0`: `st->transp[(uint8)c] = t`. **1 or 0 args → t = false**, so `palt()` ≡ `palt(0,false)` (makes color
0 opaque; it does NOT reset the table). The game calls `palt(1,true) palt(2,true) ... palt()` — under this engine that
leaves 1 and 2 transparent until the next `pal_rst()`; replicate literally. Initial state: GUESS color 0 transparent,
others opaque (game's `pal_rst()` sets exactly that). Transparency applies to all sprite blits through `plot`
(tested on the mapped color, see §0) — whether shape primitives honour it belongs to the pal/draw spec.

## 4. Window / present

### Window struct (0x168 bytes, `FUN_0042c000` / `FUN_0042cf20`)
| off | meaning |
|---|---|
| +0x00 | name (title passed to newwin) |
| +0x18 | SDL_Window* |
| +0x1c | SDL_Renderer* (non-shader path) |
| +0x20 | SDL_Texture ARGB8888 streaming, screen size, nearest |
| +0x24 | wmode: 1 resize, 2 fullscreen, 3 borderless, 4 fixed |
| +0x28 | screen Surface* (`<name>_screen`, W×H) |
| +0x2c / +0x30 | overlay Surface* / its texture (alpha blended) |
| +0x34 | u8 overlay color key |
| +0x38 / +0x40 | double scale x / y |
| +0x48 / +0x4c | window size in px (W*scale, H*scale) |
| +0x50 | smode: 1 stretch, 2 intscale, 3 scale, 4 fixed, 5 resize |
| +0x54 | trsp color (-1 none) |
| +0x58 | i16 bgcol (-1 → black) |
| +0x60 | GL shader context (NULL = SDL renderer path) |
| +0x64 | u8[256] display palette (screen-pal, identity at creation; owned by `pal(...,1)` spec) |

### newwin(title, w, h [, scale [, wmode [, smode [, shader | display [, display]]]]]) → bool
Defaults: `scale = 2.0` (`_DAT_007141f8`), `wmode = "resize"`, `smode = "intscale"`, display = -1 (GUESS: default
display). arg7 string → shader path (`FUN_0042cf20`), arg7 number → display index. Window created via
`SDL_CreateWindowWithProperties` with title "SUGAR" (renamed after), size `(int)(w*scale) × (int)(h*scale)`, flags:
resize→RESIZABLE, fullscreen→FULLSCREEN (+desktop bounds), borderless→BORDERLESS, other 6/10-char → fixed; shader
version adds SDL_WINDOW_OPENGL. Creates the screen surface `title.."_screen"` (w×h), makes the new window current
(`window(title)` → target reset), applies smode with the scale. If GL shader creation fails: logs `Error while creating
window with OpenGL shader, resorting to SDL rendering instead.` and falls back.
Game: `newwin("Shotgun King", 320, 180, 4, "resize"|"fullscreen", "scale", "assets/stretch.shader"|"assets/crt_calmos.shader")`
→ 1280×720 window. `shaderless` exe arg drops arg7.

### window(name) / delwin(name)
`window(name)`: make that window current (`st->window = win`) and `target()` (`FUN_00429450`); unknown → error
`Window '<n>' doesn't exist.` `delwin(name)`: destroy (`Could not delete inexistant window '<n>'`). Unused by game.

### flip([name])
`FUN_00428cf0` / `FUN_00429640(name)`: present the current (or named) window via `FUN_004288a0`. Called by the game
only inside achievements.lua dev loop (the main loop presents automatically, GUESS: after `_draw`).
Present, SDL path (`FUN_004288a0`):
```c
for each screen pixel i: tex[i] = PAL_ARGB[ win->dpal[screen[i]] ];      // DAT_007efd60, 0xFFRRGGBB
if (overlay) { PAL_ARGB[ckey] &= 0x00FFFFFF;                             // key color -> alpha 0
               for each overlay pixel: ovtex[i] = PAL_ARGB[win->dpal[ov[i]]];
               PAL_ARGB[ckey] |= 0xFF000000; }
SDL_SetRenderDrawColor(bgcol < 0 ? black : PAL_RGB[win->dpal[bgcol]]);  SDL_RenderClear();
SDL_RenderTexture(screen_tex, NULL, NULL);     // stretched into the logical-presentation rect
if (overlay) SDL_RenderTexture(ov_tex, NULL, NULL);   // overlay may be larger (hdtext = 2x): same dst rect
SDL_RenderPresent();
```
Scaling (`FUN_00426d90`): smode 1 → `SDL_LOGICAL_PRESENTATION_STRETCH`, 2 → `INTEGER_SCALE`, 3 (**"scale", used by
the game**) → `LETTERBOX` (aspect-preserving, fractional, centered, bgcol bars); 4/5 → no logical presentation,
`SDL_SetRenderScale(scale_x, scale_y)`. In smode 5 ("resize") a window resize **resizes the screen surface** to
`window/scale` and fires Lua `_window_resize` (`FUN_00429830`). Textures use nearest filtering.
GL path (`FUN_004973f0`): glViewport = same layout (scale: `f=min(Ww/W,Wh/H)`, viewport `(int)(W*f)×(int)(H*f)`
centered; intscale: integer f; stretch: full), clear to bgcol, upload screen as `GL_R8UI` texture (unit 0),
overlay as `GL_R8UI` (unit 1), set `time` (seconds, GUESS) and `overlayCKey`, draw fullscreen quad, swap.
(GUESS: `palette`, `screenSize`, `realSize`, `overlaySize` uniforms set in `FUN_00491da0`.)

### winspec(key [, ...])
Getter = 1 arg, setter = 2+ args. Keys:

| key | get returns | set args | notes |
|---|---|---|---|
| `wmode` | "resize"/"fullscreen"/"borderless"/"fixed" | mode string | fullscreen = SDL fullscreen at display bounds; after change re-sizes window to +0x48/+0x4c and centres (non-fullscreen). **Game**: `winspec("wmode", "resize"|"fullscreen")` from options. |
| `smode` | name, sx, sy (effective scale computed from window px for stretch/intscale/scale) | mode [, sx, sy] | modes: stretch, intscale, scale, fixed, resize; sx/sy only kept for fixed/resize (-1 → keep). |
| `screen` | w, h of screen surface | w, h | **resizes the screen surface** (`FUN_00428140`): new texture, new memory, old pixels copied row-wise into the top-left (GUESS: rest zero); the window keeps its pixel size, so presentation rescales. **Game**: punkcake intro runs at `screen 640x360` then back to `320x180`. |
| `title` | window title | string | game sets "Shotgun King: The Final Checkmate" |
| `overlay` | overlay surface name or nil | surfname, colorkey | sets the overlay (protects it, +0x60); empty name removes. Overlay drawn on top of the screen, pixels == key are transparent; may have any size (stretched to the same rect). **Game** (hdtext lib): `winspec("overlay","hdtext",255)` with a 640×360 surface for high-res text. |
| `name` | window name | – | get only |
| `top` | always-on-top bool | bool | |
| `trsp` | colour index or -1 | index [, clickthrough] | Win32 layered-window colour key transparency. Unused. |
| `display` | x0, y0, x1, y1 of the window's display | – | get only |
| `lay` | window x, y, w, h | x, y [, w, h] | **Game**: `_,_,winw,winh = winspec("lay")` (mouse mapping in gamepad.lua). |
| `focus` | has focus bool | bool (raise) | autosnaps lib |
| `bgcol` | bgcol | colour index (-1 = black) | letterbox/clear colour, mapped through display palette. **Game**: `winspec("bgcol",2)` / `1`. |
| `on_close` | – | function or nil | callback stored in registry `___winclose_<name>` |
Unknown key → error `'<k>' is not a valid specification to get.`

## 5. Shaders

### shader([path])
`FUN_00496950`: if path ends in `.shader` → load the file (also registered with the watcher, type `'s'`) and compile
(`FUN_004965a0` → `FUN_00495640`); else the arg is GLSL source text (GUESS) or a preset name. Only valid on a window
created with a shader (GL context); otherwise error. `shader()` (no args) → `FUN_00491b30`: destroy the GL shader
context and switch the window to SDL rendering. Game: `shader(SET.crt>0 and "assets/crt_calmos.shader" or
"assets/stretch.shader")` from the options menu.

### shdrf(name, v) / shdrf2..4 / shdri / shdri2..4 / shdrsrf
Set a uniform on the current window's program: look up location (`FUN_00496b10`; missing → warning
`'<name>' uniform in shader.`), then `glUniform{1,2,3,4}f`, `glUniform{1..4}i` (int args floored). A Lua table as arg2
→ array upload (`glUniform1fv(loc, #t, ...)`, `2fv` with `#t/2`, etc.). `shdrsrf(uniform, surfname)` binds a surface
as an extra `usampler2D` (`'<name>' sampler in shader.` on miss). Unused except shdrf.
Game shdrf: `shdrf("curve", 0.01)`, `shdrf("chroma", 0)` at boot; options: `shdrf("curve", SET.crt>0 and
0.005+(SET.crt-1)*0.01 or 0)`; `fx_screen_flash`: `shdrf("flash", k*(1-t/T))` every frame during flashes
(`screen_shake(n,chr,flh)` → `fx_screen_flash(1,flh)`). With stretch.shader these names don't exist → silently
ignored (warning).

### Auto-fed uniforms (from the .shader sources)
`usampler2D screenData` (R8UI indices), `vec3 palette[256]` (0..1 RGB, GUESS: after display palette), `vec2 screenSize`,
`vec2 realSize` (viewport px), `usampler2D overlayData`, `vec2 overlaySize`, `int overlayCKey`, `float time`.

### stretch.shader (default, SET.crt == 0)
Pixel-art upscaler. If the viewport/screen ratio is an **integer** → plain nearest lookup (overlay pixel if not key, else
screen). Otherwise a 4-tap "sharp bilinear": samples the 4 nearest texels at ±0.499 texel and blends with a weight
curve `b=(2*|frac-0.5|)^4` mixed toward `b^16` as magnification grows (`f=clamp(min(ratio)*0.17,0,1)`) — i.e.
nearest-looking pixels with ~1 px anti-aliased edges. Overlay is blended the same way with key-alpha. **Port:** on PSP
(320×180 → 480×272 = 1.5×) use nearest or a 2-tap sharp-bilinear; output is RGB of `palette[index]`.

### crt_calmos.shader (SET.crt > 0)
1. Barrel curvature: `c = uv*2-1; c += c.yx*c.yx * c * curve; uv = c/2+0.5` (`curve` 0.005..; game default 0.01).
2. Chromatic shift: R/G/B sampled at offsets `chroma * {(0.4381,-0.2409), (0,0.5), (-0.4381,-0.2409)} / screenSize`
   (game sets `chroma` 0).
3. Per channel, 4 taps at ±0.499 texel diagonals; each weighted by a scanline/aperture mask
   `hv = 0.5-0.5cos((min(|dx|,1)+1)π)`, `vv = 0.5-0.5cos((max(|dy|*1.5-0.5,0)+1)π)`, weight `hv*vv*vv*(1+flash)`
   clamped to 1 → visible dark gaps between pixel rows/cols.
4. `flash` boosts brightness: `col *= 1 + flash*(1-x²y²)²` (corner-weighted, used by screen-flash fx).
Overlay key handling as stretch (overlay sampled without curvature offset per tap).
**Port:** drop CRT. To keep the gameplay "flash" feedback, emulate `flash` as a full-screen additive brightening
`rgb *= (1+flash)` (GUESS acceptable approximation); `curve/chroma` can be ignored.

## 6. Open questions
1. `newsrf(pattern)` return value (count vs. bool) and exact naming rule for `<*>` captures with sub-directories.
2. Initial contents of new surfaces (assumed 0) and of the right/bottom area after `winspec("screen")` enlarges.
3. Initial `palt` table and initial sheet grid (`+0x12c/+0x130`, assumed 8×8) before the first `sprgrid` — game sets
   `sprgrid(16,16)` early, but surfaces created before that (all PNGs at `_init`) store a grid derived from the
   default cell size; they get re-gridded only when `sprgrid` is called while they are the sheet. If any sheet is used
   with `spr`/`aspr` without its own `sprgrid` call, its grid = default cell size → needs confirming
   (`codex`, `cards`, `weapons`… are used mostly via `sspr`, so low risk).
4. `aspr/asspr` with `a == 0`: exact operand order of the four truncations passed to `sspr8` (dx=x-px*sx etc.)
   inferred from x87 code, not fully traced.
5. `srfshot`/`expsrf` output path and string format; `newsrf(name, datastring)` decoding.
6. `palette` uniform: raw global palette vs. after the window display palette (`win+0x64`). The SDL path applies the
   display palette on the CPU; GL path GUESS same via uniform upload in `FUN_00491da0`.
7. Whether the main loop calls present (`FUN_004288a0`) once per frame after `_draw` — belongs to the main-loop spec.
8. `delsrf` of the current sheet/target: dangling pointer behaviour not traced.
