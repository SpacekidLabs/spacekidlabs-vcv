#!/usr/bin/env python3
"""Draws res/MARBLE.svg (10HP, the family's dark look, scripts/kit.py).
No text: labels and the screen are drawn in code (src/MarbleModule.cpp). Positions here must
match src/MarbleModule.cpp. Run from the repo root: python3 scripts/make_marble_svgs.py"""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

LOOK = "dark"
W = 50.8
SWEEP = kit.SWEEP
COL_X = [13.2, 37.6]          # knob columns: marble A, marble B
KNOB_Y = [47.4, 68.2]
JACK_X = [7.1, 19.3, 31.5, 43.7]
OUT_Y = [100.4, 113.4]        # A's outputs, then B's, on the right


def panel():
    p = kit.face(LOOK, W)
    p += kit.screen(6.6, 18.9, 37.6, 19.3)
    # arcs on the outer side of each column, away from the DROP buttons in the middle
    for cx, (a0, a1) in zip(COL_X, ((-SWEEP, -0.15 * math.pi), (0.15 * math.pi, SWEEP))):
        for ky in KNOB_Y:
            p += kit.ticks(LOOK, cx, ky, 6.6, 7.5)
            p.append(kit.arc(LOOK, cx, ky, 8.3, 0.5, a0, a1))
    for y in OUT_Y:
        for x in JACK_X[2:]:
            p += kit.out_box(LOOK, x, y)
    p.append(kit.logo(LOOK, 1.4, 115.2, 23.5))
    return kit.panel_svg(W, p)


(kit.RES / "MARBLE.svg").write_text(panel())
kit.knob_dark(10.6)
kit.jack()
print("wrote MARBLE")
