// Minimal PNG reader / writer for the converter (no canvas, so it also runs in Node tests).
// Reads 8-bit, non-interlaced PNGs (palette, grey, RGB, RGBA); writes 8-bit RGB or RGBA.
// zlib via the platform's DecompressionStream / CompressionStream ("deflate" = zlib format).

export async function inflate(bytes) {
  const s = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("deflate"));
  return new Uint8Array(await new Response(s).arrayBuffer());
}

export async function deflate(bytes) {
  const s = new Blob([bytes]).stream().pipeThrough(new CompressionStream("deflate"));
  return new Uint8Array(await new Response(s).arrayBuffer());
}

const be32 = (d, o) => ((d[o] << 24) | (d[o + 1] << 16) | (d[o + 2] << 8) | d[o + 3]) >>> 0;

// -> {w, h, ct, bpp, px (unfiltered samples), plte (Uint8Array|null), trns (Uint8Array|null)}
export async function readPng(d) {
  if (be32(d, 0) !== 0x89504e47) throw new Error("not a PNG");
  let o = 8, w = 0, h = 0, bd = 0, ct = 0, il = 0, plte = null, trns = null;
  const idat = [];
  while (o + 8 <= d.length) {
    const n = be32(d, o), t = String.fromCharCode(d[o + 4], d[o + 5], d[o + 6], d[o + 7]);
    const c = d.subarray(o + 8, o + 8 + n);
    if (t === "IHDR") { w = be32(c, 0); h = be32(c, 4); bd = c[8]; ct = c[9]; il = c[12]; }
    else if (t === "PLTE") plte = c.slice();
    else if (t === "tRNS") trns = c.slice();
    else if (t === "IDAT") idat.push(c);
    else if (t === "IEND") break;
    o += 12 + n;
  }
  if (bd !== 8 || il !== 0) throw new Error("PNG: only 8-bit, non-interlaced images are supported");
  const bpp = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[ct];
  const raw = await inflate(new Blob(idat));
  const stride = w * bpp, px = new Uint8Array(stride * h);
  for (let y = 0, i = 0; y < h; y++) {
    const f = raw[i++], row = y * stride, prev = row - stride;
    for (let x = 0; x < stride; x++) {
      const a = x >= bpp ? px[row + x - bpp] : 0, b = y ? px[prev + x] : 0, c = x >= bpp && y ? px[prev + x - bpp] : 0;
      let v = raw[i++];
      if (f === 1) v += a;
      else if (f === 2) v += b;
      else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) {
        const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      px[row + x] = v & 255;
    }
  }
  return { w, h, ct, bpp, px, plte, trns };
}

const CRC = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();
export function crc32(d, c = 0xffffffff) {
  for (let i = 0; i < d.length; i++) c = CRC[(c ^ d[i]) & 255] ^ (c >>> 8);
  return c;
}

function chunk(type, data) {
  const out = new Uint8Array(12 + data.length), v = new DataView(out.buffer);
  v.setUint32(0, data.length);
  for (let i = 0; i < 4; i++) out[4 + i] = type.charCodeAt(i);
  out.set(data, 8);
  v.setUint32(8 + data.length, (crc32(out.subarray(4, 8 + data.length)) ^ 0xffffffff) >>> 0);
  return out;
}

// rgba: Uint8Array w*h*4. alpha false -> RGB PNG (alpha dropped). Filter 0 rows.
export async function writePng(w, h, rgba, alpha) {
  const bpp = alpha ? 4 : 3, raw = new Uint8Array(h * (1 + w * bpp));
  for (let y = 0, o = 0; y < h; y++) {
    raw[o++] = 0;
    for (let x = 0; x < w; x++) {
      const s = (y * w + x) * 4;
      raw[o++] = rgba[s]; raw[o++] = rgba[s + 1]; raw[o++] = rgba[s + 2];
      if (alpha) raw[o++] = rgba[s + 3];
    }
  }
  const hdr = new Uint8Array(13), v = new DataView(hdr.buffer);
  v.setUint32(0, w); v.setUint32(4, h);
  hdr.set([8, alpha ? 6 : 2, 0, 0, 0], 8);
  const parts = [new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk("IHDR", hdr),
    chunk("IDAT", await deflate(raw)), chunk("IEND", new Uint8Array(0))];
  return new Uint8Array(await new Blob(parts).arrayBuffer());
}
