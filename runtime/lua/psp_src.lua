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

  -- ---------------------------------------------------------------- layout (kept under SUGAR_NOFAST)
  -- story vignettes at 2x (240x136): picture and text moved up so 6-7 text lines fit under the 64-px picture
  { file = "code/menu.lua", layout = true,
    old = '\t\tlocal y=16\n\t\trectfill(x,y,x+vw-1,y+vh-1,5)',
    new = '\t\tlocal y=PSP and 6 or 16\n\t\trectfill(x,y,x+vw-1,y+vh-1,5)' },
  { file = "code/menu.lua", layout = true,
    old = 'local cy=96--e.t/10', new = 'local cy=PSP and 76 or 96' },
  -- info mode: card hint buttons match the 1x cards in their slots (12x16 game px); frame drawn at 1x
  { file = "code.lua", layout = true,
    old = 'local c=mk_hint_but(sl.x,sl.y,24,32,desc,{4,3})',
    new = 'local c=mk_hint_but(sl.x,sl.y,PSP and 12 or 24,PSP and 16 or 32,desc,{4,3})' },
  { file = "code.lua", layout = true,
    old = '\n\t\t\t\trect(x, y - 1, x + 22, y + 29, 5)\n',
    new = '\n\t\t\t\tif PSP then psp_half(x, y) end rect(x, y - 1, x + 22, y + 29, 5) if PSP then psp_half() end\n' },
  -- ... and the virtual mouse lands inside them
  { file = "code/gamepad.lua", layout = true,
    old = '\t\tif mMenu.x < 149 then\n\t\t\tmx = mx + 21',
    new = '\t\tif mMenu.x < 149 then\n\t\t\tmx = mx + (PSP and 10 or 21)' },
  -- title screen: one 240x136 window (x 20..260) holds the king, the logo (moved left, psp.lua) and the menu;
  -- "press start" sits under the logo, version text moves into the window, the Discord link goes away
  { file = "code/menu.lua", layout = true,
    old = '\t\t\trectfill(244-w/2-3,116-2,244+w/2+3,116+6,1)\n\t\t\tlprint(txt,244-w/2,116,5)',
    new = '\t\t\tlocal cx, cy = PSP and 187 or 244, PSP and 112 or 116\n'
       .. '\t\t\trectfill(cx-w/2-3,cy-2,cx+w/2+3,cy+6,1)\n\t\t\tlprint(txt,cx-w/2,cy,5)' },
  { file = "code/menu.lua", layout = true,
    old = 'lprint(s,1,1,2)', new = 'lprint(s,PSP and 22 or 1,PSP and 2 or 1,2)' },
  { file = "code/menu.lua", layout = true,
    old = 'local discord=mk_but(1, 9,', new = 'local discord=mk_but(PSP and -999 or 1, 9,' },
  -- title menu grid (3 per row): left/right step one item, up/down a row
  { file = "code/gamepad.lua", layout = true,
    old = '\t\tif ingameover then\n',
    new = '\t\tlocal psp_grid = PSP and psp_grid_menu and menu == psp_grid_menu\n\t\tif ingameover or psp_grid then\n' },
  { file = "code/gamepad.lua", layout = true,
    old = 'if btnrp("leftStickY+") then selectedOption = selectedOption + 1\n\t\telseif btnrp("leftStickY-") then selectedOption = selectedOption - 1 end',
    new = 'if btnrp("leftStickY+") then selectedOption = selectedOption + (psp_grid and 3 or 1)\n'
       .. '\t\telseif btnrp("leftStickY-") then selectedOption = selectedOption - (psp_grid and 3 or 1) end' },
}
