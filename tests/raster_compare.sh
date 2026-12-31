#!/bin/bash
# RASTER's engine here against the plugin's (tests/README.md). Slots and phases must be the same bit for bit; the
# whole engine has another FFT, so there the difference in level is printed.
#   tests/raster_compare.sh path/to/raster-ref path/to/raster_match
ref=$1; mine=$2; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export DYLD_LIBRARY_PATH=${RACK_DIR:-../Rack-SDK}
for w in $(printf 'slot:%s ' {0..15}) $(printf 'pghi:%s ' {0..5}) $(printf 'engine:%s ' {0..5}); do
	( "$ref" ${w%:*} ${w#*:} > "$T/$w.a"; "$mine" ${w%:*} ${w#*:} > "$T/$w.b" ) &
	while [ "$(jobs -r | wc -l)" -ge 6 ]; do sleep 0.05; done
done; wait
python3 - "$T" <<'PY'
import sys, math
from array import array
T, bad = sys.argv[1], 0
F = ["Off","Blur","Sharpen","Edge","Shift","Shear","Rotate","Mirror","Pixel Sort","Shuffle","Posterize","Mask","Swirl","Grow","Feedback","Datamosh"]
def get(w): return [array("f", open(f"{T}/{w}.{x}", "rb").read()) for x in "ab"]
def rms(v): return math.sqrt(sum(x * x for x in v) / len(v))
for kind, n in (("slot", 16), ("pghi", 6)):
    for i in range(n):
        a, b = get(f"{kind}:{i}")
        same = len(a) == len(b) and len(a) > 0 and a.tobytes() == b.tobytes()
        bad += not same
        far = ""
        if not same and len(a) == len(b):
            d = [abs(x - y) for x, y in zip(a, b)]
            far = f"  {sum(x > 0 for x in d) / len(d) * 100:.3f} % differ, by at most {max(d):.2g}, first at {next((j for j, x in enumerate(d) if x), -1)}"
        print(kind, F[i] if kind == "slot" else i, "same" if same else f"DIFFERENT {len(a)} {len(b)}{far}")
for i in range(6):
    a, b = get(f"engine:{i}")
    d = 20 * math.log10((rms([x - y for x, y in zip(a, b)]) + 1e-9) / rms(a))
    s = len(a) // 24
    lv = [20 * math.log10((rms(b[j*s:j*s+s]) + 1e-9) / (rms(a[j*s:j*s+s]) + 1e-9)) for j in range(1, 16)]
    print(f"engine {i}: difference {d:.1f} dB, level apart by at most {max(map(abs, lv)):.2f} dB in any quarter second, last second at most {max(map(abs, a[-4*s:])):.2g} and {max(map(abs, b[-4*s:])):.2g}")
sys.exit(bad > 0)
PY
