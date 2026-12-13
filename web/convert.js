// The PSP packaging of tools/prepare_game.py + tools/package_psp.py, in JavaScript, for the browser
// converter (web/app.js) and its Node test (web/test_node.mjs). Input: the user's own game files; output:
// the files of PSP/GAME/SHOTGUNKING/. Nothing here holds game data.
//
//   const files = await convert({sgr, exe, lang, eboot, icon0, pic1, runtime}, {audio, log, progress, ...})
//
// sgr, exe: Blob (data.sgr, shotgun_king.exe). lang: [{name, data: Blob}] (the lang/*.txt files).
// eboot: Blob of the PSP build (EBOOT.PBP) or null. icon0 / pic1: finished 144x80 / 480x272 PNGs (Uint8Array)
// or null: then they are cut from the game's own title screen, as package_psp.py does.
// runtime: {"psp.lua": Uint8Array, "psp_src.lua": Uint8Array}.
// opts.audio(op, name, bytes, args) -> Promise<Uint8Array>: runs web/native/skaudio ("sfx", "music", "clip")
// or atracdenc ("atrac3") in WebAssembly, usually in a pool of workers (web/worker.js).
// Returns [{name: "PSP/GAME/SHOTGUNKING/...", data: Blob | Uint8Array}].
import { inflate, readPng, writePng } from "./png.js";

export const GAME_DIR = "PSP/GAME/SHOTGUNKING/";
// prelude chunk file offsets in shotgun_king.exe (tools/prepare_game.py EXE_CHUNKS)
const EXE_CHUNKS = [0x30bf9c, 0x310f38, 0x311e78, 0x312404, 0x312610];
const EXE_SIZE = 7437312;
const BUILTIN_NAMES = ["big", "console", "icons", "old_console", "thin"];
const CJK_FONTS = new Set(["indienovaBC.ttf", "Galmuri11.ttf"]);
// XMB music (SND0.AT3). The XMB plays it from a small buffer: a 25 s / ~414 KB clip stayed silent on hardware,
// 16 s / ~265 KB played (notes of github.com/robvagin/psp-game-preview-crop, MIT, which ftl-psp followed). ATRAC3
// LP2 is 132 kbit/s, so 20 s is ~330 KB. It also needs the RIFF "fact" encoder delay and a "smpl" loop chunk.
export const SND0 = { track: "assets/music/title_A.ogg", start: 0, seconds: 20, fade: 3, maxBytes: 400 * 1024 };

const enc = new TextEncoder(), dec = new TextDecoder();

/* ---------------------------------------------------------------- data.sgr (tools/sgr_decrypt.py) */
function decrypt(buf) {
  const n = buf.length;
  const seed = (((buf[n - 4] << 24) | (buf[n - 3] << 16) | (buf[n - 2] << 8) | buf[n - 1]) ^ 0x550f0f55) >>> 0;
  let e = seed, d = ((seed >>> 1) + 0x159a55e5) >>> 0, c = ((seed >>> 3) + 0x1f123bb5) >>> 0;
  let a = ((seed >>> 7) + 0x34dad465) >>> 0, b = ((seed >>> 5) + 0x5491333) >>> 0;
  const next = () => {
    const t = (e ^ (e >>> 7)) >>> 0, oc = c;
    e = d; d = c; c = b; b = a;
    a = (a ^ (a << 6) ^ t ^ (t << 13)) >>> 0;
    return Math.imul((oc * 2 + 1) | 0, a) >>> 0;
  };
  for (let k = next() & 0xf; k > 0; k--) next();
  const out = buf.slice(0, n - 4);
  for (let i = 0; i < n - 4; i += 2) out[i] ^= next() & 0xff;
  return out;
}

async function unpackSgr(buf) {
  const p = decrypt(buf);
  const size = ((p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]) >>> 0;
  const raw = await inflate(p.subarray(4));
  if (raw.length !== size) throw new Error(`data.sgr: unpacked ${raw.length} bytes, header says ${size}`);
  return raw;
}

function parseSgr(raw) {
  let p = 0;
  const u16 = () => { const v = (raw[p] << 8) | raw[p + 1]; p += 2; return v; };
  const str = () => { const n = u16(); const s = dec.decode(raw.subarray(p, p + n)); p += n; return s; };
  const hdr = [str(), str(), str()];
  const ents = [];
  while (p < raw.length) {
    const name = str(), flag = raw[p];
    const size = ((raw[p + 1] << 24) | (raw[p + 2] << 16) | (raw[p + 3] << 8) | raw[p + 4]) >>> 0;
    p += 5;
    ents.push({ name, flag, blob: raw.subarray(p, p + size) });
    p += size;
  }
  return { hdr, ents };
}

