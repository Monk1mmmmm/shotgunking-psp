# Shotgun King -> PSP port (personal experiment)

Source install: `/mnt/c/Program Files (x86)/Steam/steamapps/common/Shotgun King The Final Checkmate`
Never redistribute game assets/code. Everything extracted stays local (`extracted/`, gitignored).

## Findings (recon, 2026-11-28)
- Engine: **Sugar** — Trasevol Dog's custom C++ engine (MinGW, PE32 x86).
  Libs in exe: LuaJIT 2.1, SDL3, miniz, LodePNG, stb_vorbis, FreeType, GLEW (GL shaders, CRT filter; `shaderless` arg = SDL renderer fallback).
- Gameplay = Lua (`code.lua`), PICO-8-style API (`flr`, `sfx`, `music`, `spritesheet`, `add`/`deli`, `bxor`...). Sandbox env table visible in exe strings.
- `data.sgr` (82.8 MB): entropy ~8.0, no zlib header -> encrypted and/or compressed container. Loader in exe must be RE'd.
- `lang/*.txt` plaintext. `save/*.sav` binary.
- Bundled bitmap fonts (pico 4/6/8px) embedded as hex strings in exe.

## data.sgr format (SOLVED, `tools/sgr_unpack.py`)
- Loader: exe `FUN_004aa050` (fopen/fread) -> `FUN_0049d550` decrypt -> miniz uncompress.
- Cipher: seed = BE u32(last 4 bytes) ^ 0x550f0f55 -> xorshift-variant PRNG (`FUN_004181a0`/`FUN_004181f0`),
  skip `next()&0xf` outputs, XOR **even offsets only** with low byte. Trailing 4 bytes dropped.
- Outer: [u32 BE rawsize][zlib]. Inner: 3x [u16 BE len][str] (title, author, main=`code.lua`),
  then entries [u16 len][name][u8 flag][u32 BE size][data]; each entry re-encrypted same scheme.
  flag=1 -> glob listing (`assets/gfx/*.png` etc).
- Contents: 279 entries. **Plain Lua source** (~29.7k lines, 27 files incl. `../../libs/*.lua`, `../../punkcake/*`),
  22 indexed PNGs (164 KB total!), 194 WAV (16-bit mono 22 kHz, 31 MB), 27 OGG music (45 MB), 6 TTF (16 MB, mostly CJK), 2 shaders.
- **Native res 320x180 @ 60 fps** (`MCW/MCH` in code/data.lua) -> PSP 1.5x = 480x270.
- Engine API used: ~125 funcs, list in `extracted/api_census.txt` (regen: `tools/api_census.py`).
  PICO-8-like (spr/pset/rectfill/btn/sfx/music/fillp/palt) + surfaces (newsrf/target), banks (newbnk/bget/bset),
  TTF fonts (newfnt/fntspec), blend modes, shader params, gif recording, steam/fs helpers.

## Ghidra
`tools/ghidra/run.sh <out.c> <depth> <"string" | @addr | ^addr(callers)>` - decompile via headless on saved project `ghidra_proj/`.

## Strategy
Don't port the exe. **Reimplement the Sugar runtime on PSP** and run the original Lua game code on it.
Like running a PICO-8 cart on a custom player.

## Phases
0. **Setup** - git repo, layout `tools/` (extractors, py), `runtime/` (PSP C), `pc_runtime/` (same runtime on SDL/Linux for fast iteration), `extracted/` (ignored).
1. **Unpack data.sgr** - Ghidra on exe: find `data.sgr` open -> decrypt/decompress -> file table. Write `tools/sgr_unpack.py`.
   Output: code.lua (source or LuaJIT bytecode?), PNG spritesheets, OGG music/sfx, shaders, metadata.
   Risk: if code is LuaJIT bytecode -> need decompiler (luajit-decompiler-v2) + manual cleanup.
2. **API census** - list every Sugar API call the Lua uses (grep + exe export table). Spec semantics from exe disasm + observed behavior.
   Get: native resolution, fps, palette/color model, draw model (palette-indexed vs RGBA), audio channels.
3. **PC reference runtime** (C, SDL2/3, Linux) - implement the API, run the game on desktop. Diff vs real game by screenshots. Fast debug loop.
4. **PSP runtime** - same core, PSP backends:
   - video: sceGu, 480x272 (scale/crop native res; maybe 1:1 if res fits), no CRT shader.
   - audio: sceAudio + tremor/stb_vorbis, pre-converted lower-rate OGG/ADPCM.
   - input: game already has full gamepad mode (code/gamepad.lua, console glyph art) -> map PSP buttons as a controller; `ctrlr("type")` -> pick PS-style glyphs. Mouse/virtual cursor not needed.
   - Lua: code uses BOTH `goto` (5.2+) and `setfenv/getfenv` (5.1 only) -> LuaJIT semantics. Options: (a) pspdev Lua 5.4 + setfenv shim via debug lib + `bit` table shim; (b) PUC 5.1 + rewrite 2 gotos (grid.lua:107, code.lua:6669). Pick (a) first. Doubles cost on Allegrex (FPU single only) -> profile.
