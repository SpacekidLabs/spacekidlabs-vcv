#!/usr/bin/env python3
"""Draws res/FAX.svg (12HP, the family's bright look, scripts/kit.py), its colour-cap knobs and
the FAX/PHONE keys. No text: labels and the paper are drawn in code (src/FaxModule.cpp).
Positions here must match src/FaxModule.cpp. Run from the repo root: python3 scripts/make_fax_svgs.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

LOOK = "bright"
W = 60.96
SALMON = "#f4a084"
LIGHT = "#efefed"
KEY_OFF = "#f8f7f3"
KEY_ON = "#1e1e1e"
BIG_X = [12.0, 30.48, 49.0]
BIG_Y = 61.0
SMALL_X = [9.6, 23.4, 37.4, 51.3]
SMALL_Y = 75.4
OUT_X = [44.6, 55.0]
OUT_Y = 113.4


def panel():
    p = kit.face(LOOK, W)
    # the paper bay: a flat black window, the print head at its foot with its slot
    p += kit.screen(3.6, 19.4, 53.76, 27.6)
    p.append('<rect x="3.6" y="44.1" width="53.76" height="2.9" rx="0.6" fill="#15171a"/>')
    p.append('<rect x="4.4" y="44.25" width="52.16" height="0.35" fill="#000"/>')
    p.append('<line x1="5" y1="46.1" x2="55.96" y2="46.1" stroke="#3a3e42" stroke-width="0.3"/>')
    for cx in BIG_X:
        p += kit.ticks(LOOK, cx, BIG_Y, 5.3, 6.0)
    for cx in SMALL_X:
        p += kit.ticks(LOOK, cx, SMALL_Y, 4.5, 5.1)
    for x in OUT_X:
        p += kit.out_box(LOOK, x, OUT_Y)
    p.append(kit.logo(LOOK, 1.4, 115.2, 23.5))
    return kit.panel_svg(W, p)


def switch(phone):
    """FAX / PHONE as two keys: the chosen one dark with a salmon LED (the words are drawn in code)."""
    w, h = 30.0, 5.4
    body = []
    for i, on in enumerate((not phone, phone)):
        x = 0.25 + i * (w / 2)
        body.append(f'<rect x="{x:.2f}" y="0.25" width="{w/2-0.5:.2f}" height="{h-0.5}" rx="0.6" '
                    f'fill="{KEY_ON if on else KEY_OFF}" stroke="#9a9890" stroke-width="0.2"/>')
        cx = x + 1.9
        if on:
            body.append(f'<circle cx="{cx:.2f}" cy="{h/2}" r="1.3" fill="{SALMON}" fill-opacity="0.25"/>')
        body.append(f'<circle cx="{cx:.2f}" cy="{h/2}" r="0.6" fill="{SALMON if on else "#9a9890"}"/>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}mm" height="{h}mm" viewBox="0 0 {w} {h}">\n  '
            + "\n  ".join(body) + "\n</svg>\n")


for f in ("fax-knob-bg.svg", "fax-knob-fg.svg", "fax-knob-small-bg.svg", "fax-knob-small-fg.svg", "fax-jack.svg"):
    (kit.RES / f).unlink(missing_ok=True)
(kit.RES / "FAX.svg").write_text(panel())
kit.knob_bright(9.0, {"salmon": SALMON})
kit.knob_bright(7.4, {"light": LIGHT})
kit.jack()
(kit.RES / "fax-switch-0.svg").write_text(switch(False))
(kit.RES / "fax-switch-1.svg").write_text(switch(True))
print("wrote FAX")
