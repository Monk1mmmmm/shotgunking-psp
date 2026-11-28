#!/usr/bin/env python3
"""Extract all files from Sugar data.sgr.
Container (after sgr_decrypt.unpack): 3x [u16 BE len][str] header (title, author, main file),
then entries [u16 len][name][u8 flag][u32 BE size][size bytes], each entry XOR-encrypted (same scheme, own seed).
usage: sgr_unpack.py data.sgr outdir
"""
import sys, os, zlib, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sgr_decrypt import unpack, decrypt


def u16(b, p): return int.from_bytes(b[p:p + 2], 'big')


def parse(raw):
    p = 0
    hdr = []
    for _ in range(3):
        n = u16(raw, p); hdr.append(raw[p + 2:p + 2 + n].decode('utf-8', 'replace')); p += 2 + n
    ents = []
    while p < len(raw):
        n = u16(raw, p); name = raw[p + 2:p + 2 + n].decode('utf-8', 'replace'); p += 2 + n
        flag = raw[p]; size = int.from_bytes(raw[p + 1:p + 5], 'big'); p += 5
        ents.append((name, flag, raw[p:p + size])); p += size
    return hdr, ents


if __name__ == '__main__':
    src, out = sys.argv[1], sys.argv[2]
    hdr, ents = parse(unpack(open(src, 'rb').read()))
    os.makedirs(out, exist_ok=True)
    idx = {'title': hdr[0], 'author': hdr[1], 'main': hdr[2], 'files': []}
    for name, flag, data in ents:
        dec = decrypt(data) if len(data) >= 4 else data
        # never write outside outdir: '../' -> '_up/'
        parts = [('_up' if x == '..' else x) for x in name.replace('\\', '/').split('/') if x not in ('', '.')]
        safe = '/'.join(parts)
        path = os.path.join(out, safe)
        os.makedirs(os.path.dirname(path) or out, exist_ok=True)
        open(path, 'wb').write(dec)
        idx['files'].append({'name': name, 'flag': flag, 'size': len(dec)})
    json.dump(idx, open(os.path.join(out, '_index.json'), 'w'), indent=1)
    print(hdr, len(ents), 'files')
