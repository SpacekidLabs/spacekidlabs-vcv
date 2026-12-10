#!/usr/bin/env python3
"""Draws res/GENDY.svg (16HP, the family's bright look, scripts/kit.py), its colour-cap knobs
and its buttons. No text: labels and the screen are drawn in code (src/GendyModule.cpp).
WALK and BARRIER live in the right-click menu, so the screen gets their room.
Positions here must match src/GendyModule.cpp. Run from the repo root: python3 scripts/make_gendy_svgs.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

LOOK = "bright"
W = 81.28
RES = kit.RES / "gendy"
MINT = "#a6f4b7"
BLUE = "#7dd7f7"
PINK = "#f7b0d8"
CORAL = "#ffa584"
LIGHT = "#efefed"
SCREEN = (4.0, 19.5, W - 8.0, 37.5)
KNOB_Y, CV_Y = 79.0, 94.0
KNOB_X = [29.5, 43.0, 56.5, 70.0]          # TIME AMP POINTS EVOL, their CV jacks under them
PITCH = (12.0, 81.0, 11.6)
BUTTON_Y = 64.0
FREEZE_X, RESET_X, ATK_X, REL_X = 15.0, 29.0, 52.0, 66.0
FM_TRIM = (12.0, 96.4)
JACK_Y = 114.0
JACK_X = [7.4, 17.2, 27.0, 36.8, 46.6]     # V/OCT FM GATE FREEZE RESET
OUT_X = [63.6, 74.0]


def panel():
    p = kit.face(LOOK, W)
    p += kit.screen(*SCREEN)
    for x in KNOB_X:
        p += kit.ticks(LOOK, x, KNOB_Y, 4.8 + 0.8, 4.8 + 1.5)
    x, y, d = PITCH
    p += kit.ticks(LOOK, x, y, d / 2 + 0.8, d / 2 + 1.5)
    for x, y in ((ATK_X, BUTTON_Y), (REL_X, BUTTON_Y), FM_TRIM):
        p += kit.ticks(LOOK, x, y, 3.4, 4.0, 7)
    p += kit.rule(LOOK, 4, 103.4, W - 4, 103.4)
    for x in OUT_X:
        p += kit.out_box(LOOK, x, JACK_Y)
    p.append(kit.logo(LOOK, W / 2 - 9.0, 124.5, 18.0))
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
(kit.RES / "GENDY.svg").write_text(panel())
kit.knob_bright(9.6, {"pink": PINK, "mint": MINT})
kit.knob_bright(11.6, {"blue": BLUE})
kit.knob_bright(5.6, {"light": LIGHT})
kit.jack()
(RES / "freeze-0.svg").write_text(button(6.2, PINK))
(RES / "freeze-1.svg").write_text(button(6.2, "#ff7cc4"))
(RES / "reset-0.svg").write_text(button(6.2, CORAL))
(RES / "reset-1.svg").write_text(button(6.2, "#f2774c"))
print("wrote GENDY")
