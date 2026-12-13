// Page logic: picks the user's game files, fetches the XMB art, runs web/convert.js with a pool of audio workers
// (web/worker.js) and offers the PSP folder as one zip. Nothing is uploaded.
import { convert } from "./convert.js";
import { makeZip } from "./zip.js";
import { writePng } from "./png.js";

const $ = (id) => document.getElementById(id);
const go = $("go"), status = $("status"), bar = $("bar"), log = $("log");

// XMB art fetched from the stores (CORS-enabled image CDNs). Fallback: the game's own title screen.
const XMB_ART = {
  // Steam store banner (460x215), for the icon
  icon: "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/1972440/header.jpg",
  // Nintendo eShop hero image (1240x698), for the background: nintendo.com's image CDN first (the one that loads
  // for users; f_auto picks a format the browser decodes), then the eShop CDN
  background: [
    "https://assets.nintendo.com/image/upload/ar_16:9,c_lpad,w_1240/b_white/f_auto/q_auto/store/software/switch/70010000056962/11a2b9a0c6c126296b1fdb489035b2bba42ce845ed1c7e910d12ee016053ce01",
    "https://img-eshop.cdn.nintendo.net/i/11a2b9a0c6c126296b1fdb489035b2bba42ce845ed1c7e910d12ee016053ce01.jpg",
  ],
};
const ICON_ANCHOR = 0.2;   // the banner is wider than 144:80: keep the logo (left) and the king's face

let game = { sgr: null, exe: null, lang: new Map() };
let art = { icon0: null, pic1: null };   // PNG bytes at XMB size, or null (title screen fallback)
let busy = false, url = null;

function setStatus(text, cls) {
  status.textContent = text;
  status.className = "status" + (cls ? " " + cls : "");
}
const say = (t) => { log.textContent += t + "\n"; };

/* ---------------------------------------------------------------- game files */
function addFiles(list, fromFolder) {
  for (const f of list) {
    const rel = (f.webkitRelativePath || f.name).replace(/\\/g, "/");
    const parts = rel.split("/"), name = parts[parts.length - 1], low = name.toLowerCase();
    if (low === "data.sgr") game.sgr = f;
    else if (low === "shotgun_king.exe") game.exe = f;
    else if (low.endsWith(".txt") && (!fromFolder || parts[parts.length - 2] === "lang")) game.lang.set(name, f);
  }
  showFound();
}

function showFound() {
  const ul = $("found");
  ul.innerHTML = "";
  const row = (ok, text) => {
    const li = document.createElement("li");
    li.className = ok ? "ok" : "missing";
    li.textContent = (ok ? "✓ " : "✗ ") + text;
    ul.appendChild(li);
  };
  row(!!game.sgr, game.sgr ? `data.sgr (${(game.sgr.size / 1048576).toFixed(1)} MB)` : "data.sgr not found");
  row(!!game.exe, game.exe ? "shotgun_king.exe" : "shotgun_king.exe not found");
  row(game.lang.size > 0, game.lang.size ? `${game.lang.size} language files` : "no language files (lang/*.txt)");
  refresh();
}

$("folder").addEventListener("change", (e) => {
  game = { sgr: null, exe: null, lang: new Map() };
  addFiles(e.target.files, true);
});
$("files").addEventListener("change", (e) => addFiles(e.target.files, false));

function refresh() {
  go.disabled = busy || !game.sgr || !game.exe || !game.lang.size;
}

/* ---------------------------------------------------------------- XMB art */
// Scale to cover w x h and crop (anchorX: share of the spare width cut on the left); PNG bytes, 8-bit RGB
// non-interlaced (the form ftl-psp found the XMB shows; a canvas would write RGBA).
async function fitPng(blob, w, h, anchorX, canvas) {
  const bm = await createImageBitmap(blob);
  const k = Math.max(w / bm.width, h / bm.height);
  const sw = w / k, sh = h / k;
  const sx = (bm.width - sw) * anchorX, sy = (bm.height - sh) / 2;
  const c = new OffscreenCanvas(w, h), g = c.getContext("2d");
  g.imageSmoothingQuality = "high";
  g.drawImage(bm, sx, sy, sw, sh, 0, 0, w, h);
  if (canvas) canvas.getContext("2d").drawImage(c, 0, 0);
  return writePng(w, h, g.getImageData(0, 0, w, h).data, false);
}

