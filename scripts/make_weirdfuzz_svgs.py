#!/usr/bin/env python3
"""Draws res/WEIRD-FUZZ.svg (10HP, the plugin's look) and writes src/WeirdFuzzWords.hpp, the words' letters
as outlines.
The words, labels and the red wave are drawn in code. Positions here must match src/WeirdFuzzModule.cpp.
Needs fontTools. Run from the repo root: ~/venvs/refrag_lab/bin/python3 scripts/make_weirdfuzz_svgs.py"""
import math
import sys
from pathlib import Path

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.ttLib import TTFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit

PAPER, INK = "#f1efea", "#0e0e0e"
W, X0, X1 = 50.8, 4.0, 46.8
COL_X = [W * f for f in (0.14, 0.38, 0.62, 0.86)]
# The name, the logo and the jacks sit where the neighbouring modules' do.
IO_Y = 114.9
BAND_Y, BAND_WAVES = 17.9, 4

# ---------------------------------------------------------------- the panel
N = 240
pluck = [sum(math.sin(2 * math.pi * k * i / N + 0.35 * k) / k ** 1.25 for k in range(1, 9)) for i in range(N)]
top = max(map(abs, pluck))
n = BAND_WAVES * N
edge = [(W * i / n, BAND_Y - pluck[i % N] / top) for i in range(n, -1, -2)]
p = [f'<rect width="{W}" height="{kit.H}" fill="{PAPER}"/>',
     f'<path d="M0 0H{W}L' + "L".join(f"{x:.3f} {y:.3f}" for x, y in edge) + f'Z" fill="{INK}"/>']
for x in COL_X[2:]:
    p.append(f'<rect x="{x - 4.4:.3f}" y="{IO_Y - 6.5:.3f}" width="8.8" height="11.1" fill="{INK}"/>')
src = (kit.RES / "spacekidlabs-logo.svg").read_text()
inner = src[src.index(">", src.index("<svg")) + 1: src.rindex("</svg>")]
for c in ("#f2f2f2", "#ffaa00"):
    inner = inner.replace(c, INK)
inner = inner.replace('stroke-width="1.5"', 'stroke-width="3.2"')
k = 19 / 279
p.append(f'<g transform="translate({W/2 - 9.5:.3f} {123.9 - 40*k:.3f}) scale({k:.5f})">{inner}</g>')
(kit.RES / "WEIRD-FUZZ.svg").write_text(kit.panel_svg(W, p))

# ---------------------------------------------------------------- the letters
font = TTFont(kit.RES / "fonts/anton-regular.ttf")
glyphs, cmap = font.getGlyphSet(), font.getBestCmap()
CAP = 1434.0 if "OS/2" not in font else float(font["OS/2"].sCapHeight or 1434)


def contours(text):
    """The word's outlines, flattened, no piece longer than a 25th of a capital: they get bent."""
    out, x = [], 0
    longest = CAP / 25
    for ch in text:
        pen = DecomposingRecordingPen(glyphs)
        glyphs[cmap[ord(ch)]].draw(pen)
        cur = []

        def to(a, b):
            m = max(1, math.ceil(math.dist(a, b) / longest))
            cur.extend((a[0] + (b[0] - a[0]) * i / m, a[1] + (b[1] - a[1]) * i / m) for i in range(1, m + 1))
        for op, args in pen.value:
            if op == "moveTo":
                cur = [args[0]]
            elif op == "lineTo":
                to(cur[-1], args[0])
            elif op == "qCurveTo":
                pts = list(args)
                if pts[-1] is None:  # a contour of curves only
                    pts = pts[:-1]
                    s = ((pts[-1][0] + pts[0][0]) / 2, (pts[-1][1] + pts[0][1]) / 2)
                    cur, pts = [s], pts + [s]
                for i, q in enumerate(pts[:-1]):
                    e = pts[-1] if i == len(pts) - 2 else ((q[0] + pts[i + 1][0]) / 2, (q[1] + pts[i + 1][1]) / 2)
                    a = cur[-1]
                    m = max(3, math.ceil((math.dist(a, q) + math.dist(q, e)) / longest))
                    cur.extend(((1 - t) ** 2 * a[0] + 2 * t * (1 - t) * q[0] + t * t * e[0],
                                (1 - t) ** 2 * a[1] + 2 * t * (1 - t) * q[1] + t * t * e[1]) for t in (j / m for j in range(1, m + 1)))
            elif op == "closePath":
                first = cur[0]
                if math.dist(cur[-1], first) > 1:
                    to(cur[-1], first)
                cur.pop()
                area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(cur, cur[1:] + cur[:1]))
                out.append(([(q[0] + x, -q[1]) for q in cur], area > 0))  # holes run the other way
            else:
                raise SystemExit(f"{ch}: {op}")
        x += font["hmtx"][cmap[ord(ch)]][0]
    xs = [q[0] for c, _ in out for q in c]
    ys = [q[1] for c, _ in out for q in c]
    l, t, w, h = min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)
    return [([((a - l) / w, (b - t) / h) for a, b in c], hole) for c, hole in out], w / h


