#!/usr/bin/env python3
"""Draws res/COIL.svg (14HP, the family's bright look, scripts/kit.py, a row of
faders), its faders, SPREAD knob and the 3-way SERIES switch. No text:
labels and the strand screen are drawn in code (src/CoilModule.cpp).
Positions here must match src/CoilModule.cpp. Run from the repo root: python3 scripts/make_coil_svgs.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

LOOK = "bright"
W = 71.12
RES = kit.RES / "coil"
ORANGE = "#ff5a1f"
LIGHT = "#efefed"
FADER_X = [9.0, 22.3, 35.6, 48.9, 62.2]
FADER_Y = 59.5            # centre of the fader
FADER_W, FADER_H = 6.0, 30.0
TRAVEL = 12.8             # handle centre goes ±TRAVEL from FADER_Y
CV_Y = 87.0
# Row 2: V/OCT GATE ATK REL SPREAD on the fader columns; row 3: SERIES, logo, OUT L, OUT R.
ROW2_Y = 100.5
ROW3_Y = 114.0
SMALL = [(x, ROW2_Y) for x in FADER_X[2:]]  # ATK, REL, SPREAD
SPREAD_D = 7.0
SWITCH = (7.0, ROW3_Y)
SCREEN = (4.0, 20.5, 63.12, 22.0)


def panel():
    p = kit.face(LOOK, W)
    p += kit.screen(*SCREEN)
    tick = kit.LOOKS[LOOK]["tick"]
    for x in FADER_X:
        for i in range(9):
            y = FADER_Y - TRAVEL + 2 * TRAVEL * i / 8
            w = 0.35 if i in (0, 4, 8) else 0.2
            p.append(kit.line(x - 4.4, y, x - 3.3, y, tick, w))
    for xy in SMALL:
        p += kit.ticks(LOOK, *xy, SPREAD_D / 2 + 0.7, SPREAD_D / 2 + 1.3, 7)
    for x in FADER_X[3:]:
        p += kit.out_box(LOOK, x, ROW3_Y)
    p.append(kit.logo(LOOK, 23.5, ROW3_Y, 18.0))
    return kit.panel_svg(W, p)


def fader_bg():
    w, h = FADER_W, FADER_H
    top, bot = h / 2 - TRAVEL, h / 2 + TRAVEL
    return kit._svg(w, [
        f'<rect x="{w/2-0.8}" y="{top-0.6:.2f}" width="1.6" height="{bot-top+1.2:.2f}" rx="0.8" fill="#151515"/>',
        f'<rect x="{w/2-0.25}" y="{top:.2f}" width="0.5" height="{bot-top:.2f}" rx="0.25" fill="#000"/>',
    ]).replace(f'height="{w}mm" viewBox="0 0 {w} {w}"', f'height="{h}mm" viewBox="0 0 {w} {h}"')


def fader_handle(cap):
    w, h = 5.8, 4.4
    return kit._svg(w, [
        f'<rect x="0" y="0.15" width="{w}" height="{h-0.15}" rx="0.55" fill="#000" fill-opacity="0.3"/>',
        f'<rect x="0" y="0" width="{w}" height="{h-0.2}" rx="0.55" fill="#1d1d1f"/>',
        f'<rect x="0.3" y="0.3" width="{w-0.6}" height="1.0" rx="0.3" fill="#ffffff" fill-opacity="0.07"/>',
        f'<rect x="0.6" y="{h/2-0.4:.2f}" width="{w-1.2}" height="0.6" fill="{cap}"/>',
    ]).replace(f'height="{w}mm" viewBox="0 0 {w} {w}"', f'height="{h}mm" viewBox="0 0 {w} {h}"')


def switch3(pos):
    """A black 3-way toggle: lever at the top (ALL, 0), middle (NO 3RDS, 1), bottom (MÖBIUS, 2)."""
    w, h = 4.0, 9.6
    lh = 2.8
    ly = 0.6 + pos * (h - 1.2 - lh) / 2
    return kit._svg(w, [
        f'<rect x="0.2" y="0.2" width="{w-0.4}" height="{h-0.4}" rx="1.1" fill="#151515" stroke="#0b0b0b" stroke-width="0.25"/>',
        f'<rect x="0.75" y="{ly:.2f}" width="{w-1.5}" height="{lh}" rx="0.6" fill="#dcdad3"/>',
        f'<rect x="0.75" y="{ly:.2f}" width="{w-1.5}" height="0.5" rx="0.2" fill="#ffffff" fill-opacity="0.6"/>',
    ]).replace(f'height="{w}mm" viewBox="0 0 {w} {w}"', f'height="{h}mm" viewBox="0 0 {w} {h}"')


RES.mkdir(parents=True, exist_ok=True)
for old in RES.glob("*.svg"):
    old.unlink()
(kit.RES / "COIL.svg").write_text(panel())
(RES / "fader.svg").write_text(fader_bg())
(RES / "handle-orange.svg").write_text(fader_handle(ORANGE))
(RES / "handle-light.svg").write_text(fader_handle(LIGHT))
for i in range(3):
    (RES / f"series-{i}.svg").write_text(switch3(i))
kit.knob_bright(SPREAD_D, {"light": LIGHT})
kit.jack()
print("wrote COIL")
