#!/usr/bin/env python3
"""Make the PSP game folder from YOUR copy of the game (see prepare_game.py) and the built EBOOT.

    tools/package_psp.py [--game game/] [--out build/psp_game] [--cjk] [--music at3|vorbis]
                         [--music-rate 32000] [--music-q 2] [--no-convert]

Output: <out>/PSP/GAME/SHOTGUNKING/  -> copy the PSP folder to the memory stick root.
    EBOOT.PBP                 with XMB icon/background (Pillow) and music (atracdenc, optional) from your title art;
                              your own game/xmb/icon0.* (144x80) and game/xmb/pic1.* (480x272) are used instead
    extracted/data.pak        the archive in one file (runtime/src/vfs.c): sfx as IMA-ADPCM WAV (4x smaller, decoded
                              while mixing), music as ATRAC3 LP2 (--music at3, the default when atracdenc is on
                              PATH: decoded by the PSP's Media Engine) or <music-rate> Hz vorbis (decoded by the
                              CPU), streamed from the stick either way
    extracted/exe_lua, extracted/builtin_fonts, runtime/lua/psp*.lua, lang/
CJK TTF fonts (indienovaBC, Galmuri11: ~13.7 MB) are left out unless --cjk; the PSP language menu then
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

CJK_FONTS = {"indienovaBC.ttf", "Galmuri11.ttf"}


def ffmpeg(args):
    r = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y"] + args)
    if r.returncode:
        raise SystemExit("ffmpeg failed: %r" % args)


def conv_sfx(src, dst):
    # mono 22 kHz 16-bit -> IMA ADPCM, 1024-byte blocks (2041 samples) so a voice can start anywhere cheaply
    ffmpeg(["-i", src, "-ac", "1", "-ar", "22050", "-c:a", "adpcm_ima_wav", "-block_size", "1024", dst])


def conv_music(src, dst, rate, q):
    ffmpeg(["-i", src, "-ar", str(rate), "-c:a", "libvorbis", "-q:a", str(q), dst])


def riff_chunks(b):
    c, o = {}, 12
    while o + 8 <= len(b):
        n = struct.unpack_from("<I", b, o + 4)[0]
        c[bytes(b[o:o + 4])] = (o + 8, n)
        o += 8 + n + (n & 1)
    return c


def finish_at3(data, loop):
    """atracdenc's RIFF -> what sceAtrac plays: fact = (samples, encoder delay >= 2048); with loop, a WAV 'smpl'
    chunk with one loop over the whole clip (the XMB stays silent without it). As ftl-psp tools/pbp_art.py
    finish_snd0. In-game music needs no smpl chunk: the runtime loops it (runtime/src/music_at3.c)."""
    b = bytearray(data)
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        raise ValueError("encoder output is not RIFF/WAVE")
    c = riff_chunks(b)
    if not {b"fmt ", b"fact", b"data"} <= c.keys():
        raise ValueError("ATRAC3 RIFF lacks fmt/fact/data")
    fo, fl = c[b"fact"]
    fmt = c[b"fmt "][0]
    tag, ch, rate = struct.unpack_from("<HHI", b, fmt)
    align = struct.unpack_from("<H", b, fmt + 12)[0]
    if (tag, ch, rate, align) != (0x270, 2, 44100, 384) or fl < 8:
        raise ValueError("expected ATRAC3 LP2 stereo 44.1 kHz, got tag %#x ch %d %d Hz align %d" % (tag, ch, rate, align))
    if b"smpl" in c:
        return bytes(b)
    delay = max(2048, struct.unpack_from("<I", b, fo + 4)[0])
    total = c[b"data"][1] // align * 1024 - delay - 69   # 1024 samples per LP2 frame
    struct.pack_into("<II", b, fo, total, delay)
    if not loop:
        return bytes(b)
    # smpl: manufacturer, product, sample period (ns), MIDI note, pitch fraction, SMPTE format, SMPTE offset,
    # loop count, sampler data; loop: id, type (forward), start, end, fraction, play count (0 = forever)
    body = struct.pack("<15I", 0, 0, 22676, 60, 0, 0, 0, 1, 24, 0, 0, delay, total + delay - 1, 0, 0)
    at = fo + fl + (fl & 1)
    b[at:at] = b"smpl" + struct.pack("<I", len(body)) + body
    struct.pack_into("<I", b, 4, len(b) - 8)
    return bytes(b)


def conv_music_at3(src, dst):
    """ATRAC3 LP2 (132 kbit/s stereo 44.1 kHz) under the track's .ogg name: the runtime tells it by the pack index"""
    wav, at3 = dst + ".tmp.wav", dst + ".tmp.at3"
    try:
        ffmpeg(["-i", src, "-ac", "2", "-ar", "44100", "-c:a", "pcm_s16le", wav])
        subprocess.run([shutil.which("atracdenc"), "-e", "atrac3", "--container", "riff", "-i", wav, "-o", at3],
                       check=True, stdout=subprocess.DEVNULL)
        data = finish_at3(open(at3, "rb").read(), False)
        open(dst, "wb").write(data)
    finally:
        for f in (wav, at3):
            if os.path.exists(f):
                os.remove(f)