WORDS = [("SPOT", "SPOT"), ("RESTART", "RESTART"), ("BACK", "BACK"), ("CRUNCH", "CRUNCH"), ("×2", "TWICE"), ("1-BIT", "BIT"), ("ORDER", "ORDER"), ("MIX", "MIX")]
aspect, body = {}, []
for text, name in WORDS:
    cs, aspect[text] = contours(text)
    pts = [q for c, _ in cs for q in c]
    ends, at = [], 0
    for c, hole in cs:
        at += len(c)
        ends.append(-at if hole else at)
    body.append(f"// {text}\nstatic const uint16_t {name}_XY[] = {{" + ", ".join(f"{round(a * 60000)}, {round(b * 60000)}" for a, b in pts) + "};\n"
                f"static const int {name}_ENDS[] = {{" + ", ".join(map(str, ends)) + "};\n")


def row(words, gap):
    """Side by side from edge to edge, each as wide as it naturally is."""
    h = (X1 - X0 - gap * (len(words) - 1)) / sum(aspect[t] for t in words)
    x, out = X0, []
    for t in words:
        out.append((x, aspect[t] * h))
        x += aspect[t] * h + gap
    return out


def picks(words, size, gap, right=None):
    """Small names in a row: where each starts and how wide it is."""
    w = [sum(font["hmtx"][cmap[ord(c)]][0] for c in t) / font["head"].unitsPerEm * size + 0.06 * len(t) for t in words]
    x, out = X0 if right is None else right - sum(w) - gap * (len(w) - 1), []
    for v in w:
        out.append((x, v))
        x += v + gap
    return out


fmt = lambda v: "{" + ", ".join(f"{{{a:.3f}f, {b:.3f}f}}" for a, b in v) + "}"
two, bit = row(["×2", "1-BIT"], 4.5)
order, mix = row(["ORDER", "MIX"], 4.5)
head = f"""#pragma once
// Written by scripts/make_weirdfuzz_svgs.py. WEIRD FUZZ's words: the letters of Anton Regular
// (THIRD_PARTY.md) as outlines, x and y 0..60000 across the word; a contour's end is negative when it is a hole.
#include <cstdint>

namespace fuzzwords {{

"""
tail = "\nstruct Word {\n\tconst uint16_t* xy;\n\tconst int* ends;\n\tint contours;\n};\n"
tail += "#define FUZZ_WORD(n) {n##_XY, n##_ENDS, (int) (sizeof(n##_ENDS) / sizeof(int))}\n"
tail += "enum { " + ", ".join("W_" + name for _, name in WORDS) + " };\n"
tail += "static const Word WORDS[] = {" + ", ".join(f"FUZZ_WORD({name})" for _, name in WORDS) + "};\n#undef FUZZ_WORD\n\n"
tail += "// Where things are and how wide (mm).\n"
tail += f"static const float TWICE_AT[2] = {{{two[0]:.3f}f, {two[1]:.3f}f}}, BIT_AT[2] = {{{bit[0]:.3f}f, {bit[1]:.3f}f}};\n"
tail += f"static const float ORDER_AT[2] = {{{order[0]:.3f}f, {order[1]:.3f}f}}, MIX_AT[2] = {{{mix[0]:.3f}f, {mix[1]:.3f}f}};\n"
tail += f"static const float MODES_AT[3][2] = {fmt(picks(['SPOT', 'RESTART', 'BACK'], 2.7, 1.9))};\n"
tail += f"static const float DIODES_AT[2][2] = {fmt(picks(['Si', 'Ge'], 2.7, 1.9, X1))};\n"
tail += "\n} // namespace fuzzwords\n"
(kit.ROOT / "src/WeirdFuzzWords.hpp").write_text(head + "\n".join(body) + tail)
print("wrote WEIRD-FUZZ", {t: round(a, 3) for t, a in aspect.items()})
