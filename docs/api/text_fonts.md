# Sugar API spec: text and fonts

Scope: `print`, `print_col`, `console_print`, `bprint`, `bprint_col`, `cprint`, `newfnt`, `delfnt`,
`fntalias`, `font`, `expfnt`, `fntspec`, `psyms`, `strwidth`, `strheight`, `charcount`.

Sources: `extracted/api_bindings.c` (the bindings), plus my own Ghidra decompiles of the internals.
Addresses are VAs in `shotgun_king.exe`. Anything marked **GUESS** is inferred and not fully traced.

Notation: `G` = graphics context (`DAT_007ef440`). `F` = current font (`G+0x668`).
`camx,camy = G+8,G+0xc`. The clip rectangle is inclusive: `clipL=G+0x10`, `clipR=G+0x14`,
`clipT=G+0x18`, `clipB=G+0x1c`.

---------------------------------------------------------------------------------------------------

## 0. Common rules

### String argument
- Every text API converts argument 1 with `FUN_00469e60`:
  - string: as is.
  - number: `lua_tolstring`, so LuaJIT `%.14g` formatting (`print(3)` gives `"3"`, `print(0.5)` gives `"0.5"`).
  - boolean: `"true"` / `"false"`.
  - nil or none: `"[nil]"`.
  - any other type: `"[" .. typename .. "]"`.
- The result is converted from UTF-8 to UTF-16 (`std::wstring_convert<codecvt_utf8_utf16>`, object
  `DAT_007f1ec0`). Each **UTF-16 code unit** is one character, so only BMP glyphs exist: glyph maps
  are keyed by `uint16`. **GUESS:** invalid UTF-8 throws a C++ `range_error`; never observed.

### Numbers
- x, y, w and col all go through `lua_tonumber` (nil gives 0), then `FRNDINT` (x87 default mode,
  round half to even), then a cast to int. So `print(s, 2.5, 0)` draws at x=2 and `3.5` draws at x=4.
  A C port should use `lrint()` / `nearbyint()`, not `floor`.
- strheight's `w` is rounded the same way.

### Lua prelude wrappers (`extracted/exe_lua/chunk_00310f38.lua`)
The engine registers raw `print(str,x,y)`, `print_col(str,x,y,col)`, `bprint(str,x,y,w)`,
`bprint_col(str,x,y,w,col)` and `console_print(str)`. The embedded prelude then replaces them:

```lua
print(str, x, y, col, ...)    -- '&N' in str is replaced by the Nth vararg (see below)
  col ~= nil  -> return print_col(str,x,y,col)
  y   ~= nil  -> return raw print(str,x,y)        -- uses the current draw color
  else        -> console_print(str)               -- returns nothing
bprint(str, x, y, w, col, ...)
  col ~= nil  -> return bprint_col(str,x,y,w,col)
  y   ~= nil  -> return raw bprint(str,x,y,w)
  else        -> returns nothing (no-op)
cprint(str, ...)              -> console_print(str)   -- after '&N' substitution
-- afterwards: bprint_col, print_col, console_print = nil   (not visible to game code)
```
- `&N` substitution only happens when at least one vararg is given and the first one is truthy (`... and`).
  It does `gsub(str, '&(%d)', f)`, where `f(i)` returns `tbl[i]` converted by type:
  function gives `[function]`, nil gives `[nil]`, table gives `[table]`, boolean gives `true`/`false`,
  numbers and strings are returned raw.
- After the prelude runs, the engine snapshots every global into `_S` (`reg_probe.c:453`), so
  `_S.print` and `_S.bprint` (used by `hdtext.lua`) **are the prelude wrappers**.
- **The game never calls `print_col`, `bprint_col` or `console_print` directly**: they are nil to game code.

### Color
- `print_col` / `bprint_col` pass `col & 0xffff` to `FUN_00418960`, which **stores it as the
  persistent draw color** `G+0x20` (u16), like PICO-8's `color()`. Raw `print` without col reuses it.
- Low byte = primary color. High byte = secondary color (used only by fill patterns).
- Per-pixel write, glyph "on" bits only (`FUN_00434e70`):
  ```
  c1 = G.drawpal[G.col_lo]          // G+0x22[] = pal() draw map
  c2 = G.drawpal[G.col_hi]
  pbit = (G.fillp >> ((px & 3) | ((py & 3) << 2))) & 1   // G+0x122 u16; LSB = (0,0)
  if pbit == 0:            c = c1
  elif G.fillp_has_c2:     c = c2                       // G+0x124
  else:                    skip pixel
  dst = G.blend[(dst << 8) | c]                         // G+0x664, 64 KiB table (transparency/blend)
  ```
  Text therefore honors `pal`, `fillp` and the blend/transparency table exactly like other
  primitives. (The fillp bit order is LSB-first, unlike PICO-8. That belongs to the fillp spec.)
  "Off" bits are never drawn, except in psyms "bg" mode.
