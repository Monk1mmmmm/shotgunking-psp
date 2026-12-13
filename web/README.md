# Browser converter (GitHub Pages)

A static page that makes the PSP game folder from the user's own copy of the game, like
`tools/prepare_game.py` + `tools/package_psp.py` but in the browser, with nothing to install. The user picks their
game folder (`data.sgr`, `shotgun_king.exe`, `lang/`); everything runs in the tab, nothing is uploaded and the
site holds no game data. The result is one download, `SHOTGUNKING.zip`, holding `PSP/GAME/SHOTGUNKING/`.

Live at https://monk1mmmmm.github.io/shotgunking-psp/ once Pages is on (Settings, Pages, Source: GitHub Actions).
`.github/workflows/pages.yml` builds the EBOOT and the site and deploys it on every push to `main`.

Modelled on ftl-psp's converter (`web/` there), with two differences: the pipeline is JavaScript plus two small
WebAssembly programs instead of Python under Pyodide (no 30 MB download; the slow parts are the sgr XOR and audio,
which want native speed), and it makes the **XMB music**, which ftl-psp's page leaves out (its SND0 needs atracdenc,
which it only runs offline).

## Pieces

| File | Role |
|---|---|
| `index.html`, `app.js`, `style.css` | page: folder picker, XMB art fetch and preview, options, progress, zip download |
| `convert.js` | the packaging: sgr decrypt + unpack, exe prelude chunks and built-in fonts, CJK font filter, `data.pak` (SKPK), EBOOT.PBP section rewrite, SND0 RIFF fix, title-screen XMB art. Same output as the Python tools |
| `worker.js` | audio worker (the page runs one per CPU core): calls the WebAssembly below on one file |
| `png.js`, `zip.js` | PNG read / write, stored ZIP writer |
| `native/skaudio.c` | sfx WAV -> IMA ADPCM (22050 Hz mono, 1024-byte blocks), whole music tracks -> 44.1 kHz WAV for atracdenc (in-game music is ATRAC3 LP2, decoded by the PSP's Media Engine; the page's checkbox off: 32 kHz Vorbis q2), the 20 s XMB clip. stb_vorbis decodes, libvorbis encodes, own resampler |
| `native/pcm_io_wav.cpp` | WAV input for atracdenc in place of libsndfile |
| `build_site.py` | fetches the pinned libogg / libvorbis / atracdenc sources, builds both with Emscripten, assembles the site (+ `runtime/lua/psp*.lua`, `EBOOT.PBP` + `eboot.json`) |
| `test_node.mjs` | runs the converter in Node on a real game folder |
| `test_audio.mjs` | WebAssembly smoke test on synthetic audio (CI) |

## XMB art and music

- **ICON0** (144x80): the Steam store banner,
  `shared.fastly.steamstatic.com/store_item_assets/steam/apps/1972440/header.jpg`, cropped.
- **PIC1** (480x272): the Nintendo eShop title art, cropped, from `assets.nintendo.com/image/upload/.../store/software/
  switch/70010000056962/11a2b9a0...ce01` (Monk: the img-eshop.cdn.nintendo.net copy didn't load for him; it stays
  as the second try).
- Both are fetched by the page at run time (never stored in the repo or the site) and written as 8-bit RGB PNGs.
  If a fetch fails (offline, CORS, the store moved the file), that picture is cut from the game's own
  `gfx/title.png` as `package_psp.py` does. The user can also pick their own pictures.
- **SND0.AT3**: the first 20 s of `music/title_A.ogg` (0.3 s fade-in, 3 s fade-out) as ATRAC3 LP2
  (132 kbit/s, ~324 KB) in a RIFF container. What the XMB needs, per ftl-psp's notes
  (its `tools/pbp_art.py`, after github.com/robvagin/psp-game-preview-crop):
  - it plays SND0 from a small buffer: a 25 s / ~414 KB clip stays silent, 16 s / ~265 KB plays; keep it under
    ~400 KB (the converter refuses bigger);
  - the RIFF `fact` chunk must hold the sample count and an encoder delay of at least 2048;
  - it needs a WAV `smpl` chunk with one loop over the whole clip, or it stays silent.

  `convert.js` `finishSnd0` (and `package_psp.py` `finish_snd0` for the offline path) add those.

## Build and test locally

```sh
# Emscripten 7.0.5
git clone --depth 1 https://github.com/emscripten-core/emsdk.git ~/emsdk
~/emsdk/emsdk install 7.0.5 && ~/emsdk/emsdk activate 7.0.5 && source ~/emsdk/emsdk_env.sh
python3 web/build_site.py build/site --eboot build/psp/EBOOT.PBP     # after the PSP build
cd build/site && python3 -m http.server 8000                         # open http://localhost:8000/
```

In Node, on your game folder (`game/`), compared with the Python packager (audio copied as is, so the outputs
must match byte for byte apart from EBOOT.PBP, which the page also gives music):

```sh
python3 tools/package_psp.py --no-convert --out /tmp/py
node web/test_node.mjs build/site game /tmp/js --eboot build/psp/EBOOT.PBP --no-convert
diff -r /tmp/py/PSP /tmp/js/PSP
```

Without `--no-convert` it converts the audio too (about 45 s in Node on one core, ~15 s in Chrome with workers).
