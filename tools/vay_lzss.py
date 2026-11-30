#!/usr/bin/env python3
"""Vay (Sega CD) LZSS, as implemented by the Sub CPU program (SP.bin $11B0 / $1D7C):
4-byte BE header = compressed byte count; flags LSB-first, 1 = literal;
ref = 2 bytes, pos = b0 | (b1 & 0xF0) << 4, len = (b1 & 0xF) + 3; 4 KB ring, write pos starts $FEE.
usage: vay_lzss.py IN [OUT]   or   vay_lzss.py --all FILESDIR OUTDIR"""
import sys, os, struct
def is_packed(d): return len(d) >= 5 and struct.unpack(">I", d[:4])[0] == len(d) - 4
def unpack(d, ring_init=0):
    n = struct.unpack(">I", d[:4])[0]; src = d[4:4+n]
    ring = bytearray([ring_init]) * 4096; r = 0xFEE; out = bytearray(); i = 0; fl = 0
    while i < len(src):
        fl >>= 1
        if not (fl & 0x100): fl = src[i] | 0xFF00; i += 1
        if i >= len(src): break
        if fl & 1:
            c = src[i]; i += 1; out.append(c); ring[r] = c; r = (r+1) & 0xFFF
        else:
            if i + 1 >= len(src): break
            b0, b1 = src[i], src[i+1]; i += 2
            p = b0 | ((b1 & 0xF0) << 4)
            for _ in range((b1 & 0xF) + 3):
                c = ring[p]; p = (p+1) & 0xFFF; out.append(c); ring[r] = c; r = (r+1) & 0xFFF
    return bytes(out)
if __name__ == "__main__":
    if sys.argv[1] == "--all":
        src, dst = sys.argv[2], sys.argv[3]; os.makedirs(dst, exist_ok=True); n = 0; diff = []
        for fn in sorted(os.listdir(src)):
            d = open(os.path.join(src, fn), "rb").read()
            if is_packed(d):
                u = unpack(d); open(os.path.join(dst, fn), "wb").write(u); n += 1
                if unpack(d, 0x20) != u: diff.append(fn)
        print(n, "unpacked;", len(diff), "depend on ring init:", diff[:10])
    else:
        u = unpack(open(sys.argv[1], "rb").read())
        open(sys.argv[2], "wb").write(u) if len(sys.argv) > 2 else sys.stdout.buffer.write(u)