- Coordinates are screen coordinates after the camera, clipped per pixel to the clip rect.

---------------------------------------------------------------------------------------------------

## 1. Data structures

### Font (`0x8c` bytes, zero-initialised)
| off | type | meaning | fntspec key |
|---|---|---|---|
| +0x00 | std::string | name | `name` (read only) |
| +0x18 | u8 | space / tab advance (px) | `space` |
| +0x1c | int | max glyph advance (or max width + 1); used only to cull text horizontally | - |
| +0x20 | int | min glyph y-offset ("top"; 0 for bitmap fonts, negative for TTF) | - |
| +0x24 | int | max (yoff + h) ("bottom") | - |
| +0x28 | int | **dy**: offset added to the y argument | `dy` |
| +0x2c | int | **h**: line height (bprint / strheight) | `h` |
| +0x30 | Font* | fallback font | `fallback` |
| +0x34 | string | memory-bank name `"<name>_font"` | - |
| +0x4c/+0x50 | | memory bank id / ptr; glyph bitmap = `**(F+0x50) + glyph.off` | - |
| +0x54.. | unordered_map<u16,Glyph> | glyphs; `+0x5c` node list, `+0x60` count | `charcount` |
| | | an extra 256-entry fast table for codes < 0x100 (`FUN_0069cd70`) | |

### Glyph (12 bytes)
```
u8  w, h          // bitmap size
s8  xoff, yoff    // draw offset from pen (x, y_line)
s8  adv           // advance (sign-extended)
u32 off           // BYTE offset of the bitmap in the font's bank
bitmap: w*h bits, row-major, LSB-first in each byte, rows NOT padded, starts on a byte boundary
```

### Glyph lookup with fallback (`FUN_00434090(font, ch, &ydelta, &outFont)`)
```
if ch == 0x20: return NULL
f = font
loop:
  if g = f.glyphs[ch]: *outFont = f; return g
  ydelta = ydelta - f.dy + f.fallback.dy        // glyph drawn with the fallback's dy
  f = f.fallback; if !f: return NULL
```
- There is no cycle protection: a fallback cycle plus a missing glyph hangs.
- The caller resolves a missing glyph like this:
  ```
  g = lookup(ch) or lookup(0x2B1C '⬜')
  if g: draw g, advance g.adv
  else: advance F.space, draw nothing
  ```
  **Exception:** `strwidth` does NOT try U+2B1C. It adds `F.space` for any missing char (see §4).

---------------------------------------------------------------------------------------------------

## 2. print / print_col (`FUN_004395a0`, `FUN_00439a70`)

`print(str, x, y [, col])` returns `int` (pen x after the last drawn glyph, world coordinates).

```
F = current font; if !F: warn "Attempt to draw text but no font is set."; return x
if str == "": return x
X = x - camx
Y = y - camy + F.dy                      // top of the text line plus dy
if clipB < Y + F.top or Y + F.bottom < clipT
   or X > clipR or X + F.maxadv * len16(str) < clipL:
      return x + strwidth(str)           // nothing drawn
pen = X
for each u16 ch:                         // psyms handling omitted (game disables it, see §9)
   if ch == ' ' or ch == '\t': pen += F.space
   else:
      ydelta = 0; g = lookup(F,ch,&ydelta,&gf) or lookup(F,0x2B1C,&ydelta,&gf)
      if g: blit(g, gf, pen + g.xoff, Y + ydelta + g.yoff); pen += g.adv
      else: pen += F.space
   if pen > clipR: break                 // stops early: the return value is truncated!
return pen + camx
```
- **Position:** `(x,y)` is the top-left of the line plus `dy`. For bitmap fonts (PNG, built-in),
  `yoff >= 0` and `dy = 0`, so y is the top of the glyph cell. For TTF fonts, `yoff = -bitmap_top`,
  so **the baseline is at `y + dy`**; the game sets dy = 8..10 (≈ ascent).
