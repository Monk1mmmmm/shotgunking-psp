-- PSP platform patch (port code, not game code). Runs after the game's main chunk, before _init.
-- Text: everything drawn with "pico" goes to the hdtext overlay at 1.5x (480x270) using a 1.5x font
-- built by tools/make_psp_font.py, so it stays crisp while the game image is scaled 1.5x.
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
