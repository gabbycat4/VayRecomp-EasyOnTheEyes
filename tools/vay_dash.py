#!/usr/bin/env python3
"""Calmer-dash measurement: find Vay's walk/dash speed in Main RAM.
usage: python3 tools/vay_dash.py work/measure/dash.mot
Reads a VAYMOT1 log WITH Main RAM (--motion-ram). Frames are classified by the plane-B camera
step: walk (1 px), dash (4 px), still (0). Lists RAM bytes/words that are constant while walking
and a different constant while dashing, and bytes equal to the per-frame step."""
import struct, sys, os
from collections import Counter

fn = sys.argv[1]
f = open(fn, 'rb'); h = f.read(16)
assert h[:7] == b'VAYMOT1', 'not a VAYMOT1 log'
rb, flags = struct.unpack('<II', h[8:16])
assert flags & 1, 'log has no RAM (needs --motion-ram)'
base = rb - 65536
n = (os.path.getsize(fn) - 16) // rb
recs = []
for i in range(n):
    f.seek(16 + i * rb); d = f.read(rb)
    fr, w = struct.unpack('<IH', d[:6])
    vs = struct.unpack('<40H', d[32:112]); hs = struct.unpack('>HH', d[112:116])
    recs.append((fr, w, hs[1] & 0x3FF, vs[1] & 0x3FF, d[base:base + 65536]))
def wr(x):
    x &= 0x3FF; return x - 0x400 if x >= 0x200 else x
walk, dash, still, step = [], [], [], {}
for i in range(1, n):
    fr, w, H, V, ram = recs[i]
    if w != 320 or recs[i-1][1] != 320: continue
    dh, dv = wr(H - recs[i-1][2]), wr(V - recs[i-1][3])
    s = max(abs(dh), abs(dv))
    step[i] = s
    (walk if s == 1 else dash if s == 4 else still if s == 0 else []).append(i)
print(f'records {n} (frames {recs[0][0]}..{recs[-1][0]}): walk {len(walk)}, dash {len(dash)}, still {len(still)}')
print('step sizes seen:', Counter(step.values()).most_common())
if not walk or not dash:
    sys.exit('need both walking and dashing frames')

def consts(idx, size):
    """address -> value if constant over all frames in idx, else absent"""
    out = {}
    first = recs[idx[0]][4]
    for a in range(0, 65536 - size + 1, 1 if size == 1 else 2):
        v = first[a:a + size]
        if all(recs[i][4][a:a + size] == v for i in idx): out[a] = int.from_bytes(v, 'big')
    return out
for size in (1, 2):
    cw, cd = consts(walk, size), consts(dash, size)
    hits = [(a, cw[a], cd[a]) for a in cw if a in cd and cw[a] != cd[a]]
    print(f'\n{size}-byte values constant while walking AND (different) constant while dashing: {len(hits)}')
    for a, vw, vd in hits[:60]:
        print(f'  $FF{a:04X}  walk {vw:#x}  dash {vd:#x}')
moving = walk + dash
eq = [a for a in range(65536) if all(recs[i][4][a] == step[i] for i in moving)]
print('\nbytes equal to the step (1 walking, 4 dashing) on every moving frame:', ' '.join(f'$FF{a:04X}' for a in eq[:40]) or 'none')