- **No newline handling.** `"\n"` (U+000A) is looked up like any glyph. It is normally missing, so
  it draws the U+2B1C box glyph. Multi-line text goes through `bprint` (hdtext `pprint`).
- **Return value** = x + Σ advances, with no trailing-gap correction. If drawing stops at the right
  clip edge, it is the pen position at that point.
- The psyms state (align, wave, shake, bg, drip, see §9) is reset at the end of every print/bprint.

---------------------------------------------------------------------------------------------------

## 3. bprint / bprint_col: wrapped paragraph (`FUN_00439ec0`, `FUN_0043a520`, line drawer `FUN_00439af0`)

`bprint(str, x, y, w [, col])` returns `int`: the y below the last line, in world coordinates.

```
F = current font; if !F: warn; return y
if str == "": return y
Y = y - camy + F.dy
if clipB < Y + F.top:                       return Y + strheight(str,w)    // NB: screen-space bug
X = x - camx
if X > clipR or X + w < clipL:              return Y + strheight(str,w)    // NB: same bug
align = 0                                   // only psyms can change it
lineStart = p = s; lineW = 0; lastSp = s; wAtSp = 0; nSp = 0; spSum = 0
while Y + F.top <= clipB:
   ch = *p
   if ch == '\n':
      drawLine(lineStart, p, lineW, -1, -1)      // Y += F.h
      lineStart = p+1; lineW = 0; nSp = spSum = 0
   else:
      if ch == ' ' or ch == '\t': adv = F.space; nSp++; spSum += adv; lastSp = p; wAtSp = lineW + adv
      else: adv = (lookup(ch) or lookup(0x2B1C)).adv  or  F.space
      newW = lineW + adv
      if newW > w:                               // strictly greater
         if lineStart < lastSp:                  // word wrap at the last space
            drawLine(lineStart, lastSp, wAtSp - F.space, spSum - F.space, nSp - 1)
            lineStart = lastSp + 1; lineW = newW - wAtSp
         else:                                   // no space: hard break before ch
            drawLine(lineStart, p, lineW, spSum, nSp)
            lineStart = p; lineW = adv
         nSp = spSum = 0
      else: lineW = newW
   p++
   if p >= end:
      if lineStart < end: drawLine(lineStart, end, lineW, -1, -1)
      return Y + camy - F.dy
// fell out because Y passed the clip bottom: measure the rest
Y += strheight(substr(lineStart, end), w)
return Y + camy - F.dy
```
`drawLine(a, b, lineW, spaceSum, spaceCount)`:
```
X0 = X + shakeX
align: 1 = center: X0 += (w - lineW) >> 1;  2 = right: X0 += w - lineW
       3 = justify (only if spaceCount > 0): leading spaces skipped, remaining slack spread over spaces
pen = X0
for ch in [a, b): same as print, but glyphs are drawn only when clipT <= Y + F.bottom (whole line culled)
Y += F.h                                  // always, even for empty lines
```
- The space a line wraps on is consumed. Other spaces, including trailing ones, are kept as
  advance. Leading spaces of the next line are kept, except the consumed one.
- A wrapped line's width excludes the wrap space.
- Lines are `F.h` apart. The first line is drawn at `Y` (same vertical rule as print).
- `"abc\n"` draws 1 line and returns `y + h`. An empty string returns y unchanged.
- **Edge case:** if a line's first glyph is already wider than `w`, an empty line is emitted first
  (Y += h), then the glyph goes on the next line. Each later glyph overflows the same way.
- The early-out paths return `y - camy + dy + strheight`, not `y + strheight`. That is an engine
  quirk; keep it only if camera/dy-dependent behavior matters (with camy = dy = 0 it is identical).

---------------------------------------------------------------------------------------------------

## 4. strwidth / strheight / charcount

`strwidth(str)` returns `int` (`FUN_004389e0`, then `FUN_004388b0`):
```
if !F: return 0
sum = 0
for ch: g = lookup(F, ch)        // through fallbacks; ' ' always NULL
        sum += g ? g.adv : F.space    // NO 0x2B1C retry; '\n' and '\t' count as F.space
return sum
```
**Note:** `print`'s return value differs from `x + strwidth` for chars missing from the whole
fallback chain: print uses ⬜'s advance and strwidth uses space. The game's fonts always reach a
built-in fallback that has U+2B1C, so this only matters for truly missing glyphs.

