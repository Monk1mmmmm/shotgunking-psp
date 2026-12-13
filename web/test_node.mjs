// Runs the browser converter (web/convert.js + the site's WebAssembly) in Node on a game folder, for tests:
//   node web/test_node.mjs SITE_DIR GAME_DIR OUT_DIR [--eboot EBOOT.PBP] [--no-convert] [--icon0 PNG] [--pic1 PNG]
//                                                      [--zip]
// SITE_DIR: output of web/build_site.py. GAME_DIR holds data.sgr, shotgun_king.exe, lang/. Writes OUT_DIR/PSP/...
// (and OUT_DIR/SHOTGUNKING.zip with --zip). Compare with tools/package_psp.py --no-convert: same files, same bytes
// except EBOOT.PBP.
import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

const argv = process.argv.slice(2);
const flag = (n) => { const i = argv.indexOf(n); if (i < 0) return null; const v = argv[i + 1]; argv.splice(i, 2); return v; };
const eboot = flag("--eboot"), icon0 = flag("--icon0"), pic1 = flag("--pic1");
const noConvert = argv.includes("--no-convert"), wantZip = argv.includes("--zip");
const [site, game, outDir] = argv.filter((a) => !a.startsWith("--"));
if (!outDir) {
  console.error("usage: test_node.mjs SITE_DIR GAME_DIR OUT_DIR [--eboot F] [--no-convert] [--icon0 F] [--pic1 F] [--zip]");
  process.exit(2);
}
const imp = (f) => import(pathToFileURL(path.resolve(site, f)).href);
const { convert } = await imp("convert.js");
const { runAudio } = await imp("worker.js");
const { makeZip } = await imp("zip.js");
const blob = (f) => new Blob([fs.readFileSync(f)]);
const t0 = Date.now();
const files = await convert({
  sgr: blob(path.join(game, "data.sgr")),
  exe: blob(path.join(game, "shotgun_king.exe")),
  lang: fs.readdirSync(path.join(game, "lang")).sort().map((n) => ({ name: n, data: blob(path.join(game, "lang", n)) })),
  eboot: eboot ? blob(eboot) : null,
  icon0: icon0 ? new Uint8Array(fs.readFileSync(icon0)) : null,
  pic1: pic1 ? new Uint8Array(fs.readFileSync(pic1)) : null,
  runtime: Object.fromEntries(["psp.lua", "psp_src.lua"].map((n) => [n, new Uint8Array(fs.readFileSync(path.join(site, "runtime/lua", n)))])),
}, {
  noConvert,
  log: (t) => console.log(t),
  audio: (op, name, bytes, args) => runAudio(op, bytes, args),
});
for (const f of files) {
  const p = path.join(outDir, f.name);
  fs.mkdirSync(path.dirname(p), { recursive: true });
  fs.writeFileSync(p, f.data instanceof Blob ? new Uint8Array(await f.data.arrayBuffer()) : f.data);
}
if (wantZip) {
  const z = await makeZip(files.map((f) => ({ name: f.name, data: f.data instanceof Blob ? f.data : new Blob([f.data]) })));
  fs.writeFileSync(path.join(outDir, "SHOTGUNKING.zip"), new Uint8Array(await z.arrayBuffer()));
}
console.log(`${files.length} files in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
