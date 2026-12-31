#!/usr/bin/env python3
"""Draws res/RASTER.svg (12HP) and res/RASTER-X4.svg (34HP): paper, the boxes round the outputs and the logo.
The pictures, lines, words and controls are drawn in code. Positions here must match src/RasterModule.cpp.
Run from the repo root: python3 scripts/make_raster_svgs.py"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

PAPER, INK = "#f2efe6", "#17161b"
IO_Y = 114.9  # the jacks and the logo sit where the neighbouring modules' do

src = (kit.RES / "spacekidlabs-logo.svg").read_text()
logo = src[src.index(">", src.index("<svg")) + 1: src.rindex("</svg>")]
for c in ("#f2f2f2", "#ffaa00"):
    logo = logo.replace(c, INK)
logo = logo.replace('stroke-width="1.5"', 'stroke-width="3.2"')


def panel(name, w, outs):
    k = 19 / 279
    p = [f'<rect width="{w}" height="{kit.H}" fill="{PAPER}"/>']
    p += [f'<rect x="{x - 4.6:.3f}" y="{IO_Y - 6.9:.3f}" width="9.2" height="11.6" fill="{INK}"/>' for x in outs]
    p.append(f'<g transform="translate({w/2 - 9.5:.3f} {123.9 - 40*k:.3f}) scale({k:.5f})">{logo}</g>')
    (kit.RES / f"{name}.svg").write_text(kit.panel_svg(w, p))


panel("RASTER", 60.96, (37.8, 52.4))
panel("RASTER-X4", 172.72, (152.2, 165.5))
print("wrote RASTER, RASTER-X4")