`strheight(str [, w])` returns `int` (`FUN_00438a70`):
```
if !F: return 0
if w < 1: return F.h                      // the default, since w=nil gives 0
if str == "": return 0
total = 0; same wrap state machine as bprint:
  '\n'     -> total += F.h; new line
  overflow -> total += F.h; wrap at last space or hard break
end: if lineStart < end: total += F.h
return total
```
`charcount` is not a global function. It is the `fntspec("charcount")` getter (§7), which returns the number of glyphs in the current font.

---------------------------------------------------------------------------------------------------

## 5. Font registry: font / fntalias / delfnt / expfnt

- Fonts live in a name-to-Font* map, plus an alias map (`DAT_007f0288`).
- Registering a font (`FUN_0043a7d0`) stores it by name. If no default font exists yet, it becomes
  the default. If no font is current, it becomes current.
- Re-registering an existing name replaces the old font (`FUN_0043c150` is called first by every
  loader; this is what hot reload uses). **GUESS:** fonts whose fallback was the old Font* are re-pointed.

`font([name])` (`api_font`)
- `font()`: current = default font (`DAT_007f0268`). After engine init that is the built-in
  `"thin"`. Returns nothing.
- `font(name)`: looks up the name in fonts, then aliases. If found, current = that font. If not
  found, logs `Cannot use inexistant font '<name>'.` and the current font is unchanged.
- Returns nothing in both forms. The game uses hdtext's Lua `font()` wrapper, which returns the
  last name set (§10).

`fntalias(font, alias)` (`FUN_0043a5a0`)
- Adds `alias` pointing to the same Font*. If the font is missing, logs `Couldn't find font '<font>'.`
- With 1 argument (alias = ""), it only checks that the font exists.
- At init: `t` = thin, `c` = console, `b` = big, `i` = icons.
- Unused by the game.

`delfnt(name)` (`FUN_0043ff70`)
- Frees the font (`FUN_0043bd50`) and removes the map entry.
- Unregisters the asset-watch entries (types `'P'` and `'t'`) and logs `Deleted font '<name>'`.
- If the name is unknown, logs `Could not delete inexistant font '<name>'.`
- Unused by the game.

`expfnt()` returns string (`FUN_00432480`)
- Serialises the current font into the built-in hex format (§8):
  `"<space>|" .. for each glyph "<cp>=<WW><HH><XX+80><YY+80><AA+80><off>|" .. <hex bitmap>`.
- With no current font, logs `No font is set.` and returns `""`.
- Unused by the game.

---------------------------------------------------------------------------------------------------

## 6. newfnt (`api_newfnt` @004701a0)

Before the extension test, arg1 is copied with every `<` and `>` removed, so that wildcard
paths like `assets/fonts/<*>.png` test correctly.

| call form | dispatch | loader | returns |
|---|---|---|---|
| `newfnt(path, size:number)` | 2 args, arg2 is a number | `FUN_00435ff0`, asset cmd `'a'` (TTF). **GUESS:** the name is derived from the file name or wildcard | int (asset result) |
| `newfnt(name, hexdata)` | 2 args, arg1 does not end in `.png` | `FUN_0043c360`: builds a font from a built-in-format string (§8) | name or `""` |
| `newfnt(path.png, X)` | 2 args, arg1 ends in `.png` | **GUESS:** same hex path after reading/renaming; unused | string |
| `newfnt(name, path.png, chars)` | 3 args, arg2 ends in `.png` | `FUN_00436e40(name,path,chars,spacing=1)`, cmd `'P'`, then `FUN_0043d370` | name, or `""` if it failed |
| `newfnt(name, path.ttf\|.otf, size)` | 3 args | `FUN_00437790(name,path,size)`, cmd `'a'`, then `FUN_0043e5e0` | name or `""` |
| `newfnt(path, chars, spacing)` | 3 args, arg2 not png/ttf/otf | `FUN_00436430`, cmd `'P'` (name from path, **GUESS**) | int |
| `newfnt(name, path, chars, spacing)` | 4+ args | `FUN_00436e40(name,path,chars,round(arg4))` | name or `""` |

- Loads are synchronous (`FUN_004b1580` → asset system). They are also registered for hot reload (watch).
- The extension test is case-sensitive and checks the last 4 characters of arg2.
- **Game usage:**
  - `newfnt("pico", "assets/fonts/pico_font.png", <103 chars>)`
  - `newfnt(<Name>, "assets/fonts/<Name>.ttf", size)`
  - `punkcake_intro.lua:816` `newfnt("../../punkcake/averia.ttf", 24, "averia")` is dead code.
    `punkcake_wait` is never called. It would hit the `(path, chars, spacing)` form and fail.