async function fetchBlob(u) {
  if (Array.isArray(u)) {   // first one that loads
    for (const x of u) {
      const b = await fetchBlob(x);
      if (b) return b;
    }
    return null;
  }
  const ctl = new AbortController();
  const timer = setTimeout(() => ctl.abort(), 15000);
  try {
    const r = await fetch(u, { mode: "cors", signal: ctl.signal });
    return r.ok ? await r.blob() : null;
  } catch (_) {
    return null;
  } finally {
    clearTimeout(timer);
  }
}

function placeholder(canvas, text) {
  const g = canvas.getContext("2d");
  g.fillStyle = "#2a2d35";
  g.fillRect(0, 0, canvas.width, canvas.height);
  g.fillStyle = "#9aa0aa";
  g.font = "12px system-ui, sans-serif";
  g.textAlign = "center";
  g.fillText(text, canvas.width / 2, canvas.height / 2 + 4);
}

async function loadArt() {
  const missed = [];
  const one = async (key, blob, w, h, anchor, canvas, what) => {
    try {
      if (blob) {
        art[key] = await fitPng(blob, w, h, anchor, canvas);
        return true;
      }
    } catch (_) { /* not an image the browser can read */ }
    art[key] = null;
    placeholder(canvas, "from your title screen");
    missed.push(what);
    return false;
  };
  const [ic, bg] = await Promise.all([fetchBlob(XMB_ART.icon), fetchBlob(XMB_ART.background)]);
  await one("icon0", ic, 144, 80, ICON_ANCHOR, $("icon0"), "icon");
  await one("pic1", bg, 480, 272, 0.5, $("pic1"), "background");
  $("artnote").textContent = missed.length ? `The ${missed.join(" and the ")} couldn't be fetched from the store, ` +
    `so ${missed.length > 1 ? "they" : "it"} will be cut from your game's title screen.` : "";
}
placeholder($("icon0"), "fetching...");
placeholder($("pic1"), "fetching...");
loadArt();

$("myicon").addEventListener("change", async (e) => {
  if (e.target.files[0]) art.icon0 = await fitPng(e.target.files[0], 144, 80, 0.5, $("icon0")).catch(() => art.icon0);
});
$("mypic").addEventListener("change", async (e) => {
  if (e.target.files[0]) art.pic1 = await fitPng(e.target.files[0], 480, 272, 0.5, $("pic1")).catch(() => art.pic1);
});

/* ---------------------------------------------------------------- EBOOT */
fetch("eboot.json", { cache: "no-cache" }).then((r) => (r.ok ? r.json() : null)).then((j) => {
  if (j && j.tag) $("ebootver").textContent = ` (build ${j.tag})`;
}).catch(() => {});

async function getEboot() {
  const picked = $("eboot").files[0];
  const b = picked || await fetch("EBOOT.PBP", { cache: "no-cache" }).then((r) => (r.ok ? r.blob() : null)).catch(() => null);
  if (!b) return null;
  const head = new Uint8Array(await b.slice(0, 4).arrayBuffer());
  if (head[0] !== 0 || String.fromCharCode(head[1], head[2], head[3]) !== "PBP") {
    throw new Error(picked ? `"${picked.name}" is not an EBOOT.PBP.` : "the page's EBOOT.PBP is damaged.");
  }
  return b;
}

