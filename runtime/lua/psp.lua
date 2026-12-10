-- PSP platform patch (port code, not game code). Runs after the game's main chunk, before _init.
-- The PSP shows the game at exactly 2x: 480x272 = 240x136 game pixels. The 128x128 board is centered;
-- the HUD moves into the two 56-px side columns, and cards are drawn at native size (1:1 PSP pixels)
-- with psp_half() so 10 card slots per side fit as rows of 4.
local debug = ...   -- real debug lib, passed by the host (hidden from game code)
PSP = true
MCW, MCH = 240, 136

local OFF = -1000            -- coordinate that puts a HUD group off screen

-- ---------------------------------------------------------------- board position
-- init_game/new_level compute board_y=(MCH-h)/2+4 = 8; use 4 so the board's bottom band stays visible
local function with_board_up(f)
  return function(...)
    local m = MCH
    MCH = MCH - 8
    local r = { f(...) }
    MCH = m
    return unpack(r)
  end
end

-- ---------------------------------------------------------------- card slots: rows of 4 at 1x
-- slot anchor in game px = PSP px / 2; a 24x32 card at 1x covers 12x16 game px
local function psp_slot_data(team, i)
  if i > 9 then return nil end
  local col, row = i % 4, flr(i / 4)
  return { x = (team == 0 and 4 or 188) + col * 12, y = 4 + row * 16, team = team }
end

local function half_dr(f)
  return function(e, x, y, ...)
    psp_half(x, y)
    f(e, x, y, ...)
    psp_half()
  end
end

local _new_card = new_card
function new_card(...)
  local e = _new_card(...)
  if e and e.dr then e.dr = half_dr(e.dr) end
  return e
end

-- ---------------------------------------------------------------- HUD (inter.dr) regrouped
-- inter.dr draws: shells/shotgun at board.x/board.y, info+stats panel at board_x-27/board_y+32,
-- FLOOR (mode.draw_inter) at MCW/2,board_y-19 and the footer at MCW/2,board_y+134.
-- Draw it once per group, moving that group into place and every other group off screen.
local function hud_pass(f, bx, by, gx, gy, mcw, cx, cy, cw, ch)
  local sbx, sby, sgx, sgy, smcw = board.x, board.y, board_x, board_y, MCW
  board.x, board.y, board_x, board_y, MCW = bx, by, gx, gy, mcw
  clip(cx, cy, cw, ch)
  f()
  clip()
  board.x, board.y, board_x, board_y, MCW = sbx, sby, sgx, sgy, smcw
end

local function psp_inter(f)
  return function(...)
    -- shells / shields / shotgun: left column, y 54..73
    hud_pass(f, 4, 76, OFF, OFF, 2000, 0, 52, 56, 24)
    -- info panel / stats: left column from y 76 (panel x = board_x-27 = 16)
    hud_pass(f, OFF, OFF, 43, 44, 2000, 0, 75, 56, 61)
    -- FLOOR: right column, y 106 (souls slots sit on the board's midline above it)
    hud_pass(f, OFF, OFF, OFF, 125, 424, 160, 104, 80, 10)
    -- footer (turn / messages): right column, y 120 (long messages may run over the board edge)
    hud_pass(f, OFF, OFF, OFF, -14, 424, 160, 118, 80, 12)
  end
end

-- ---------------------------------------------------------------- hook init_game / new_level
local _init_game = init_game
init_game = with_board_up(function(...)
  local m = mode
  local own = m and not m.get_slot_data
  if own then m.get_slot_data = psp_slot_data end
  local r = { _init_game(...) }
  if own then m.get_slot_data = nil end
  for sl in all(card_slots or {}) do sl.dr = half_dr(sl.dr) end
  if inter and inter.dr then inter.dr = psp_inter(inter.dr) end
  return unpack(r)
end)

new_level = with_board_up(new_level)

-- souls slots center on the board's midline; draw them 8 px lower so the "SOULS" label clears the
-- third row of enemy card slots
local _add_soul_slot = add_soul_slot
function add_soul_slot(...)
  local r = { _add_soul_slot(...) }
  local sl = souls and souls[#souls]
  if sl and sl.dr and not sl.psp_shifted then
    local d = sl.dr
    sl.dr = function(e, x, y, ...) return d(e, x, y + 8, ...) end
    sl.psp_shifted = true
  end
  return unpack(r)
end

-- ---------------------------------------------------------------- speed
-- pal_rst() runs after every entity draw (29 API calls each). Same effect in one native call, as long as
-- pal/palt/sfillp are still the engine's (brd()/fbrd() swap pal for a no-op meanwhile: then use the original).
do
  local _pal_rst, npal, npalt, nsfillp = pal_rst, pal, palt, sfillp
  local function native(f) return f and debug.getinfo(f, "S").what == "C" end
  if psp_all and all == psp_all and _pal_rst and native(npal) and native(npalt) and native(nsfillp) then
    function pal_rst()
      if pal == npal and palt == npalt and sfillp == nsfillp then return psp_pal_rst() end
      return _pal_rst()
    end
  end
end

-- upe()/dre() run for every entity every frame: native versions (api_port.c) with the same steps.
-- Their rare tween block is this function (same arithmetic as the game's).
function psp_tween(e)
  local c = min(e.twc + 1 / e.tws, 1)
  cc = e.twcv and e.twcv(c) or c
  e.x = e.sx + (e.ex - e.sx) * cc
  e.y = e.sy + (e.ey - e.sy) * cc
  if e.jmp then
    local k = sin(c / 2) * e.jmp
    local a = e.jma or -.25
    e.x = e.x + cos(a) * k
    e.y = e.y + sin(a) * k
  end
  if e.spiral then
    local ray = sin(c / 2) * 80
    local an = .5 + cc * 3
    e.x = e.x + cos(an) * ray
    e.y = e.y + sin(an) * ray
  end
  e.twc = c
  if c == 1 then
    e.twc, e.jmp, e.twcv = nil, nil, nil
    local f = e.twf
    if f then e.twf = nil f() end
  end
end
if psp_all and all == psp_all and split then split = psp_split end
if psp_all and all == psp_all and upe and dre then
  upe, dre = psp_entity_fns()
  -- entities track their "c_*" counters (see psp_counters): only mke() entities, the ones upe() walks
  local _mke = mke
  function mke(...)
    local e = _mke(...)
    psp_track(e)
    return e
  end
end