### 6a. PNG fonts (`FUN_0043d370(name, path, chars, spacing)`)
Glyphs are found by a column scan. Colors are irrelevant: a pixel is "ink" when its RGBA differs
from the pixel at (0,0) (the "bg" color, transparent in pico_font.png).
```
bg = px(0,0); start = 0; ci = 0; reset(minInk=W, lastInk=0, top=H-1, bottom=0)
for x in 0..W-1 while ci < len(chars16):
   colAny = false; colInk = false; ctop = 0; cbot = 0; run = false
   for y in 0..H-1:
      nb = px(x,y) != bg
      if y == H-1:                     // LAST ROW = width-marker row (never ink)
         if run: cbot = H-1; run = false
         if nb: (if !colAny: ctop = y); colAny = run = true
      elif nb: colInk = true; (if !colAny: ctop = y); colAny = run = true
      elif run: run = false; cbot = y          // exclusive end of a vertical run
   if colAny:
      if colInk: lastInk = x; minInk = min(minInk, x)
      top = min(top, ctop); bottom = max(bottom, cbot); continue
   // empty column: it ends a glyph
   if x == start: start = x+1; continue        // runs of empty columns
   cell = x - start
   glyph(chars[ci++]) = { w = lastInk+1-minInk, h = bottom-top, xoff = minInk-start, yoff = top,
                          adv = cell + spacing, bits copied from (minInk, top) }
   if cp == ' ' or space == 0: space = cell + 1   // first glyph or an explicit ' ' sets the space width
   start = x+1; reset(...)
```
- A glyph is only emitted when an empty column follows it. The marker row widens a cell without
  adding ink: in pico_font, `!` has ink in one column, but its marker spans 3 columns, so cell = 3
  and adv = 4.
- Font fields: `space` as above; `+0x1c = maxW+1`; `top = 0`; `bottom = max(glyph.yoff+h)`;
  **`h = bottom + 2`**; `dy = 0`; `fallback = defaultFallback(maxW)` (see 6d).
- **Verified:** `tools/decode_builtin_fonts.py --png-font` reimplements this scan.
  - pico_font.png (435×7) gives **exactly 103 glyphs for the 103 chars** in `code.lua:74`.
  - Metrics: space=4, h=7, all ASCII glyphs 3×5 cells with adv 4.
  - The tail chars `⓵⓶⓷⓸éèêôû` map to **button/arrow icon glyphs** (5×5, adv 6), not accented letters.
  - The pico chain falls back to built-in `console` (maxW=5).

### 6b. TTF/OTF fonts (`FUN_0043e5e0(name, path, size)`)
```
face = FT_New_Memory_Face(archive bytes) or FT_New_Face(path)
FT_Set_Pixel_Sizes(face, 0, size)                // size = PIXEL height (em), not points
for (cp, gi) in FT_Get_First_Char / FT_Get_Next_Char:      // every cmap entry
    FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT)                 // hinted; embedded bitmaps preferred
    if slot.format != FT_GLYPH_FORMAT_BITMAP: FT_Render_Glyph(slot, FT_RENDER_MODE_MONO)  // 1-bpp, NO AA
    glyph[cp & 0xffff] = { w = bitmap.width, h = bitmap.rows, xoff = bitmap_left,
                           yoff = -bitmap_top, adv = (s8)(advance.x >> 6), bits = repack(MSB-first,pitch -> LSB-first,unpadded) }
font: space = adv of U+0020 (0 if absent); +0x1c = max adv; top = min yoff; bottom = max(yoff+h)
      h = size; dy = 0; fallback = defaultFallback(maxAdv - 1)
```
- On failure, logs `Could not open <path> font: <FT error>` or `Failed to load char <cp> from <path> font: ...`.
- For a C port: rasterize once with FreeType mono at the given pixel size, or **pre-bake**. The
  output is deterministic 1-bit, so pre-baked atlases reproduce it exactly when made with the same
  FreeType version and hinting.

### 6c. Hex-string fonts (`FUN_0043c360`)
Same format as the built-ins (§8). Font: `space` = header value; `+0x1c = maxW+1`; `top = 0`;
`bottom = max(Y+H)`; `h = bottom+2`; `dy = 0`; `fallback = defaultFallback(maxW)`.

