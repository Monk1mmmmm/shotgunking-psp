// Audio worker of the browser converter: runs the WebAssembly builds of web/native/skaudio.c and atracdenc on one
// file at a time. The page keeps a pool of these (one per CPU core). Also imported by web/test_node.mjs, which
// calls runAudio() directly.
//   in:  {id, op: "sfx" | "music" | "clip" | "track" | "atrac3", name, bytes: Uint8Array, args: []}
//   out: {id, bytes: Uint8Array} | {id, error: string}
import SkAudio from "./wasm/skaudio.mjs";
import AtracDEnc from "./wasm/atracdenc.mjs";

let sk = null, lastErr = [];
const capture = { print: () => {}, printErr: (t) => lastErr.push(t) };

export async function runAudio(op, bytes, args) {
  lastErr = [];
  if (op === "atrac3") {
    // a fresh instance per run: atracdenc's main() keeps getopt state
    const a = await AtracDEnc({ ...capture });
    a.FS.writeFile("/in.wav", bytes);
    const rc = a.callMain(["-e", "atrac3", "--container", "riff", "-i", "/in.wav", "-o", "/out.at3"]);
    if (rc) throw new Error(`atracdenc failed (${rc}): ${lastErr.join(" ")}`);
    return a.FS.readFile("/out.at3");
  }
  sk = sk || (await SkAudio({ ...capture }));
  const ext = op === "sfx" ? ".wav" : ".ogg", outExt = op === "clip" || op === "track" || op === "sfx" ? ".wav" : ".ogg";
  sk.FS.writeFile("/in" + ext, bytes);
  try {
    const rc = sk.callMain([op, "/in" + ext, "/out" + outExt, ...args.map(String)]);
    if (rc) throw new Error(`${op} failed: ${lastErr.join(" ")}`);
    return sk.FS.readFile("/out" + outExt);
  } catch (e) {
    sk = null;   // after a crash (e.g. out of memory) start a fresh instance
    throw e;
  } finally {
    for (const f of ["/in" + ext, "/out" + outExt]) {
      try { sk && sk.FS.unlink(f); } catch (_) { /* not written */ }
    }
  }
}

if (typeof WorkerGlobalScope !== "undefined" && self instanceof WorkerGlobalScope) {
  self.onmessage = async (ev) => {
    const { id, op, bytes, args } = ev.data;
    try {
      const out = await runAudio(op, bytes, args);
      self.postMessage({ id, bytes: out }, [out.buffer]);
    } catch (e) {
      self.postMessage({ id, error: String((e && e.message) || e) });
    }
  };
}