// archive name -> path under data/ (prepare_game.py: '..' -> '_up', '*' -> '@')
const safePath = (name) => name.replace(/\\/g, "/").split("/").filter((x) => x !== "" && x !== ".")
  .map((x) => (x === ".." ? "_up" : x.replace(/\*/g, "@"))).join("/");

// Python's json.dump(indent=1) for the index (ASCII-only output, like ensure_ascii)
const pyJson = (v) => JSON.stringify(v, null, 1).replace(/[\u007f-￿]/g,
  (ch) => "\\u" + ch.charCodeAt(0).toString(16).padStart(4, "0"));

/* ---------------------------------------------------------------- shotgun_king.exe */
function exeChunks(exe, log) {
  if (exe.length !== EXE_SIZE) {
    log(`warning: shotgun_king.exe is ${exe.length} bytes, expected ${EXE_SIZE}; prelude offsets may be wrong`);
  }
  const out = [];
  for (const o of EXE_CHUNKS) {
    if (o >= exe.length || exe[o - 1] !== 0) throw new Error(`no Lua chunk at exe offset 0x${o.toString(16)} (different game version?)`);
    const e = exe.indexOf(0, o);
    out.push({ name: `chunk_${o.toString(16).padStart(8, "0")}.lua`, data: exe.slice(o, e) });
  }
  return out;
}

function builtinFonts(exe) {
  // tools/decode_builtin_fonts.py find_builtin_strings: "<sp>|<cp>=<glyph>|...|<hex blob>" NUL-terminated
  const s = new TextDecoder("latin1").decode(exe);
  const re = /(?<![0-9A-Za-z|=])[0-9A-F]{1,2}\|[0-9A-F]+=[0-9A-F]{10,}\|/g;
  const out = [];
  let m;
  while ((m = re.exec(s))) {
    const end = s.indexOf("\0", m.index);
    if (out.length >= BUILTIN_NAMES.length) throw new Error("shotgun_king.exe: more built-in fonts than expected");
    out.push({ name: BUILTIN_NAMES[out.length] + ".txt", data: exe.slice(m.index, end) });
    re.lastIndex = end;
  }
  if (out.length !== BUILTIN_NAMES.length) throw new Error(`shotgun_king.exe: found ${out.length} built-in fonts, expected 5`);
  return out;
}

/* ---------------------------------------------------------------- data.pak (package_psp.py write_pak) */
// ATRAC3 music (an RIFF under the track's .ogg name): [samples, 44100 | channels << 24 | 1 << 30], bit 30 tells the
// runtime (runtime/src/audio.c) it is ATRAC3. As package_psp.py at3_info.
function at3Info(d) {
  const c = riffChunks(d.subarray(0, Math.min(d.length, 4096)));
  if (!c.fact || !c["fmt "]) return [0, 0];
  const v = new DataView(d.buffer, d.byteOffset, d.byteLength);
  const ch = v.getUint16(c["fmt "][0] + 2, true), rate = v.getUint32(c["fmt "][0] + 4, true);
  return [v.getUint32(c.fact[0], true), (rate | (ch << 24) | (1 << 30)) >>> 0];
}
const isRiff = (d) => d.length >= 4 && d[0] === 0x52 && d[1] === 0x49 && d[2] === 0x46 && d[3] === 0x46;

function oggInfo(d) {
  let last = -1;
  for (let i = d.length - 4; i >= 0; i--) {
    if (d[i] === 0x4f && d[i + 1] === 0x67 && d[i + 2] === 0x67 && d[i + 3] === 0x53) { last = i; break; }
  }
  let id = -1;
  for (let i = 0; i + 7 <= d.length; i++) {
    if (d[i] === 1 && d[i + 1] === 0x76 && dec.decode(d.subarray(i + 1, i + 7)) === "vorbis") { id = i; break; }
  }
  if (last < 0 || id < 0) return [0, 0];
  const v = new DataView(d.buffer, d.byteOffset, d.byteLength);
  const samples = Number(v.getBigInt64(last + 6, true));
  if (samples <= 0) return [0, 0];
  const ch = d[id + 11], rate = v.getUint32(id + 12, true);
  return [samples >>> 0, (rate | (ch << 24)) >>> 0];
}

