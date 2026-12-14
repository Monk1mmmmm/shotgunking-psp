# Shotgun King -> PSP (personal experiment)

Reimplements the Sugar engine runtime (C) and runs the original Lua game code on PSP and desktop.
**This repo contains no game assets or code.** You need your own copy of the game (Steam,
*Shotgun King: The Final Checkmate*). Everything extracted stays local and gitignored.

## Requirements
- Linux / WSL, Python 3, CMake >= 3.16, a C compiler
- [pspdev](https://github.com/pspdev/pspdev) toolchain (PSP build)
- SDL3 (optional, desktop window build only)
- PPSSPP to test without hardware; a real PSP needs custom firmware (e.g. ARK)

```
export PSPDEV=$HOME/pspdev
export PATH=$PSPDEV/bin:$PATH
```

## Easiest: the browser converter
Open the [converter page](https://monk1mmmmm.github.io/shotgunking-psp/) in a desktop browser, pick your game
folder and press Convert. It takes about 15 s and gives `SHOTGUNKING.zip`: unzip it to the root of the memory
stick. The zip has the game (`EBOOT.PBP`, with the XMB icon, background and title music), the converted data and
your language files. Everything runs in the browser tab; nothing is uploaded. See [web/README.md](web/README.md).

The steps below build everything yourself instead.

## 1. Game files
Copy these from the Steam install into `game/`:
```
mkdir -p game
cp -r "<steam>/Shotgun King The Final Checkmate/"{data.sgr,shotgun_king.exe,lang} game/
python3 tools/prepare_game.py        # unpacks into extracted/
```

## 2. PSP build
```
psp-cmake -B build/psp runtime
cmake --build build/psp -j8          # -> build/psp/EBOOT.PBP
python3 tools/package_psp.py         # -> build/psp_game/PSP (add --cjk to ship CJK fonts)
```
Copy `build/psp_game/PSP` to the memory stick root (or open
`PSP/GAME/SHOTGUNKING/EBOOT.PBP` in PPSSPP). Saves: `ms0:/PSP/SAVEDATA/SHOTGUNKING`.

Debug hooks: an `args.txt` next to `EBOOT.PBP` adds arguments (`--perf`, `--apitime`,
`--press "frame:btn:len,..."`).

CPU clock (**untested on real hardware**): at startup the game reads the CPU clock and raises it to
333/333/166 MHz only if it is lower; a clock that your CFW or a plugin set higher is never lowered. To change this,
put one of these in `args.txt`: `clock=keep` leaves the clock alone, `clock=222`, `clock=266`, `clock=300` or
`clock=333` sets that CPU clock (bus = half of it). Add `--log log.txt` to `args.txt` to see `[clock]` lines with the
clock before and after, which shows whether ARK's own clock setting overrides the game's.

## 3. Desktop build (fast iteration)
```
cmake -B build/pc runtime && cmake --build build/pc -j8
build/pc/sugar            # native 320x180
build/pc/sugar --psp      # PSP layout (2x buffer, 480x272 view)
build/pc/sugar_headless --psp --frames 600 --dump preview --every 60   # screenshots, no window
```

See `PLAN.md` for design notes, status and known limits.

## Releases

`.github/workflows/release.yml` builds the engine `EBOOT.PBP` and publishes it as a GitHub release
(`shotgunking-psp-engine-<tag>.zip`, never game data). Start it either way:

- push a tag: `git tag v0.4.0 && git push origin v0.4.0`;
- or Actions -> release -> Run workflow, pick the branch and type the tag (the tag is made on that branch).

The release text is a standard intro plus `docs/releases/<tag>.md` if it exists (its first `# ` line becomes the
release title), otherwise the commit subjects since the previous tag. Write that file before tagging.
If the release already exists, the workflow only replaces its zip.
