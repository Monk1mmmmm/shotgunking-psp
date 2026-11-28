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
   - input: map mouse-driven aiming to analog nub + buttons (virtual cursor). Biggest UX design item.
   - Lua: PUC Lua 5.1 + bitop shim (LuaJIT JIT unusable on Allegrex; game expects 5.1 semantics). Doubles = softfloat-ish cost on Allegrex (FPU single only) -> profile; fallback float LUA_NUMBER only if safe.
5. **Asset pipeline** - repack to PSP-friendly format: indexed/4444 textures, swizzled, VRAM budget 2 MB; audio 22-32 kHz mono/stereo; streaming music from MS.
   RAM budget: target PSP Street E1000 (64 MB, ARK CFW) -> ~52 MB user. Test in PPSSPPHeadless (/usr/local/bin).
6. **Perf + controls polish**, saves to `ms0:/PSP/SAVEDATA`, EBOOT.PBP packaging.

## Known limits / risks
- 82 MB assets vs 32/64 MB RAM -> streaming + recompression mandatory.
- Mouse aiming -> nub cursor; UI hit-tests may need tweaks in Lua.
- Steam/Discord calls -> stub.
- Lua perf on 333 MHz MIPS; GC pauses.
- Lua 5.4 in pspdev is wrong version -> build 5.1 (or LuaJIT interpreter-only, -DLUAJIT_DISABLE_JIT, if it builds for psp mips soft-float).