def at3_info(path):
    """(samples, 44100 | channels << 24 | 1 << 30) of an ATRAC3 RIFF: bit 30 tells the runtime it is ATRAC3"""
    b = open(path, "rb").read(4096)
    c = riff_chunks(b)
    if b"fact" not in c or b"fmt " not in c:
        return 0, 0
    ch, rate = struct.unpack_from("<HI", b, c[b"fmt "][0] + 2)
    return struct.unpack_from("<I", b, c[b"fact"][0])[0], rate | ch << 24 | 1 << 30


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
            with open(p, "rb") as f:
                riff = f.read(4) == b"RIFF"
            x0, x1 = at3_info(p) if riff else ogg_info(p)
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


def xmb_user_image(game, name, size, tmp, fit):
    """game/xmb/<name>.* (your own images, any format Pillow or ffmpeg reads) -> <size> PNG.
    fit: scale to fit and pad with transparency; else scale to cover and crop the centre."""
    d = os.path.join(game, "xmb")
    src = next((os.path.join(d, f) for f in sorted(os.listdir(d)) if os.path.splitext(f)[0].lower() == name), None) \
        if os.path.isdir(d) else None
    if not src:
        return None
    from PIL import Image
    try:
        im = Image.open(src)
        im.load()
    except Exception:   # e.g. AVIF without a Pillow plugin: let ffmpeg decode it
        png = os.path.join(tmp, name + "_src.png")
        ffmpeg(["-i", src, png])
        im = Image.open(png)
    im = im.convert("RGBA")
    w, h = size
    k = (min if fit else max)(w / im.width, h / im.height)
    im = im.resize((max(1, round(im.width * k)), max(1, round(im.height * k))), Image.LANCZOS)
    out = Image.new("RGBA", size, (0, 0, 0, 0))
    out.paste(im, ((w - im.width) // 2, (h - im.height) // 2))
    path = os.path.join(tmp, name.upper() + ".PNG")
    (out if fit else out.convert("RGB")).save(path)
    print("xmb: %s from %s" % (name.upper(), src))
    return path


def xmb_art(ext, tmp):
    """ICON0.PNG (144x80: the title logo at 1x) and PIC1.PNG (480x272: the title backdrop at 2x, the PSP title
    window x 20..260) cut from YOUR copy's gfx/title.png, laid out as menu.lua's init_menu draws it."""
    try:
        from PIL import Image
    except ImportError:
        print("xmb: Pillow not installed (pip install pillow): no ICON0/PIC1")
        return None, None
    t = Image.open(os.path.join(ext, "data", "assets", "gfx", "title.png"))
    if t.mode != "P":
        print("xmb: unexpected title.png format: no ICON0/PIC1")
        return None, None
    pal = t.getpalette()

    def layer(size, parts):
        im = Image.new("P", size, 0)
        im.putpalette(pal)
        for sx, sy, sw, sh, dx, dy in parts:
            piece = t.crop((sx, sy, sx + sw, sy + sh))
            im.paste(piece, (dx, dy), piece.point(lambda v: 255 if v else 0, "L"))
        return im
    # sky, castle (y 17), small trees (0, 151), trees (115, 73)
    bg = layer((320, 180), [(0, 0, 320, 180, 0, 0), (0, 189, 307, 163, 0, 17),
                            (463, 216, 49, 29, 0, 151), (307, 245, 205, 107, 115, 73)])
    pic1 = os.path.join(tmp, "PIC1.PNG")
    bg.crop((20, 0, 260, 136)).resize((480, 272), Image.NEAREST).convert("RGB").save(pic1)
    logo = t.crop((320, 0, 464, 80)).convert("RGBA")
    px = logo.load()
    idx = t.crop((320, 0, 464, 80)).load()
    for y in range(80):
        for x in range(144):
            if idx[x, y] == 0:
                px[x, y] = (0, 0, 0, 0)
    icon0 = os.path.join(tmp, "ICON0.PNG")
    logo.save(icon0)
    return icon0, pic1


# XMB music (SND0.AT3). The XMB plays it from a small buffer: a 25 s / ~414 KB clip stayed silent on hardware,
# 16 s / ~265 KB played (notes of github.com/robvagin/psp-game-preview-crop, MIT, as used by ftl-psp). ATRAC3 LP2
# is 132 kbit/s, so 20 s is ~330 KB. It also needs the RIFF fact encoder delay and a smpl loop chunk (finish_snd0).
# Same clip as the browser converter (web/convert.js SND0).
SND0_SECONDS, SND0_FADE, SND0_MAX = 20, 3, 400 * 1024


def finish_snd0(data):
    """SND0.AT3 for the XMB: fact delay and a smpl loop (finish_at3)"""
    return finish_at3(data, True)


def xmb_snd0(ext, tmp):
    """SND0.AT3: 20 s of the title music as ATRAC3 LP2, if the free encoder atracdenc is on PATH
    (github.com/dcherednik/atracdenc); ffmpeg has no ATRAC3 encoder. The browser converter has it built in."""
    enc = shutil.which("atracdenc")
    if not enc:
        print("xmb: atracdenc not found on PATH: no XMB music (SND0.AT3)")
        return None
    wav, at3 = os.path.join(tmp, "snd0.wav"), os.path.join(tmp, "SND0.AT3")
    ffmpeg(["-i", os.path.join(ext, "data", "assets", "music", "title_A.ogg"), "-t", str(SND0_SECONDS),
            "-af", "afade=t=in:d=0.3,afade=t=out:st=%d:d=%d" % (SND0_SECONDS - SND0_FADE, SND0_FADE),
            "-ac", "2", "-ar", "44100", "-c:a", "pcm_s16le", wav])
    r = subprocess.run([enc, "-e", "atrac3", "--container", "riff", "-i", wav, "-o", at3], stdout=subprocess.DEVNULL)
    if r.returncode or not os.path.exists(at3):
        print("xmb: atracdenc failed: no XMB music")
        return None
    try:
        data = finish_snd0(open(at3, "rb").read())
    except ValueError as e:
        print("xmb: %s: no XMB music" % e)
        return None
    if len(data) > SND0_MAX:
        print("xmb: SND0.AT3 is %d bytes, over the XMB's limit: no XMB music" % len(data))
        return None
    open(at3, "wb").write(data)
    return at3


def xmb_eboot(eboot, out, ext, game, no_snd0):
    """Repack the built EBOOT.PBP with XMB art and music made from the user's game files (never shipped)."""
    import tempfile
    pack, unpack = shutil.which("pack-pbp"), shutil.which("unpack-pbp")
    if not pack or not unpack:
        print("xmb: pack-pbp/unpack-pbp (pspdev) not on PATH: EBOOT without XMB art")
        shutil.copy2(eboot, out)
        return
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([unpack, os.path.abspath(eboot)], cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        icon0, pic1 = xmb_art(ext, tmp)
        try:   # your own images in game/xmb/ (icon0.*, pic1.*) win over the ones cut from title.png
            icon0 = xmb_user_image(game, "icon0", (144, 80), tmp, True) or icon0
            pic1 = xmb_user_image(game, "pic1", (480, 272), tmp, False) or pic1
        except ImportError:
            pass
        snd0 = None if no_snd0 else xmb_snd0(ext, tmp)
        n = lambda p: p or "NULL"
        subprocess.run([pack, os.path.abspath(out), os.path.join(tmp, "PARAM.SFO"), n(icon0), "NULL", "NULL",
                        n(pic1), n(snd0), os.path.join(tmp, "DATA.PSP"), "NULL"], check=True, stdout=subprocess.DEVNULL)
    print("xmb: EBOOT.PBP with%s icon, background%s" % ("" if icon0 else "out", ", music" if snd0 else ""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default=os.path.join(ROOT, "game"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "psp_game"))
    ap.add_argument("--eboot", default=os.path.join(ROOT, "build", "psp", "EBOOT.PBP"))
    ap.add_argument("--cjk", action="store_true", help="include the CJK fonts (+13.7 MB, more RAM when used)")
    ap.add_argument("--music", choices=("at3", "vorbis"), default=None,
                    help="music format: at3 (Media Engine decode; default when atracdenc is on PATH) or vorbis")
    ap.add_argument("--music-rate", type=int, default=32000)
    ap.add_argument("--music-q", type=float, default=2)
    ap.add_argument("--no-snd0", action="store_true", help="no XMB music even if atracdenc is installed")
    ap.add_argument("--no-convert", action="store_true", help="copy audio as is (quick test builds)")
    a = ap.parse_args()

    if a.music is None:
        a.music = "at3" if shutil.which("atracdenc") else "vorbis"
        if a.music == "vorbis":
            print("music: atracdenc not found on PATH: vorbis music (decoded by the CPU). "
                  "With atracdenc (github.com/dcherednik/atracdenc) music is ATRAC3, decoded by the Media Engine.")
    elif a.music == "at3" and not shutil.which("atracdenc"):
        raise SystemExit("error: --music at3 needs atracdenc on PATH (github.com/dcherednik/atracdenc)")
    prepare_game.require_game(a.game)
    if not os.path.exists(a.eboot):
        raise SystemExit("error: %s not built (psp-cmake -B build/psp runtime && cmake --build build/psp)" % a.eboot)
    ext = os.path.join(ROOT, "extracted")
    prepare_game.main(["prepare_game.py", a.game, ext])

    dst = os.path.join(a.out, "PSP", "GAME", "SHOTGUNKING")
    os.makedirs(dst, exist_ok=True)
    xmb_eboot(a.eboot, os.path.join(dst, "EBOOT.PBP"), ext, a.game, a.no_snd0)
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
                with open(d, "rb") as f:
                    riff = f.read(4) == b"RIFF"
                if low.endswith(".wav") or riff == (a.music == "at3"):
                    continue   # already converted (to the chosen music format)
            if low.endswith(".wav"):
                jobs.append((conv_sfx, s, d))
            else:
                jobs.append((conv_music_at3, s, d) if a.music == "at3" else (conv_music, s, d, a.music_rate, a.music_q))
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
