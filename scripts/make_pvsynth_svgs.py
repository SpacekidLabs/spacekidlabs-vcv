#!/usr/bin/env python3
"""Draws res/PVSYNTH.svg (20HP, the family's bright look, scripts/kit.py), its colour-cap knobs
and its buttons. No text: labels and the screen are drawn in code (src/PvSynthModule.cpp).
Layout: NAPKIN sketch "PV SYNTH" v1 (picked 2026-12-11), look 1 Bright · cream from
docs/mockups/pvsynth-looks.html. Knob caps in PV Synth's own Device-look colours.
Positions here must match src/PvSynthModule.cpp. Run from the repo root: python3 scripts/make_pvsynth_svgs.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

LOOK = "bright"
W = 101.6
RES = kit.RES / "pvsynth"
CORAL = "#f2603a"
AMBER = "#ffb23f"
WHITE = "#f0f0ec"
LILAC = "#b48cff"
LIGHT = "#efefed"
SCREEN = (4.0, 19.5, W - 8.0, 29.0)
BUTTON_Y, FREEZE_X, PING_X = 58.0, 41.5, 60.0
POS = (13.0, 72.0, 15.0)
KNOB_Y, CV_Y = 70.0, 86.5
KNOB_X = [34.0, 52.0, 70.0, 88.0]            # SPEED SMEAR FORMANT MORPH, their CV jacks under them
TRIM_Y = 96.0
TRIM_X = [30.5, 44.5, 58.5, 76.5, 90.5]      # TRANS NOISE SPREAD ATK REL
JACK_Y = 115.0
OUT_X = [82.0, 92.6]


def panel():
    p = kit.face(LOOK, W)
    p += kit.screen(*SCREEN)
    x, y, d = POS
    p += kit.ticks(LOOK, x, y, d / 2 + 0.8, d / 2 + 1.5)
    for x in KNOB_X:
        p += kit.ticks(LOOK, x, KNOB_Y, 5.0 + 0.8, 5.0 + 1.5)
    for x in TRIM_X:
        p += kit.ticks(LOOK, x, TRIM_Y, 3.4, 4.0, 7)
    p += kit.rule(LOOK, 4, 104.0, W - 4, 104.0)
    for x in OUT_X:
        p += kit.out_box(LOOK, x, JACK_Y)
    p.append(kit.logo(LOOK, 43.0, JACK_Y, 20.0))
    return kit.panel_svg(W, p)


def button(d, cap):
    r = d / 2
    return kit._svg(d, [
        f'<circle cx="{r}" cy="{r}" r="{r*0.97:.3f}" fill="#151515" stroke="#0b0b0b" stroke-width="0.25"/>',
        f'<circle cx="{r}" cy="{r}" r="{r*0.7:.3f}" fill="{cap}"/>',
        f'<circle cx="{r}" cy="{r - r*0.08:.3f}" r="{r*0.52:.3f}" fill="#ffffff" fill-opacity="0.18"/>',
    ])


RES.mkdir(parents=True, exist_ok=True)
for old in RES.glob("*.svg"):
    old.unlink()
(kit.RES / "PVSYNTH.svg").write_text(panel())
kit.knob_bright(15.0, {"coral": CORAL})
kit.knob_bright(10.0, {"coral": CORAL, "amber": AMBER, "white": WHITE, "lilac": LILAC})
kit.knob_bright(5.6, {"light": LIGHT})
kit.jack()
(RES / "freeze-0.svg").write_text(button(6.2, "#3a3a3a"))
(RES / "freeze-1.svg").write_text(button(6.2, CORAL))
(RES / "ping-0.svg").write_text(button(6.2, "#3a3a3a"))
(RES / "ping-1.svg").write_text(button(6.2, AMBER))
print("wrote PVSYNTH")
