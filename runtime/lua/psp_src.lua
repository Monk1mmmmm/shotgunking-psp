-- PSP source patches (port code): plain-text replacements applied to game files as they load (host.c
-- apply_src_patches). Only hot spots that a wrapper in psp.lua cannot reach. Each `old` must match exactly once;
-- a missing anchor is reported as "[srcpatch] ... skipped" and the game runs unpatched there.
return {
  -- upe(): the "c_*" counter pass walked every field of every entity with a sub() call per field
  -- (~5000 calls/frame on the board). psp_counters does the same walk natively.
  { file = "code.lua",
    old = 'for v,n in pairs(e) do\tif sub(v,1,2)=="c_" then\n\t\tn=n+(e.rev_c and 1 or -1)\n\t\te[v]= n>0 and n or nil\n\n\tend end',
    new = 'psp_counters(e, e.rev_c)' },
  -- lang.lua: the "key:N:text" pattern on every language-file line (backtracking .+ is slow on the PSP)
  { file = "code/lang.lua",
    old = 'match(s, "(.+):(%d+):(.+)")',
    new = 'psp_match_kdp(s)', all = true },
}
