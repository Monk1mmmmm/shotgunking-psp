# Shotgun King -> PSP port (personal experiment)

Reimplements the Sugar runtime (Trasevol Dog's engine) on PSP and runs the original Lua game code on it.
Never redistribute game assets/code: the repo and EBOOT ship no game data. Everything is built from the user's own
copy in `game/` (gitignored: data.sgr, shotgun_king.exe, lang/); extracted files stay in `extracted/` (gitignored).

## Build and run
`python3 tools/prepare_game.py` -> `psp-cmake -B build/psp runtime && cmake --build build/psp` (PSPDEV=/opt/pspdev,
/opt/pspdev/bin on PATH) -> `python3 tools/package_psp.py [--cjk] [--music at3]` -> copy `build/psp_game/PSP` to the
memory stick. Saves: ms0:/PSP/SAVEDATA/SHOTGUNKING. Don't leave test args.txt or debug Lua in the package folder.
- data.sgr format: `tools/sgr_unpack.py` (encrypted zlib container; plain Lua source, indexed PNGs, WAV, OGG, TTF).
- PC runtime: `build/pc/sugar` (SDL3, `--psp` = PSP view) and `build/pc/sugar_headless [--psp] --frames N --pad
  --press "f:btn:len,..." --dump DIR --every N --patch file.lua` (deterministic).
- PSP test hooks: `args.txt` next to EBOOT.PBP adds arguments: `--press`, `--perf`, `--apitime`, `--luaprof N`,
  `--memlog N`, `--log FILE`, `--trace`, `--nogpu`, `--idlegc 0`, `clock=keep|222|266|300|333`.
- Bot play in PPSSPP (PSP-1000 config): `tools/test/autoplay.lua` + `start_lvl5.lua`, args
  `--fixedseed --frameskip 0 --virtclock`; `tools/test/fn_timing.lua` times named functions;
  `tools/test/float_check.sh` compares double and float builds.

## Decisions
- Runs the game as the shipped export (IN_EXPORT=true), not DEV mode.
- Layout: integer 2x only (240x136 game px at 480x272), original art only, no upscalers. Some HUD at 1x is fine
  (`psp_half`). Board layout in `runtime/lua/psp.lua`; other screens re-laid for 240x136 via `runtime/lua/psp_src.lua`.
  Every screen must fit the PSP screen entirely (no panning).
- Drawing goes through the GE (GPU renderer); don't cut animations unless measurements show they're the laggiest.
- Lua 5.2.4 float build (`third_party/lua-5.2.4`) with setfenv shim; speedups are measured native hot spots,
  frames must stay identical to main.
- Languages: Latin TTFs shipped, CJK fonts only with `--cjk`. Mods, GIF recording, Steam, Discord off.
- Music streamed from the memory stick (ATRAC3 when atracdenc is on PATH), sfx ADPCM.
- CPU clock raised to 333 only when lower; `clock=` in args.txt overrides.

## Status (2026-12-13)
Plays on PSP. PPSSPP PSP-1000, bot play: update ~2.1 ms, draw ~6.7 ms; no leaks (live Lua ~2 MB, C heap ~15 MB).
PPSSPP timing is optimistic: none of the speed work is confirmed on hardware yet (target: PSP Street E1000).

## Open
- Hardware results from the E1000: speed on the board, CPU clock log.
- Turn hitches (~50-180 ms) spread over the AI (get_range), play() setup, dr_piece ~300 us a piece, GC full cycles.
- ~1 GE sync per board frame from pixel reads (pget in shadows, blend-table lights).