function writePak(files) {
  // files: [{name, data: Uint8Array}] -> Blob: "SKPK" u32 count, {u16 len, name, u32 off, size, x0, x1}, data at 64
  const list = files.map((f) => ({ ...f, nb: enc.encode(f.name) }));
  list.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
  const indexSize = 8 + list.reduce((s, f) => s + 2 + f.nb.length + 16, 0);
  const idx = new Uint8Array(indexSize), v = new DataView(idx.buffer);
  idx.set(enc.encode("SKPK"), 0);
  v.setUint32(4, list.length, true);
  let p = 8, off = (indexSize + 63) & ~63;
  const parts = [idx, new Uint8Array(off - indexSize)];
  for (const f of list) {
    const [x0, x1] = f.name.toLowerCase().endsWith(".ogg") ? (isRiff(f.data) ? at3Info(f.data) : oggInfo(f.data)) : [0, 0];
    v.setUint16(p, f.nb.length, true);
    idx.set(f.nb, p + 2);
    p += 2 + f.nb.length;
    v.setUint32(p, off, true); v.setUint32(p + 4, f.data.length, true);
    v.setUint32(p + 8, x0, true); v.setUint32(p + 12, x1, true);
    p += 16;
    const end = off + f.data.length, next = (end + 63) & ~63;
    parts.push(f.data);
    if (f !== list[list.length - 1] && next > end) parts.push(new Uint8Array(next - end));
    off = next;
  }
  return new Blob(parts);
}

/* ---------------------------------------------------------------- EBOOT.PBP (ftl-psp tools/pbp.py) */
const PBP_NAMES = ["PARAM.SFO", "ICON0.PNG", "ICON1.PMF", "PIC0.PNG", "PIC1.PNG", "SND0.AT3", "DATA.PSP", "DATA.PSAR"];

export async function pbpRead(blob) {
  const head = new DataView(await blob.slice(0, 40).arrayBuffer());
  if (head.byteLength < 40 || head.getUint32(0) !== 0x00504250) throw new Error("not an EBOOT.PBP");
  const offs = [];
  for (let i = 0; i < 8; i++) offs.push(head.getUint32(8 + 4 * i, true));
  offs.push(blob.size);
  const out = {};
  for (let i = 0; i < 8; i++) {
    if (offs[i + 1] < offs[i]) throw new Error("EBOOT.PBP: bad section offsets");
    out[PBP_NAMES[i]] = blob.slice(offs[i], offs[i + 1]);
  }
  return out;
}

export function pbpWrite(sections) {
  const head = new Uint8Array(40), v = new DataView(head.buffer);
  v.setUint32(0, 0x00504250); v.setUint32(4, 0x00010000, true);
  let off = 40;
  const parts = [head];
  PBP_NAMES.forEach((n, i) => {
    const s = sections[n] || new Blob([]);
    v.setUint32(8 + 4 * i, off, true);
    off += s.size;
    parts.push(s);
  });
  return new Blob(parts);
}

/* ---------------------------------------------------------------- XMB art and music */
// ICON0 (144x80: the title logo) and PIC1 (480x272: the title backdrop at 2x, PSP window x 20..260) cut from
// the game's gfx/title.png, laid out as menu.lua's init_menu draws it (package_psp.py xmb_art).
async function titleArt(titlePng) {
  const t = await readPng(titlePng);
  if (t.ct !== 3) throw new Error("unexpected title.png format");
  const pal = t.plte, at = (x, y) => t.px[y * t.w + x];
  const bg = new Uint8Array(320 * 180);
  for (const [sx, sy, sw, sh, dx, dy] of [[0, 0, 320, 180, 0, 0], [0, 189, 307, 163, 0, 17],
    [463, 216, 49, 29, 0, 151], [307, 245, 205, 107, 115, 73]]) {
    for (let y = 0; y < sh; y++) {
      for (let x = 0; x < sw; x++) {
        const X = dx + x, Y = dy + y;
        if (X >= 320 || Y >= 180 || sx + x >= t.w || sy + y >= t.h) continue;
        const v = at(sx + x, sy + y);
        if (v || (sx === 0 && sy === 0)) bg[Y * 320 + X] = v;
      }
    }
  }
  const pic = new Uint8Array(480 * 272 * 4);
  for (let y = 0; y < 272; y++) {
    for (let x = 0; x < 480; x++) {
      const v = bg[(y >> 1) * 320 + 20 + (x >> 1)], o = (y * 480 + x) * 4;
      pic[o] = pal[v * 3]; pic[o + 1] = pal[v * 3 + 1]; pic[o + 2] = pal[v * 3 + 2]; pic[o + 3] = 255;
    }
  }
  const icon = new Uint8Array(144 * 80 * 4);
  for (let y = 0; y < 80; y++) {
    for (let x = 0; x < 144; x++) {
      const v = at(320 + x, y), o = (y * 144 + x) * 4;
      icon[o] = pal[v * 3]; icon[o + 1] = pal[v * 3 + 1]; icon[o + 2] = pal[v * 3 + 2]; icon[o + 3] = v ? 255 : 0;
    }
  }
  return { icon0: await writePng(144, 80, icon, true), pic1: await writePng(480, 272, pic, false) };
}