5. **Asset pipeline** - repack to PSP-friendly format: indexed/4444 textures, swizzled, VRAM budget 2 MB; audio 22-32 kHz mono/stereo; streaming music from MS.
   RAM budget: target PSP Street E1000 (64 MB, ARK CFW) -> ~52 MB user. Test in PPSSPPHeadless (/usr/local/bin).
6. **Perf + controls polish**, saves to `ms0:/PSP/SAVEDATA`, EBOOT.PBP packaging.

## Status (2026-11-29)
PC runtime plays the game. Built-in fonts need `tools/decode_builtin_fonts.py --hex` once.
- `build/pc/sugar` - SDL3 window, keyboard/mouse/gamepad, 48 kHz audio. `--psp` = PSP view + layout.
- `build/pc/sugar_headless [--psp] --frames N --pad --press "900:ry-:120,965:rtrig:4" --mouse "f:x:y[:btn]"
   --dump DIR --every N --first N --zoom Z --wav out.wav` (deterministic: fixed rawtime).
- Saves: encfile/afile(enc) = [BE32 len][zlib 1], byte-compatible with real game `save/*.sav`.

## PSP layout (decided 2026-11-29)
Integer 2x only: 480x272 = 240x136 game px (MCW/MCH), original art untouched. 1.5x scaling (any method:
bilinear, Scale3x, nearest, re-drawn fonts) was tried and rejected - see git history before ef58ed5..
- Runtime: screen kept as a 2x buffer; `psp_half(x,y)` draws following calls 1:1 (native-size art) anchored at
  (x,y) -> used for cards/slots (rows of 4).
- `runtime/lua/psp.lua`: board y=4; left column = player cards, shells/shotgun, stats/info panel;
  right column = enemy cards, souls, FLOOR, TURN/messages. inter.dr redrawn per HUD group (no game code copied).
- Overflow rules (2026-12-12): souls (up to 5) and wands (up to 3) at 1x in the right column under the enemy
  cards (wands are off screen above the board otherwise); a shells/shields/grenades or barrels row too long for
  the 52 px before the board turns into icon + count; with a gun special the stats show 5 at a time, paging
  every 2.5 s.
- Next session, in order:
  1. Verify cards at 1x in slots (need a run with cards: script pad presses through a level-up, or give cards
     via a debug patch) and the level-up/card-choice screen.
  2. Gamepad info mode ("back"/select) tooltips + info panel placement in the new layout.
  3. Other screens below. Check each with `sugar_headless --psp --dump preview ...` and show the user
     PNGs in `preview/` (gitignored; user views them from Windows: \\wsl.localhost\Debian\...\preview).
  4. Then PSP backend (sceGu present of the 480x272 buffer, sceAudio, ctrl), EBOOT.
- User preferences: original art only (no upscalers/redrawn fonts); exact 2x, some HUD at 1x is fine.
- TODO: other screens (menus, level-up, shop/charnier, codex, tutorial), gamepad info-mode tooltips,
  mouse hit areas (irrelevant on PSP).

