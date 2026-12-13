// Smoke test of the browser converter's WebAssembly on synthetic audio (no game data; CI runs it before deploying):
//   node web/test_audio.mjs SITE_DIR TONE.ogg
// TONE.ogg: any Ogg Vorbis file of 25 s or more, e.g.
//   ffmpeg -f lavfi -i "sine=f=440:d=30" -ac 2 -ar 44100 -c:a libvorbis tone.ogg
import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

const [site, tone] = process.argv.slice(2);
const imp = (f) => import(pathToFileURL(path.resolve(site, f)).href);
const { runAudio } = await imp("worker.js");
const { finishSnd0, pbpRead, pbpWrite, SND0 } = await imp("convert.js");
let failed = 0;
const check = (ok, what) => { console.log((ok ? "ok   " : "FAIL ") + what); if (!ok) failed++; };
const u16 = (b, o) => b[o] | (b[o + 1] << 8), u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;

// sfx: 1 s stereo 44.1 kHz 16-bit sine -> mono 22050 Hz IMA ADPCM, 1024-byte blocks
const n = 44100, wav = new Uint8Array(44 + n * 4), v = new DataView(wav.buffer);
wav.set(new TextEncoder().encode("RIFF"), 0); v.setUint32(4, 36 + n * 4, true);
wav.set(new TextEncoder().encode("WAVEfmt "), 8); v.setUint32(16, 16, true); v.setUint16(20, 1, true);
v.setUint16(22, 2, true); v.setUint32(24, 44100, true); v.setUint32(28, 176400, true); v.setUint16(32, 4, true);
v.setUint16(34, 16, true); wav.set(new TextEncoder().encode("data"), 36); v.setUint32(40, n * 4, true);
for (let i = 0; i < n; i++) {
  const s = Math.round(Math.sin((i / 44100) * 2 * Math.PI * 440) * 12000);
  v.setInt16(44 + i * 4, s, true); v.setInt16(46 + i * 4, s, true);
}
const sfx = await runAudio("sfx", wav, []);
check(u16(sfx, 20) === 0x11 && u16(sfx, 22) === 1 && u32(sfx, 24) === 22050 && u16(sfx, 32) === 1024,
  `sfx: IMA ADPCM mono 22050 Hz, block 1024 (${sfx.length} bytes)`);
check(u32(sfx, 48) === 22050, `sfx: fact = ${u32(sfx, 48)} samples (1 s)`);

const ogg = new Uint8Array(fs.readFileSync(tone));
const music = await runAudio("music", ogg, [32000, 2]);
const id = music.findIndex((b, i) => b === 1 && String.fromCharCode(...music.subarray(i + 1, i + 7)) === "vorbis");
check(id > 0 && u32(music, id + 12) === 32000, `music: Vorbis at 32000 Hz (${music.length} bytes)`);

const clip = await runAudio("clip", ogg, [SND0.start, SND0.seconds, SND0.fade]);
check(u32(clip, 24) === 44100 && u16(clip, 22) === 2 && Math.abs(u32(clip, 40) / 176400 - SND0.seconds) < 0.01,
  "clip: 20 s, 44100 Hz stereo");
const at3 = finishSnd0(await runAudio("atrac3", clip, []));
const txt = new TextDecoder("latin1").decode(at3);
check(u16(at3, 20) === 0x270 && u16(at3, 32) === 384, "SND0: ATRAC3 LP2 (align 384)");
check(txt.includes("smpl") && u32(at3, txt.indexOf("fact") + 12) >= 2048, "SND0: smpl loop chunk, fact delay >= 2048");
check(at3.length <= SND0.maxBytes, `SND0: ${at3.length} bytes <= ${SND0.maxBytes}`);

// EBOOT repack keeps the other sections
const fake = pbpWrite({ "PARAM.SFO": new Blob(["SFO"]), "DATA.PSP": new Blob(["~PSP code"]) });
const sec = await pbpRead(fake);
sec["SND0.AT3"] = new Blob([at3]);
const back = await pbpRead(pbpWrite(sec));
check(await back["DATA.PSP"].text() === "~PSP code" && back["SND0.AT3"].size === at3.length, "EBOOT.PBP repack");
process.exit(failed ? 1 : 0);