function riffChunks(b) {
  const td = (o) => String.fromCharCode(b[o], b[o + 1], b[o + 2], b[o + 3]);
  if (b.length < 12 || td(0) !== "RIFF" || td(8) !== "WAVE") throw new Error("ATRAC3 encoder output is not RIFF/WAVE");
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength), out = {};
  for (let o = 12; o + 8 <= b.length;) {
    const n = v.getUint32(o + 4, true);
    out[td(o)] = [o + 8, n];
    o += 8 + n + (n & 1);
  }
  return out;
}

// atracdenc's RIFF -> what sceAtrac plays: fact = (samples, encoder delay >= 2048); with loop, a WAV "smpl" chunk
// with one loop over the whole clip (the XMB stays silent without it). Same as package_psp.py finish_at3 and ftl-psp
// tools/pbp_art.py finish_snd0. In-game music needs no smpl chunk: the runtime loops it.
export function finishSnd0(data) { return finishAt3(data, true); }
export function finishAt3(data, loop) {
  const c = riffChunks(data);
  if (!c["fmt "] || !c.fact || !c.data) throw new Error("ATRAC3 RIFF lacks fmt/fact/data");
  const v = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const [fmt] = c["fmt "], [fo, fl] = c.fact;
  const tag = v.getUint16(fmt, true), ch = v.getUint16(fmt + 2, true), rate = v.getUint32(fmt + 4, true);
  const align = v.getUint16(fmt + 12, true);
  if (tag !== 0x270 || ch !== 2 || rate !== 44100 || align !== 384 || fl < 8) {
    throw new Error(`expected ATRAC3 LP2 stereo 44.1 kHz, got tag 0x${tag.toString(16)} ch ${ch} ${rate} Hz align ${align}`);
  }
  if (c.smpl) return data;
  const delay = Math.max(2048, v.getUint32(fo + 4, true));
  const total = Math.floor(c.data[1] / align) * 1024 - delay - 69;   // 1024 samples per LP2 frame
  if (!loop) {
    const out = data.slice(), ov = new DataView(out.buffer);
    ov.setUint32(fo, total, true); ov.setUint32(fo + 4, delay, true);
    return out;
  }
  const out = new Uint8Array(data.length + 8 + 60), ov = new DataView(out.buffer);
  const at = fo + fl + (fl & 1);
  out.set(data.subarray(0, at), 0);
  ov.setUint32(fo, total, true); ov.setUint32(fo + 4, delay, true);
  out.set(enc.encode("smpl"), at);
  ov.setUint32(at + 4, 60, true);
  // manufacturer, product, sample period (ns), MIDI note, pitch fraction, SMPTE format, SMPTE offset, loop count,
  // sampler data; loop: id, type (forward), start, end, fraction, play count (0 = forever)
  [0, 0, 22676, 60, 0, 0, 0, 1, 24, 0, 0, delay, total + delay - 1, 0, 0].forEach((x, i) => ov.setUint32(at + 8 + 4 * i, x, true));
  out.set(data.subarray(at), at + 68);
  ov.setUint32(4, out.length - 8, true);
  return out;
}

