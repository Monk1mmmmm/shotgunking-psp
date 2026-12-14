-- PSP platform patch (port code, not game code). Runs after the game's main chunk, before _init.
-- The PSP shows the game at exactly 2x: 480x272 = 240x136 game pixels. The 128x128 board is centered;
-- the HUD moves into the two 56-px side columns, and cards are drawn at native size (1:1 PSP pixels)
-- with psp_half() so 10 card slots per side fit as rows of 4.
local debug = ...   -- real debug lib, passed by the host (hidden from game code)
PSP = true
MCW, MCH = 240, 136
IGNORE_MODS = true   -- no mod loading on the PSP (load_mods() checks it)

_psp_lprint = lprint
local OFF = -1000            -- coordinate that puts a HUD group off screen

-- ---------------------------------------------------------------- screen views
-- The board screen is laid out for 240x136 at 2x (below). Every other screen (title, menus, codex, credits,
-- achievements, charnier hub) keeps its original 320x180 layout, also drawn at 2x; the display shows a 480x272
-- window of it that follows the gamepad's virtual cursor (mx,my), the point the game moves to the selected item.
PSP_BDIRS = {0,0,1,0,1,1,0,1}   -- the bullet hit test's corner offsets (read only)

-- custom_sort (toolkit) with each key computed once: same comparisons, same swaps, for a pure key function.
-- psp_ksort is native (api_port.c) and falls back to this one when a key is not a number.
function psp_ksort_lua(a, f)
  local n, k = #a, {}
  for i = 1, n do k[i] = f(a[i]) end
  for i = 1, n do
    local j = i
    while j > 1 and k[j - 1] > k[j] do
      a[j], a[j - 1] = a[j - 1], a[j]
      k[j], k[j - 1] = k[j - 1], k[j]
      j = j - 1
    end
  end
end

PSP_NONE = {}   -- an empty list (read only) / a key for "no argument" (psp_src.lua patches)

-- build_stack's setup_piece loop (psp_src.lua): every card field that names a piece, parsed once per stack build:
-- flat list of parsed key, targets, value, in get_all_cards() order and each card's pairs order
function psp_setup_cache()
  local c, n = {}, 0
  for ca in all(get_all_cards()) do
    for k, v in pairs(ca) do
      local k2, tg = parse_effect(k)
      if tg[1] and not tg.choose then c[n + 1], c[n + 2], c[n + 3], n = k2, tg, v, n + 3 end
    end
  end
  return c
end
-- card pick (psp_src.lua): the needs table is built once per pick() call
psp_in_pick = false
local _pick = pick
function pick(...)
  psp_in_pick, psp_needs, psp_needs_o = true, nil, nil
  local r = _pick(...)
  psp_in_pick, psp_needs, psp_needs_o = false, nil, nil
  return r
end

local function psp_set_view(w, h)
  if MCW == w and MCH == h then return end
  MCW, MCH = w, h
  psp_view(w, h)
  newsrf("playground", w, h)
end
function psp_full_view() psp_set_view(320, 180) end
function psp_board_view() psp_set_view(240, 136) end

-- hint boxes (item descriptions) are kept in view with the cursor when both fit: remember their size
local hint_w, hint_h = 0, 0
local _show_hint = show_hint
function show_hint(str, colors, pw, ...)
  local r = { _show_hint(str, colors, pw, ...) }
  -- same measure as show_hint: margins 4, text width pw-12
  pw = pw or 98
  local s = sbs(sbs(str, "|", "\n"), "%$", lang.degree_symbol)
  local ph, l, n = -100, 0, 0
  repeat
    l = n + 1
    n = find(s, "\n", l)
    ph = pprint(sub(s, l, n and (n - 1)), 0, ph, pw - 12, 0, 0)
  until not n
  hint_w, hint_h = pw + 3, 8 + (ph - 1 + 100) + 3
  return unpack(r)
