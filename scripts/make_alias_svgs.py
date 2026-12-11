#!/usr/bin/env python3
"""Draws res/ALIAS.svg (12HP, the family's bright look, scripts/kit.py, layout B "Grid" from
docs/mockups/alias-layouts.html), its knobs in the ALIAS plugin's Riso red and blue, and the
Track/Fixed switch. No text: labels and the screen are drawn in code (src/AliasModule.cpp).
Positions here must match src/AliasModule.cpp. Run from the repo root: python3 scripts/make_alias_svgs.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

LOOK = "bright"
W = 60.96
RES = kit.RES / "alias"
RED = "#ff4a3d"
BLUE = "#1f3aa8"
LIGHT = "#efefed"
KNOB_D = 11.0
KNOBS = {"rate": (14.5, 58.0), "tilt": (46.46, 58.0), "spread": (14.5, 78.5), "fm": (46.46, 78.5)}
TRIM = (30.48, 78.5)
JACK_X = [8.48 + 11.0 * i for i in range(5)]
ROW1_Y, ROW2_Y = 96.5, 110.5
ENV_D = 7.6  # ATK and REL in row 2, beside GATE


def panel():
    p = kit.face(LOOK, W)
    p += kit.screen(4.0, 21.4, 52.96, 25.0)
    for x, y in KNOBS.values():
        p += kit.ticks(LOOK, x, y, KNOB_D / 2 + 0.8, KNOB_D / 2 + 1.5)
    p += kit.ticks(LOOK, *TRIM, 3.4, 4.0, 7)
    p += kit.rule(LOOK, 4, 90.0, W - 4, 90.0)
    for x in JACK_X[1:3]:
        p += kit.ticks(LOOK, x, ROW2_Y, ENV_D / 2 + 0.6, ENV_D / 2 + 1.3)
    for x in JACK_X[3:]:
        p += kit.out_box(LOOK, x, ROW2_Y)
    # Row 2 is GATE ATK REL OUT L OUT R, so the lockup sits centred under it, between the screws.
    # x nudged 0.06 mm left so the ink (not the box) is centred, measured on the screenshot
    p.append(kit.logo(LOOK, W / 2 - 9.06, 124.2, 18.0))
    return kit.panel_svg(W, p)


def switch(up):
    """A small black toggle: lever up = Tracked (value 0), down = Fixed (value 1)."""
    w, h = 4.0, 8.4
    ly = 0.7 if up else h / 2 + 0.1
    return kit._svg(w, [
        f'<rect x="0.2" y="0.2" width="{w-0.4}" height="{h-0.4}" rx="1.1" fill="#151515" stroke="#0b0b0b" stroke-width="0.25"/>',
        f'<rect x="0.75" y="{ly:.2f}" width="{w-1.5}" height="{h/2-0.8:.2f}" rx="0.6" fill="#dcdad3"/>',
        f'<rect x="0.75" y="{ly + (0 if up else h/2-1.3):.2f}" width="{w-1.5}" height="0.5" rx="0.2" fill="#ffffff" fill-opacity="0.6"/>',
    ]).replace(f'height="{w}mm" viewBox="0 0 {w} {w}"', f'height="{h}mm" viewBox="0 0 {w} {h}"')


RES.mkdir(parents=True, exist_ok=True)
for old in RES.glob("*.svg"):
    old.unlink()
(kit.RES / "ALIAS.svg").write_text(panel())
kit.knob_bright(KNOB_D, {"red": RED, "blue": BLUE, "light": LIGHT})
kit.knob_bright(5.6, {"light": LIGHT})
kit.knob_bright(ENV_D, {"light": LIGHT})
kit.jack()
(RES / "switch-0.svg").write_text(switch(True))
(RES / "switch-1.svg").write_text(switch(False))
print("wrote ALIAS")
