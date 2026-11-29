-- PSP platform patch (port code, not game code). Runs after the game's main chunk, before _init.
-- Text: everything drawn with "pico" goes to the hdtext overlay at 1.5x (480x270) using a 1.5x font
-- built by tools/make_psp_font.py, so it stays crisp while the game image is scaled 1.5x.
local debug = ...   -- real debug lib, passed by the host (hidden from game code)
PSP = true
OVERLAY_SCALE = 1.5

local PSP_FONT = "extracted/psp/pico15.hexfnt"

local _addfont = addfont
function addfont(name, overlay, path, chars, ...)
  if name == "pico" then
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
  end
  return _fntspec(k, v, ...)
end

-- lprint on the 1.5x overlay: hdtext's outline offsets (+-2/+-1) are tuned for 2x and its fractional
-- coordinates hit round-half-even. Snap the text origin to a whole overlay pixel and draw a 1-px 8-way outline.
local _lprint = lprint
local function upval(f, name)
  local i = 1
  while true do
    local n, v = debug.getupvalue(f, i)
    if not n then return nil end
    if n == name then return v end
    i = i + 1
  end
end
local _raw_print = upval(_lprint, "_print")
local _font_on_ov = upval(font, "_font_on_ov")
OUTLINE_OFFS = { {-2,0},{2,0},{0,-2},{0,2}, {-1,-1},{1,-1},{-1,1},{1,1}, {-1,0},{1,0},{0,-1},{0,1} }
function lprint(str, x, y, c, align, outline)
  if not (_raw_print and _font_on_ov and _font_on_ov[font()]) then
    return _lprint(str, x, y, c, align, outline)
  end
  local s = OVERLAY_SCALE
  local camx, camy = upval(camera, "_camx") or 0, upval(camera, "_camy") or 0
  target(OVERLAY_SURF)
  if align then x = x - align * 0.5 * strwidth(str) / s end
  local px = flr(x * s - (s - 1) * camx + .5)
  local py = flr(y * s - (s - 1) * camy + .5)
  if outline then
    -- solid badge like the native 1-px outline around 3x5 glyphs: +-2 orthogonal and +-1 all around
    for _, o in ipairs(OUTLINE_OFFS) do _raw_print(str, px + o[1], py + o[2], outline) end
  end
  local res
  if c then res = _raw_print(str, px, py, c) else res = _raw_print(str, px, py) end
  target()
  return (res + (s - 1) * camx) / s
end