## Status (2026-12-10): PSP build plays
Build and run (game files are the user's own, in `game/`: data.sgr, shotgun_king.exe, lang/):
`python3 tools/prepare_game.py` -> `psp-cmake -B build/psp runtime && cmake --build build/psp` (PSPDEV=/opt/pspdev)
-> `python3 tools/package_psp.py [--cjk]` -> copy `build/psp_game/PSP` to the memory stick. Saves: ms0:/PSP/SAVEDATA/SHOTGUNKING.
- Runtime runs the game as the shipped export (IN_EXPORT=true): punkcake intro (real `sugar_step()`), title, menus.
- Screens: board = 240x136 at 2x (layout in runtime/lua/psp.lua). Every other screen keeps its 320x180 layout at 2x
  (640x360 buffer); the PSP shows a 480x272 window that follows the gamepad cursor (mx,my) and any open hint box;
  the analog nub pans by hand. Story vignettes are re-laid for 240x136 (psp_src.lua). Pause menu hides
  fullscreen/CRT/HD-text/rumble. Level-up choice cards at 2x, slot cards at 1x (psp_half), 1x info-mode frame.
  Left column: shells, then stats (1 column, or 2 columns past 5 stats / with the special-ability icon).
  Footer messages word-wrap in the right column.
- Languages: Terminus/LanaPixel/Determination TTF shipped (HD-text overlay at 2x works in all views); CJK fonts only
  with --cjk, else those languages are hidden. syslang() reads the PSP system language. Mods off (IGNORE_MODS).
- Speed (PPSSPP, board idle, shipped mode): update 6.8 ms, draw 20.9 ms; logic 60 Hz, ~20 fps drawn (frameskip 2).
  Menus (640x360): draw 10-25 ms. Heap ~15-17 MB of ~52 MB.
- Test hooks: `args.txt` next to EBOOT.PBP adds arguments (`--press "f:btn:len,..."`, `--perf`, `--apitime`,
  `--luaprof N --frames M`).
- CPU clock (2026-12-13, untested on real hardware): plat_init reads scePowerGetCpuClockFrequencyInt() before the
  audio thread starts and raises the clock to 333/333/166 only when it is lower (was: always set 333). args.txt
  `clock=keep` skips it, `clock=222|266|300|333` forces that value (bus = CPU/2). `[clock]` log lines give the
  clock before/after the call, and --perf reports log it again if it changes later (e.g. a plugin resets it). Headless: `sugar_headless --psp --pad --press ... --dump DIR --every N`;
  `--patch file.lua` for debug patches (e.g. START_LVL=5, call mode.on_empty() to reach a level-up).
- Next: try on a real PSP (timing in PPSSPP is optimistic); board draw (64 Lua square draws) is the main cost;
  codex detail panel sits far from the cursor (nub to see it); charnier hub/shop and endings not yet checked
  in the panned view.

## Speed pass (2026-12-13)
Measured with bot play in PPSSPP (PSP-1000 config): `tools/test/autoplay.lua` + `start_lvl5.lua`, args
`--fixedseed --frameskip 0 --virtclock`; `tools/test/fn_timing.lua` times named functions per slow update.
Against main (after PR 2/4): floor start 490-910 -> 370-426 ms, turn hitch 73 -> 68 ms avg, draw 9.6 -> 8.3 ms,
update 4.0 -> 3.6 ms. Frames pixel-identical to main, picks/stacks identical, AI scores equal.
- build_stack parses every card field once per rebuild (psp_setup_cache) instead of once per piece.
- score_grid's piece loop native (psp_sg_pieces).
- Draw-call coordinates floored without the double round trip (3 soft-float calls each); shpr (shadows of hopping
  pieces and particles) and sfillp_rst native.
- Leaks: none. 40k desktop frames: live Lua 2.9-3.3 MB after full GC; 27.6k PSP frames: live Lua 1.9-2.1 MB,
  C heap 12.8-14.8 MB in a flat 15.2-15.4 MB arena (`--memlog N` prints live KB after a full GC every N frames).
- Tried, no gain: -O3 for Lua, gcpause 250, Lua 5.2 generational GC.
- Left: turn hitches ~50-180 ms are spread over the AI (get_range ~45 us a call, ~400 calls a turn), play() setup
  (~22 ms: buttons per square, init_safe_mode); dr_piece ~300 us a piece; GC full cycles ~20-70 ms.

## Speed and correctness pass 3 (2026-12-13)
PPSSPP PSP-1000, bot play (`--fixedseed --frameskip 0 --virtclock`, frames 2400-21000) against main: update
2.76 -> 2.11 ms, draw 7.95 -> 6.73 ms, time in slow updates 12.3 -> 8.4 s, worst update 429 -> 344 ms. Frames
identical to main (desktop double and float dumps 0/152, PSP GE shots 0/31). None of it tried on hardware yet.
- Lua VM (third_party/lua-5.2.4): table get/set fast paths, computed-goto dispatch, Allegrex floor.w.s / sqrt.s for
  `%`, math.floor, math.sqrt (same results bit for bit). The VM's float arithmetic was already on the FPU.
- Float32: rawtime() keeps its seconds on the float build (low 24 bits; it only seeds the RNG).
  `tools/test/float_check.sh` runs the bot on the double and float desktop builds and reports differing frames and
  where the RNG logs part: from the punkcake intro (`ti % 0.05 < dt()` lands on other frames in float), and with
  `--reseed` from table iteration order (pieces spawned in another order). chrono_time counts frames and would stop
  at 2^24 (77 h of one run).
- GC: incremental steps in each frame's spare time (`--idlegc 0` turns it off).
- GE: fill patterns are one GU_REPEAT 8x8 texture quad per span. ~1 GE sync per board frame remains, from pixel
  reads (pget in shadows, blend-table lights): read-modify-write needs the GE's result.
- Music: ATRAC3 LP2 (atracdenc, package_psp.py `--music at3` default when on PATH, and the web converter) decoded by
  sceAtrac; the audio thread decodes ahead outside the audio lock (runtime/src/music_at3.c). Mixer 119 -> 62 ms/s.
  Pack 29 -> 41 MB.

## Known limits / risks
- 95 MB unpacked (76 MB audio, 16 MB CJK fonts, gfx only 164 KB) vs 64 MB RAM -> stream music, compress sfx (ADPCM/VAG), pre-bake Latin font atlases, CJK optional.
- Controls: gamepad path exists in Lua; only glyph/button-count mapping (PSP has no L2/R2/L3/R3, 1 stick).
- Steam/Discord calls -> stub.
- Lua perf on 333 MHz MIPS; GC pauses.
- Lua 5.4 in pspdev is wrong version -> build 5.1 (or LuaJIT interpreter-only, -DLUAJIT_DISABLE_JIT, if it builds for psp mips soft-float).
