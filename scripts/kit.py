"""The SpaceKidLabs Rack family kit: the parts every module's panel script uses, so all modules
look like one company. Two looks: "dark" (MARBLE) and "bright" (FAX). Picked 2026-12-08:
  dark knob = B "Soft", bright knob = A "Skirt" (colour caps), bright face = cream,
  title centred with a what-it-is line under it, lockup bottom left beside the outputs,
  a box per output jack (opposite colour to the face), black-nut jacks, flat black screens.
Text is drawn in code (src/Kit.hpp has the matching colours). Import from a scripts/make_*.py:
    import kit
"""
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RES = ROOT / "res"
KIT = RES / "kit"
H = 128.5
SWEEP = 0.83 * math.pi

LOOKS = {
    "dark": {"top": "#424242", "bot": "#353535", "hi": "#5a5a5a", "lo": "#1c1c1c",
             "ink": "#e2e0da", "tick": "#e2e0da", "rule_dark": "#1f1f1f", "rule_light": "#555555"},
    "bright": {"top": "#eeede8", "bot": "#dedcd5", "hi": "#fbfbf9", "lo": "#a9a8a3",
               "ink": "#1c1c1c", "tick": "#3a3a3a", "rule_dark": "#b9b7b0", "rule_light": "#fbfbf9"},
}
SCREEN = "#0b0d0e"
BOX_W, BOX_H = 9.9, 13.4


def pt(cx, cy, r, a):
    return cx + r * math.sin(a), cy - r * math.cos(a)


def line(x0, y0, x1, y1, color, width):
    return (f'<line x1="{x0:.3f}" y1="{y0:.3f}" x2="{x1:.3f}" y2="{y1:.3f}" stroke="{color}" '
            f'stroke-width="{width:.3f}" stroke-linecap="round"/>')


# ---------------------------------------------------------------- panel parts

def face(look, w):
    """The face, its bevel, and the gradient defs the other parts use."""
    L = LOOKS[look]
    return [
        f"""<defs>
    <linearGradient id="face" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{L['top']}"/><stop offset="1" stop-color="{L['bot']}"/>
    </linearGradient>
    <linearGradient id="cream" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#ecebe6"/><stop offset="1" stop-color="#d6d4cd"/>
    </linearGradient>
  </defs>""",
        f'<rect width="{w}" height="{H}" fill="url(#face)"/>',
        f'<path d="M0.2 {H-0.2} V0.2 H{w-0.2}" fill="none" stroke="{L["hi"]}" stroke-width="0.4"/>',
        f'<path d="M{w-0.2} 0.2 V{H-0.2} H0.2" fill="none" stroke="{L["lo"]}" stroke-width="0.4"/>',
    ]


def screen(x, y, w, h):
    """Screen B: a flat black window with round corners (same on both looks)."""
    return [f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="1.6" fill="{SCREEN}"/>']


def ticks(look, cx, cy, r0, r1, count=11, width=0.35):
    col = LOOKS[look]["tick"]
    out = []
    for i in range(count):
        a = -SWEEP + 2 * SWEEP * i / (count - 1)
        out.append(line(*pt(cx, cy, r0, a), *pt(cx, cy, r1, a), col, width))
    return out


def arc(look, cx, cy, r, width, a0, a1):
    x0, y0 = pt(cx, cy, r, a0)
    x1, y1 = pt(cx, cy, r, a1)
    large = 1 if (a1 - a0) > math.pi else 0
    return (f'<path d="M {x0:.3f} {y0:.3f} A {r} {r} 0 {large} 1 {x1:.3f} {y1:.3f}" fill="none" '
            f'stroke="{LOOKS[look]["tick"]}" stroke-width="{width}" stroke-linecap="round"/>')


def rule(look, x0, y0, x1, y1):
    """An engraved line: a dark line and a light one beside it."""
    L = LOOKS[look]
    dx, dy = (0.35, 0) if x0 == x1 else (0, 0.35)
    return [line(x0, y0, x1, y1, L["rule_dark"], 0.35), line(x0 + dx, y0 + dy, x1 + dx, y1 + dy, L["rule_light"], 0.25)]


def out_box(look, cx, jack_y):
    """A box round one output jack, the opposite colour to the face (its label goes inside,
    under the jack, at jack_y + 6.0)."""
    fill = "url(#cream)" if look == "dark" else "#1e1e1e"
    x, y = cx - BOX_W / 2, jack_y - 5.4
    return [f'<rect x="{x:.2f}" y="{y+0.15:.2f}" width="{BOX_W}" height="{BOX_H}" rx="0.3" fill="#000" fill-opacity="0.35"/>',
            f'<rect x="{x:.2f}" y="{y:.2f}" width="{BOX_W}" height="{BOX_H}" rx="0.3" fill="{fill}"/>']


def logo(look, x, cy, width):
    """The site's lockup (res/spacekidlabs-logo.svg, 279 x 80 units) at left x, centred on cy."""
    src = (RES / "spacekidlabs-logo.svg").read_text()
    inner = src[src.index(">", src.index("<svg")) + 1: src.rindex("</svg>")]
    ink = LOOKS[look]["ink"]
    inner = inner.replace('fill="#f2f2f2"', f'fill="{ink}"').replace('stroke="#f2f2f2"', f'stroke="{ink}"')
    inner = inner.replace('stroke-width="1.5"', 'stroke-width="3.2"')
    sc = width / 279.0
    return f'<g transform="translate({x:.3f} {cy - 40 * sc:.3f}) scale({sc:.5f})">{inner}</g>'


def panel_svg(w, parts):
    body = "\n  ".join(parts)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}mm" height="{H}mm" '
            f'viewBox="0 0 {w} {H}">\n  {body}\n</svg>\n')