### 6d. defaultFallback(m) (`FUN_00436d20`)
`m < 4`: `"thin"` (if absent, falls through to console); `m <= 5`: `"console"`; otherwise it looks
up a font named **`"icono"`** (sic: the string in the exe is "icono", not "icons"). That font
does not exist, so wider fonts get no fallback. The game overrides this with `fntspec("fallback", ...)` for Terminus.

---------------------------------------------------------------------------------------------------

## 7. fntspec (`api_fntspec`): acts on the CURRENT font

| key | get `fntspec(k)` | set `fntspec(k, v)` |
|---|---|---|
| `"name"` | string | (ignored) |
| `"charcount"` | int glyph count | (ignored) |
| `"dy"` | int `F.dy` | `F.dy = round(v)` |
| `"h"` | int `F.h` | `F.h = round(v)` |
| `"space"` | int `F.space` | `F.space = (u8)round(v)` |
| `"fallback"` | the fallback font's name; 0 results if none | `F.fallback = font named v`; missing gives `Cannot use inexistant font 'v' as fallback.` |
| `""` | error log: `Please use a valid specification for fntspec() call.` | same |

- Setters return 0 values.
- Values may be strings: lang files pass `"12"`, and `lua_tonumber` converts them.
- With no current font: logs `No font is set.` and returns 0.
- **Quirk:** a 1-argument call with an unknown key returns 1 value (the key itself; the stack is not cleared).
- **Game usage:** `fntspec("h", n)`, `fntspec("dy", n)`, `fntspec("fallback", "TerminusThai")`.
  Also `fntspec(k, v)` over `FONTS_DATA` entries, which contain `sz`. **Note:** the key `"sz"`
  matches nothing, so it is a silent no-op.

---------------------------------------------------------------------------------------------------

## 8. Built-in fonts (embedded in the exe)

### Strings
| name | file off | VA | space | glyphs | maxW | line h (bottom+2) | default fallback |
|---|---|---|---|---|---|---|---|
| `big` | 0x305d60 | 0x706f60 | 8 | 106 | 7 | 11 | none ("icono") |
| `console` | 0x306964 | 0x707b64 | 6 | 106 | 5 | 11 | `console` only if it was already registered, else none (order-dependent, GUESS) |
| `icons` | 0x30741c | 0x70861c | 8 | 106 | 7 | 11 | none |
| `old_console` | 0x308008 | 0x709208 | 6 | 106 | 5 | 11 | `console` if already registered (GUESS) |
| `thin` | 0x308adc | 0x709cdc | 4 | 106 | 3 | 11 | `console` if already registered; thin itself is registered only after its fallback is chosen (GUESS) |

- The name-to-string map is built in the static initializer `FUN_006e3320`.
- The fonts are created by `FUN_0043cfd0` in hash-map order, then:
  - default font = `thin`
  - aliases t/c/b/i
- A built-in's fallback depends on which fonts were already registered. **GUESS** for console/big/icons.
- Glyph set (all 5 fonts):
  - U+0021–U+007E
  - U+00D7 ×, U+00FF ÿ
  - U+2588 █, U+25A1 □, U+25B2 ▲, U+25B3 △, U+25B6 ▶, U+25BC ▼, U+25C0 ◀, U+25CB ○, U+25CF ●
  - U+2B1C ⬜, the missing-glyph box
- `icons` is a full-icon font: hearts, faces, keys and so on are mapped onto ASCII codepoints.
- The game uses `old_console` for the end/success messages when the language font is pico (`code.lua:14909`).

### Format
`<space>|<cp>=<WW><HH><XX><YY><AA><OFF>|...|<HEXBLOB>` (`FUN_0043c360`)
- `space`: hex, the space/tab advance.
- `cp`: hex UTF-16 code unit.
- `WW HH`: hex width and height of the bitmap.
- `XX YY AA`: hex x-offset, y-offset and advance, each **biased by 0x80** (signed = v - 0x80).
- `OFF`: the remaining hex digits, a **byte** offset into the blob.
- `HEXBLOB`: the final field, `len/2` bytes.
- Glyph bits: W·H bits starting at `OFF*8`, row-major, **LSB-first**, unpadded rows.
- Example: thin `A` = `03078080840` gives 3×7, x0 y0, adv 4, offset 0. All built-in glyphs have
  `yoff = 0` and include blank rows (cell-style, top-aligned).
- The parser validates the charset `0123456789ABCDEFabcdef|=`. On failure it logs `data format is wrong.`
- The bitmap is stored in a memory bank named `"<name>_font"`. It is visible to the memory API.
  **GUESS:** this matters only if game code peeks memory, and it does not.

