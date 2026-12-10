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

## 3. Desktop build (fast iteration)
```
cmake -B build/pc runtime && cmake --build build/pc -j8
build/pc/sugar            # native 320x180
build/pc/sugar --psp      # PSP layout (2x buffer, 480x272 view)
build/pc/sugar_headless --psp --frames 600 --dump preview --every 60   # screenshots, no window
```

See `PLAN.md` for design notes, status and known limits.