# ---------------------------------------------------------------- knobs and jacks

def _svg(d, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{d}mm" height="{d}mm" '
            f'viewBox="0 0 {d} {d}">\n  ' + "\n  ".join(body) + "\n</svg>\n")


def tag(d):
    return f"{round(d * 10):d}"


def knob_dark(d):
    """Knob B "Soft": one smooth matte knob and a long light line. Writes
    res/kit/knob-dark-<tag>-bg.svg (still) and -fg.svg (turns); returns the tag."""
    r = d / 2
    KIT.mkdir(parents=True, exist_ok=True)
    (KIT / f"knob-dark-{tag(d)}-bg.svg").write_text(_svg(d, [
        f'<circle cx="{r}" cy="{r}" r="{r*0.92:.3f}" fill="#2a2a2a" stroke="#111111" stroke-width="{d*0.024:.3f}"/>',
        f'<circle cx="{r}" cy="{r}" r="{r*0.72:.3f}" fill="#ffffff" fill-opacity="0.05"/>',
    ]))
    (KIT / f"knob-dark-{tag(d)}-fg.svg").write_text(_svg(d, [
        line(r, r - r * 0.84, r, r - r * 0.2, "#e2e0da", d * 0.048),
    ]))
    return tag(d)


def knob_bright(d, caps):
    """Knob A "Skirt": ridged black skirt, a flat cap in a colour, a line across both. Writes
    res/kit/knob-bright-<tag>-<cap>-bg.svg for each cap {name: colour} and one -fg.svg."""
    r = d / 2
    KIT.mkdir(parents=True, exist_ok=True)
    for name, cap in caps.items():
        (KIT / f"knob-bright-{tag(d)}-{name}-bg.svg").write_text(_svg(d, [
            f'<circle cx="{r}" cy="{r}" r="{r:.3f}" fill="#151515"/>',
            f'<circle cx="{r}" cy="{r}" r="{r*0.64:.3f}" fill="#0b0b0b"/>',
            f'<circle cx="{r}" cy="{r}" r="{r*0.6:.3f}" fill="{cap}"/>',
            f'<circle cx="{r - r*0.12:.3f}" cy="{r - r*0.14:.3f}" r="{r*0.4:.3f}" fill="#ffffff" fill-opacity="0.1"/>',
        ]))
    body = []
    for i in range(36):
        a = 2 * math.pi * i / 36
        body.append(line(*pt(r, r, r * 0.72, a), *pt(r, r, r * 0.98, a), "#2e2e2e", d * 0.019).replace(' stroke-linecap="round"', ''))
    body.append(line(r, r - r * 0.97, r, r - r * 0.7, "#f2f0ea", d * 0.042))
    # the line on the cap: dark (-fg) for light caps, light (-fg-light) for dark caps
    for suffix, col in (("fg", "#1c1c1c"), ("fg-light", "#f2f0ea")):
        (KIT / f"knob-bright-{tag(d)}-{suffix}.svg").write_text(_svg(d, body + [line(r, r - r * 0.55, r, r - r * 0.12, col, d * 0.042)]))
    return tag(d)


def jack(d=7.6):
    """Jack C: a black nut and a silver washer (both looks)."""
    r = d / 2
    KIT.mkdir(parents=True, exist_ok=True)
    (KIT / "jack.svg").write_text(_svg(d, [
        f'<circle cx="{r}" cy="{r}" r="{r*0.95:.3f}" fill="#26292c" stroke="#111111" stroke-width="0.25"/>',
        f'<circle cx="{r}" cy="{r}" r="{r*0.6:.3f}" fill="#b9bcc0"/>',
        f'<circle cx="{r}" cy="{r}" r="{r*0.41:.3f}" fill="#050506"/>',
    ]))