/* ---------------------------------------------------------------- audio worker pool */
function makePool(n) {
  const workers = [], queue = [], waiting = new Map();
  let seq = 0;
  const idle = [];
  const pump = () => {
    while (idle.length && queue.length) {
      const w = idle.pop(), job = queue.shift();
      w.job = job;
      w.postMessage({ id: job.id, op: job.op, bytes: job.bytes, args: job.args });
    }
  };
  for (let i = 0; i < n; i++) {
    const w = new Worker("worker.js", { type: "module" });
    w.onmessage = (ev) => {
      const { id, bytes, error } = ev.data, p = waiting.get(id);
      waiting.delete(id);
      w.job = null;
      idle.push(w);
      if (error) p.reject(new Error(`${p.name}: ${error}`));
      else p.resolve(bytes);
      pump();
    };
    w.onerror = (ev) => {   // the worker itself failed (e.g. the WebAssembly didn't load): fail everything
      const err = new Error(`audio worker failed: ${ev.message || "unknown error"}`);
      for (const job of [...waiting.values()]) job.reject(err);
      waiting.clear();
      queue.length = 0;
    };
    workers.push(w);
    idle.push(w);
  }
  return {
    run(op, name, bytes, args) {
      return new Promise((resolve, reject) => {
        const id = ++seq, job = { id, op, name, args, bytes: bytes.slice(), resolve, reject };
        waiting.set(id, job);
        queue.push(job);
        pump();
      });
    },
    close() { workers.forEach((w) => w.terminate()); },
  };
}

/* ---------------------------------------------------------------- convert */
const PHASES = { unpack: [0, 0.1], "xmb music": [0.1, 0.15], audio: [0.15, 0.95], pack: [0.95, 1] };
function progress(phase, i, n) {
  const [a, b] = PHASES[phase] || [0, 1];
  bar.value = a + (b - a) * (n ? i / n : 1);
  const label = { unpack: "Unpacking data.sgr", "xmb music": "Encoding the XMB music", audio: "Converting audio",
    pack: "Packing" }[phase];
  setStatus(phase === "audio" ? `${label}: ${i} / ${n}` : `${label}...`);
}

go.addEventListener("click", async () => {
  busy = true;
  refresh();
  log.textContent = "";
  $("result").hidden = true;
  if (url) URL.revokeObjectURL(url);
  bar.hidden = false;
  bar.value = 0;
  const t0 = performance.now();
  let pool = null;
  try {
    if (game.sgr.size < 1 << 20) throw new Error(`"${game.sgr.name}" is too small to be the game's data.sgr.`);
    setStatus("Getting the game (EBOOT.PBP)...");
    const eboot = await getEboot();
    if (!eboot) say("No EBOOT.PBP on this page and none picked: the zip has the data only, add your own EBOOT.PBP.");
    const runtime = {};
    for (const n of ["psp.lua", "psp_src.lua"]) {
      const r = await fetch("runtime/lua/" + n);
      if (!r.ok) throw new Error(`runtime/lua/${n}: HTTP ${r.status}`);
      runtime[n] = new Uint8Array(await r.arrayBuffer());
    }
    pool = makePool(Math.max(1, Math.min(navigator.hardwareConcurrency || 2, 8)));
    const files = await convert({
      sgr: game.sgr, exe: game.exe, eboot, runtime,
      lang: [...game.lang].sort(([a], [b]) => (a < b ? -1 : 1)).map(([name, data]) => ({ name, data })),
      icon0: art.icon0, pic1: art.pic1,
    }, {
      cjk: $("cjk").checked, snd0: $("snd0").checked, music: $("at3music").checked ? "at3" : "vorbis", log: say, progress,
      audio: (op, name, bytes, args) => pool.run(op, name, bytes, args),
    });
    setStatus("Making the zip...");
    const zip = await makeZip(files.map((f) => ({ name: f.name, data: f.data instanceof Blob ? f.data : new Blob([f.data]) })));
    url = URL.createObjectURL(zip);
    $("dlzip").href = url;
    $("dlzip").textContent = `Download SHOTGUNKING.zip (${(zip.size / 1048576).toFixed(1)} MB)`;
    $("result").hidden = false;
    bar.value = 1;
    setStatus(`Done in ${Math.round((performance.now() - t0) / 1000)} s.`, "ok");
  } catch (e) {
    say(String((e && e.stack) || e));
    setStatus(`Failed: ${(e && e.message) || e}`, "err");
    bar.hidden = true;
  } finally {
    if (pool) pool.close();
    busy = false;
    refresh();
  }
});