### Decoder
`tools/decode_builtin_fonts.py [exe] [outdir]` writes `<name>.png` atlases (4× scale; glyph
pixels in white on the advance box in blue).
- Checked visually: thin, old_console and icons render correctly, which confirms the LSB-first
  bit order.
- `--png-font <png> <chars> [outdir]` runs the §6a scan and prints the per-glyph metrics.

---------------------------------------------------------------------------------------------------

## 9. psyms: inline text effects (DISABLED by the game)

`code.lua:5` runs `psyms(false)` first thing. Nothing re-enables it, and console_print
force-disables it while drawing. **A port may implement psyms as a stub:** store the flag, return the
old value.

API (`api_psyms`):
- `psyms(bool|nil)` sets the enabled flag and returns the previous boolean.
- `psyms()` installs the default symbol table and enables. Defaults (`FUN_0043ba10`):
  `$` color, `|` bg, `*` font, `~` wave, `#` drip, `@` spr, `%` button, `{` align, `` ` `` shake, `"` move.
  The `replace` effect has no default char.
- `psyms("c>name c>name ...")` sets a custom table (whitespace-separated pairs; `FUN_0043b7b0`).
  The names are `color font replace spr wave button drip bg align shake move`, with ids 1–11
  (`FUN_006e3320`).

Syntax:
- `<sym>arg1,arg2,...` with up to 5 args.
- The args end at a space, tab, LF, CR, `;`, another symbol char, or end of string. A space or `;`
  terminator is consumed.
- `<sym><sym>` is the literal character.

Effects:
- `color`: set the draw color.
- `font`: switch font mid-string, adjusting dy.
- `wave`: `y += round(a*sin(t*b + x*c))`.
- `drip`: draw at most n glyphs.
- `bg`: fill glyph boxes.
- `align`: 1 center / 2 right / 3 justify (bprint only).
- `shake`, `move`: offset x/y.
- `spr`: inline sprite.
- `button`: inline button glyph.

---------------------------------------------------------------------------------------------------

## 10. console_print / cprint
- `console_print(str)` (raw, prelude-only) and `cprint(str, ...)` write to the engine's debug
  console overlay. They do nothing unless the console is active (`DAT_007f2084`).
- Internally (`FUN_004825d0`): selects font `console`, word-wraps to the console width minus 2 with
  bprint logic (psyms off), scrolls, and restores the font.
- No return value. The game's `print(str)` with only one argument also lands here.
- A port can route it to stdout or a log.

---------------------------------------------------------------------------------------------------

## 11. How the game uses all this

### hdtext.lua (`_up/_up/libs/hdtext.lua`, loaded first)
- `addfont(name, overlay, path, sizeOrChars)` calls `newfnt(name, path, sizeOrChars)`. With
  overlay=true, the font is drawn on surface `"hdtext"`, which is **2× the game resolution**
  (`OVERLAY_SCALE=2`, transparent key 255, `winspec("overlay", ...)`).
- Lua `font(name)` calls the engine `font` and remembers the name. `font()` returns that name
  (default `"default"`).
- `lprint(str,x,y,c,align,outline)` prints one line.
  - Overlay fonts: coordinates are multiplied by 2, adjusted for the camera, and drawn into
    "hdtext". The return value is divided by 2.
  - `align`: x -= align·0.5·width.
  - Outline: 4 or 12 extra prints.
- `pprint(str,x,y,w,c,align,lim,outline)` prints a paragraph.
  - The plain path is `bprint`.
  - With align or lim, it wraps in Lua (using `txtwidth`) and recursive-prints each line.
    Line step = `strheight()` (= F.h), halved for overlay, plus 1 when not aligned.
- `txtwidth` = `strwidth` (halved on overlay). `txtheight(s,w)` = `strheight(s, 2w)/2` on overlay.
- So **TTF text on PC is rendered at 2× (12 px Terminus = 6 game px)**. pico is native 1×.

### lang.lua: font per language
- Defaults: `fnt = "pico"`, size 5, `{h = 7, dy = 0}`.
- Lang file keys `font>>`, `font_size>>`, `font_line_height>>` (h) and `font_offset_y>>` (dy)
  override them.
- The TTF is loaded from `assets/fonts/<font>.ttf`.
- On PC, `load_hd_font` loads Terminus 12 (h12 dy8, fallback TerminusThai) and TerminusThai 12 (h12 dy8).
- English with the `hdtext` setting (`force_HD`) uses Terminus with `FONTS_DATA.Terminus`
  (dy 8, h 14), instead of pico.

