-- float/double check: reseed the shared RNG when each floor starts, so the intro's frame-timing
-- differences (float vs double) don't carry into the board through the RNG stream
local _nl = new_level
new_level = function(...) srand(4242) return _nl(...) end
