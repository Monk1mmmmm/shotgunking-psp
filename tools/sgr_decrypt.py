#!/usr/bin/env python3
"""Decrypt + decompress a Sugar .sgr archive (algorithm from shotgun_king.exe FUN_0049d550 / FUN_004aa050).

Layout: [enc payload][u32 BE seed^0x550f0f55]; payload (after XOR) = [u32 BE rawsize][zlib stream].
Only even offsets are XORed with low byte of a xorshift-variant PRNG.
usage: sgr_decrypt.py data.sgr out.bin
"""
import sys, zlib

M = 0xFFFFFFFF


class Rng:
    def __init__(self, seed):
        self.e = seed
        self.d = ((seed >> 1) + 0x159a55e5) & M
        self.c = ((seed >> 3) + 0x1f123bb5) & M
        self.a = ((seed >> 7) + 0x34dad465) & M
        self.b = ((seed >> 5) + 0x5491333) & M

    def next(self):
        t = self.e ^ (self.e >> 7)
        oc = self.c
        self.e, self.d, self.c, self.b = self.d, self.c, self.b, self.a
        self.a = (self.a ^ (self.a << 6) ^ t ^ (t << 13)) & M
        return ((oc * 2 + 1) * self.a) & M


def decrypt(buf: bytes) -> bytes:
    n = len(buf)
    seed = int.from_bytes(buf[-4:], 'big') ^ 0x550f0f55
    r = Rng(seed)
    for _ in range(r.next() & 0xf):
        r.next()
    out = bytearray(buf[:-4])
    for i in range(0, n - 4, 2):
        out[i] ^= r.next() & 0xff
    return bytes(out)


def unpack(buf: bytes) -> bytes:
    p = decrypt(buf)
    size = int.from_bytes(p[:4], 'big')
    raw = zlib.decompress(p[4:])
    if len(raw) != size:
        print(f'warn: size {len(raw)} != header {size}', file=sys.stderr)
    return raw


if __name__ == '__main__':
    raw = unpack(open(sys.argv[1], 'rb').read())
    open(sys.argv[2], 'wb').write(raw)
    print(f'{len(raw)} bytes -> {sys.argv[2]}')