/* ---------------------------------------------------------------- main */
export async function convert(inp, opts) {
  const log = opts.log || (() => {}), progress = opts.progress || (() => {});
  const musicRate = opts.musicRate || 32000, musicQ = opts.musicQ ?? 2, atrac = (opts.music || "at3") === "at3";
  const out = [];
  const add = (name, data) => out.push({ name: GAME_DIR + name, data });

  progress("unpack", 0, 1);
  log("Reading shotgun_king.exe...");
  const exe = new Uint8Array(await inp.exe.arrayBuffer());
  for (const c of exeChunks(exe, log)) add("extracted/exe_lua/" + c.name, c.data);
  for (const f of builtinFonts(exe)) add("extracted/builtin_fonts/" + f.name, f.data);

  log("Unpacking data.sgr...");
  const sgr = new Uint8Array(await inp.sgr.arrayBuffer());
  const { hdr, ents } = parseSgr(await unpackSgr(sgr));
  const data = new Map();   // path under data/ -> bytes
  const index = { title: hdr[0], author: hdr[1], main: hdr[2], files: [] };
  for (const e of ents) {
    const d = e.blob.length >= 4 ? decrypt(e.blob) : e.blob.slice();
    data.set(safePath(e.name), d);
    index.files.push({ name: e.name, flag: e.flag, size: d.length });
  }
  data.set("_index.json", enc.encode(pyJson(index)));
  log(`${ents.length} files in data.sgr`);
  progress("unpack", 1, 1);

  // XMB: art first (needs title.png), music clip from the title theme
  let eboot = null;
  if (inp.eboot) {
    const sec = await pbpRead(inp.eboot);
    let icon0 = inp.icon0, pic1 = inp.pic1;
    if (!icon0 || !pic1) {
      const title = data.get("assets/gfx/title.png");
      try {
        const art = await titleArt(title);
        icon0 = icon0 || art.icon0;
        pic1 = pic1 || art.pic1;
      } catch (err) {
        log(`xmb: no art from title.png (${err.message})`);
      }
    }
    if (icon0) sec["ICON0.PNG"] = new Blob([icon0]);
    if (pic1) sec["PIC1.PNG"] = new Blob([pic1]);
    if (opts.snd0 !== false) {
      try {
        const ogg = data.get(SND0.track);
        if (!ogg) throw new Error(SND0.track + " not in data.sgr");
        progress("xmb music", 0, 1);
        log("XMB music: encoding the title theme to ATRAC3...");
        const wav = await opts.audio("clip", "snd0.wav", ogg, [SND0.start, SND0.seconds, SND0.fade]);
        const at3 = finishSnd0(await opts.audio("atrac3", "SND0.AT3", wav, []));
        if (at3.length > SND0.maxBytes) throw new Error(`SND0.AT3 is ${at3.length} bytes, over the XMB's limit`);
        sec["SND0.AT3"] = new Blob([at3]);
        log(`XMB music: SND0.AT3 ${(at3.length / 1024).toFixed(0)} KB, ${SND0.seconds} s`);
      } catch (err) {
        log(`XMB music failed: ${err.message || err}`);
      }
      progress("xmb music", 1, 1);
    }
    eboot = pbpWrite(sec);
    log(`EBOOT.PBP: icon ${sec["ICON0.PNG"].size ? "yes" : "no"}, background ${sec["PIC1.PNG"].size ? "yes" : "no"}, ` +
      `music ${sec["SND0.AT3"].size ? "yes" : "no"}`);
  }

  // audio (package_psp.py): sfx -> IMA ADPCM, music -> ATRAC3 LP2 (decoded by the PSP's Media Engine; opts.music
  // "vorbis": 32 kHz Vorbis, decoded by the CPU); CJK fonts only on request
  const fonts = [], jobs = [];
  for (const [path, d] of [...data]) {
    const slash = path.lastIndexOf("/"), dir = slash < 0 ? "" : path.slice(0, slash), f = path.slice(slash + 1);
    const low = f.toLowerCase();
    if (dir === "assets/fonts" && CJK_FONTS.has(f) && !opts.cjk) { data.delete(path); continue; }
    if (dir === "assets/fonts" && low.endsWith(".ttf")) fonts.push(f.slice(0, f.lastIndexOf(".")));
    if (opts.noConvert || f.includes("@") || !(low.endsWith(".wav") || low.endsWith(".ogg"))) continue;
    jobs.push(path);
  }
  data.set("psp_fonts.txt", enc.encode(fonts.sort().join("\n") + "\n"));
  let done = 0;
  progress("audio", 0, jobs.length);
  log(`Converting ${jobs.length} audio files...`);
  // longest first, so the pool doesn't end waiting on one big track
  jobs.sort((a, b) => data.get(b).length - data.get(a).length);
  await Promise.all(jobs.map(async (path) => {
    const src = data.get(path), wav = path.toLowerCase().endsWith(".wav");
    const res = wav ? await opts.audio("sfx", path, src, [])
      : atrac ? finishAt3(await opts.audio("atrac3", path, await opts.audio("track", path, src, []), []), false)
        : await opts.audio("music", path, src, [musicRate, musicQ]);
    data.set(path, res);
    progress("audio", ++done, jobs.length);
  }));

  progress("pack", 0, 1);
  const pak = writePak([...data].map(([name, d]) => ({ name, data: d })));
  data.clear();
  add("extracted/data.pak", pak);
  log(`data.pak: ${(pak.size / 1e6).toFixed(1)} MB`);
  for (const [n, d] of Object.entries(inp.runtime)) add("runtime/lua/" + n, d);
  for (const f of inp.lang) add("lang/" + f.name, f.data);
  if (eboot) add("EBOOT.PBP", eboot);
  progress("pack", 1, 1);
  return out;
}
