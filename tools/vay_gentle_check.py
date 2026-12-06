#!/usr/bin/env python3
"""Gentle start / steady camera check (v0.3.0) from a VAY_VIDEO_CHECK csv.

usage: python3 tools/vay_gentle_check.py work/measure/worldmap.video.csv
Prints, for every walk that starts from standing: the real camera speed and the SHOWN speed
of its first 12 frames, the largest frame-to-frame change of the shown speed inside walks,
the largest lag, and how many field frames had exact layers (layers_ok)."""
import csv, sys

rows = list(csv.DictReader(open(sys.argv[1])))
if "shown_dx" not in rows[0]:
    sys.exit("old csv (no shown_dx column): rebuild with v0.3.0 and run tools/vay_measure.sh again")
field = [r for r in rows if r["field"] == "1"]
ok = sum(r["layers_ok"] == "1" for r in field)
print(f"field frames {len(field)}, exact layers {ok} ({100.0 * ok / max(1, len(field)):.1f}%)")
still, starts, maxjump, maxlag, prev = 99, 0, 0.0, 0.0, None
for i, r in enumerate(rows):
    if r["field"] != "1" or r["layers_ok"] != "1":
        still, prev = 0, None
        continue
    dx, dy = int(r["cam_dx"]), int(r["cam_dy"])
    sx, sy = float(r["shown_dx"]), float(r["shown_dy"])
    maxlag = max(maxlag, abs(float(r["lag_x"])), abs(float(r["lag_y"])))
    moving = dx or dy
    if moving and still >= 8:
        starts += 1
        seq = rows[i:i + 12]
        real = [abs(int(q["cam_dx"])) + abs(int(q["cam_dy"])) for q in seq]
        shown = [round(abs(float(q["shown_dx"])) + abs(float(q["shown_dy"])), 2) for q in seq]
        print(f"walk from standing at frame {r['frame']}: real {real}\n                     shown {shown}")
    still = 0 if moving else still + 1
    s = abs(sx) + abs(sy)
    if prev is not None and (moving or prev > 0.01):
        maxjump = max(maxjump, abs(s - prev))
    prev = s
print(f"walks from standing {starts}; largest change of shown speed between frames {maxjump:.2f} px; largest lag {maxlag:.1f} px")
