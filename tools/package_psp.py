#!/usr/bin/env python3
"""Make the PSP game folder from YOUR copy of the game (see prepare_game.py) and the built EBOOT.

    tools/package_psp.py [--game game/] [--out build/psp_game] [--cjk] [--music-rate 32000] [--music-q 2]
                         [--no-convert]

Output: <out>/PSP/GAME/SHOTGUNKING/  -> copy the PSP folder to the memory stick root.
    EBOOT.PBP
    extracted/data.pak        the archive in one file (runtime/src/vfs.c): sfx as IMA-ADPCM WAV (4x smaller, decoded
                              while mixing), music re-encoded to <music-rate> Hz vorbis (streamed from the stick)
    extracted/exe_lua, extracted/builtin_fonts, runtime/lua/psp*.lua, lang/
CJK TTF fonts (indienovaBC, Galmuri11, LanaPixel: ~15 MB) are left out unless --cjk; the PSP language menu then
hides the languages that need them (runtime/lua/psp.lua reads extracted/data/psp_fonts.txt).
"""
import argparse
import os
import struct
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import prepare_game  # noqa: E402

CJK_FONTS = {"indienovaBC.ttf", "Galmuri11.ttf", "LanaPixel.ttf"}


def ffmpeg(args):
    r = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y"] + args)
    if r.returncode:
        raise SystemExit("ffmpeg failed: %r" % args)


def conv_sfx(src, dst):
    # mono 22 kHz 16-bit -> IMA ADPCM, 1024-byte blocks (2041 samples) so a voice can start anywhere cheaply
    ffmpeg(["-i", src, "-ac", "1", "-ar", "22050", "-c:a", "adpcm_ima_wav", "-block_size", "1024", dst])


def conv_music(src, dst, rate, q):
    ffmpeg(["-i", src, "-ar", str(rate), "-c:a", "libvorbis", "-q:a", str(q), dst])


def ogg_info(path):
    """(samples, rate | channels << 24) from the last page's granule position and the identification header"""
    d = open(path, "rb").read()
    last = d.rfind(b"OggS")
    samples = struct.unpack_from("<q", d, last + 6)[0] if last >= 0 else 0
    i = d.find(b"\x01vorbis")
    if i < 0 or samples <= 0:
        return 0, 0
    ch, rate = d[i + 11], struct.unpack_from("<I", d, i + 12)[0]
    return samples, rate | ch << 24


def write_pak(src, out):
    """SKPK pack read by runtime/src/vfs.c: u32 count, entries {u16 len, name, u32 off, size, x0, x1}, data"""
    files = []
    for base, _, fs in os.walk(src):
        for f in fs:
            p = os.path.join(base, f)
            files.append((os.path.relpath(p, src).replace(os.sep, "/"), p))
    files.sort()
    index_size = 8 + sum(2 + len(n.encode()) + 16 for n, _ in files)
    off = (index_size + 63) & ~63
    entries, blobs = [], []
    for name, p in files:
        size = os.path.getsize(p)
        x0 = x1 = 0
        if name.lower().endswith(".ogg"):
            x0, x1 = ogg_info(p)
        entries.append((name, off, size, x0, x1))
        blobs.append((off, p))
        off = (off + size + 63) & ~63
    with open(out, "wb") as o:
        o.write(b"SKPK" + struct.pack("<I", len(entries)))
        for name, of, size, x0, x1 in entries:
            nb = name.encode()
            o.write(struct.pack("<H", len(nb)) + nb + struct.pack("<IIII", of, size, x0, x1))
        for of, p in blobs:
            o.write(b"\0" * (of - o.tell()))
            o.write(open(p, "rb").read())
    print("pack: %s (%d files, %.1f MB)" % (out, len(entries), off / 1e6))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default=os.path.join(ROOT, "game"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "psp_game"))
    ap.add_argument("--eboot", default=os.path.join(ROOT, "build", "psp", "EBOOT.PBP"))
    ap.add_argument("--cjk", action="store_true", help="include the CJK fonts (+15 MB, more RAM when used)")
    ap.add_argument("--music-rate", type=int, default=32000)
    ap.add_argument("--music-q", type=float, default=2)
    ap.add_argument("--no-convert", action="store_true", help="copy audio as is (quick test builds)")
    a = ap.parse_args()

    prepare_game.require_game(a.game)
    if not os.path.exists(a.eboot):
        raise SystemExit("error: %s not built (psp-cmake -B build/psp runtime && cmake --build build/psp)" % a.eboot)
    ext = os.path.join(ROOT, "extracted")
    prepare_game.main(["prepare_game.py", a.game, ext])

    dst = os.path.join(a.out, "PSP", "GAME", "SHOTGUNKING")
    os.makedirs(dst, exist_ok=True)
    shutil.copy2(a.eboot, os.path.join(dst, "EBOOT.PBP"))
    for sub in ("exe_lua", "builtin_fonts"):
        d = os.path.join(dst, "extracted", sub)
        shutil.rmtree(d, ignore_errors=True)
        shutil.copytree(os.path.join(ext, sub), d)
    os.makedirs(os.path.join(dst, "runtime", "lua"), exist_ok=True)
    for f in ("psp.lua", "psp_src.lua"):
        shutil.copy2(os.path.join(ROOT, "runtime", "lua", f), os.path.join(dst, "runtime", "lua", f))
    shutil.rmtree(os.path.join(dst, "lang"), ignore_errors=True)
    shutil.copytree(os.path.join(a.game, "lang"), os.path.join(dst, "lang"))

    # converted files are cached in build/psp_cache; the PSP folder only gets the pack
    src_data, dst_data = os.path.join(ext, "data"), os.path.join(ROOT, "build", "psp_cache", "data")
    jobs, fonts = [], []
    for base, dirs, files in os.walk(src_data):
        rel = os.path.relpath(base, src_data)
        for f in files:
            s, d = os.path.join(base, f), os.path.join(dst_data, rel, f)
            os.makedirs(os.path.dirname(d), exist_ok=True)
            low = f.lower()
            if rel.replace("\\", "/") == "assets/fonts" and f in CJK_FONTS and not a.cjk:
                if os.path.exists(d):
                    os.remove(d)
                continue
            if rel.replace("\\", "/") == "assets/fonts" and low.endswith(".ttf"):
                fonts.append(os.path.splitext(f)[0])
            if a.no_convert or not (low.endswith(".wav") or low.endswith(".ogg")) or "@" in f:
                if not os.path.exists(d) or os.path.getsize(d) != os.path.getsize(s) or a.no_convert:
                    shutil.copy2(s, d)
                continue
            if os.path.exists(d) and os.path.getmtime(d) >= os.path.getmtime(s):
                continue   # already converted
            if low.endswith(".wav"):
                jobs.append((conv_sfx, s, d))
            else:
                jobs.append((conv_music, s, d, a.music_rate, a.music_q))
    open(os.path.join(dst_data, "psp_fonts.txt"), "w").write("\n".join(sorted(fonts)) + "\n")
    print("converting %d audio files..." % len(jobs))
    with ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        list(ex.map(lambda j: j[0](*j[1:]), jobs))

    write_pak(dst_data, os.path.join(dst, "extracted", "data.pak"))
    shutil.rmtree(os.path.join(dst, "extracted", "data"), ignore_errors=True)

    total = 0
    for base, _, files in os.walk(dst):
        total += sum(os.path.getsize(os.path.join(base, f)) for f in files)
    print("PSP folder: %s (%.1f MB). Copy %s to the memory stick root."
          % (dst, total / 1e6, os.path.join(a.out, "PSP")))


if __name__ == "__main__":
    main()