| language | font | size(px) | h | dy |
|---|---|---|---|---|
| english, safe_english | pico (PNG) | – | 6 | 0 |
| catalan, dutch, french, galician, german, italian, latam, portuguese, spanish | Terminus.ttf | 12 | 12 | 8 |
| romanian | Terminus.ttf | 12 | 13 | 8 |
| polish, russian, ukrainian | LanaPixel.ttf | 11 | 14 | 8 |
| vietnamese | Determination.ttf | 13 | 16 | 9 |
| japanese, korean | Galmuri11.ttf | 12 | 14 | 10 |
| simplified_chinese | indienovaBC.ttf | 12 | 14 | 9 |
| (fallback for Terminus) | TerminusThai.ttf | 12 | 12 | 8 |

### Non-ASCII glyphs per language
Taken from `lang/*.txt` values. Every language also needs ASCII 0x20–0x7E and `°`.
- catalan: `«°·º»ÀÇÈÉÍÏÒÓÚÜàçèéíïòóúü’“”`
- dutch: `°éëïó“”`
- french: `«°»ÀÂÈÉÊàâçèéêîïôöùûō’…` plus U+00A0 nbsp
- galician: `«°»ÓÚáéíñóú` plus nbsp
- german: `°ÖÜßäéöüō–“„`
- italian: `°ÈÉàèéìòù`
- latam: `¡°¿ÑÓÚáéíñóúō`
- spanish: `¡«°»¿ÓÚáéíñóúō“”…` plus nbsp
- portuguese: `°ºÁÓÚàáâãçéêíóôõúō“”`
- romanian: `°ÎâîăşȘșȚț`
- polish (LanaPixel): `°óąćęŁłńŚśźŻż–”„…`
- russian (LanaPixel): Cyrillic А–я, ё, `«»—`
- ukrainian (LanaPixel): Cyrillic plus `ЄІЇєіїґ–—…`
- vietnamese (Determination): 82 chars of Latin Extended / Vietnamese
- CJK: ja 930, ko 628, zh 1157 distinct chars (max U+FF5E)

### PSP pre-bake recommendation
- Bake every font that is reachable with the exact engine metrics (§6) into 1-bpp glyph tables in
  the §8 format:
  - pico plus the 5 built-ins
  - Terminus/TerminusThai 12, LanaPixel 11 and Determination 13, restricted to the union of chars in
    the lang files, the code literals and ASCII
  - optionally the CJK fonts (≈1.2k glyphs each)
- `expfnt()` in the original exe can dump any loaded font in that format. This is the simplest
  exact source.

### Direct engine calls in game code
- `print` × ~10 (achievements.lua, tutorial.lua, code.lua end messages)
- `lprint` / `pprint` × 34
- `fntspec` in lang.lua
- `strheight()` in hdtext
- `psyms(false)` once
- `newfnt` via addfont

---------------------------------------------------------------------------------------------------

## Open questions
1. `newfnt` 2-arg forms (`(path,size)`, `(path.png, x)`) and `(path,chars,spacing)`: how the name is
   derived from the path or wildcard, and the exact int return value. Unused by the game.
2. The registration order of the built-ins (unordered_map iteration), and therefore the fallbacks
   of big/console/icons. A missing glyph in a font whose chain contains a cycle would hang. This
   only matters if game text hits glyphs missing from a built-in (`old_console` end messages in
   English are ASCII-only).
3. The `"icono"` fallback name looks like an engine typo. As written, fonts wider than 5 px get no
   default fallback. The game sets an explicit fallback only for Terminus (TerminusThai); LanaPixel,
   Determination, Galmuri and indienova have none. In those TTFs, a char that is missing (with
   U+2B1C missing too) draws nothing and advances by `space`.
4. The FT_LOAD_DEFAULT hinting/bitmap-strike result depends on the FreeType version: the exact
   glyph bitmaps of the TTFs need a real dump (`expfnt()` in the running game) to confirm.
5. Invalid-UTF-8 behavior of the codecvt conversion (throw vs replace).
6. The blend table at `G+0x664` and how `palt` transparency feeds it belong to the palette/draw
   spec. Text simply goes through the same path.
7. bprint's early-out return value uses screen space (`y-camy+dy+H`). Confirm whether any game path
   relies on it (hdtext pprint during camera shake with offscreen text).