end
local function span(a0, a1, view, size)   -- window start showing a0..a1 (else centred on a0..a1's middle)
  local lo, hi = a1 - view, a0
  local c = (a0 + a1) / 2 - view / 2
  if lo <= hi then c = mid(lo, c, hi) end
  return mid(0, c, size - view)
end

-- the analog nub (the game's right stick, unused in menus) also pans the view by hand until the cursor moves
local pan_x, pan_y, pan_tx, pan_ty = 0, 0, 0, 0
local man_mx, man_my
local function stick(a, b) return btnv(b) - btnv(a) end   -- unknown button names read 0
local function update_pan()
  if MCW ~= 320 then pan_x, pan_y, pan_tx, pan_ty, man_mx = 0, 0, 0, 0, nil return end
  local sx, sy = stick("rightStickX-", "rightStickX+"), stick("rightStickY-", "rightStickY+")
  if abs(sx) > .3 or abs(sy) > .3 then
    man_mx, man_my = mx, my
    pan_tx = mid(0, pan_tx + sx * 4, MCW - 240)
    pan_ty = mid(0, pan_ty + sy * 4, MCH - 136)
  elseif man_mx and (mx ~= man_mx or my ~= man_my) then
    man_mx = nil
  end
  if title and not title.dead and not codex then   -- title screen and its menus: fixed window (see below)
    pan_tx, pan_ty, man_mx = TITLE_PAN_X, 0, nil
  elseif not man_mx and mx and my and mx >= 0 and my >= 0 then
    local x0, x1, y0, y1 = mx - 12, mx + 12, my - 10, my + 10
    local hb = hint_box
    if hb and not hb.dead and hb.x then
      local hx0, hx1 = min(x0, hb.x), max(x1, hb.x + hint_w)
      local hy0, hy1 = min(y0, hb.y), max(y1, hb.y + hint_h)
      if hx1 - hx0 <= 240 then x0, x1 = hx0, hx1 end
      if hy1 - hy0 <= 136 then y0, y1 = hy0, hy1 end
    end
    pan_tx, pan_ty = span(x0, x1, 240, MCW), span(y0, y1, 136, MCH)
  end
  pan_x = pan_x + (pan_tx - pan_x) * .2
  pan_y = pan_y + (pan_ty - pan_y) * .2
  if abs(pan_tx - pan_x) < .5 then pan_x = pan_tx end
  if abs(pan_ty - pan_y) < .5 then pan_y = pan_ty end
  psp_pan(pan_x, pan_y)
end
local _draw_button = draw_button
-- PSP button icons (the ftl-psp way, drawn with primitives, pico font): L / R are shoulder tabs (outer top
-- corner cut), SELECT / START are pills. A Select chord is the SEL pill then the shoulder. Lit (5) while held.
local IC_FILL, IC_RIM = 1, 3
local function ic_pill(s, x, y, on)
  local w = txtwidth(s) + 3
  rectfill(x + 1, y, x + w - 2, y + 6, IC_RIM)
  rectfill(x, y + 1, x + w - 1, y + 5, IC_RIM)
  rectfill(x + 1, y + 1, x + w - 2, y + 5, IC_FILL)
  lprint(s, x + 2, y + 1, on and 5 or 4)
  return w
end
local function ic_shoulder(s, x, y, on)
  local l = s == "L"
  rectfill(x, y + 2, x + 8, y + 5, IC_RIM)                 -- 9x7 tab, 2 px cut on the outer top corner
  rectfill(l and x + 1 or x, y + 1, l and x + 8 or x + 7, y + 1, IC_RIM)
  rectfill(l and x + 2 or x, y, l and x + 8 or x + 6, y, IC_RIM)
  rectfill(x + 1, y + 6, x + 7, y + 6, IC_RIM)
  rectfill(x + 1, y + 2, x + 7, y + 5, IC_FILL)
  rectfill(l and x + 2 or x + 1, y + 1, l and x + 7 or x + 6, y + 1, IC_FILL)
  lprint(s, x + 3, y + 1, on and 5 or 4)
  return 9
end
-- icon sets per game button: {kind, text}; "info" is Select (the PS4 set shows a dithered touchpad), L1 / R1 are
-- Select+L / Select+R, the triggers are plain L / R (the glyphs say L2 / R2), L3 (danger display) is
-- Select+Square, Options is Start
local ICONS = {
  leftPage = { "p", "SEL", "s", "L" }, rightPage = { "p", "SEL", "s", "R" }, shoot = { "s", "R" }, unsafe = { "s", "L" },
  lstickb = { "p", "SEL" }, pause = { "p", "START" }, info = { "p", "SELECT" },
}
local function icons(ic, x, y, on, dry)
  local sav = font()
  font("pico")
  local w = 0
  for i = 1, #ic, 2 do
    if w > 0 then w = w + 1 end
    if ic[i] == "s" then w = w + (dry and 9 or ic_shoulder(ic[i + 1], x + w, y, on))
    else w = w + (dry and txtwidth(ic[i + 1]) + 3 or ic_pill(ic[i + 1], x + w, y, on)) end
  end
  font(sav)
  return w
end
-- centred icon prompt (card panels' free corner during level-up / Select to read cards)
function psp_hint(but, cx, y)
  local ic = ICONS[but]
  return icons(ic, cx - flr(icons(ic, 0, 0, false, true) / 2), y, btn(but))
end
local function label(sp, x, y, on)
  return icons({ "p", sp }, x, y, on)
end
local _draw_stick = draw_stick
-- the left stick is the D-pad on the PSP (the nub is the right stick)
function draw_stick(stick, x, y, ...)
  if stick == "leftStick" then return label("D-PAD", x, y + 2) end
  return _draw_stick(stick, x, y, ...)
end
function draw_button(but, x, y, ...)
  if but == "rightPage" and ingame and not (leveling or info or menu or codex) and is_basic_mode() then
    local dx = flr((icons(ICONS.rightPage, 0, 0, false, true) - 9) / 2)  -- the soul menu: tap L (plat_psp.c)
    return icons(ICONS.unsafe, x + dx, y, ctrl_mode == "select_soul")
  end
  local ic = ICONS[but]
  if not ic then return _draw_button(but, x, y, ...) end
  local w = icons(ic, x, y, but ~= "info" and btn(but))
  if but == "lstickb" then w = w + 1 + _draw_button("special", x + w + 1, y, ...) end
  if but == "info" then return 8 end
  return w
end

-- D-pad snap between buttons (track_but_ctrl patch), the ftl-psp way. Each entry: b (button, w/h), x,y (centre).
-- 1) buttons entirely on the pressed side that overlap the current one across the direction: smallest edge gap,
--    ties to the closest centre across; 2) otherwise the nearest centre in a cone around the direction.
function psp_snap(buts, sel, dx, dy)
  local fw, fh = sel.b.w or 0, sel.b.h or 0
  local fx, fy = sel.x - fw / 2, sel.y - fh / 2
  local eps = 1.5
  local best, bs
  for b in all(buts) do
    if b ~= sel then
      local w, h = b.b.w or 0, b.b.h or 0
      local x, y = b.x - w / 2, b.y - h / 2
      local gap, ov
      if dx ~= 0 then
        gap = dx > 0 and x - (fx + fw) or fx - (x + w)
        ov = y < fy + fh - eps and y + h > fy + eps
      else
        gap = dy > 0 and y - (fy + fh) or fy - (y + h)
        ov = x < fx + fw - eps and x + w > fx + eps
      end
      if gap >= -eps and ov then
        local sc = (gap + .01 * (dx ~= 0 and abs(b.y - sel.y) or abs(b.x - sel.x))) / (b.b.track_boost or 1)
        if not best or sc < bs then best, bs = b, sc end
      end
    end
  end
  if best then return best end
  for b in all(buts) do
    if b ~= sel then
      local vx, vy = b.x - sel.x, b.y - sel.y
      local along, perp = vx * dx + vy * dy, abs(vx * dy - vy * dx)
      if along > 1 and perp <= along * 1.8 then
        local sc = (along + 2 * perp) / (b.b.track_boost or 1)
        if not best or sc < bs then best, bs = b, sc end
      end
    end
  end
  return best
end

-- board move cursor (move_ctrl patches, psp_src.lua). psp_far_moves: a move square beyond the 8 around the hero.
function psp_far_moves(moves, hsq)
  if not hsq then return false end
  for sq in all(moves) do
    if abs(sq.px - hsq.px) > 1 or abs(sq.py - hsq.py) > 1 then return true end
  end
  return false
end

-- The game's own walk (nearest square on the pressed side) left some squares out of reach. Here up/down go to
-- the nearest row of moves above/below (closest square across in it), left/right to the next square in the same
-- row, and only when the row has none that way to the nearest square on that side. Rows are visited in order and
-- each row is walked end to end, so every square can be reached.
function psp_move_nav(moves, cur, dx, dy)
  local best, bs, bp
  if dx ~= 0 then
    for sq in all(moves) do
      local d = (sq.x - cur.x) * dx
      if sq.y == cur.y and d > 0 and (not best or d < bs) then best, bs = sq, d end
    end
    if best then return best end
    for sq in all(moves) do
      local d, p = (sq.x - cur.x) * dx, abs(sq.y - cur.y)
      if d > 0 and (not best or d + p < bs or (d + p == bs and p < bp)) then best, bs, bp = sq, d + p, p end
    end
  elseif dy ~= 0 then
    for sq in all(moves) do
      local d, p = (sq.y - cur.y) * dy, abs(sq.x - cur.x)
      if d > 0 and (not best or d < bs or (d == bs and p < bp)) then best, bs, bp = sq, d, p end
    end
  end
  return best
end

-- per-frame inputs for the mk_but patch (psp_src.lua): cursor still and no click -> idle buttons skip frames
psp_fc, psp_force_aim, psp_still = 0, false, false
local lmx, lmy, lcm
local function but_frame()
  psp_fc = psp_fc + 1
  psp_force_aim = btn("force_aim")
  psp_still = mx == lmx and my == lmy and ctrl_mode == lcm and not (mcl or mcr or mlb)
  lmx, lmy, lcm = mx, my, ctrl_mode
  psp_smx, psp_smy = mx, my   -- the mk_but patch also checks the cursor has not moved yet this frame
end
local _mk_but = mk_but
local but_k = 0
function mk_but(...)
  local e = _mk_but(...)
  but_k = (but_k + 1) % 4
  if e then e.psp_k = but_k end
  return e
end
local _psp_update = _update
-- a tap of L opens / closes the soul menu (plat_psp.c) when the game's R1-hold would open it
local function soulkey_ok()
  if not ingame or leveling or info or menu or codex or any_card_menu or not hero then return false end
  if mode and mode.track_but then return false end
  local c = ctrl_mode
  if c == "select_soul" then return true end
  return (c == "move" or c == "aim" or c == "move_soul") and souls ~= nil and #souls > 0
end
function _update(...)
  update_pan()
  but_frame()
  psp_soulkey(soulkey_ok())
  return _psp_update(...)
end

local function full_view(f)
  return function(...)
    psp_full_view()
    return f(...)
  end
end
init_menu, init_credits = full_view(init_menu), full_view(init_credits)
-- codex tabs (psp_src.lua): the PSP prompts (SEL pill + shoulder, 25 px) are wider than the PC glyph the 95 px tab
-- was drawn around, and "ACHIEVEMENTS: 00%" plus its prompt ran past the tab onto the fireplace picture. Each tab
-- is sized to its prompt + label (at least the original 95 px; the box sprite's middle is plain, so it is drawn as
-- its left part plus as much of its right part as the width needs) and its hover box follows.
function psp_codex_tab(e, x, y, bg, s, but)
  local iw, tw = icons(ICONS[but], 0, 0, false, true), txtwidth(s)
  local w = mid(95, iw + tw + 14, 140)
  e.w = w
  if bg then
    sspr(0, 171, 50, 13, x, y)
    sspr(145 - w, 171, w - 50, 13, x + 50, y)
  end
  local l = but == "leftPage"
  local ix = l and x + 4 or x + w - 4 - iw
  local tx0, tx1 = l and ix + iw + 3 or x + 4, l and x + w - 4 or ix - 3
  lprint(s, flr((tx0 + tx1) / 2), y + 4, 4, 1)
  pal()
  draw_button(but, ix, y + 3)
end
local _init_codex = init_codex
function init_codex(...)   -- laid out for 240x136 (psp_src.lua)
  psp_board_view()
  return _init_codex(...)
end
init_achievements, init_intro = full_view(init_achievements), full_view(init_intro)
-- story vignettes: a 128x64 picture and a text column, laid out for 2x (psp_src.lua)
local _init_vig = init_vig
function init_vig(...)
  psp_board_view()
  return _init_vig(...)
end
if init_charnier then init_charnier = full_view(init_charnier) end

-- card pick reroll (psp_src.lua): a top-level D-pad stop over the reroll button. The level-up cursor puts the
-- virtual mouse 8 px into the stop, i.e. inside the 15 px button, so X clicks it (recycle). The stop follows the
-- panel while it slides in and goes when the button does (no rerolls left) or the pick ends (remove_buts).
function psp_reroll_nav(ch, e, b)
  local n = mke(0, 0, 0)
  n.lvlup_inspect, n.button = true, true
  n.w, n.h = 15, 15
  local function place()
    n.x, n.y = ch.x + e.x, ch.y + e.y
  end
  place()
  n.upd = function()
    if e.dead or b.dead or ch.dead then kl(n) return end
    place()
  end
end

-- ---------------------------------------------------------------- board position
-- init_game/new_level compute board_y=(MCH-h)/2+4 = 8; psp_src.lua drops the +4 so the board's bottom band shows

-- ---------------------------------------------------------------- card slots: rows of 4 at 1x
-- slot anchor in game px = PSP px / 2; a 24x32 card at 1x covers 12x16 game px
-- 10 slots: rows of 4, 4 and 2, each row centred in its 56-px column (the short last row too)
local function psp_slot_data(team, i)
  if i > 9 then return nil end
  local col, row = i % 4, flr(i / 4)
  local n = min(4, 10 - row * 4)                    -- short last row: black cards left, white cards right (outer
  return { x = (team == 0 and 4 or 188 + (4 - n) * 12) + col * 12, y = 4 + row * 16, team = team }  -- edges)
end

local function half_dr(f)
  return function(e, x, y, ...)
    psp_half(x, y)
    f(e, x, y, ...)
    psp_half()
  end
end
-- cards: native size only once they belong to a slot (e.sl); choice panels, show_card etc. stay at 2x
local function card_dr(f)
  return function(e, x, y, ...)
    if not e.sl then return f(e, x, y, ...) end
    psp_half(x, y)
    f(e, x, y, ...)
    psp_half()
  end
end

local _new_card = new_card
function new_card(...)
  local e = _new_card(...)
  if e and e.dr then e.dr = card_dr(e.dr) end
  return e
end

-- ---------------------------------------------------------------- HUD (inter.dr) regrouped
-- inter.dr draws: shells/shotgun at board.x/board.y, info+stats panel at board_x-27/board_y+32,
-- FLOOR (mode.draw_inter) at MCW/2,board_y-19 and the footer at MCW/2,board_y+134.
-- Draw it once per group, moving that group into place and every other group off screen.
-- lite: a pass that shows neither the shotgun group nor the stats (FLOOR, footer) skips drawing them off screen
-- (inter.dr's `if not mode.no_shotgun` blocks hold only draw calls)
local function hud_pass(f, bx, by, gx, gy, mcw, cx, cy, cw, ch, lite)
  local sbx, sby, sgx, sgy, smcw = board.x, board.y, board_x, board_y, MCW
  board.x, board.y, board_x, board_y, MCW = bx, by, gx, gy, mcw
  psp_norov = gx == OFF   -- the piece panel (rov) sits at board_x: off screen in this pass
  local nsg = mode.no_shotgun
  if lite then mode.no_shotgun = true end
  clip(cx, cy, cw, ch)
  f()
  clip()
  mode.no_shotgun = nsg
  psp_norov = nil
  board.x, board.y, board_x, board_y, MCW = sbx, sby, sgx, sgy, smcw
end

-- footer text: one centred line at (212,120) in the 56-px right column (184..240) when it fits; else word-wrapped
-- lines, bottom-aligned above the screen edge (widening over the board's edge if it would take over 3 lines)
local function wrap_words(s, w)
  local lines, cur = {}, nil
  local i = 1
  while i <= #s do
    local j = find(s, " ", i, true) or #s + 1
    local word = sub(s, i, j - 1)
    i = j + 1
    local try = cur and (cur .. " " .. word) or word
    if cur and txtwidth(try) > w then add(lines, cur) cur = word else cur = try end
  end
  if cur then add(lines, cur) end
  return lines
end
local footer_wrapped = false
function footer_lprint(s, x, y, c, align, ...)
  if align ~= 1 or type(s) ~= "string" or txtwidth(s) <= 54 then return _psp_lprint(s, x, y, c, align, ...) end
  footer_wrapped = true
  local cx, lines = 212, wrap_words(s, 54)
  if #lines > 3 then cx, lines = 201, wrap_words(s, 76) end
  local y0 = 135 - #lines * 7
  for i = 1, #lines do _psp_lprint(lines[i], cx, y0 + (i - 1) * 7, c, 1, ...) end
  return cx
end

-- ---------------------------------------------------------------- blade cue
-- The blade (cards with the blade stat: Ritual Dagger, Nightbane, Bushido...) kills an enemy on one of the 8
-- squares around the king when its life is at or under the blade value: move the board cursor onto that piece with
-- the D-pad and press X. It costs no shell. The game shows its sword icon only once the cursor is on the piece, so
-- nothing said a blade kill was there. On the PSP each blade target shows that icon, blinking, while the cursor is
-- elsewhere, and the right column under TURN prompts "D-PAD BLADE" (a target in reach) or "X BLADE" (cursor on it).
local BLADE_ICON = 15 * 16   -- mk_sq_but icon of the game's blade buttons (play(), BLADE)
local function blade_turn()
  return not MOUSE and playing and ctrl_mode == "move" and not btn("force_aim")
end
local _mk_sq_but = mk_sq_but
function mk_sq_but(sq, f, icon, ...)
  local e = _mk_sq_but(sq, f, icon, ...)
  if e and icon == BLADE_ICON then
    e.psp_blade = true
    local dr = e.dr
    e.dr = function(e, x, y, ...)
      dr(e, x, y, ...)
      if not e.ov and t % 40 < 26 and blade_turn() then spr(32 + BLADE_ICON, x, y) end
    end
  end
  return e
end
local function blade_prompt()
  if not (blade_turn() and hero and hero.sq) then return end
  local any = false
  for di = 0, 7 do
    local sq = dsq(hero.sq, di, 1)
    if sq and sq.pad_but and sq.pad_but.psp_blade then any = true break end
  end
  if not any then return end
  local on = rov_slash ~= nil
  local s = lang.blade or "Blade"
  local iw = on and 9 or icons({ "p", "D-PAD" }, 0, 0, false, true)
  local x = 212 - flr((iw + 2 + txtwidth(s)) / 2)
  if on then draw_button("validate", x, 126) else label("D-PAD", x, 128) end
  _psp_lprint(s, x + iw + 2, 128, on and 5 or 3)   -- FLOOR label colours: 3, red 5 once X will slash
end

-- get_disp_stats() during the stats passes: this pass's share of the list, from y 77 with 12-px rows
-- get_disp_stats() inside the HUD passes: computed once per frame (it is costly: every stat getter runs);
-- the stats passes get their share of the list from y 77 with 12-px rows, every other pass none
psp_gds = get_disp_stats
local NO_STATS = { part = 0 }
function get_disp_stats()
  local m = psp_stats
  if not m then return psp_gds() end
  if m.part == 0 then return {}, -500, 12 end
  local a, r = m.a, {}
  for i = (m.part == 2 and m.rows + 1 or 1), (m.part == 2 and #a or m.rows) do add(r, a[i]) end
  -- 5 rows from y 77 end at 137: the last value was cut by the screen's bottom edge; start 2 px higher then
  return r, m.rows >= 5 and 75 or 77, 12
end
-- The side panels (HUD) redraw at 30 fps (Roman OK'd it, 2026-12-11): every other drawn frame replays the
-- previous frame's recorded HUD draw calls (psp_hud_play, host.c) instead of running inter.dr's 5 passes
local function psp_inter(f)
  local hud = psp_inter_passes(f)
  if not psp_hud_play then return hud end
  return function(...)
    if psp_hud_play() then return end
    psp_hud_rec(true)
    hud(...)
    psp_hud_rec(false)
  end
end
function psp_inter_passes(f)
  return function(...)
    psp_stats = NO_STATS
    -- shells / shields / shotgun: left column, y 54..73
    hud_pass(f, 4, 76, OFF, OFF, 2000, 0, 52, 56, 24)
    -- info panel / stats: left column from y 76 (panel x = board_x-27). Shotgun stats: one column of up to 5
    -- (centred, or at the left when the special-ability icon takes the right half), else two columns
    local special = not rov and not mode.no_shotgun and stack and stack.special and stack.special ~= "none"
    local a = (rov or mode.no_shotgun) and {} or psp_gds()
    local n = #a
    -- with the special-ability icon in the right half: one column of up to 5, paging every 2.5 s when longer
    if special and n > 5 then
      local pages = ceil(n / 5)
      local pg = flr(t / 150) % pages
      local b = {}
      for i = pg * 5 + 1, min(n, pg * 5 + 5) do add(b, a[i]) end
      a, n = b, #b
    end
    local two = n > 5
    local rows = two and ceil(n / 2) or n
    psp_stats = { part = 1, rows = rows, a = a }
    if rov or not (two or special) then
      hud_pass(f, OFF, OFF, 43, 44, 2000, 0, 75, 56, 61)
    else
      hud_pass(f, OFF, OFF, 30, 44, 2000, 0, 75, 28, 61)
      if two then
        psp_stats.part = 2
        hud_pass(f, OFF, OFF, 57, 44, 2000, 28, 75, 28, 61)
      end
      if special then   -- draw_mode(): icon at (board_x-25, board_y+110), button below it
        local y = two and 77 + rows * 12 or 80
        psp_stats = NO_STATS
        hud_pass(f, OFF, OFF, 59, y - 110, 2000, 28, y - 1, 28, 137 - y)
      end
    end
    psp_stats = NO_STATS
    -- FLOOR: right column, y 106 (souls slots sit on the board's midline above it)
    hud_pass(f, OFF, OFF, OFF, 125, 424, 160, 104, 80, 10, true)
    -- footer (turn / messages): right column from y 116; long messages are wrapped to the column
    local lp = lprint
    lprint = footer_lprint
    footer_wrapped = false
    hud_pass(f, OFF, OFF, OFF, -14, 424, 160, 114, 80, 22, true)
    lprint = lp
    if not footer_wrapped then blade_prompt() end   -- under the one-line footer (TURN), y 126..135
    psp_stats = nil
  end
end

-- prerendered checkerboard (psp_src.lua): on only once its entity drew this frame
local _draw_game = draw_game
psp_sqg = true   -- square fast path off until draw_game has set the per-frame checks
function draw_game(...)
  psp_bc_on = false
  psp_sqg = DEV or SHOW_DIST or SHOW_PDIST or SHOW_DANGER
  psp_sqhl = not MOUSE and playing and ctrl_mode == "move"
  psp_sqdz = info or show_danger_zone or (mode and mode.always_show_danger) or VISION
  return _draw_game(...)
end

-- ---------------------------------------------------------------- hook init_game / new_level
local _init_game = init_game
function init_game(...)
  psp_board_view()
  local m = mode
  local own = m and not m.get_slot_data
  if own then m.get_slot_data = psp_slot_data end
  local r = { _init_game(...) }
  if own then m.get_slot_data = nil end
  for sl in all(card_slots or {}) do sl.dr = half_dr(sl.dr) end
  if inter and inter.dr then inter.dr = psp_inter(inter.dr) end
  return unpack(r)
end


-- right column under the white cards (y 53..103), all at 1x like the card slots: wands row at y 56 (Select+L hint
-- at its left; on desktop they sit above the board, off the 136-px screen here), "SOULS" + the L hint at y 66,
-- soul slots (12x16, up to 5) in one row at y 74. FLOOR stays at y 104.
PSP_WAND_Y, PSP_SOUL_Y = 56, 74
local function hint_w(ic) return icons(ic, 0, 0, false, true) end
function psp_soul_pos(i, n)
  local step = n >= 5 and 11 or 13
  local w = (n - 1) * step + 12
  return 212 - flr(w / 2) + i * step, PSP_SOUL_Y, 30
end
function psp_wand_pos(i, n)
  local hw = hint_w(ICONS.leftPage)
  local x0 = 212 - flr((hw + 2 + n * 9 - 1) / 2)
  return x0 + hw + 2 + (n - i) * 9, PSP_WAND_Y, 30
end
local function nop() return 0 end
-- the slot art at 1x; its "SOULS" label and button hint (drawn at 2x around it) are drawn here at full size,
-- the empty slot's absolution text too (centred on its 1x spot)
local _add_soul_slot = add_soul_slot
function add_soul_slot(...)
  local r = { _add_soul_slot(...) }
  local sl = souls and souls[#souls]
  if sl and sl.dr and not sl.psp_half then
    local d = sl.dr
    sl.dr = function(e, x, y, ...)
      local lp, db, pp = lprint, draw_button, pprint
      local deferred
      lprint, draw_button = nop, nop
      pprint = function(str, px, py, ...)
        deferred = { str, x + (px - x) / 2, y + (py - y) / 2, ... }
      end
      psp_half(x, y)
      d(e, x, y, ...)
      psp_half()
      lprint, draw_button, pprint = lp, db, pp
      if deferred then pp(unpack(deferred)) end
      if e == souls[1] then
        local hint = ingame and not (leveling or info) and is_basic_mode()
        local tw = txtwidth(lang.souls)
        local lx = 212 - flr((tw + (hint and 11 or 0)) / 2)
        lprint(lang.souls, lx, y - 8, 2)
        if hint then
          local hx = lx + tw + 2
          for p in all_pieces() do
            if not p.bad and p.ready and not p.smoke_king then hx = hx + cyc(0, 2) break end
          end
          icons(ICONS.unsafe, hx, y - 9, ctrl_mode == "select_soul")
        end
      end
    end
    sl.psp_half = true
  end
  return unpack(r)
end
local _add_scepter = add_scepter
function add_scepter(...)
  local r = { _add_scepter(...) }
  local e = scepters and scepters[#scepters]
  if e and e.dr and not e.psp_half then
    local d = e.dr
    e.dr = function(e, x, y, ...)
      local db = draw_button
      draw_button = nop
      psp_half(x, y)
      d(e, x, y, ...)
      psp_half()
      draw_button = db
      if e == scepters[#scepters] and ingame and not (menu or leveling or info) and is_basic_mode() then
        icons(ICONS.leftPage, x - hint_w(ICONS.leftPage) - 2, y, btn("leftPage"))
      end
    end
    e.psp_half = true
  end
  return unpack(r)
end

-- barrels row (inter.dr, psp_src.lua): when barrels + shotgun + reload hint would pass the board's edge, the
-- barrels become one icon and "loaded/max"; returns the width the shotgun then sits after
function psp_chamber_row(chmax, rch)
  if chmax * 4 + 24 + 10 <= 52 then return nil end
  local x, y = board.x, board.y - 19
  local sav = font()
  font("pico")
  local s = rch .. "/" .. chmax
  sspr(rch > 0 and 4 or 0, 56, 3, 7, x, y)
  lprint(s, x + 4, y + 1, 4)
  local w = 4 + txtwidth(s) + 1
  font(sav)
  return w
end
-- shells / folly shields / grenades row (inter.dr, psp_src.lua): when it would run past the 52 px before the
-- board, groups turn into one icon and a count, step by step until it fits: shells "17/23", grenades "3/4",
-- grenades "3", shields "2", shells "17"
local AMMO_STEPS = { { 1, 1 }, { 3, 1 }, { 3, 2 }, { 2, 2 }, { 1, 2 } }
function psp_ammo_row()
  local bx, y = board.x, board.y - 10
  local amax, gmax = stack.ammo_max, stack.grenades_max
  local smax = SET.shields
  if mode.id == "tutorial" then smax = 2 end
  if mode.infinite_shield then smax = 1 end
  -- widths: shells + 1 + shields [+ 1 + grenades]
  local full = { amax * 4 - 1, smax * 6, gmax * 6 }
  local function total(w) return w[1] + 1 + w[2] + (gmax > 0 and 1 + w[3] or 0) end
  if total(full) <= 52 then return false end
  local ram = ammo - wait_ammo
  if mode.highlight_ammo and t % 60 < 30 then ram = 0 end
  local rsh = shields
  if inter.c_shield_lost and t % 6 < 3 then rsh = rsh + 1 end
  if mode.highlight_shields and t % 60 < 30 then rsh = 0 end
  local sav = font()
  font("pico")
  local cur, max_, icon = { ram, rsh, grenades }, { amax, smax, gmax }, { 3, 6, 6 }
  local lvl, w = { 0, 0, 0 }, { full[1], full[2], full[3] }
  local txt = {}
  for _, st in ipairs(AMMO_STEPS) do
    if total(w) <= 52 then break end
    local k, l = st[1], st[2]
    if not (k == 2 and mode.infinite_shield) and not (k == 3 and gmax == 0) then
      local s = l == 1 and (cur[k] .. "/" .. max_[k]) or (cur[k] .. "")
      local cw = icon[k] + 1 + txtwidth(s)
      if cw < w[k] then w[k], lvl[k], txt[k] = cw, l, s end
    end
  end
  local x = bx
  -- shells
  if lvl[1] > 0 then
    sspr(ram > 0 and 4 or 0, 56, 3, 7, x, y)
    lprint(txt[1], x + 4, y + 1, 4)
  else
    for i = 0, amax - 1 do sspr(i < ram and 4 or 0, 56, 3, 7, x + i * 4, y) end
  end
  x = x + w[1] + 1
  -- shields
  if mode.infinite_shield then
    pal(5, 3)
    sspr(32 + ((inter.c_shield_lost and t % 6 < 3) and 6 or 0), 64, 6, 7, x, y)
    pal_rst()
  elseif lvl[2] > 0 then
    sspr(rsh > 0 and 32 or 38, 64, 6, 7, x, y)
    lprint(txt[2], x + 7, y + 1, 4)
  else
    for i = 0, smax - 1 do sspr(i < rsh and 32 or 38, 64, 6, 7, x + i * 6, y) end
  end
  -- grenades
  if gmax > 0 then
    x = x + w[2] + 1
    if lvl[3] > 0 then
      sspr(grenades > 0 and 44 or 50, 64, 6, 7, x, y)
      lprint(txt[3], x + 7, y + 1, 4)
    else
      for i = 0, gmax - 1 do sspr(i < grenades and 44 or 50, 64, 6, 7, x + i * 6, y) end
    end
  end
  font(sav)
  return true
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
    psp_fast_palrst(pal_rst, npal, npalt, nsfillp)   -- dre() skips the call when it would do just this
  end
end
-- sfillp_rst() (six sfillp calls, after each piece's draw) and shpr() (piece shadows: a sget, pget, bright and pset
-- per pixel of the mask, ~30 pixels a piece) in one native call each, while the engine functions they call are
-- the engine's; shpr runs the Lua while the HUD is being recorded (psp_shpr returns false)
do
  local _sfillp_rst, _shpr, nsfillp, nsget, npget, npset, nbright = sfillp_rst, shpr, sfillp, sget, pget, pset, bright
  if psp_sfillp_rst and _sfillp_rst then
    function sfillp_rst()
      if sfillp == nsfillp then return psp_sfillp_rst() end
      return _sfillp_rst()
    end
  end
  if psp_shpr and _shpr then
    function shpr(px, py, pw, ph, x, y, inc)
      if sget == nsget and pget == npget and pset == npset and bright == nbright and psp_shpr(px, py, pw, ph, x, y, inc) then return end
      return _shpr(px, py, pw, ph, x, y, inc)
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

-- ---------------------------------------------------------------- title screen
-- The title keeps its art at 2x; the window shows x 20..260 (the king and the castle), the logo moves 57 px left
-- to sit in the window's right part, and the main menu becomes a 3x2 grid of buttons under the logo
TITLE_PAN_X = 20
local _init_menu_title = init_menu
function init_menu(...)
  local r = { _init_menu_title(...) }
  if title then title.x = -57 end
  return unpack(r)
end
-- rank select: the last two elements (Start, Back buttons) side by side; returns the stacked height and the gap.
-- The column (ranks 48 + weapons 64 + buttons 12, 6-px gaps) was 136 px: the selected panel's border sat above the
-- screen. Gaps shrink to 4 px. The speedrun best-time line (first element, 8 px, SET.speedrun) no longer stacks on
-- top (it pushed Start / Back off the bottom): it sits at the window's top left on a panel-coloured box.
function psp_rank_layout(el, ec)
  local n = #el
  local st, bk = el[n - 1], el[n]
  if st and bk then
    st.x, bk.x = st.x - 34, bk.x + 34
    bk.psp_side = true
  end
  local bt = el[1]
  if bt and not bt.isRankPan and not bt.psp_side and bt.ph == 8 and bt ~= st then
    bt.psp_free, bt.x = 12, TITLE_PAN_X + 4
    local d = bt.dr
    bt.dr = function(e, x, y, ...)
      local tm = mode.get_best_time and mode.get_best_time() or 0
      if tm ~= 0 then rectfill(x, y - 3, x + 63, y + 14, 1) end
      return d(e, x, y, ...)
    end
  end
  ec = min(ec, 4)
  local th = 0
  for e in all(el) do if not (e.psp_side or e.psp_free) then th = th + e.ph + ec end end
  return th - ec, ec
end

-- other title menus (play, options...): column at the window's right, description box at its left
local sub_menu
local _mk_hint_but = mk_hint_but
function mk_hint_but(x, y, w, h, str, a, b, c, d)
  if sub_menu and type(d) == "table" and d.center_y then
    d.x, d.y = 24, 92
  end
  return _mk_hint_but(x, y, w, h, str, a, b, c, d)
end
local main_menu_i
local _mk_menu_but = mk_menu_but
function mk_menu_but(id, x, y, w, h, ...)
  if main_menu_i then
    local i = main_menu_i
    main_menu_i = i + 1
    local col, row = i % 3, flr(i / 3)
    local n_row = min(3, main_menu_n - row * 3)
    x = 117 + col * 48 + (3 - n_row) * 24
    y = 106 + row * 13
    w = 45
  end
  if sub_menu then x = x - 24 end
  return _mk_menu_but(id, x, y, w, h, ...)
end

-- ---------------------------------------------------------------- options
-- window/shader options mean nothing on the PSP (fixed 480x272 output, no CRT shader, no HD text overlay)
local PSP_HIDDEN_OPTS = { fullscren = true, crt = true, ["HD text"] = true, rumble = true }
local _open_menu = open_menu
function open_menu(a, ...)
  if a then
    local r = {}
    for id in all(a) do if not PSP_HIDDEN_OPTS[id] then add(r, id) end end
    a = r
  end
  if not a and not ingame then   -- main menu: grid under the logo (mk_menu_but above)
    main_menu_i, main_menu_n = 0, CONSOLE and 4 or 5
    local r = { _open_menu(a, ...) }
    main_menu_i = nil
    psp_grid_menu = menu
    return unpack(r)
  end
  if not ingame and MCW == 320 and title and not title.dead then   -- title submenus: centred in the window
    sub_menu, MCH = true, 136
    local r = { _open_menu(a, ...) }
    sub_menu, MCH = nil, 180
    return unpack(r)
  end
  return _open_menu(a, ...)
end

-- ---------------------------------------------------------------- languages
-- languages whose TTF font was left out of the PSP data (CJK fonts are opt-in: tools/package_psp.py --cjk)
-- are hidden from the language option; a saved choice of one of them falls back to English
local LANG_FONT = { japanese = "Galmuri11", korean = "Galmuri11", simplified_chinese = "indienovaBC",
                    traditional_chinese = "indienovaBC", polish = "LanaPixel", russian = "LanaPixel",
                    ukrainian = "LanaPixel", vietnamese = "Determination" }
local psp_no_lang = {}
for l, f in pairs(LANG_FONT) do
  if not psp_has_file("assets/fonts/" .. f .. ".ttf") then psp_no_lang[l] = true end
end
if LANGUAGES then
  for l in all({ unpack(LANGUAGES) }) do if psp_no_lang[l] then del(LANGUAGES, l) end end
  for o in all(OPTIONS or {}) do if o.id == "lang" then o.opt = #LANGUAGES end end
end
local _load_lang = load_lang
function load_lang(s, ...)
  if psp_no_lang[s] then
    s = "english"
    if SET then SET.lang = s end
  end
  return _load_lang(s, ...)
end

-- ---------------------------------------------------------------- --trace breadcrumbs (crash hunting on hardware)
if psp_trace then
  for _, n in pairs({"init_menu", "init_codex", "init_game", "init_credits", "init_achievements", "fade_to", "open_menu",
                     "show_title", "remove_last_pan", "remove_buts"}) do
    local f = _G[n]
    if type(f) == "function" then
      _G[n] = function(...)
        psp_trace(n)
        local r = { f(...) }
        psp_trace(n .. " done")
        return unpack(r)
      end
    end
  end
end
