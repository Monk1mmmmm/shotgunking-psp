-- PSP source patches (port code): plain-text replacements applied to game files as they load (host.c
-- apply_src_patches). Only hot spots that a wrapper in psp.lua cannot reach. Each `old` must match exactly once;
-- a missing anchor is reported as "[srcpatch] ... skipped" and the game runs unpatched there.
return {
  -- upe(): the "c_*" counter pass walked every field of every entity with a sub() call per field
  -- (~5000 calls/frame on the board). psp_counters does the same walk natively.
  { file = "code.lua",
    old = 'for v,n in pairs(e) do\tif sub(v,1,2)=="c_" then\n\t\tn=n+(e.rev_c and 1 or -1)\n\t\te[v]= n>0 and n or nil\n\n\tend end',
    new = 'psp_counters(e, e.rev_c)' },
  -- mk_but upd (~70 buttons on the board, every frame): force_aim read once per frame (psp.lua), and while the
  -- cursor is still, a button the cursor is not over re-checks its hover box every 4th frame only
  { file = "code.lua",
    old = '\t\tif btn"force_aim" then return end\n\t\tif cancel_but then return end\n',
    new = '\t\tif psp_force_aim then return end\n\t\tif cancel_but then return end\n'
       .. '\t\tif psp_still and not inside and mx==psp_smx and my==psp_smy and (psp_fc + (e.psp_k or 0)) % 4 ~= 0 then return end\n' },
  -- boot: the 3.5 s publisher intro can be skipped with X, O or Start after its first half second
  { file = "../../punkcake/punkcake_intro.lua", layout = true,
    old = '  while t() < startt + 3.5 do\n',
    new = '  while t() < startt + 3.5 and not (PSP and t() > startt + .5 and (btn"c:a" or btn"c:b" or btn"c:start")) do\n' },
  -- boot: the publisher logo plays first thing in _init (once the palette is up) instead of after ~1.5 s of
  -- sound, picture, font, language and save loading; the loading animation then covers that load
  { file = "code.lua", layout = true,
    old = '\tpalette("assets/gfx/gfx.png")\n\tlogs={}\n',
    new = '\tpalette("assets/gfx/gfx.png")\n\tlogs={}\n\tif PSP and not DEV then newwin("Shotgun King", MCW, MCH, MSC, "fullscreen", "scale") winspec("screen", MCW*2, MCH*2) punkcake_intro() winspec("screen", MCW, MCH) psp_loading() end\n' },
  { file = "code.lua", layout = true,
    old = '\t\twinspec("screen", MCW*2, MCH*2)\n\t\tpunkcake_intro()\n',
    new = '\t\tif not PSP then winspec("screen", MCW*2, MCH*2) punkcake_intro() end\n' },
  { file = "code.lua", layout = true,   -- the window already exists (made for the early logo)
    old = '\t\tnewwin("Shotgun King", MCW, MCH, MSC, wmode, "scale", shader)\n',
    new = '\t\tif not (PSP and not DEV) then newwin("Shotgun King", MCW, MCH, MSC, wmode, "scale", shader) end\n' },
  -- board squares (64 draws per frame, ~4 ms): a plain square (no glyph, hole, highlight, danger mark or
  -- sinking animation) is just its tile; draw that and skip the rest of the checks. dre() resets the palette after.
  -- The checks on globals are made once per drawn frame (psp.lua draw_game: psp_sqg / psp_sqhl / psp_sqdz).
  { file = "code.lua",
    old = '\t\tsq.dr=function(sq,x,y)\n\n\t\t\tlocal icl=3-sq.cl\n',
    new = '\t\tsq.dr=function(sq,x,y)\n'
       .. '\t\t\tif not (psp_sqg or sq.c_deep or sq.penta or sq.waypoint or sq.flagstone or sq.hole or sq.c_was_hole or sq.show or sq.c_show '
       .. 'or sq.selectable or (psp_sqhl and sq.highlight) or (psp_sqdz and sq.danger[1])) then '
       .. 'if not psp_bc_on then spr(sq.moat and 28+sq.cl or 30+sq.cl,x,y,1,1+3/16) end return end\n'
       .. '\n\t\t\tlocal icl=3-sq.cl\n' },
  -- draw_game y-sort: 15 del()+add() on the ~200-entity list each drawn frame (~1.4 ms) -> one native pass
  { file = "code.lua",
    old = '\tfor e in all(a) do del(ents,e) add(ents,e) end\n',
    new = '\tpsp_zmove(ents,a)\n' },
  -- board shade pass: a Lua call to exe() for each of ~200 entities, almost all without a shade (~1 ms)
  { file = "code.lua",
    old = '\t\tfor e in all(ents) do exe(e.drs) end\n',
    new = '\t\tfor e in all(ents) do local f=e.drs if f then f() end end\n' },
  -- prerendered checkerboard: an entity drawn just before the squares copies the board's tiles in one go
  -- (api_port.c psp_board_cache); squares then skip their own tile (a plain square draws nothing). One per board:
  -- the previous floor's is killed (it outlived its board: floor N drew the board N times)
  { file = "code.lua",
    old = '\t-- SQUARES\t\n\tlocal tempo=60\n\tsquares={}\t\n',
    new = '\t-- SQUARES\t\n\tlocal tempo=60\n\tsquares={}\t\n'
       .. '\tif PSP and psp_board_cache then if psp_bc_ent then kl(psp_bc_ent) end local bc=mke() psp_bc_ent=bc bc.dp=DP_BOARD bc.dr=function() if bc~=psp_bc_ent then return end psp_bc_on=psp_board_cache(squares) psp_sq_hide(squares,psp_bc_on) end end\n' },
  { file = "code.lua",   -- with the copy on, a square's own tile stops at 16 rows (the next square covers the rest)
    old = '\t\t\tspr(fr,x,y,1,1+3/16)\n',
    new = '\t\t\tspr(fr,x,y,1,(psp_bc_on and sq.py<ymax-1) and 1 or 1+3/16)\n' },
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
    old = 'lprint(s,1,1,2)',
    -- (hidden while the credits panel is open: its left edge cut through this line)
    new = 'if not (PSP and psp_credits and not psp_credits.dead) then lprint(s,PSP and 22 or 1,PSP and 2 or 1,2) end' },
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
  -- rank select inside the title window (x 20..260, y 0..136): column at x 190, Start and Back side by side
  { file = "code/menu.lua", layout = true,
    old = '\tlocal bx=240\n', new = '\tlocal bx=PSP and 186 or 240\n' },
  { file = "code/menu.lua", layout = true,
    old = '\tlocal y=(MCH-th)/2\n\tlocal wt=0\n\tfor e in all(elements) do\n\t\te.y=y+MCH\n',
    new = '\tif PSP then th, ec = psp_rank_layout(elements, ec) end\n'
       .. '\tlocal y=((PSP and 136 or MCH)-th)/2\n\tlocal wt=0\n\tfor e in all(elements) do\n'
       .. '\t\tif e.psp_side then y=y-e.ph-ec end\n\t\tlocal psp_y0=y if e.psp_free then y=e.psp_free end\n\t\te.y=y+MCH\n' },
  -- ... the speedrun best time (psp_free) is placed on its own, outside the column (psp_rank_layout)
  { file = "code/menu.lua", layout = true,
    old = '\t\ty=y+e.ph+ec\n', new = '\t\tif PSP and e.psp_free then y=psp_y0 else y=y+e.ph+ec end\n' },
  -- speedrun chrono: the screen's bottom right corner is the right column's footer (wrapped messages, blade
  -- prompt), which it covered. On the PSP it sits centred in the column's free band between souls and FLOOR (y 93).
  { file = "code.lua", layout = true,
    old = 'local x,y=MCW-cw-1,MCH-ch-1', new = 'local x,y=MCW-cw-1,MCH-ch-1 if PSP then x,y=212-flr(cw/2),93 end' },
  -- board 4 px higher than the desktop's (MCH-h)/2+4 so the whole board and its bottom band fit 136 px
  { file = "code.lua", layout = true, all = true,
    old = 'board_y=(MCH-ymax*SQ)/2+4--+8', new = 'board_y=(MCH-ymax*SQ)/2+(PSP and 0 or 4)--+8' },
  -- souls slots: one row of 1x slots in the right column (psp.lua psp_soul_pos) instead of one tall stack
  { file = "code.lua", layout = true, all = true,
    old = 'mvt(sl,sl.x,board.y+ymax*8+i*32-#souls*16,30)',
    new = 'if PSP then mvt(sl,psp_soul_pos(i,#souls)) else mvt(sl,sl.x,board.y+ymax*8+i*32-#souls*16,30) end' },
  -- credits: panel centred in the title window (x 20..260) instead of the 320-wide screen's right half
  { file = "code/menu.lua", layout = true,
    old = '\tlocal e=mke(0,230,14)\n', new = '\tlocal e=mke(0,PSP and 140 or 230,14)\n\tif PSP then psp_credits=e end\n' },
  { file = "code/menu.lua", layout = true, all = true,
    old = '(MCW/2-10)+(MCW/2-w)/2', new = '(PSP and 60 or MCW/2-10)+(MCW/2-w)/2' },
  { file = "code/menu.lua", layout = true,
    old = '\tlocal x,y=MCW-35,MCH-20\n', new = '\tlocal x,y=PSP and 222 or MCW-35,PSP and 122 or MCH-20\n' },
  -- the "info" prompt over the first card slot: on the PSP the cards start at the top (it covered slot 1)
  { file = "code.lua", layout = true,
    old = '\t\t\tdraw_button("info",x-2,y-2)\n', new = '\t\t\tif not PSP then draw_button("info",x-2,y-2) end\n' },
  -- card pick reroll button (search stat): it is a child of its choice panel, and the level-up D-pad (gamepad.lua,
  -- e.lvlup_inspect) only steps between top-level card entities, so it could never be selected: only Triangle
  -- rerolled. psp.lua psp_reroll_nav adds a D-pad stop on it; X there rerolls (the cursor clicks the button)
  { file = "code.lua", layout = true,
    old = '\t\t\t\tadd_child(e,b)\n\t\t\t\tadd_child(ch,e)\n',
    new = '\t\t\t\tadd_child(e,b)\n\t\t\t\tadd_child(ch,e)\n\t\t\t\tif PSP then psp_reroll_nav(ch,e,b) end\n' },
  -- in-game buttons (card picks, level-up, shop...): D-pad snapping as in ftl-psp (psp.lua psp_snap): neighbours
  -- beside the current button first, then the nearest in a cone. Sets dx,dy to 0 so the original pick is skipped.
  { file = "code/gamepad.lua", layout = true,
    old = '\tif sel and abs(dx)+abs(dy)>0 then\n\t\tlocal a={}\n',
    new = '\tif PSP and sel and abs(dx)+abs(dy)>0 then\n'
       .. '\t\tlocal sl=psp_snap(buts,sel,dx,dy)\n'
       .. '\t\tif sl and sl~=sel then sel=sl pad_cursor.sel=sel if sel.b.pad_cursor then sfx("tic") end end\n'
       .. '\t\tdx,dy=0,0\n\tend\n'
       .. '\tif sel and abs(dx)+abs(dy)>0 then\n\t\tlocal a={}\n' },
  -- title menus (menu_ctrl): items side by side (START / BACK under the rank panel) are steps of the up/down list
  -- only; on the PSP left/right also moves to the item beside the current one on the same row
  { file = "code/gamepad.lua", layout = true,
    old = '\tlocal skip_ctrl=false\n\trepeat\n',
    new = '\tlocal skip_ctrl=false\n'
       .. '\tif PSP and not ingameover and not selectedButton.isRankPan and not selectedButton.slider and not selectedButton.opt then\n'
       .. '\t\tlocal d=btnrp("leftStickX+") and 1 or btnrp("leftStickX-") and -1 or 0\n'
       .. '\t\tlocal nb=d~=0 and menu[selectedOption+1+d]\n'
       .. '\t\tif nb and not nb.skip and nb.y and abs(nb.y-selectedButton.y)<4 and (nb.x-selectedButton.x)*d>0 then\n'
       .. '\t\t\tselectedOption=selectedOption+d sfx("tic",.5)\n\t\tend\n\tend\n'
       .. '\trepeat\n' },
  -- title: Start/X opens the menu after half a second instead of only after the 4 s entrance animation
  { file = "code/menu.lua", layout = true,
    old = 'if intro and mcl and bg.t>240 then', new = 'if intro and mcl and bg.t>(PSP and 30 or 240) then' },
  -- codex at 2x on the 240x136 screen: 5 card columns, detail panel to their right
  { file = "code/codex.lua", layout = true,
    old = '\tlocal xmax=8\n', new = '\tlocal xmax=PSP and 5 or 8\n' },
  -- achievements tab: its grid was 5 columns of 38 px (190), but the codex column is 120 px wide on the PSP, so the
  -- 4th and 5th columns sat under the fireplace picture. 3 columns, and the pane surface they are drawn into to match
  { file = "code.lua", layout = true,
    old = 'newsrf("achievements_pane",190,ceil(#ACHIEVEMENTS/5)*38-1)',
    new = 'newsrf("achievements_pane",PSP and 114 or 190,ceil(#ACHIEVEMENTS/(PSP and 3 or 5))*38-1)' },
  { file = "code/codex.lua", layout = true,
    old = '\t\t\tach.x=2+(n%5)*38\n\t\t\tach.y=1+flr(n/5)*38\n',
    new = '\t\t\tlocal psp_ac=PSP and 3 or 5\n\t\t\tach.x=2+(n%psp_ac)*38\n\t\t\tach.y=1+flr(n/psp_ac)*38\n' },
  -- "choose any card" picker: its page prompts (SEL+L / SEL+R, 25 px) are centred in the 32 px side margins instead
  -- of starting 10 px in, where they ran 3 px into the cards and past the panel's right edge
  { file = "code.lua", layout = true,
    old = 'draw_button(bt, x-2, y-8)',
    new = 'draw_button(bt, PSP and x-9 or x-2, y-8)' },
  -- locked codex cards (the card-back outline from gfx.png) used whatever sheet was current: on the PSP the
  -- achievements tab is drawn just before them (as the picture's child) and leaves codex.png set, so the locked
  -- cards showed a slice of the fireplace bricks. Select gfx.png for them
  { file = "code/codex.lua", layout = true,
    old = '\t\t\t\telse\n\t\t\t\t\tsspr(24,72,24,32,x,y)\n',
    new = '\t\t\t\telse\n\t\t\t\t\tif PSP then spritesheet("gfx") end\n\t\t\t\t\tsspr(24,72,24,32,x,y)\n' },
  -- codex / achievements tabs: sized to the PSP prompts and their label, so nothing sticks out (psp_codex_tab, psp.lua)
  { file = "code/codex.lua", layout = true,
    old = '\t\tif dr_bg then\tsspr(0,171,95,13,x,y) end\n\t\t\n\t\tlprint(get_lang("ui_codex", min_digits(flr(comp*100),2)),x+16+39,y+4,4,1)\n',
    new = '\t\tif PSP then return psp_codex_tab(e,x,y,dr_bg,get_lang("ui_codex", min_digits(flr(comp*100),2)),"leftPage") end\n'
       .. '\t\tif dr_bg then\tsspr(0,171,95,13,x,y) end\n\t\t\n\t\tlprint(get_lang("ui_codex", min_digits(flr(comp*100),2)),x+16+39,y+4,4,1)\n' },
  { file = "code/codex.lua", layout = true,
    old = '\t\tif dr_bg then\tsspr(0,171,95,13,x,y) end\n\t\t\n\t\tif PSN then\n',
    new = '\t\tif PSP then return psp_codex_tab(e,x,y,dr_bg,get_lang(PSN and "ui_trophies" or "ui_achievements", min_digits(flr(comp_ach*100),2)),"rightPage") end\n'
       .. '\t\tif dr_bg then\tsspr(0,171,95,13,x,y) end\n\t\t\n\t\tif PSN then\n' },
  -- ... the achievements tab then overlaps the fireplace picture: draw it as the picture's child, on top
  { file = "code/codex.lua", layout = true,
    old = 'add_child(bg,achb)',
    new = 'if PSP then achb.x,achb.y=achb.x-pan_bg.x,achb.y-pan_bg.y add_child(pan_bg,achb) else add_child(bg,achb) end' },
  -- enemy turn (the lag spike after each move): trace_heros_dists runs the same breadth-first search 7 to 8 times
  -- and trace_piece_dist once per enemy, through closures that build a table per square and dsq calls per step.
  -- psp_hdist (api_port.c) does the search natively with the same neighbour rules; the Lua stays as the fallback.
  { file = "code.lua",
    old = 'trace_hdist("wdist",{hsq},gnx)',
    new = 'if not psp_hdist("wdist",{hsq},1,nil) then trace_hdist("wdist",{hsq},gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("rdist",{hsq},gnx)',
    new = 'if not psp_hdist("rdist",{hsq},2,nil,0,3,stack.rook_minr,12) then trace_hdist("rdist",{hsq},gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("qdist",{hsq},gnx)',
    new = 'if not psp_hdist("qdist",{hsq},2,nil,0,7,stack.queen_minr) then trace_hdist("qdist",{hsq},gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("bdist",{hsq},gnx)',
    new = 'if not psp_hdist("bdist",{hsq},2,nil,4,7,stack.bishop_minr) then trace_hdist("bdist",{hsq},gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("kdist",{hsq},gnx)',
    new = 'if not psp_hdist("kdist",{hsq},3,nil) then trace_hdist("kdist",{hsq},gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("gdist",a,gnx)',
    new = 'if not psp_hdist("gdist",a,1,nil) then trace_hdist("gdist",a,gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("ddist",{hsq},gnx)',
    new = 'if not psp_hdist("ddist",{hsq},4,nil) then trace_hdist("ddist",{hsq},gnx) end' },
  { file = "code.lua",
    old = 'trace_hdist("doubt_dist",a)',
    new = 'if not psp_hdist("doubt_dist",a,5,nil) then trace_hdist("doubt_dist",a) end' },
  { file = "code.lua",
    old = '\n\t\n\tfor sq in all(squares) do dgr[sq]=99 end\n',
    new = '\n\tdo local m,a,b,mn,mx=5 if e.seek=="bdist" then m,a,b,mn=2,4,7,stack.bishop_minr elseif e.seek=="rdist" then m,a,b,mn,mx=2,0,3,stack.rook_minr,12 '
       .. 'elseif e.seek=="qdist" then m,a,b,mn=2,0,7,stack.queen_minr elseif e.seek=="kdist" then m=3 end '
       .. 'if psp_hdist(dgr,{get_hero_sq()},m,e,a,b,mn,mx) then return end end\n'
       .. '\tfor sq in all(squares) do dgr[sq]=99 end\n' },
  -- parse_effect splits and rejoins a card key every call (pick / build_stack / card hints, thousands per level
  -- start and hundreds per move): remember each key's result (reset when the piece list is rebuilt). Every caller
  -- (code.lua, codex.lua) only reads the target table, so the cached one is shared.
  { file = "code.lua",
    old = 'function parse_effect(s)\n\tlocal targets={bad=true}\n',
    new = 'local psp_pe_c,psp_pe_pn={}\nfunction parse_effect(s)\n'
       .. '\tif psp_pe_pn~=PIECES_NAMES then psp_pe_c,psp_pe_pn={},PIECES_NAMES end\n'
       .. '\tlocal c=psp_pe_c[s]\n'
       .. '\tif c then return c[1],c[2] end\n'
       .. '\tlocal r,t=psp_parse_effect0(s)\n'
       .. '\tif s~=nil then psp_pe_c[s]={r,t} end\n'
       .. '\treturn r,t\nend\nfunction psp_parse_effect0(s)\n\tlocal targets={bad=true}\n' },
  -- lowercase / uppercase build a string one character at a time (the leader's name in every card hint after
  -- each move): remember results per string, and the global i they leave behind
  { file = "code.lua",
    old = 'function lowercase(s)\n\tif s=="" then return "" end\n',
    new = 'local psp_lowercase_c,psp_lowercase_n={},0\nfunction lowercase(s)\n'
       .. '\tif type(s)~="string" or s=="" then return psp_lowercase0(s) end\n'
       .. '\tlocal c=psp_lowercase_c[s] if c then i=c[2] return c[1] end\n'
       .. '\tlocal r=psp_lowercase0(s)\n'
       .. '\tif psp_lowercase_n>=512 then psp_lowercase_c,psp_lowercase_n={},0 end\n'
       .. '\tpsp_lowercase_c[s]={r,i} psp_lowercase_n=psp_lowercase_n+1\n'
       .. '\treturn r\nend\nfunction psp_lowercase0(s)\n\tif s=="" then return "" end\n' },
  { file = "code.lua",
    old = 'function uppercase(s)\n\tlocal str=""\n\ti=1\n',
    new = 'local psp_uppercase_c,psp_uppercase_n={},0\nfunction uppercase(s)\n'
       .. '\tif type(s)~="string" or s=="" then return psp_uppercase0(s) end\n'
       .. '\tlocal c=psp_uppercase_c[s] if c then i=c[2] return c[1] end\n'
       .. '\tlocal r=psp_uppercase0(s)\n'
       .. '\tif psp_uppercase_n>=512 then psp_uppercase_c,psp_uppercase_n={},0 end\n'
       .. '\tpsp_uppercase_c[s]={r,i} psp_uppercase_n=psp_uppercase_n+1\n'
       .. '\treturn r\nend\nfunction psp_uppercase0(s)\n\tlocal str=""\n\ti=1\n' },
  -- tutorial (240x136 on the PSP): side panels, objectives, hint boxes and dialogue were laid out for 320x180 and
  -- ran under the board or off the screen. Narrower text columns, boxes next to the PSP HUD, dialogue on screen.
  { file = "code/modes/tutorial.lua", layout = true,
    old = '\t\tlocal width=65\n\t\tif e.ctrl_info then width=70 end\n',
    new = '\t\tlocal width=65\n\t\tif e.ctrl_info then width=70 end\n\t\tif PSP then width=50 end\n' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = 'pprint(get_lang("objective_tuto_"..e.obj), x, y+6, 85, 3, 0)',
    new = 'pprint(get_lang("objective_tuto_"..e.obj), x, y+6, PSP and 48 or 85, 3, 0)' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = 'function ev_tuto_box(x,y,w,str_key)\n\tlocal box=mke()\n',
    new = 'function ev_tuto_box(x,y,w,str_key)\n\tif PSP then x,y,w=58,({tuto_barrels=40,tuto_ammo=52,tuto_folly_shields=24})[str_key] or y,min(w,150) end\n\tlocal box=mke()\n' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = '\tdia.x,dia.y=64,124\n',
    new = '\tif PSP then dia.x,dia.y=24,86 else dia.x,dia.y=64,124 end\n' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = 'draw_button("validate", 244-45, 160)',
    new = 'if PSP then draw_button("validate", x+135, y+36) else draw_button("validate", 244-45, 160) end' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = 'draw_button("validate", 244, 160)',
    new = 'if PSP then draw_button("validate", x+180, y+36) else draw_button("validate", 244, 160) end' },
  -- the danger-display toggle (L3, Select+Square on the PSP) had its tutorial line commented out: show it
  { file = "code/modes/tutorial.lua", layout = true,
    old = '\t\t--\t{space=4},\n\t\t--\t{text="ctrl_tuto_5_3"}, {but="lstickb"}\n',
    new = '\t\t\t{space=4},\n\t\t\t{text="ctrl_tuto_5_3"}, {but="lstickb"}\n' },
  -- ... from floor 3 the shotgun HUD fills the left side: the piece panel then shares the right column with the
  -- controls panel, the two taking turns every 4 seconds (the controls one while info is open)
  { file = "code/modes/tutorial.lua", layout = true,
    old = '\tmv(chess_panel,-100,0,30)\n',
    new = '\tmv(chess_panel,chess_panel.psp_right and 100 or -100,0,30)\n' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = '\tif not mode.no_shotgun then chess_panel.x = chess_panel.x-12 end\n\tmv(chess_panel,100,0,30)\n',
    new = '\tif not mode.no_shotgun then chess_panel.x = chess_panel.x-12 end\n'
       .. '\tchess_panel.psp_right=PSP and not mode.no_shotgun\n'
       .. '\tif chess_panel.psp_right then chess_panel.x=(3*MCW+8*SQ)/4+100 mv(chess_panel,-100,0,30) else mv(chess_panel,100,0,30) end\n' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = 'function dr_tuto_panel(e,x,y)\n',
    new = 'function dr_tuto_panel(e,x,y)\n'
       .. '\tif chess_panel and chess_panel.psp_right and (e==chess_panel)==(info or flr(time()/4)%2==1) then return end\n' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = '\t\t\tif content.space then\n\t\t\t\tpY=pY+content.space\n',
    new = '\t\t\tif content.space then\n\t\t\t\tpY=pY+(PSP and min(content.space,4) or content.space)\n' },
  -- PC is true on the PSP (it runs the PC build), which turned off the console-only danger display toggle (L3)
  -- and its tutorial line: on the PSP it is Select+Square
  { file = "code.lua", layout = true,
    old = 'if btnp("lstickb") and not PC then',
    new = 'if btnp("lstickb") and (not PC or PSP) then' },
  { file = "code/modes/tutorial.lua", layout = true,
    old = 'if PC then \n\tpan_contents[5].ctrl={',
    new = 'if PC and not PSP then \n\tpan_contents[5].ctrl={' },
  -- enemy turn: score_grid tries every move of every piece through get_range (four closures and a dsq walk per
  -- call); psp_get_range (api_port.c) does the same steps natively and returns nil for what it does not cover
  { file = "code.lua",
    old = 'function get_range(p,pm)\t--tag,soul_type,planning\n',
    new = 'function get_range(p,pm)\t--tag,soul_type,planning\n\tlocal psp_r=psp_get_range(p,pm) if psp_r then return psp_r end\n' },
  -- score_grid (run for every candidate move): its passes over all squares, natively (api_port.c psp_sg_*)
  { file = "code/grid.lua",
    old = '\tfor sq in all(squares) do sq.op=sq.p end\n\tfor p,sq in pairs(grid.pos) do sq.p=p end\n\t\n\t-- DANGER\n\tfor sq in all(squares) do sq.dan=0 end\n',
    new = '\tpsp_sg_begin(squares)\n\tfor p,sq in pairs(grid.pos) do sq.p=p end\n' },
  { file = "code/grid.lua",
    old = '\t-- SCAN ALL SQUARES ( DANGER )\n\tif not hero.cloaked or hero.holoking then\n\t\tlocal ai_lvl=stack.ai_lvl or 0\n',
    new = '\tgrid.score=psp_sg_end(grid,squares,not hero.cloaked or hero.holoking,hero.holoking or hero,stack.ai_lvl or 0,grid.score)\n\tif false then\n\t\tlocal ai_lvl=stack.ai_lvl or 0\n' },
  { file = "code/grid.lua",
    old = '\t-- LOG DANGERS\n\tgrid.dangers={}\n\tfor sq in all(squares) do\n\t\tgrid.dangers[sq]=sq.dan\n\tend\n\t\n\t-- END\n\tfor sq in all(squares) do sq.p=sq.op end\n',
    new = '' },
  -- turn start: init_cards_hint built every card's hint text (get_desc, ~30% of the enemy-turn hitch) for hint
  -- buttons that show it only when the cursor rests on a card; mk_hint_but takes a function, so build it then.
  -- (Behaviour change, minor: the text reflects the card's state when shown, not at the start of the turn.)
  { file = "code.lua",
    old = '\t\tlocal desc=get_desc(ca)\n\t\tdesc=get_lang(ca.id).."|"..desc\n\t\tlocal c=mk_hint_but(sl.x,sl.y,PSP and 12 or 24,PSP and 16 or 32,desc,{4,3})\n',
    new = '\t\tlocal c=mk_hint_but(sl.x,sl.y,PSP and 12 or 24,PSP and 16 or 32,function() return get_lang(ca.id).."|"..get_desc(ca) end,{4,3})\n' },
  -- aiming: the HUD's piece panel (the piece under the cursor, with its move map) ran in all five HUD passes;
  -- only the info-panel pass shows it (the others move the panel off screen), so the others skip it
  { file = "code.lua",
    old = '\t\tlocal gy=28\n\t\tif rov then\n',
    new = '\t\tlocal gy=28\n\t\tif rov and not psp_norov then\n' },
  -- aiming: the crosshair dots and arcs called get_spread() per dot (~50 a frame); it cannot change within the draw
  { file = "code.lua",
    old = '\tlocal fra=get_firerange()\n\n\t--\tclip(board_x,board_y,8*SQ,8*SQ) --not on console\n',
    new = '\tlocal fra=get_firerange()\n\tlocal psp_csp=get_spread()/720\n\n\t--\tclip(board_x,board_y,8*SQ,8*SQ) --not on console\n' },
  { file = "code.lua", all = true,
    old = 'hero.an+(get_spread()/720)*',
    new = 'hero.an+psp_csp*' },
  -- the AI sorts its candidate moves by score with custom_sort, an insertion sort that calls the key function twice
  -- per comparison; psp_ksort (native) computes each key once and makes the same swaps (the key is -gr.score)
  { file = "code.lua", all = true,
    old = 'custom_sort(grids,f)',
    new = 'psp_ksort(grids,f)' },
  -- shot frames: each pellet tests 36 points a frame through get_square_at, and allocates its corner list each time
  { file = "code.lua",
    old = 'function get_square_at(x,y)\n',
    new = 'function get_square_at(x,y)\n\tlocal psp_r=psp_gsa(x,y) if psp_r~=false then return psp_r end\n' },
  { file = "code.lua",
    old = '\t\tlocal dirs={0,0,1,0,1,1,0,1}\n\t\tlocal steps=8\n',
    new = '\t\tlocal dirs=PSP_BDIRS\n\t\tlocal steps=8\n' },
  -- shot frames: every pellet trail sets and resets a light blend (blend_light) three times a frame
  { file = "code.lua",
    old = 'function blend_light(src,inc)\n',
    new = 'function blend_light(src,inc)\n\tif psp_blend_light(src,inc) then return end\n' },
  -- draw_game depth lists: one native pass into 16 kept lists instead of 16 new tables and ~200 add() calls
  { file = "code.lua",
    old = '\tlocal a={}\n\tfor i=0,15 do add(a,{}) end\n\tfor e in all(ents) do \n\t\tadd(a[e.dp+1],e) \n\tend\t\n',
    new = '\tlocal a=psp_buckets(ents)\n' },
  -- new_turn sorts the ~50 free squares by distance + danger with custom_sort (each key twice per comparison;
  -- about a third of every enemy-turn hitch): native psp_ksort, same order. draw_game's y-sort, the same, each frame.
  { file = "code.lua",
    old = '\tshuffle(spots)\n\tcustom_sort(spots,f)\n',
    new = '\tshuffle(spots)\n\tpsp_ksort(spots,f)\n' },
  { file = "code.lua",
    old = '\tcustom_sort(a,function(e) return e.y+(e.ysort_dy or 0) end)\n',
    new = '\tpsp_ksort(a,function(e) return e.y+(e.ysort_dy or 0) end)\n' },
  -- mk_but: ~70 buttons on the board each run a Lua upd every frame that, for a button not hovered and not under
  -- the cursor, does nothing. The button's box and 'inside' are mirrored into fields so that upe (api_port.c
  -- but_idle) can see that case and skip the call.
  { file = "code.lua",
    old = '\tlocal inside=false\n\te.upd=function()\n',
    new = '\tlocal inside=false\n\te.psp_bx,e.psp_by,e.psp_bw,e.psp_bh=x,y,w,h\n\te.upd=function()\n' },
  { file = "code.lua",
    old = '\t\tinside=ins\n',
    new = '\t\tinside=ins e.psp_in=ins\n' },
  { file = "code.lua",
    old = '\t\t\tcancel_but=1\n\t\tend\n\n\tend\n\tif SHOW_BUTS then\n',
    new = '\t\t\tcancel_but=1\n\t\tend\n\n\tend\n\te.psp_bupd=e.upd\n\tif SHOW_BUTS then\n' },
  -- level start (card pick, ~1 s on the PSP): pick() asks is_card_available for each of the ~100 cards in the
  -- pool, and each call rebuilt the same needs table from every owned card and re-split each card key with
  -- parse_effect. Inside one pick (psp.lua sets psp_in_pick) the needs are built once for the same 'others'.
  { file = "code.lua",
    old = 'function is_card_available(ca,others)\n\tothers=others or {}\n',
    new = 'function is_card_available(ca,others)\n\tlocal psp_o0=others\n\tothers=others or {}\n' },
  { file = "code.lua",
    old = '\tcompile_needs(get_all_cards(true))\n\tcompile_needs(others)\n',
    new = '\tif psp_in_pick and psp_needs and psp_needs_o==psp_o0 then all_needs=psp_needs else\n'
       .. '\tcompile_needs(get_all_cards(true))\n\tcompile_needs(others)\n'
       .. '\tif psp_in_pick then psp_needs,psp_needs_o=all_needs,psp_o0 end end\n' },
  -- its "NEEDS + NO" loop goes over every field of the card, but only a key with a "need" part can do anything
  -- (parse_effect never sets targets.no) and every exit is 'return false', so the order does not matter:
  -- psp_need_kv lists just the fields whose key contains "need"
  { file = "code.lua",
    old = '\tfor k,v in pairs(ca) do\n\t\tlocal kk=k\n\t\tlocal k,targets=parse_effect(k)\n',
    new = '\tlocal psp_nk=psp_need_kv(ca)\n\tfor psp_i=1,#psp_nk,2 do local k,v=psp_nk[psp_i],psp_nk[psp_i+1]\n\t\tlocal kk=k\n\t\tlocal k,targets=parse_effect(k)\n' },
  -- pal_inc (each square while the board builds or sinks, pieces flashing): 10 sget/mid/pal rounds in Lua -> native
  { file = "code.lua",
    old = 'function pal_inc(k)\n\tfor i=0,9 do pal(i,sget(16+i,mid(1,4+k,8))) end\nend',
    new = 'function pal_inc(k)\n\tif psp_pal_inc(k) then return end\n\tfor i=0,9 do pal(i,sget(16+i,mid(1,4+k,8))) end\nend' },
  -- board squares' upd (64 calls a frame): only plague or 2+ shells on the square do anything; upe skips the
  -- call otherwise (api_port.c sq_idle)
  { file = "code.lua",
    old = '\t\tsq.dr=function(sq,x,y)\n\t\t\tif not (psp_sqg',
    new = '\t\tsq.psp_squpd=sq.upd\n\t\tsq.dr=function(sq,x,y)\n\t\t\tif not (psp_sqg' },
  -- level-up / Select prompts of the card panels: in the corner the short last row leaves free, next to the board
  -- (at the panels' top-left they were under the cards); psp_hint centres them on x
  { file = "code.lua", layout = true,
    old = '\tbutL.x = 8\n\tbutL.y = 4\n\tbutL.dr=function(sl,x,y)\n\t\tif get_nb_cards(0) == 0 then return end\n',
    new = '\tbutL.x = PSP and 42 or 8\n\tbutL.y = PSP and 41 or 4\n\tbutL.dr=function(sl,x,y)\n\t\tif get_nb_cards(0) == 0 and not (PSP and not leveling and get_nb_cards(1) > 0) then return end\n'
       .. '\t\tif PSP then psp_hint(leveling and "leftPage" or "info",x,y) return end\n' },
  { file = "code.lua", layout = true,
    old = '\tbutR.x = MCW-8-13\n\tbutR.y = 4\n\tbutR.dr=function(sl,x,y)\n',
    new = '\tbutR.x = PSP and 198 or MCW-8-13\n\tbutR.y = PSP and 41 or 4\n\tbutR.dr=function(sl,x,y)\n'
       .. '\t\tif PSP then if leveling and get_nb_cards(1) > 0 then psp_hint("rightPage",x,y) end return end\n' },
  -- shells / shields / grenades row: too long for the 52 px left of the board -> counts (psp.lua psp_ammo_row)
  { file = "code.lua", layout = true,
    old = '\t\t\t-- AMMO\n', new = '\t\t\tif not (PSP and psp_ammo_row()) then\n\t\t\t-- AMMO\n' },
  { file = "code.lua", layout = true,
    old = '\n\t\t\t-- CHAMBER\n', new = '\n\t\t\tend\n\t\t\t-- CHAMBER\n' },
  -- barrels: too many for the shotgun and its reload hint to fit -> a count (psp.lua psp_chamber_row)
  { file = "code.lua", layout = true,
    old = '\t\t\tfor i=0,chmax-1 do\n\t\t\t\tlocal y=board.y-19\n',
    new = '\t\t\tlocal psp_cw = PSP and psp_chamber_row(chmax, rch)\n\t\t\tfor i=0,psp_cw and -1 or chmax-1 do\n\t\t\t\tlocal y=board.y-19\n' },
  { file = "code.lua", layout = true,
    old = '\t\t\tpal_rst()\n\t\t\t-- SHOTGUN\n',
    new = '\t\t\tpal_rst()\n\t\t\tif psp_cw then chmax = psp_cw / 4 end\n\t\t\t-- SHOTGUN\n' },
  -- wands and soul slots at 1x in the right column (psp.lua psp_wand_pos / psp_soul_pos): buttons, hint frames
  -- and the virtual mouse sized to match
  { file = "code.lua", layout = true,
    old = 'mvt(e,board.x+SQ*8-i*16,board.y-18,30)',
    new = 'if PSP then mvt(e,psp_wand_pos(i,#scepters)) else mvt(e,board.x+SQ*8-i*16,board.y-18,30) end' },
  { file = "code.lua", layout = true,
    old = 'local s=mk_hint_but(e.x,e.y,16,16,desc,{4,3})',
    new = 'local s=mk_hint_but(e.x,e.y,PSP and 8 or 16,PSP and 8 or 16,desc,{4,3})' },
  { file = "code.lua", layout = true,
    old = 'local b=mk_but(e.x,e.y,16,16,f)',
    new = 'local b=mk_but(e.x,e.y,PSP and 8 or 16,PSP and 8 or 16,f)' },
  { file = "code.lua", layout = true,
    old = 'local s=mk_hint_but(sl.x,sl.y,24,32,desc,{4,3},68,true)',
    new = 'local s=mk_hint_but(sl.x,sl.y,PSP and 12 or 24,PSP and 16 or 32,desc,{4,3},68,true)' },
  { file = "code.lua", layout = true,
    old = 'if not MOUSE and hint_but==s then rect(x, y - off, x + 22, y + 30 - off, 5) end',
    new = 'if not MOUSE and hint_but==s then if PSP then psp_half(x, y) end rect(x, y - off, x + 22, y + 30 - off, 5) if PSP then psp_half() end end' },
  { file = "code.lua", layout = true,
    old = 'local b=mk_but(sl.x,sl.y,24,32,bind(activate_soul,sl))',
    new = 'local b=mk_but(sl.x,sl.y,PSP and 12 or 24,PSP and 16 or 32,bind(activate_soul,sl))' },
  { file = "code/gamepad.lua", layout = true,
    old = '\telseif ctrl_mode == "select_wand" then\n\t\tmx = mMenu.x + 8\n',
    new = '\telseif ctrl_mode == "select_wand" then\n\t\tmx = mMenu.x + (PSP and 4 or 8)\n' },
  -- ask_card (Bold Plan, Sabotage...): pick buttons and the first cursor spot sized for the 1x slot cards
  -- (12x16, 12 px apart); at 24x32 each button covered the next cards too and the earlier card took the press
  { file = "code.lua", layout = true,
    old = '\t\tlocal b=mk_but(sl.ca.x,sl.ca.y,24,32,f)\n',
    new = '\t\tlocal b=mk_but(sl.ca.x,sl.ca.y,PSP and 12 or 24,PSP and 16 or 32,f)\n' },
  { file = "code.lua", layout = true,
    old = '\tmMenu.x=cards[1].x+11\n\tmMenu.y=cards[1].y+26\n',
    new = '\tmMenu.x=cards[1].x+(PSP and 5 or 11)\n\tmMenu.y=cards[1].y+(PSP and 8 or 26)\n' },
  -- level start (~2.5 s in the emulator): each add_card rebuilds the stack, and build_stack runs setup_piece on
  -- every piece, each walking every field of every card (cards are entities: ~40 fields) through parse_effect.
  -- The cards do not change during that loop: psp_setup_cache (psp.lua) parses them once, keeping only the fields
  -- that name a piece (is_valid_target is false for the rest), in the same pairs order with the same values.
  { file = "code.lua",
    old = '\tlocal a=clone(bads or {})\n\tadd(a,hero)\n\tfor b in all(a) do\n\t\tsetup_piece(b)\n\t\tif FRAGILE then b.hp=1 end\n\tend\n',
    new = '\tlocal a=clone(bads or {})\n\tadd(a,hero)\n\tpsp_spc=psp_setup_cache()\n\tfor b in all(a) do\n\t\tsetup_piece(b)\n\t\tif FRAGILE then b.hp=1 end\n\tend\n\tpsp_spc=nil\n' },
  { file = "code.lua",
    old = '\t-- ALL BONUS\n\tfor ca in all(get_all_cards()) do\n',
    new = '\t-- ALL BONUS\n\tif psp_spc then local c=psp_spc for i=1,#c,3 do if is_valid_target(e,c[i+1]) then adb(e,c[i],c[i+2]) end end end\n'
       .. '\tfor ca in all(psp_spc and PSP_NONE or get_all_cards()) do\n' },
  -- score_grid's loop over the grid's pieces (get_range per enemy, danger paint, cover, seek...): natively, in the
  -- same order with the same arithmetic (api_port.c psp_sg_pieces); the Lua loop runs when it declines (ward)
  { file = "code/grid.lua",
    old = '\tlocal hsq=get_hero_sq()\n\tlocal hsd=pside(hsq)\n\n\tfor p,sq in pairs(grid.pos) do\n',
    new = '\tlocal hsq=get_hero_sq()\n\tlocal hsd=pside(hsq)\n\n\tif not psp_sg_pieces(grid,from,hsq,hsd) then\n\tfor p,sq in pairs(grid.pos) do\n' },
  { file = "code/grid.lua",
    old = '\t\t::continue::\n\n\tend\n',
    new = '\t\t::continue::\n\n\tend\n\tend\n' },
  -- board moves with the D-pad (move_ctrl): with plain king moves each of the 8 directions picks one square
  -- around the hero. When cards add squares further out (jumps, extra moves), two squares can share a direction
  -- and only the first one listed could ever be picked, so some highlighted squares were unreachable. Those
  -- move sets now use the cursor walk (psp.lua psp_move_nav), which reaches every square.
  { file = "code/gamepad.lua", layout = true,
    old = '\tif range == 1 then\n',
    new = '\tif range == 1 and not (PSP and psp_far_moves(moves, hsq)) then\n' },
  { file = "code/gamepad.lua", layout = true,
    old = '\t\tlocal bestv\n\t\tfor sq in all(pos) do\n',
    new = '\t\tlocal bestv\n\t\tif PSP then pos={} best=psp_move_nav(moves,mCursor,dirX,dirY) end\n\t\tfor sq in all(pos) do\n' },
}
