-- PSP platform patch (port code, not game code). Runs after the game's main chunk, before _init.
-- Text: everything drawn with "pico" goes to the hdtext overlay at 1.5x (480x270) using pico-style 1.5x fonts
-- built by tools/make_psp_font.py. hdtext.lua assumes a 2x overlay in a few places; those are corrected here.
local debug = ...   -- real debug lib, passed by the host (hidden from game code)
PSP = true
OVERLAY_SCALE = 1.5

local PSP_FONT = "extracted/psp/pico15.hexfnt"
local PSP_BOX = "extracted/psp/pico15box.hexfnt"   -- solid glyph boxes, for outlines

local function upval(f, name)
  local i = 1
  while true do
    local n, v = debug.getupvalue(f, i)
    if not n then return nil end
    if n == name then return v end
    i = i + 1
  end
end

local _raw_font = upval(font, "_font")              -- engine font(), no hdtext bookkeeping
local _font_on_ov = upval(font, "_font_on_ov")
local _raw_print = upval(lprint, "_print")
local _raw_bprint = upval(pprint, "_bprint")
local _raw_strheight = strheight

local _addfont = addfont
function addfont(name, overlay, path, chars, ...)
  if name == "pico" then
    newfnt("pico_box", PSP_BOX, "")
    return _addfont("pico", true, PSP_FONT, "")
  end
  return _addfont(name, overlay, path, chars, ...)
end

-- line height / y offset of pico are given in game pixels; the overlay font works in overlay pixels
local _fntspec = fntspec
function fntspec(k, v, ...)
  if v == nil then return _fntspec(k) end
  if (k == "h" or k == "dy") and font() == "pico" then
    v = flr((tonum(v) or 0) * OVERLAY_SCALE + .5)
    _raw_font("pico_box"); _fntspec(k, v); _raw_font("pico")
  end
  return _fntspec(k, v, ...)
end

-- hdtext pprint's line step does strheight()*.5 on the overlay (2x assumption): feed it h*2/scale instead.
-- (pprint is the only caller of the global strheight; hdtext's own measuring uses its local copy)
function strheight(s, w)
  if s == nil and _font_on_ov and _font_on_ov[font()] then
    return _raw_strheight() * 2 / OVERLAY_SCALE
  end
  return _raw_strheight(s, w)
end

local function on_overlay() return _raw_print and _font_on_ov and _font_on_ov[font()] end
local function cam()
  return upval(camera, "_camx") or 0, upval(camera, "_camy") or 0
end
-- overlay position. The engine print subtracts the (game-pixel) camera itself, so pass ov + cam.
-- Camera moves (shake, fbrd outline nudges of +-1) map to trunc(1.5*cam): symmetric, +-1 stays +-1.
local function sgn_trunc(v) if v < 0 then return -flr(-v) end return flr(v) end
local to_ov
to_ov = function(x, y)
  local s = OVERLAY_SCALE
  local cx, cy = cam()
  -- world pos snapped without camera, then camera offset applied symmetrically
  return flr(x * s + .5) - sgn_trunc(cx * s) + cx, flr(y * s + .5) - sgn_trunc(cy * s) + cy
end

-- fbrd() (game outline helper) redraws with pal() disabled and every colour mapped to the outline colour,
-- nudging the camera +-1. Native 3x5 glyphs + 1-px ring = solid badge; draw box glyphs to get the same.
local ORIG_PAL = pal
local function in_fbrd() return pal ~= ORIG_PAL end

-- outline like the native 1-px 4-way outline around pico glyphs: 4-way around the glyph *boxes* -> solid badge
local OUT4 = { {-1,0},{1,0},{0,-1},{0,1} }
local OUT12 = { {-2,0},{2,0},{0,-2},{0,2}, {-1,-1},{1,-1},{-1,1},{1,1}, {-1,0},{1,0},{0,-1},{0,1} }
local function draw_outline(fn, str, px, py, w, oc)
  if font() == "pico" then
    _raw_font("pico_box")
    for _, o in ipairs(OUT4) do fn(str, px + o[1], py + o[2], w, oc) end
    _raw_font("pico")
  else
    for _, o in ipairs(OUT12) do fn(str, px + o[1], py + o[2], w, oc) end
  end
end
local function p3(str, x, y, w, c) return _raw_print(str, x, y, c) end

-- line print, pixel-snapped
local _lprint = lprint
function lprint(str, x, y, c, align, outline)
  if not on_overlay() then return _lprint(str, x, y, c, align, outline) end
  local s = OVERLAY_SCALE
  target(OVERLAY_SURF)
  if align then x = x - align * 0.5 * strwidth(str) / s end
  local px, py = to_ov(x, y)
  if outline then draw_outline(p3, str, px, py, 0, outline) end
  local res
  local boxed = in_fbrd() and font() == "pico"
  if boxed then _raw_font("pico_box") end
  if c then res = _raw_print(str, px, py, c) else res = _raw_print(str, px, py) end
  if boxed then _raw_font("pico") end
  target()
  local cx = cam()
  return (res + (s - 1) * cx) / s
end

-- paragraph print: the align/lim path wraps in Lua and calls pprint per line (-> plain path below)
local _pprint = pprint
function pprint(str, x, y, w, c, align, lim, outline)
  if align or lim or not (on_overlay() and _raw_bprint) then
    return _pprint(str, x, y, w, c, align, lim, outline)
  end
  local s = OVERLAY_SCALE
  target(OVERLAY_SURF)
  local px, py = to_ov(x, y)
  local ow = flr(w * s + .5)
  if outline then draw_outline(_raw_bprint, str, px, py, ow, outline) end
  local res
  local boxed = in_fbrd() and font() == "pico"
  if boxed then _raw_font("pico_box") end
  if c then res = _raw_bprint(str, px, py, ow, c) else res = _raw_bprint(str, px, py, ow) end
  if boxed then _raw_font("pico") end
  target()
  local _, cy = cam()
  return (res + (s - 1) * cy) / s
end
