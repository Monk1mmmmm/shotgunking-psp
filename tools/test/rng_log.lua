-- Logs every rnd/irnd/srand call (game clock, argument, result, caller) to rng.log in the working folder.
-- Port test tool for tools/test/float_check.sh, not shipped.
local debug = ...
local L = debug.getregistry()._LOADED
local io, string = L.io, L.string
local f = io.open("rng.log", "w")
local _t = t
local function w(kind, a, r)
  local i = debug.getinfo(3, "Sl")
  f:write(string.format("%.3f %s %s -> %s @%s:%d\n", _t(), kind, type(a)=="number" and string.format("%.4f",a) or (type(a)=="table" and ("#"..#a) or type(a)), type(r)=="number" and string.format("%.4f",r) or (type(r)=="table" and L.string.format("tbl:%s", tostring and "" or "")..(r.id or r.type or r.name or ((r.x or "?")..","..(r.y or "?"))) or type(r)), i and i.short_src or "?", i and i.currentline or 0))
end
local _rnd, _irnd, _srand = rnd, irnd, srand
rnd = function(a, ...) local r = _rnd(a, ...) w("rnd", a, r) return r end
irnd = function(a, ...) local r = _irnd(a, ...) w("irnd", a, r) return r end
srand = function(a, ...) w("srand", a, nil) return _srand(a, ...) end
