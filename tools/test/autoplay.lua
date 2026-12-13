-- Autoplay for profiling and leak checks (port test tool, not shipped): every 45 frames on the player's turn it
-- aims at a random enemy and shoots (2 in 3), else takes a random highlighted move; it picks random level-up cards
-- and answers "try again?" with yes. Deterministic with --fixedseed.
--   desktop: build/pc/sugar_headless --psp --pad --fixedseed --patch tools/test/start_lvl5.lua \
--              --patch tools/test/autoplay.lua --press "300:a:4,420:a:4,...,1860:a:4" --frames 40000 --memlog 5000
--   PPSSPP:  copy both files next to EBOOT.PBP; args.txt: --fixedseed --frameskip 0 --virtclock
--              --patch start_lvl5.lua --patch autoplay.lua --press 300:a:4,420:a:4,...
local debug = ...
local seed = 12345
local function r(n) seed = (seed * 1103515245 + 12345) % 2147483648 return flr(seed / 65536) % n end
local _sc = shoot_ctrl
local shootf
shoot_ctrl = function(f) shootf = f return _sc(f) end
local _u = _update
local fc = 0
BOT_TURNS = 0
_update = function(...)
  _u(...)
  fc = fc + 1
  if fc % 45 ~= 0 or pause then return end
  if ingameover and menu and menu[2] and menu[2].but and not BOT_GO then BOT_GO=true BOT_GAMES=(BOT_GAMES or 0)+1 menu[2].but.left_clic() return end
  if not ingameover then BOT_GO=nil end
  if playing and hero and not hero.dead then
    local moves = {}
    for e in all(ents) do if e.issq and e.left_clic then add(moves, e) end end
    if shootf and chamber and chamber > 0 and bads and #bads > 0 and r(3) > 0 then
      local b = bads[r(#bads) + 1]
      if b and b.x then hero.an = atan2(b.x - hero.x, b.y - hero.y) end
      local pl = playing
      shootf()
      if not playing and pl then BOT_TURNS = BOT_TURNS + 1 return end
    end
    if #moves > 0 then BOT_TURNS = BOT_TURNS + 1 moves[r(#moves) + 1].left_clic() end
  elseif leveling or selecting then
    local bs = {}
    for e in all(ents) do if e.button and e.left_clic and not e.issq then add(bs, e) end end
    if #bs > 0 then bs[r(#bs) + 1].left_clic() end
  end
end
