#pragma once
// What each effect does, drawn over its picture as something to grab: the RASTER plugin's handles.rs. Only
// geometry, in the plugin's picture cells: 108 across, 220 rows of pitch (20 kHz at the top), 0,0 at the top left.
#include "Raster.hpp"

namespace raster {
namespace handles {

struct P {
	float x, y;
};
static const float W = 108.f, H = 220.f;
static const float COLS_PER_CELL = 3.f;
static const float ROWS_PER_OCT = H / OCTAVES;

// How long things are on the picture. `wide`: how much wider than the drawing the picture's own cells are, for
// what has to lie on the sound's own slants.
struct Time {
	float cells_per_beat = 31.25f, wide = 1.f;
};

inline float row_of_oct(float oct) { return H * (1.f - oct / OCTAVES); }
inline float fit(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }

// Where the end of a loop of step i of n goes: its true length while that fits, and never on top of the longer
// ones, which are parked at the right.
inline float loop_cells(double beats, int i, int n, const Time& t) {
	return fit((float) beats * t.cells_per_beat * t.wide, 6.f, 84.f - 9.f * (n - 1 - i));
}
inline float mask_len(float a, const Time& t) { return loop_cells(LENGTHS[length_index(a)] * 4.0, step(a, 5), 5, t); }
inline float mosh_len(float a, const Time& t) { return loop_cells(synced_beats(MOSH_TIMES[step(a, 6)], 4.0), step(a, 6), 6, t); }
inline float echo_len(float a, const Time& t) { return loop_cells(synced_beats(FEEDBACK_TIMES[step(a, 7)], 4.0), step(a, 7), 7, t); }

// A straight hit after Shear, at `pos` (0 bottom … 1 top): as slanted as in the picture (240 columns at full
// slant), moved so it stays on the panel.
inline float shear_x(float slant, float curve, float pos, const Time& t) {
	float full = 240.f / COLS_PER_CELL * t.wide;
	float foot = 54.f - 29.f * fit(slant / 0.4f, -1.f, 1.f);
	pos = clamp01(pos);
	return foot + full * slant * (slant >= 0.f ? std::pow(pos, curve) : 1.f - std::pow(1.f - pos, curve));
}
// A straight hit after Rotate, at a row.
inline float rotate_x(float angle, float zoom, float y, const Time& t) {
	return 54.f + (100.f - y) * (16.f / ROWS_PER_OCT / COLS_PER_CELL) * std::sin(angle) / zoom * t.wide;
}
// How far Swirl drags a hit, d sixteenths of an octave from its centre.
inline float swirl_x(float twist, float d, const Time& t) {
	float r = std::fabs(d);
	if (r >= 24.f) return 0.f;
	float fall = 1.f - r / 24.f;
	return std::fabs(d * std::sin(twist * fall * fall)) * 3.f / COLS_PER_CELL * t.wide;
}
static const float SHIFT_X = 30.f, SHIFT_Y = 123.f;  // where Shift's arrow starts
static const float SWIRL_GRIP = 10.f;                // how far up from Swirl's centre its Twist handle sits
// Sharpen's peak: height and half width.
inline P peak(float a, float b) { return P{6.f + 28.f * b, 20.f + 70.f * a}; }
inline P grow_radii(float a, float b) {
	float r = 10.f + 34.f * (1.f - a);
	return P{r * std::min(0.45f + 1.1f * b, 1.f), r * std::min(1.55f - 1.1f * b, 1.f)};
}
// Posterize's scale.
static const float SCALE_TOP = 125.f, SCALE_BOTTOM = 185.f, SCALE_X = 91.f, SCALE_W = 12.f;
// The first echo's height, out of 90.
inline float echo_height(float b) { return 14.f + 76.f * feedback_gain(b) / 0.95f; }

// Where the handle for a knob (0 = A, 1 = B) is; false if this effect has none for it (its bar does the job).
inline bool grip(int fx, int which, float a, float b, const Time& t, P& p) {
	const Mapped m(a, b);
	const float sn = std::sin(b * PI_F / 2.f), cs = std::cos(b * PI_F / 2.f);
	switch (fx * 2 + which) {
		case BLUR * 2: p = P{32.f + 66.f * a, 110.f}; break;
		case BLUR * 2 + 1: p = P{20.f, 98.f - ROWS_PER_OCT * 2.f * b}; break;
		case SHARPEN * 2: p = P{54.f, 125.f - peak(a, b).y}; break;
		case SHARPEN * 2 + 1: p = P{54.f + peak(a, b).x + 6.f, 125.f - peak(a, b).y * 0.2f}; break;
		case EDGE * 2: p = P{54.f + sn * (18.f + 28.f * a), 100.f - cs * (18.f + 28.f * a)}; break;
		case EDGE * 2 + 1: p = P{54.f - sn * 40.f, 100.f + cs * 40.f}; break;
		case SHIFT * 2: p = P{SHIFT_X, SHIFT_Y}; break;
		case SHEAR * 2: p = P{shear_x(m.slant, m.curve, 0.94f, t), H * 0.06f}; break;
		case SHEAR * 2 + 1: p = P{shear_x(m.slant, m.curve, 0.5f, t), H * 0.5f}; break;
		case ROTATE * 2: p = P{rotate_x(m.angle, m.zoom, 15.f, t), 15.f}; break;
		case ROTATE * 2 + 1: p = P{rotate_x(m.angle, m.zoom, 115.f + 70.f * b, t), 115.f + 70.f * b}; break;
		case MIRROR * 2: p = P{54.f, row_of_oct(m.pivot_oct)}; break;
		case PIXELSORT * 2 + 1: p = P{54.f, 133.f - ROWS_PER_OCT * m.sort_st / 12.f}; break;
		case SHUFFLE * 2: p = P{24.f + 72.f * a, 100.f}; break;
		case POSTERIZE * 2 + 1: p = P{SCALE_X, SCALE_BOTTOM - (SCALE_BOTTOM - SCALE_TOP) * m.gate}; break;
		case MASK * 2: p = P{10.f + mask_len(a, t), 9.f}; break;
		case DATAMOSH * 2: p = P{10.f + mosh_len(a, t), 9.f}; break;
		case SWIRL * 2: p = P{30.f + swirl_x(m.twist, SWIRL_GRIP, t), row_of_oct(m.swirl_oct) - ROWS_PER_OCT * SWIRL_GRIP / 16.f}; break;
		case SWIRL * 2 + 1: p = P{30.f, row_of_oct(m.swirl_oct)}; break;
		case GROW * 2: p = P{54.f + grow_radii(a, b).x * 0.70710678f, 100.f - grow_radii(a, b).y * 0.70710678f}; break;
		case FEEDBACK * 2: p = P{12.f + echo_len(a, t), 160.f}; break;
		case FEEDBACK * 2 + 1: p = P{12.f + echo_len(a, t), 160.f - echo_height(b)}; break;
		default: return false;
	}
	p.x = fit(p.x, 6.f, W - 6.f);
	p.y = fit(p.y, 8.f, H - 8.f);
	return true;
}

typedef std::vector<P> Line;
// The lines under the handles.
inline std::vector<Line> lines(int fx, float a, float b, const Time& t) {
	const Mapped m(a, b);
	P ga = {54.f, 100.f}, gb = ga;
	grip(fx, 0, a, b, t, ga);
	grip(fx, 1, a, b, t, gb);
	std::vector<Line> v;
	Line l;
	switch (fx) {
		case BLUR: v.push_back({gb, P{20.f, 110.f}, ga}); break;
		case SHARPEN: {
			P p = peak(a, b);
			for (int i = 0; i <= 96; i++) {
				float x = 6.f + i, d = std::fabs(x - 54.f) / p.x, e = (d - 2.f) / 0.7f;
				l.push_back(P{x, 125.f - p.y * (std::exp(-d * d) - 0.22f * std::exp(-e * e))});
			}
			v.push_back(l);
		} break;
		case EDGE: v.push_back({ga, gb}); break;
		case SHIFT: {
			// As long as a tone moves up or down.
			float tip = SHIFT_Y - ROWS_PER_OCT * m.shift_st / 12.f;
			v.push_back({P{SHIFT_X, SHIFT_Y}, P{SHIFT_X, tip}});
			if (std::fabs(tip - SHIFT_Y) > 7.f) {
				float s = tip > SHIFT_Y ? 5.f : -5.f;
				v.push_back({P{SHIFT_X - 3.5f, tip - s}, P{SHIFT_X, tip}, P{SHIFT_X + 3.5f, tip - s}});
			}
		} break;
		case SHEAR:
			for (int i = 0; i <= 100; i++) l.push_back(P{shear_x(m.slant, m.curve, 1.f - i / 100.f, t), H * i / 100.f});
			v.push_back(l);
			break;
		case ROTATE: v.push_back({P{rotate_x(m.angle, m.zoom, 0.f, t), 0.f}, gb}); break;
		case MIRROR: v.push_back({P{0.f, ga.y}, P{W, ga.y}}); break;
		case PIXELSORT: v.push_back({P{54.f, gb.y}, P{54.f, 133.f}, P{61.f, 133.f}}); break;
		case SHUFFLE: v.push_back({P{12.f, 93.f}, P{ga.x, 93.f}, P{ga.x, 107.f}, P{12.f, 107.f}, P{12.f, 93.f}}); break;
		case MASK:
		case DATAMOSH: v.push_back({P{10.f, 16.f}, P{10.f, 9.f}, P{ga.x, 9.f}, P{ga.x, 16.f}}); break;
		case SWIRL:
			for (int i = 0; i <= 160; i++) {
				float y = H * i / 160.f;
				l.push_back(P{30.f + swirl_x(m.twist, (OCTAVES * (1.f - y / H) - m.swirl_oct) * 16.f, t), y});
			}
			v.push_back(l);
			break;
		case GROW: {
			P r = grow_radii(a, b);
			for (int i = 0; i <= 60; i++) l.push_back(P{54.f + r.x * std::cos(TAU_F * i / 60.f), 100.f + r.y * std::sin(TAU_F * i / 60.f)});
			v.push_back(l);
		} break;
		case FEEDBACK: {
			float len = echo_len(a, t), ratio = echo_height(b) / 90.f;
			v.push_back({P{12.f, 160.f}, P{W - 6.f, 160.f}});
			v.push_back({P{12.f, 160.f}, P{12.f, 70.f}});
			float height = 90.f * ratio;
			for (float x = 12.f + len; x < W - 5.f && height > 3.f; x += len, height *= ratio) v.push_back({P{x, 160.f}, P{x, 160.f - height}});
		} break;
		default: break;
	}
	return v;
}

// The knob value for a handle pulled to `to`, coming from a and b. `moved` is this step's pull.
inline float pull(int fx, int which, float a, float b, const Time& t, P to, P moved) {
	const float now = which == 0 ? a : b;
	// Handles whose place says too little about the value: so many cells from one end to the other.
	switch (fx * 2 + which) {
		case SHEAR * 2: return clamp01(now + moved.x / 160.f);
		case SHEAR * 2 + 1: return clamp01(now - moved.x / 60.f);
		case SWIRL * 2: return clamp01(now + moved.x / (a < 0.5f ? -70.f : 70.f));
		// The arrow's tip goes as far as the mouse: 48 semitones from one end to the other.
		case SHIFT * 2: return clamp01(now - moved.y / (4.f * ROWS_PER_OCT));
	}
	// The rest: the value that puts the handle nearest the mouse.
	auto nearest = [&](float from, float till) {
		float best = now, least = 1e30f;
		for (int i = 0; i <= 200; i++) {
			float v = clamp01(from + (till - from) * i / 200.f);
			P p;
			if (!grip(fx, which, which == 0 ? v : a, which == 0 ? b : v, t, p)) return now;
			float miss = std::sqrt((p.x - to.x) * (p.x - to.x) + (p.y - to.y) * (p.y - to.y)) + 0.02f * std::fabs(v - now);
			if (miss < least) {
				least = miss;
				best = v;
			}
		}
		return best;
	};
	float v = nearest(0.f, 1.f);
	return nearest(v - 0.005f, v + 0.005f);
}

}  // namespace handles
}  // namespace raster
