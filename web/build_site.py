#!/usr/bin/env python3
"""Assemble the browser converter (static site, GitHub Pages) into OUTDIR.

    web/build_site.py OUTDIR [--eboot build/psp/EBOOT.PBP] [--src-cache DIR]

The site holds no game data. It has:
    index.html app.js convert.js worker.js png.js zip.js style.css   the page (web/)
    wasm/skaudio.{mjs,wasm}     web/native/skaudio.c + stb_vorbis + libvorbis/libogg: sfx -> ADPCM, music -> 32 kHz
                                Vorbis, the XMB music clip
    wasm/atracdenc.{mjs,wasm}   the atracdenc ATRAC3 encoder (LGPL-2.1) for SND0.AT3, with web/native/pcm_io_wav.cpp
                                in place of its libsndfile input
    runtime/lua/psp.lua, psp_src.lua   copied into the PSP folder by the page
    EBOOT.PBP, eboot.json       the PSP build (no game data) when --eboot is given; the page adds the XMB art and music
    licenses/                   atracdenc / libgha / libvorbis / libogg licences

Needs Emscripten (emcc) on PATH, EMSCRIPTEN_VERSION below; git fetches the pinned encoder sources into
--src-cache (default build/web_src).
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys

EMSCRIPTEN_VERSION = "7.0.5"
SOURCES = {   # name: (git url, tag or commit), fetched at build time, never committed
    "ogg": ("https://github.com/xiph/ogg", "v1.3.6"),
    "vorbis": ("https://github.com/xiph/vorbis", "v1.3.7"),
    "atracdenc": ("https://github.com/dcherednik/atracdenc", "cb170709f836cb43dc0312455188c791159d81dc"),
    "libgha": ("https://github.com/dcherednik/libgha", "00a95243254cfb1e43b05888ebc68e9aa401507a"),
}
PAGE = ["index.html", "app.js", "convert.js", "worker.js", "png.js", "zip.js", "style.css"]
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEB = os.path.join(ROOT, "web")

VORBIS_LIB = ["analysis", "bitrate", "block", "codebook", "envelope", "floor0", "floor1", "info", "lookup", "lpc",
              "lsp", "mapping0", "mdct", "psy", "registry", "res0", "sharedbook", "smallft", "synthesis", "vorbisenc",
              "window"]
ATRAC_CXX = ["wav", "aea", "env", "transient_detector", "transient_spectral_upsampler", "atrac1denc",
             "atrac/at1/atrac1", "atrac/at1/atrac1_bitalloc", "atrac/at1/atrac1_dequantiser", "atrac/atrac_scale",
             "atrac/atrac_enc_cache", "atrac/atrac_psy_common", "oma", "rm", "at3", "raw", "atrac3denc",
             "atrac/at3/atrac3", "atrac/at3/atrac3_bitstream", "atrac/at3p/at3p", "atrac/at3p/at3p_bitstream",
             "atrac/at3p/at3p_gha", "atrac/at3p/at3p_mdct", "atrac/at3p/at3p_tables", "lib/mdct/mdct",
             "lib/bs_encode/encode", "qmf/qmf", "lib/bitstream/bitstream", "main", "help"]
ATRAC_C = ["atrac/atrac3plus_pqf/atrac3plus_pqf", "atrac/at3p/ff/atrac3plusdsp", "lib/liboma/src/liboma",
           "lib/fft/kissfft_impl/kiss_fft", "lib/fft/kissfft_impl/tools/kiss_fftr"]
OGG_TYPES = """#ifndef __CONFIG_TYPES_H__
#define __CONFIG_TYPES_H__
#include <stdint.h>
typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
#endif
"""
# ES module factory usable in browsers, workers and Node; main() run on demand (callMain), files via FS
EM_COMMON = ["-O3", "-sMODULARIZE=1", "-sEXPORT_ES6=1", "-sENVIRONMENT=web,worker,node", "-sINVOKE_RUN=0",
             "-sEXIT_RUNTIME=0", "-sALLOW_MEMORY_GROWTH=1", "-sMAXIMUM_MEMORY=2gb",
             "-sEXPORTED_RUNTIME_METHODS=callMain,FS", "-sFORCE_FILESYSTEM=1"]


def run(cmd, **kw):
    r = subprocess.run(cmd, **kw)
    if r.returncode:
        sys.exit("build_site: failed: %s" % " ".join(cmd[:4]))


def fetch(cache, name):
    url, rev = SOURCES[name]
    d = os.path.join(cache, name)
    stamp = os.path.join(d, ".rev")
    if os.path.exists(stamp) and open(stamp).read() == rev:
        return d
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    run(["git", "init", "-q"], cwd=d)
    run(["git", "fetch", "-q", "--depth", "1", url, rev], cwd=d)
    run(["git", "checkout", "-q", "FETCH_HEAD"], cwd=d)
    open(stamp, "w").write(rev)
    return d


def check_emcc():
    emcc = shutil.which("emcc")
    if not emcc:
        sys.exit("build_site: emcc not found (Emscripten %s: emsdk install %s && emsdk activate %s)"
                 % ((EMSCRIPTEN_VERSION,) * 3))
    ver = subprocess.run([emcc, "--version"], capture_output=True, text=True).stdout
    m = re.search(r"\) (\d+\.\d+\.\d+)", ver)
    if not m or m.group(1) != EMSCRIPTEN_VERSION:
        print("build_site: warning: emcc %s, tested with %s" % (m.group(1) if m else "?", EMSCRIPTEN_VERSION))


def build_skaudio(cache, out):
    ogg, vorbis = fetch(cache, "ogg"), fetch(cache, "vorbis")
    inc = os.path.join(cache, "ogg_inc")
    os.makedirs(os.path.join(inc, "ogg"), exist_ok=True)
    for h in ("ogg.h", "os_types.h"):
        shutil.copy(os.path.join(ogg, "include", "ogg", h), os.path.join(inc, "ogg", h))
    open(os.path.join(inc, "ogg", "config_types.h"), "w").write(OGG_TYPES)
    src = [os.path.join(WEB, "native", "skaudio.c")]
    src += [os.path.join(vorbis, "lib", f + ".c") for f in VORBIS_LIB]
    src += [os.path.join(ogg, "src", f + ".c") for f in ("bitwise", "framing")]
    run(["emcc"] + EM_COMMON + ["-w", "-I" + inc, "-I" + os.path.join(vorbis, "include"),
         "-I" + os.path.join(vorbis, "lib"), "-I" + os.path.join(ROOT, "third_party", "stb"),
         "-sEXPORT_NAME=SkAudio", "-o", os.path.join(out, "skaudio.mjs")] + src)


def build_atracdenc(cache, out):
    a = fetch(cache, "atracdenc")
    gha = fetch(cache, "libgha")
    s = os.path.join(a, "src")
    inc = ["-I" + s, "-I" + os.path.join(s, "lib"), "-I" + os.path.join(s, "lib", "liboma", "include"),
           "-I" + os.path.join(s, "lib", "fft", "kissfft_impl"), "-I" + os.path.join(cache, "gha_root"),
           "-I" + os.path.join(gha, "include")]
    # atracdenc includes libgha (a git submodule there) as <libgha/include/libgha.h>, libgha itself as
    # <include/libgha.h>
    root = os.path.join(cache, "gha_root")
    os.makedirs(root, exist_ok=True)
    link = os.path.join(root, "libgha")
    if not os.path.exists(link):
        os.symlink(gha, link)
    objdir = os.path.join(cache, "atracdenc_obj")
    shutil.rmtree(objdir, ignore_errors=True)
    os.makedirs(objdir)
    objs = []

    def cc(path, extra):
        o = os.path.join(objdir, "%d.o" % len(objs))
        is_cxx = path.endswith(".cpp")
        # libc++ needs explicit <cerrno> / <type_traits> where libstdc++ pulls them in
        run(["em++" if is_cxx else "emcc", "-O3", "-w", "-fexceptions"] + (["-std=c++17", "-include", "cerrno", "-include", "type_traits"] if is_cxx else [])
            + inc + extra + ["-c", path, "-o", o])
        objs.append(o)
    for f in ATRAC_CXX:
        cc(os.path.join(s, f + ".cpp"), [])
    cc(os.path.join(WEB, "native", "pcm_io_wav.cpp"), [])
    for f in ATRAC_C:
        cc(os.path.join(s, f + ".c"), ["-Dkiss_fft_scalar=float"])
    for f in ("gha", "sle"):
        cc(os.path.join(gha, "src", f + ".c"), ["-ffp-contract=off", "-Dkiss_fft_scalar=float",
                                                  "-DLIBGHA_HAVE_ALLOCA_H", "-I" + gha])
    run(["em++"] + EM_COMMON + ["-fexceptions", "-sEXPORT_NAME=AtracDEnc", "-o",
                                os.path.join(out, "atracdenc.mjs")] + objs)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("outdir")
    ap.add_argument("--eboot", help="the PSP build to serve with the page (no game data in it)")
    ap.add_argument("--eboot-tag", default="", help="label shown on the page for that EBOOT (e.g. a commit)")
    ap.add_argument("--src-cache", default=os.path.join(ROOT, "build", "web_src"))
    ap.add_argument("--skip-wasm", action="store_true", help="page files only (keep OUTDIR/wasm)")
    a = ap.parse_args(argv)
    out = os.path.abspath(a.outdir)
    os.makedirs(out, exist_ok=True)
    for f in PAGE:
        shutil.copy(os.path.join(WEB, f), os.path.join(out, f))
    open(os.path.join(out, ".nojekyll"), "w").close()
    lua = os.path.join(out, "runtime", "lua")
    os.makedirs(lua, exist_ok=True)
    for f in ("psp.lua", "psp_src.lua"):
        shutil.copy(os.path.join(ROOT, "runtime", "lua", f), os.path.join(lua, f))
    if a.eboot:
        shutil.copy(a.eboot, os.path.join(out, "EBOOT.PBP"))
        json.dump({"tag": a.eboot_tag}, open(os.path.join(out, "eboot.json"), "w"))
    if not a.skip_wasm:
        check_emcc()
        cache = os.path.abspath(a.src_cache)
        os.makedirs(cache, exist_ok=True)
        wasm = os.path.join(out, "wasm")
        os.makedirs(wasm, exist_ok=True)
        build_skaudio(cache, wasm)
        build_atracdenc(cache, wasm)
        lic = os.path.join(out, "licenses")
        os.makedirs(lic, exist_ok=True)
        for name, f in (("atracdenc", "LICENSE"), ("libgha", "LICENSE"), ("vorbis", "COPYING"), ("ogg", "COPYING")):
            shutil.copy(os.path.join(cache, name, f), os.path.join(lic, name + ".txt"))
    print("site written to", out)


if __name__ == "__main__":
    main(sys.argv[1:])
