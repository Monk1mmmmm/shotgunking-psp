#!/usr/bin/env python3
"""Build the runtime's input files from YOUR copy of the game. Nothing from the game is in this repo.

The game folder (default: game/, gitignored) must hold, copied from the Steam install:
    data.sgr            the game archive
    shotgun_king.exe    the engine (Lua prelude chunks + built-in bitmap fonts are read from it)
    lang/               the language files

Writes (default: extracted/, gitignored):
    data/           unpacked archive (code, gfx, sfx, music, fonts)
    exe_lua/        prelude chunks, run verbatim by the runtime (docs/api/system.md 1.2)
    builtin_fonts/  built-in font strings (docs/api/text_fonts.md)
    game.stamp      size+mtime of data.sgr, so a changed archive is re-unpacked

usage: prepare_game.py [game_dir] [out_dir]
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

# prelude chunk file offsets in shotgun_king.exe (NUL-terminated Lua text), in engine run order
EXE_CHUNKS = [0x30bf9c, 0x310f38, 0x311e78, 0x312404, 0x312610]
EXE_SIZE = 7437312   # the Steam build these offsets were taken from


def die(msg):
    sys.stderr.write("error: %s\n" % msg)
    sys.exit(1)


def require_game(game):
    need = ["data.sgr", "shotgun_king.exe", "lang"]
    missing = [n for n in need if not os.path.exists(os.path.join(game, n))]
    if missing:
        die("game folder '%s' is missing %s.\n"
            "Copy them from your Steam install (Shotgun King The Final Checkmate) into that folder."
            % (game, ", ".join(missing)))


def extract_chunks(exe, out):
    d = open(exe, "rb").read()
    if len(d) != EXE_SIZE:
        print("warning: shotgun_king.exe is %d bytes, expected %d; prelude offsets may be wrong" % (len(d), EXE_SIZE))
    os.makedirs(out, exist_ok=True)
    for o in EXE_CHUNKS:
        if d[o - 1] != 0:
            die("no Lua chunk at exe offset 0x%x (different game version?)" % o)
        e = d.index(b"\0", o)
        open(os.path.join(out, "chunk_%08x.lua" % o), "wb").write(d[o:e])


def main(argv):
    game = argv[1] if len(argv) > 1 else os.path.join(ROOT, "game")
    out = argv[2] if len(argv) > 2 else os.path.join(ROOT, "extracted")
    require_game(game)
    sgr = os.path.join(game, "data.sgr")
    st = os.stat(sgr)
    stamp = "v2 %d %d" % (st.st_size, int(st.st_mtime))   # bump v when the unpacked layout changes
    stamp_path = os.path.join(out, "game.stamp")
    data = os.path.join(out, "data")
    if os.path.exists(stamp_path) and open(stamp_path).read() == stamp and os.path.isdir(data):
        print("data.sgr unchanged, keeping", data)
    else:
        from sgr_unpack import parse
        from sgr_decrypt import unpack, decrypt
        import json
        print("unpacking", sgr)
        if os.path.isdir(data):
            shutil.rmtree(data)
        hdr, ents = parse(unpack(open(sgr, "rb").read()))
        idx = {"title": hdr[0], "author": hdr[1], "main": hdr[2], "files": []}
        for name, flag, blob in ents:
            dec = decrypt(blob) if len(blob) >= 4 else blob
            # '*' (glob listing names) is illegal on FAT/NTFS: the runtime maps it to '@'
            parts = [("_up" if x == ".." else x.replace("*", "@")) for x in name.replace("\\", "/").split("/") if x not in ("", ".")]
            path = os.path.join(data, *parts)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            open(path, "wb").write(dec)
            idx["files"].append({"name": name, "flag": flag, "size": len(dec)})
        json.dump(idx, open(os.path.join(data, "_index.json"), "w"), indent=1)
        open(stamp_path, "w").write(stamp)
        print(len(ents), "files")
    exe = os.path.join(game, "shotgun_king.exe")
    extract_chunks(exe, os.path.join(out, "exe_lua"))
    import decode_builtin_fonts as dbf
    dbf.main(["decode_builtin_fonts.py", "--hex", exe, os.path.join(out, "builtin_fonts")])
    print("ready:", out)


if __name__ == "__main__":
    main(sys.argv)
