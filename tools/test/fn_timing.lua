-- Per-function update timing (port test tool, not shipped): wraps the named globals with psp_us() and prints, for
-- each update over 40 ms, the inclusive time of each one over 1 ms. Wrapping adds ~20 us per call (PSP).
local debug = ...
local R = debug.getregistry()._LOADED
local fmt = R.string.format
local function pr(x) R.io.stderr:write(x, "\n") end
local names = {"score_grid", "psp_sg_pieces", "psp_sg_begin", "psp_sg_end", "get_hero_sq", "pside", "get_hero_trg", "get_piece_next_action", "mk_grid", "choose_piece_move", "trace_heros_dists", "init_safe_mode", "play", "psp_ksort", "custom_sort", "mk_sq_but", "new_turn", "opp_turn", "get_range", "get_zone_targets", "init_cards_hint", "remove_buts", "check_fatality", "get_square_danger", "hdist"}
local acc, depth = {}, {}
for i = 1, #names do
  local n = names[i]
  local f = _ENV[n]
  if f then
    acc[n] = 0 depth[n] = 0
    _ENV[n] = function(...)
      depth[n] = depth[n] + 1
      local t0 = psp_us()
      local a, b, c, d = f(...)
      depth[n] = depth[n] - 1
      if depth[n] == 0 then acc[n] = acc[n] + (psp_us() - t0) end
      return a, b, c, d
    end
  end
end
local _u = _update
local fr = 0
_update = function(...)
  for i = 1, #names do if acc[names[i]] then acc[names[i]] = 0 end end
  local t0 = psp_us()
  _u(...)
  local dt = psp_us() - t0
  fr = fr + 1
  if dt > 40000 then
    local s = fmt("[tim] f%d update %.0f ms:", fr, dt / 1000)
    for i = 1, #names do local v = acc[names[i]] if v and v > 1000 then s = s .. fmt(" %s %.0f", names[i], v / 1000) end end
    pr(s)
  end
end
