// RASTER's engine for VCV Rack, ported line for line from the RASTER plugin 0.1.1 (its
// src/engine.rs, fx.rs, pghi.rs, stamp.rs, limiter.rs). Audio → a rolling STFT spectrogram ("the picture") → image
// effects, one after the other → phase guessed by RTPGHI → audio. Hann windows, hop = M/8, M = 1024 (Fast) or
// 2048 (Sharp). `Engine<4>` is the plugin (RASTER X4), `Engine<1>` has one effect and looks less far ahead (RASTER).
// Latency: M + (SLOTS·LOOK + 1)·hop samples, +1.5 ms for the limiter.
// The FFT is pffft (src/FftAlign.hpp); everything else is the plugin's, checked by tests/raster_match.cpp.
#pragma once
#include "FftAlign.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace raster {

static const int MAX_M = 2048;
static const int MAX_BINS = MAX_M / 2 + 1;
static const int HISTORY = 256;  // columns kept per stage
static const int LOOK = 2;       // columns the slot looks ahead
static const float MAX_PAST = (float) (HISTORY - 4 * LOOK - 8);  // as the plugin, however many slots there are

static const float DB_FLOOR = -100.f;
static const float DB_RANGE = 112.f;
static const float F_LOW = 20.f;
static const float COLS_PER_OCT = 16.f;
static const int BANDS = 16;
static const float MASK_DEPTH = 60.f / DB_RANGE;
static const float MASK_ADD = 0.82f;
static const float MASK_GRAIN = 0.25f;
static const float SWIRL_R = 1.5f * COLS_PER_OCT;
static const float SWIRL_TIME = 3.f;
static const float GROW_MAX = 6.f;
static const float GROW_TIME = 4.f;
static const int GROW_COLS = 32;
static const float MOSH_PER_OCT = 48.f;
static const int MOSH_GRID = 512;
static const int MOSH_SEARCH = 8;
static const int MOSH_COLS = 2048;
static const float MOSH_LEAK = 0.97f;
static const float GUARD = 4.f;
static const int FB_COLS = 1024;
static const float FB_CEIL = 0.25f;
// A Mask adds its stamp only while a sound comes in: anything over this (dB), and after it for HOLD seconds,
// then fading out over FADE seconds.
static const float PLAYING_DB = -90.f, PLAYING_HOLD = 0.25f, PLAYING_FADE = 0.25f;
static const float PI_F = 3.14159265358979f;
static const float TAU_F = 6.28318530717959f;

enum Fx { OFF, BLUR, SHARPEN, EDGE, SHIFT, SHEAR, ROTATE, MIRROR, PIXELSORT, SHUFFLE, POSTERIZE, MASK, SWIRL, GROW, FEEDBACK, DATAMOSH, FX_COUNT };
static const char* const FX_NAMES[FX_COUNT] = {"Off", "Blur", "Sharpen", "Edge", "Shift", "Shear", "Rotate", "Mirror",
	"Pixel Sort", "Shuffle", "Posterize", "Mask", "Swirl", "Grow", "Feedback", "Datamosh"};
static const char* const FX_A[FX_COUNT] = {"A", "Time", "Amount", "Gain", "Pitch", "Slant", "Angle", "Pivot",
	"Threshold", "Block", "Steps", "Length", "Twist", "Grow", "Time", "Key"};
static const char* const FX_B[FX_COUNT] = {"B", "Pitch", "Radius", "Direction", "Hz", "Curve", "Zoom", "Below",
	"Length", "Chance", "Gate", "Mode", "Centre", "Shape", "Repeats", "Strength"};

inline float hash01(uint64_t x) {
	x ^= x >> 33;
	x *= 0xff51afd7ed558ccdULL;
	x ^= x >> 33;
	x *= 0xc4ceb9fe1a85ec53ULL;
	x ^= x >> 33;
	return (float) (x >> 40) / (float) (1ULL << 24);
}
inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
inline float db_to_v(float db) { return clamp01((db - DB_FLOOR) / DB_RANGE); }
inline float v_to_db(float v) { return DB_FLOOR + v * DB_RANGE; }
inline float v_to_power(float v) { return v <= 0.f ? 0.f : std::pow(10.f, v_to_db(v) / 10.f); }
// Under −100 dB (with some room for rounding) is black.
inline float power_to_v(float p) { return p < 0.99e-10f ? 0.f : db_to_v(10.f * std::log10(p)); }
inline int step(float v, int n) { return std::min((int) (clamp01(v) * n), n - 1); }

struct Synced { const char* text; double beats; bool bars; };
static const Synced FEEDBACK_TIMES[7] = {{"1/16", 0.25, false}, {"1/8", 0.5, false}, {"1/8 dot", 0.75, false},
	{"1/4", 1.0, false}, {"1/4 dot", 1.5, false}, {"1/2", 2.0, false}, {"1 bar", 1.0, true}};
static const Synced MOSH_TIMES[6] = {{"1/16", 0.25, false}, {"1/8", 0.5, false}, {"1/4", 1.0, false},
	{"1/2", 2.0, false}, {"1 bar", 1.0, true}, {"2 bars", 2.0, true}};
inline double synced_beats(const Synced& t, double bar) { return t.bars ? t.beats * bar : t.beats; }
inline float feedback_gain(float b) { return clamp01(b) * 0.95f; }

// ---------------------------------------------------------------- Mask stamps (stamp.rs)
static const int SW = 64, SH = 48, CELLS = SW * SH;
static const float OCTAVES = 9.965784f;
static const double LENGTHS[5] = {0.25, 0.5, 1.0, 2.0, 4.0};
static const char* const LENGTH_TEXT[5] = {"1/4 bar", "1/2 bar", "1 bar", "2 bars", "4 bars"};
inline int length_index(float a) { return std::min((int) (a * 5), 4); }
enum Pattern { SWEEP, RISE, GATE, STRIPES, BLOCKS, PATTERNS };
static const char* const PATTERN_NAMES[PATTERNS] = {"Sweep", "Rise", "Gate", "Stripes", "Blocks"};

// A place in a stamp's column: the rows below and above, and how far between.
struct Row { uint8_t a, b; float f; };
inline Row stamp_row(float oct) {
	float y = std::min(std::max(oct / OCTAVES * SH - 0.5f, 0.f), (float) (SH - 1));
	int y0 = (int) y;
	return Row{(uint8_t) y0, (uint8_t) std::min(y0 + 1, SH - 1), y - y0};
}

inline void make_pattern(Pattern p, uint8_t* cells, uint32_t seed) {
	uint32_t rng = seed | 1;
	auto rnd = [&]() {
		rng ^= rng << 13;
		rng ^= rng >> 17;
		rng ^= rng << 5;
		return (float) rng / (float) UINT32_MAX;
	};
	for (int y = 0; y < SH; y++)
		for (int x = 0; x < SW; x++) {
			float fx = (float) x / SW, fy = (float) y / SH, v = 0.f;
			switch (p) {
				case SWEEP: v = clamp01(1.f - std::fabs(fy - (0.1f + 0.8f * fx)) / 0.12f); break;
				case RISE: v = clamp01((0.3f + 0.7f * fx - fy) / 0.08f + 0.5f); break;
				case GATE: {
					int st = x / 4;
					bool open = (x % 4) < 2;
					v = !open ? 0.f : (st % 4 == 0 ? 1.f : (fy < 0.45f ? 0.9f : 0.f));
				} break;
				case STRIPES: {
					float ph = fy * 6.f + fx;
					ph -= std::floor(ph);
					v = ph < 0.5f ? 1.f : 0.1f;
				} break;
				default: break;
			}
			cells[y * SW + x] = (uint8_t) (v * 255.f);
		}
	if (p == BLOCKS)
		for (int by = 0; by < 6; by++)
			for (int bx = 0; bx < 8; bx++) {
				uint8_t v = rnd() < 0.45f ? (uint8_t) (155.f + rnd() * 100.f) : 0;
				for (int y = by * 8; y < (by + 1) * 8; y++)
					for (int x = bx * 8; x < (bx + 1) * 8; x++) cells[y * SW + x] = v;
			}
}

// ---------------------------------------------------------------- knobs → units (Mapped)
struct Mapped {
	float blur_tau, blur_st, sharp_st, edge_gain, shift_st, shift_hz, slant, curve, angle, zoom, pivot_oct, sort_st;
	int block;
	int levels;
	float gate, twist, swirl_oct, grow;
	Mapped(float a, float b) {
		auto bip = [](float x) { return (x - 0.5f) * 2.f; };
		float hz = bip(b);
		blur_tau = a * a * 3.f;
		blur_st = b * 24.f;
		sharp_st = 0.5f + b * 11.5f;
		edge_gain = 1.f + a * a * 23.f;
		shift_st = bip(a) * 24.f;
		shift_hz = (hz > 0.f ? 1.f : (hz < 0.f ? -1.f : 0.f)) * hz * hz * 2000.f;
		slant = bip(a);
		curve = std::exp2(bip(b) * 2.f);
		angle = bip(a) * (PI_F / 4.f);
		zoom = std::exp2(bip(b));
		pivot_oct = std::log2(50.f / F_LOW) + a * std::log2(10000.f / 50.f);
		sort_st = 1.f + b * 47.f;
		block = 2 + (int) std::round(a * a * 62.f);
		levels = 2 + (int) std::round((1.f - a) * (1.f - a) * 30.f);
		gate = b * 0.8f;
		twist = bip(a) * TAU_F;
		swirl_oct = b * std::log2(20000.f / F_LOW);
		grow = bip(a);
	}
};

inline std::string text(const char* how, double v) {
	char s[48];
	std::snprintf(s, sizeof s, how, v);
	return s;
}
inline std::string percent(float v) { return text("%.0f %%", v * 100.f); }
inline std::string hz_text(float hz) { return hz >= 1000.f ? text("%.1f kHz", hz / 1000.f) : text("%.0f Hz", hz); }

// Knob A (which = 0) or B (1) as the plugin's window writes it, but with a plain minus.
inline std::string format(int fx, int which, float v) {
	Mapped m(which == 0 ? v : 0.5f, which == 1 ? v : 0.5f);
	switch (fx * 2 + which) {
		case BLUR * 2: return text("%.0f ms", m.blur_tau * 1000.f);
		case BLUR * 2 + 1: return text("%.1f st", m.blur_st);
		case SHARPEN * 2 + 1: return text("%.1f st", m.sharp_st);
		case EDGE * 2: return text("×%.1f", m.edge_gain);
		case EDGE * 2 + 1: return v < 0.34f ? "time " + percent(1.f - v) : v > 0.66f ? "pitch " + percent(v) : "both";
		case SHIFT * 2: return text("%+.1f st", m.shift_st);
		case SHIFT * 2 + 1: return text("%+.0f Hz", m.shift_hz);
		case SHEAR * 2: return m.slant >= 0.f ? "highs " + percent(m.slant) : "lows " + percent(-m.slant);
		case SHEAR * 2 + 1: return text("%.2f", m.curve);
		case ROTATE * 2: return text("%+.0f°", m.angle * 180.f / PI_F);
		case ROTATE * 2 + 1: return text("×%.2f", m.zoom);
		case MIRROR * 2: return hz_text(F_LOW * std::exp2(m.pivot_oct));
		case PIXELSORT * 2: return text("%.0f dB", v_to_db(v));
		case PIXELSORT * 2 + 1: return text("%.0f st", m.sort_st);
		case SHUFFLE * 2: return text("%.0f cols", m.block);
		case POSTERIZE * 2: return text("%.0f", m.levels);
		case POSTERIZE * 2 + 1: return text("%.0f dB", v_to_db(m.gate));
		case MASK * 2: return LENGTH_TEXT[length_index(v)];
		case MASK * 2 + 1: return v < 0.02f ? "filter" : v > 0.98f ? "add" : "add " + percent(v);
		case SWIRL * 2: return text("%+.0f°", m.twist * 180.f / PI_F);
		case SWIRL * 2 + 1: return hz_text(F_LOW * std::exp2(m.swirl_oct));
		case GROW * 2: return std::fabs(m.grow) < 0.02f ? "off" : m.grow < 0.f ? "dilate " + percent(-m.grow) : "erode " + percent(m.grow);
		case GROW * 2 + 1: return v < 0.4f ? "tall" : v > 0.6f ? "wide" : "round";
		case FEEDBACK * 2: return FEEDBACK_TIMES[step(v, 7)].text;
		case FEEDBACK * 2 + 1: return percent(feedback_gain(v));
		case DATAMOSH * 2: return MOSH_TIMES[step(v, 6)].text;
		default: return percent(v);
	}
}

// ---------------------------------------------------------------- frequency layout (Geo)
struct Geo {
	int bins = 0;
	float bin_hz = 1.f, hop_s = 0.f, oct_max = 1.f;
	uint32_t version = 0;       // goes up with every change, so that what was worked out for another layout is made again
	float oct[MAX_BINS] = {};   // log2(f / F_LOW) of each bin (bin 0 counted as half a bin)
	uint8_t band[MAX_BINS] = {};  // each bin's band (Shuffle, Datamosh)
	Row stamp[MAX_BINS];        // each bin's place in a stamp's column
	struct Between { uint16_t k0, k1; float f; } grid[MOSH_GRID];  // Datamosh's grid: the bins each point lies between
	int grid_len = 0;

	void configure(int m, int hop, float sr) {
		bins = m / 2 + 1;
		bin_hz = sr / m;
		hop_s = hop / sr;
		for (int k = 0; k < bins; k++) oct[k] = std::log2(std::max((float) k, 0.5f) * bin_hz / F_LOW);
		oct_max = oct[bins - 1];
		version++;
		float span = oct_max / BANDS;
		for (int k = 0; k < bins; k++) {
			band[k] = (uint8_t) std::min((int) (std::max(oct[k], 0.f) / span), BANDS - 1);
			stamp[k] = stamp_row(oct[k]);
		}
		grid_len = std::min((int) (oct_max * MOSH_PER_OCT) + 1, MOSH_GRID);
		for (int i = 0; i < grid_len; i++) {
			float k = std::min(bin_of_oct(i / MOSH_PER_OCT), (float) (bins - 1));
			int k0 = (int) std::floor(k);
			grid[i] = Between{(uint16_t) k0, (uint16_t) std::min(k0 + 1, bins - 1), k - k0};
		}
	}
	float bin_of_oct(float o) const { return F_LOW * std::exp2(o) / bin_hz; }
};

// A place in the picture between four pixels, seen from the column being written.
struct Place {
	static const uint16_t OUTSIDE = 0xffff;
	uint16_t k0 = 0, k1 = 0;  // the bins below and above, and how far between
	float fk = 0.f;
	int16_t t0 = 0;           // the column before, and how far to the next
	float ft = 0.f;

	Place() {}
	Place(float dt, float k, int bins) {
		if (!(k >= 0.f && k <= (float) (bins - 1))) {
			k0 = OUTSIDE;
			return;
		}
		dt = std::min(std::max(dt, -MAX_PAST), (float) LOOK);
		float t = std::floor(dt);
		int b = (int) std::floor(k);
		k0 = (uint16_t) b;
		k1 = (uint16_t) std::min(b + 1, bins - 1);
		fk = k - b;
		t0 = (int16_t) t;
		ft = dt - t;
	}
};

// One stage's picture: HISTORY columns of MAX_BINS, by absolute column number.
struct Ring {
	std::vector<float> data;
	Ring() : data((size_t) HISTORY * MAX_BINS, 0.f) {}
	float* col(uint64_t t) { return &data[(size_t) (t % HISTORY) * MAX_BINS]; }
	const float* col(uint64_t t) const { return &data[(size_t) (t % HISTORY) * MAX_BINS]; }
	void clear() { std::fill(data.begin(), data.end(), 0.f); }
	float at(uint64_t c, const Place& p) const {
		if (p.k0 == Place::OUTSIDE) return 0.f;
		uint64_t ta = (uint64_t) ((int64_t) c + p.t0);
		const float* a = col(ta);
		float va = a[p.k0] + (a[p.k1] - a[p.k0]) * p.fk;
		if (p.ft <= 0.f) return va;
		const float* b = col(ta + 1);
		float vb = b[p.k0] + (b[p.k1] - b[p.k0]) * p.fk;
		return va + (vb - va) * p.ft;
	}
};

struct SlotSettings {
	int fx = OFF;
	bool on = true;
	float amount = 1.f, a = 0.5f, b = 0.5f;
};
struct SlotCtx {
	const uint8_t* stamp;                      // this slot's stamp (Mask)
	double at_beat, bar_beats, cols_per_beat;  // where the column sits in the song
	uint32_t mosh;                             // goes up by one each time Mosh is pressed
	float playing;                             // 1 while a sound comes in, 0 a moment after it
};

// The louder (or, eroding, the quieter) of each pair.
inline void merge(float* to, const float* from, int n, bool erode) {
	if (erode)
		for (int i = 0; i < n; i++) to[i] = std::min(to[i], from[i]);
	else
		for (int i = 0; i < n; i++) to[i] = std::max(to[i], from[i]);
}

inline uint32_t bits(float v) {
	uint32_t b;
	std::memcpy(&b, &v, 4);
	return b;
}

// ---------------------------------------------------------------- a slot (fx.rs Slot)
struct Slot {
	int last_fx = OFF;
	std::vector<float> iir, prefix, tmp, power;
	// Where each pixel comes from (Shift, Shear, Rotate, Mirror, Swirl), and the settings and layout that is
	// for: it changes only when a knob moves.
	std::vector<Place> places;
	std::array<uint32_t, 4> places_for;
	// `freq_blur`'s reach at each bin, and the width and layout that is for.
	std::vector<std::pair<uint16_t, uint16_t>> reach;
	std::array<uint32_t, 2> reach_for;
	uint64_t band_start[BANDS] = {};
	float band_back[BANDS] = {};
	uint32_t rng;
	// Grow: each column after its pass along pitch, and the newest column done.
	std::vector<float> grow;
	uint64_t grow_last = 0;
	// Datamosh: the column on the log-pitch grid, now and one before, the motion recorded since the key,
	// the key's count and column, and each band's push.
	std::vector<float> mosh_cur, mosh_prev;
	std::vector<std::array<float, BANDS>> mosh_rec;
	int64_t mosh_key = INT64_MIN;
	uint32_t mosh_count = 0;
	uint64_t mosh_start = 0;
	int mosh_len = 1;
	float mosh_push[BANDS] = {};

	explicit Slot(uint32_t seed)
		: iir(MAX_BINS), prefix(MAX_BINS + 1), tmp(MAX_BINS), power(MAX_BINS), places(MAX_BINS), reach(MAX_BINS), rng(seed | 1),
		  grow((size_t) GROW_COLS * MAX_BINS), mosh_cur(MOSH_GRID), mosh_prev(MOSH_GRID), mosh_rec(MOSH_COLS) {
		// (no layout has version 0)
		places_for.fill(0);
		reach_for.fill(0);
	}

	void reset() {
		std::fill(iir.begin(), iir.end(), 0.f);
		for (int i = 0; i < BANDS; i++) {
			band_start[i] = 0;
			band_back[i] = 0.f;
			mosh_push[i] = 0.f;
		}
		grow_last = 0;
		mosh_key = INT64_MIN;
		mosh_len = 1;
	}

	float rand() {
		uint32_t x = rng;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		rng = x;
		return (float) x / (float) UINT32_MAX;
	}

	// Box-blur column `src` over ±st/2 semitones into `tmp`.
	void freq_blur(const float* src, float st, const Geo& geo) {
		int bins = geo.bins;
		if (st < 0.05f) {
			std::copy(src, src + bins, tmp.begin());
			return;
		}
		std::array<uint32_t, 2> now = {{bits(st), geo.version}};
		if (reach_for != now) {
			reach_for = now;
			float r = std::exp2(st / 24.f);
			for (int k = 0; k < bins; k++) {
				float kf = (float) k;
				int lo = std::min((int) std::floor(kf / r), k);
				int hi = std::min(std::max((int) std::ceil(kf * r), k), bins - 1);
				reach[k] = std::make_pair((uint16_t) lo, (uint16_t) (hi + 1));
			}
		}
		float sum = 0.f;
		prefix[0] = 0.f;
		for (int k = 0; k < bins; k++) prefix[k + 1] = sum += src[k];
		for (int k = 0; k < bins; k++) tmp[k] = (prefix[reach[k].second] - prefix[reach[k].first]) / (float) (reach[k].second - reach[k].first);
	}

	// Makes `places` for these settings, unless they are still the ones of the last column.
	template <typename F>
	void aim(const SlotSettings& s, const Geo& geo, F from) {
		std::array<uint32_t, 4> now = {{(uint32_t) s.fx, bits(s.a), bits(s.b), geo.version}};
		if (places_for == now) return;
		places_for = now;
		for (int k = 0; k < geo.bins; k++) {
			std::pair<float, float> p = from(k);
			places[k] = Place(p.first, p.second, geo.bins);
		}
	}
	void fetch(const Ring& inp, uint64_t c, float* out, int bins) const {
		for (int k = 0; k < bins; k++) out[k] = inp.at(c, places[k]);
	}

	// Grow's pass along pitch for column j: the max (dilate) or min (erode) over ±rf bins.
	void grow_column(const Ring& inp, uint64_t j, int rf, bool erode, int bins) {
		const float* src = inp.col(j);
		float* dst = &grow[(size_t) (j % GROW_COLS) * MAX_BINS];
		for (int k = 0; k < bins; k++) dst[k] = erode ? std::min(src[k], 1.f) : std::max(src[k], 0.f);
		for (int r = 1; r <= rf; r++) {
			merge(dst + r, src, bins - r, erode);
			merge(dst, src + r, bins - r, erode);
		}
	}

	static void to_grid(const float* src, const Geo& g, float* dst) {
		for (int i = 0; i < g.grid_len; i++) {
			float a = src[g.grid[i].k0], b = src[g.grid[i].k1];
			dst[i] = a + (b - a) * g.grid[i].f;
		}
	}

	// The pitch motion of each band from the last column to this one, in grid steps (block matching, refined
	// between steps; 0 where the band is too quiet to tell).
	void measure_motion(const Geo& g, float* motion) const {
		const int n = g.grid_len, D = 2 * MOSH_SEARCH + 1;
		for (int b = 0; b < BANDS; b++) {
			motion[b] = 0.f;
			int lo = b * n / BANDS;
			int hi = std::max((b + 1) * n / BANDS, lo + 1);
			float mx = 0.f;
			for (int i = lo; i < hi; i++) mx = std::max(mx, mosh_cur[i]);
			if (mx < 0.35f) continue;
			float err[D];
			for (int di = 0; di < D; di++) {
				float sum = 0.f;
				for (int i = lo; i < hi; i++) sum += std::fabs(mosh_cur[i] - mosh_prev[std::min(std::max(i - (di - MOSH_SEARCH), 0), n - 1)]);
				err[di] = sum;
			}
			int best = 0;
			for (int i = 1; i < D; i++)
				if (err[i] < err[best]) best = i;
			// A flat error (no clear match) means no motion.
			if (err[best] >= err[MOSH_SEARCH] * 0.98f) continue;
			float d = (float) best - (float) MOSH_SEARCH;
			if (best > 0 && best + 1 < D) {
				float l = err[best - 1], c = err[best], r = err[best + 1];
				float den = l - 2.f * c + r;
				if (den > 1e-6f) d += std::min(std::max(0.5f * (l - r) / den, -0.5f), 0.5f);
			}
			motion[b] = d;
		}
	}

	// Write column c of `out` from `inp` (which holds columns up to c + LOOK).
	void process(const SlotSettings& s, const Ring& inp, float* out, uint64_t c, const Geo& geo, const SlotCtx& ctx) {
		typedef std::pair<float, float> P;
		const int bins = geo.bins;
		const float* src = inp.col(c);
		if (s.fx != last_fx) {
			reset();
			// Start a smear from the present, not from silence.
			if (s.fx == BLUR)
				for (int k = 0; k < bins; k++) iir[k] = v_to_power(src[k]);
			else
				std::copy(src, src + bins, iir.begin());
			last_fx = s.fx;
		}
		if (!s.on || s.fx == OFF || s.amount <= 0.f) {
			std::copy(src, src + bins, out);
			return;
		}
		const Mapped m(s.a, s.b);
		switch (s.fx) {
			case BLUR: {
				// On power, not brightness: a tail should keep the energy, like a reverb.
				for (int k = 0; k < bins; k++) power[k] = v_to_power(src[k]);
				freq_blur(power.data(), m.blur_st, geo);
				float coef = m.blur_tau > 0.001f ? std::exp(-geo.hop_s / m.blur_tau) : 0.f;
				for (int k = 0; k < bins; k++) {
					iir[k] = iir[k] * coef + tmp[k] * (1.f - coef);
					out[k] = power_to_v(iir[k]);
				}
			} break;
			case SHARPEN: {
				freq_blur(src, m.sharp_st, geo);
				float coef = std::exp(-geo.hop_s / (0.02f + s.b * 0.3f));
				float gain = s.a * 4.f;
				float p_in = 0.f, p_out = 0.f;
				for (int k = 0; k < bins; k++) {
					iir[k] = iir[k] * coef + tmp[k] * (1.f - coef);
					out[k] = clamp01(src[k] + gain * (src[k] - iir[k]));
					float p = v_to_power(src[k]);
					p_in += p;
					p_out += out[k] == src[k] ? p : v_to_power(out[k]);
				}
				// More contrast, same level.
				if (p_out > 0.f && p_in > 0.f) {
					float shift = 10.f * std::log10(p_in / p_out) / DB_RANGE;
					for (int k = 0; k < bins; k++)
						if (out[k] > 0.f) out[k] = clamp01(out[k] + shift);
				}
			} break;
			case EDGE: {
				const float* p = inp.col(c - 1);
				const float* n = inp.col(c + 1);
				float wt = 1.f - s.b, wf = s.b;
				for (int k = 0; k < bins; k++) {
					int lo = std::max(k - 1, 0), hi = std::min(k + 1, bins - 1);
					float gt = (n[lo] + 2.f * n[k] + n[hi]) - (p[lo] + 2.f * p[k] + p[hi]);
					float gf = (p[hi] + 2.f * src[hi] + n[hi]) - (p[lo] + 2.f * src[lo] + n[lo]);
					float e = std::sqrt((wt * gt) * (wt * gt) + (wf * gf) * (wf * gf)) * 0.25f;
					out[k] = std::min(e * m.edge_gain, 1.f);
				}
			} break;
			case SHIFT: {
				float ratio = std::exp2(m.shift_st / 12.f);
				aim(s, geo, [&](int k) {
					float f = k * geo.bin_hz;
					return P(0.f, (f / ratio - m.shift_hz) / geo.bin_hz);
				});
				fetch(inp, c, out, bins);
			} break;
			case SHEAR: {
				aim(s, geo, [&](int k) {
					float pos = clamp01(geo.oct[k] / geo.oct_max);
					float d = m.slant >= 0.f ? m.slant * MAX_PAST * std::pow(pos, m.curve)
					                         : -m.slant * MAX_PAST * std::pow(1.f - pos, m.curve);
					return P(-d, (float) k);
				});
				fetch(inp, c, out, bins);
			} break;
			case ROTATE: {
				float sn = std::sin(std::fabs(m.angle)), cs = std::cos(std::fabs(m.angle));
				float y0 = m.angle >= 0.f ? 0.f : geo.oct_max * COLS_PER_OCT;
				aim(s, geo, [&](int k) {
					float dy = geo.oct[k] * COLS_PER_OCT - y0;
					float sy = y0 + dy * cs / m.zoom;
					return P(-std::fabs(dy) * sn / m.zoom, geo.bin_of_oct(sy / COLS_PER_OCT));
				});
				fetch(inp, c, out, bins);
			} break;
			case MIRROR: {
				aim(s, geo, [&](int k) { return P(0.f, geo.bin_of_oct(2.f * m.pivot_oct - geo.oct[k])); });
				for (int k = 0; k < bins; k++) {
					float mir = inp.at(c, places[k]);
					out[k] = geo.oct[k] >= m.pivot_oct ? mir : src[k] + (mir - src[k]) * s.b;
				}
			} break;
			case PIXELSORT: {
				std::copy(src, src + bins, out);
				float thr = s.a;
				float r = std::exp2(m.sort_st / 12.f);
				int k = 1;
				while (k < bins) {
					if (out[k] <= thr) {
						k++;
						continue;
					}
					int start = k;
					int limit = std::min(std::max((int) std::ceil(start * r), start + 1), bins);
					while (k < limit && out[k] > thr) k++;
					std::sort(out + start, out + k);
				}
			} break;
			case SHUFFLE: {
				Place from[BANDS];
				for (int band = 0; band < BANDS; band++) {
					if (c >= band_start[band] + (uint64_t) m.block || c < band_start[band]) {
						// Stagger the bands so they don't all jump together.
						uint64_t jitter = (uint64_t) (rand() * m.block * 0.5f);
						band_start[band] = c + jitter;
						float max_back = std::max(MAX_PAST - m.block, 1.f);
						band_back[band] = rand() < s.b ? m.block + rand() * std::max(max_back - m.block, 0.f) : 0.f;
					}
					// Whole columns and whole bins: nothing in between.
					from[band].t0 = (int16_t) std::min(std::max(-std::round(band_back[band]), -MAX_PAST), (float) LOOK);
				}
				for (int k = 0; k < bins; k++) out[k] = inp.col((uint64_t) ((int64_t) c + from[geo.band[k]].t0))[k];
			} break;
			case MASK: {
				double ph = ctx.at_beat / (ctx.bar_beats * LENGTHS[length_index(s.a)]);
				float phase = (float) (ph - std::floor(ph));
				int x = std::min((int) (phase * SW), SW - 1);
				for (int k = 0; k < bins; k++) {
					float v = src[k];
					const Row& r = geo.stamp[k];
					float lo = ctx.stamp[r.a * SW + x], hi = ctx.stamp[r.b * SW + x];
					float mk = (lo + (hi - lo) * r.f) / 255.f;
					// Filter: brightness scaled by the stamp. Add: the stamp shows through as sound where the
					// input is quieter, while a sound comes in.
					float filtered = std::max(v - (1.f - mk) * MASK_DEPTH, 0.f);
					if (s.b == 0.f) {
						out[k] = filtered;
						continue;
					}
					// A rough texture, so painted areas come out as noise rather than a buzz.
					float h = hash01((uint64_t) k ^ (c << 12)) * MASK_GRAIN;
					float added = std::max(v, mk * (MASK_ADD - h) * ctx.playing);
					out[k] = filtered + (added - filtered) * s.b;
				}
			} break;
			case SWIRL: {
				if (std::fabs(m.twist) < 1e-3f) {
					std::copy(src, src + bins, out);
					break;
				}
				float yc = m.swirl_oct * COLS_PER_OCT;
				aim(s, geo, [&](int k) {
					float dy = geo.oct[k] * COLS_PER_OCT - yc;
					float r = std::fabs(dy);
					if (r >= SWIRL_R) return P(0.f, (float) k);
					float fall = 1.f - r / SWIRL_R;
					float a = m.twist * fall * fall;
					// What would come from the future comes from the past instead, as in Rotate.
					float dt = -std::fabs(dy * std::sin(a)) * SWIRL_TIME;
					return P(dt, geo.bin_of_oct((yc + dy * std::cos(a)) / COLS_PER_OCT));
				});
				fetch(inp, c, out, bins);
			} break;
			case GROW: {
				float r = std::fabs(m.grow) * GROW_MAX;
				bool erode = m.grow > 0.f;
				if (r < 0.5f) {
					std::copy(src, src + bins, out);
					break;
				}
				// A partial is only about two bins wide: erode reaches one bin up and down, and does its work
				// along time (noise flickers, partials hold).
				float rf_max = erode ? 1.f : r;
				int rf = (int) std::round(rf_max * std::min(2.f * (1.f - s.b), 1.f));
				uint64_t rt = (uint64_t) std::round(r * GROW_TIME * std::min(2.f * s.b, 1.f));
				// Each column gets its pitch pass once; refresh the ones not done yet.
				uint64_t newest = c + LOOK;
				uint64_t from = std::max(grow_last + 1, newest + 1 - (uint64_t) (GROW_COLS - 2));
				for (uint64_t j = from; j <= newest; j++) grow_column(inp, j, rf, erode, bins);
				grow_last = newest;
				// Then along time: the past rt columns and up to LOOK ahead.
				uint64_t ahead = std::min(rt, (uint64_t) LOOK);
				std::fill(out, out + bins, erode ? 1.f : 0.f);
				for (uint64_t j = c - rt; j <= c + ahead; j++) merge(out, &grow[(size_t) (j % GROW_COLS) * MAX_BINS], bins, erode);
				float p_in = 0.f, p_out = 0.f;
				for (int k = 0; k < bins; k++) {
					float p = v_to_power(src[k]);
					p_in += p;
					p_out += out[k] == src[k] ? p : v_to_power(out[k]);
				}
				// Honest level: dilate may add up to +3 dB, erode is brought back up (by at most 12 dB).
				if (p_in > 0.f && p_out > 0.f) {
					float target = erode ? std::min(p_in, p_out * 16.f) : std::min(p_out, p_in * 2.f);
					float shift = 10.f * std::log10(target / p_out) / DB_RANGE;
					if (std::fabs(shift) > 1e-5f)
						for (int k = 0; k < bins; k++)
							if (out[k] > 0.f) out[k] = clamp01(out[k] + shift);
				}
			} break;
			case DATAMOSH: {
				mosh_cur.swap(mosh_prev);
				to_grid(src, geo, mosh_cur.data());
				float motion[BANDS];
				measure_motion(geo, motion);
				// A new key on every step of the song grid, or when Mosh is pressed.
				double span = synced_beats(MOSH_TIMES[step(s.a, 6)], ctx.bar_beats);
				int64_t key = (int64_t) std::floor(ctx.at_beat / span);
				if (key != mosh_key || ctx.mosh != mosh_count) {
					mosh_key = key;
					mosh_count = ctx.mosh;
					mosh_start = c;
					for (float& p : mosh_push) p = 0.f;
					// The first quarter of the key's time is recorded, then replayed over the rest.
					mosh_len = (int) std::min(std::max(std::round(span * ctx.cols_per_beat / 4.0), 1.0), (double) MOSH_COLS);
				}
				size_t j = (size_t) (c - mosh_start);
				if (j < (size_t) mosh_len) {
					for (int i = 0; i < BANDS; i++) mosh_rec[j][i] = motion[i];
					std::copy(src, src + bins, out);
				}
				else {
					const std::array<float, BANDS>& rec = mosh_rec[(j - mosh_len) % mosh_len];
					for (int i = 0; i < BANDS; i++) mosh_push[i] = mosh_push[i] * MOSH_LEAK + rec[i];
					for (int k = 0; k < bins; k++) {
						float push = mosh_push[geo.band[k]];
						float moshed = std::fabs(push) < 1e-3f ? src[k]
							: inp.at(c, Place(0.f, geo.bin_of_oct(geo.oct[k] - push / MOSH_PER_OCT), bins));
						out[k] = src[k] + (moshed - src[k]) * s.b;
					}
				}
			} break;
			case POSTERIZE: {
				float steps = (float) (m.levels - 1);
				for (int k = 0; k < bins; k++) out[k] = src[k] < m.gate ? 0.f : std::round(src[k] * steps) / steps;
			} break;
			// Feedback's echo is sent back to slot 1 by the engine; here the picture passes.
			default: std::copy(src, src + bins, out); break;
		}
		if (s.amount < 1.f)
			for (int k = 0; k < bins; k++) out[k] = src[k] + (out[k] - src[k]) * s.amount;
	}
};

// ---------------------------------------------------------------- RTPGHI (pghi.rs)
// Rust's BinaryHeap, move for move, so that equally loud bins leave it in the same order as in the plugin.
// `louder` compares two entries.
template <typename T, bool (*louder)(const T&, const T&)>
struct Heap {
	std::vector<T> data;
	void push(T e) {
		data.push_back(e);
		up(0, data.size() - 1);
	}
	T pop() {
		T item = data.back();
		data.pop_back();
		if (data.empty()) return item;
		std::swap(item, data[0]);
		// To the bottom first, then up again.
		size_t end = data.size(), pos = 0, child = 1;
		T e = data[0];
		while (child + 2 <= end) {
			if (!louder(data[child], data[child + 1])) child++;
			data[pos] = data[child];
			pos = child;
			child = 2 * pos + 1;
		}
		if (child + 1 == end) {
			data[pos] = data[child];
			pos = child;
		}
		data[pos] = e;
		up(0, pos);
		return item;
	}
	// The top gives way to `e`.
	void replace(T e) {
		size_t end = data.size(), pos = 0, child = 1;
		while (child + 2 <= end) {
			if (!louder(data[child], data[child + 1])) child++;
			if (!louder(data[child], e)) break;
			data[pos] = data[child];
			pos = child;
			child = 2 * pos + 1;
		}
		if (child + 1 == end && louder(data[child], e)) {
			data[pos] = data[child];
			pos = child;
		}
		data[pos] = e;
	}
private:
	void up(size_t start, size_t pos) {
		T e = data[pos];
		while (pos > start) {
			size_t parent = (pos - 1) / 2;
			if (!louder(e, data[parent])) break;
			data[pos] = data[parent];
			pos = parent;
		}
		data[pos] = e;
	}
};

// Real-time Phase Gradient Heap Integration (Průša & Holighaus 2017): a phase for each new column from
// magnitudes alone, from the loudest bin outwards. Who gets its phase from whom is worked out first (`order`),
// the phases after that. `by_heap` is the plain way and always right; `by_edges` leaves out what can't change
// the outcome, but gives up when two equally loud bins want the same neighbour; in silence the order is known.
struct Pghi {
	static constexpr float REL_TOL = 1e-5f, FLOOR = 1e-9f;
	static const uint32_t PREV = 1u << 31;  // an entry of the previous column
	// Where a bin's phase comes from, in the top two bits of `order`: its own past, the bin below, the bin
	// above, or nowhere (a new sound: a random phase).
	static const uint32_t PAST = 0, BELOW = 1u << 30, ABOVE = 2u << 30, NOWHERE = 3u << 30, FROM = 3u << 30;
	struct Entry { int32_t s; uint32_t idx; };
	static bool louder(const Entry& a, const Entry& b) { return a.s > b.s; }
	static bool bigger(const uint64_t& a, const uint64_t& b) { return a > b; }

	int m = 0, hop = 0, bins = 0;
	float lambda = 1.f, prev_max = 0.f, ln_floor, ln_tol;
	std::vector<float> s_prev, s_cur, s_next, dx_prev, dx_cur, df_cur, phase_prev, phase, past;
	std::vector<char> done;
	Heap<Entry, louder> heap;
	Heap<uint64_t, bigger> edges;     // loudness in the high half, the bin in the low one
	std::vector<uint32_t> party, order, still;
	std::vector<uint64_t> rest;       // bins left when nothing passes a phase on any more, loudest last
	bool tied = false;                // the last column had to go through `by_heap`
	uint32_t rng;

	explicit Pghi(uint32_t seed)
		: ln_floor(std::log(FLOOR)), ln_tol(std::log(REL_TOL)), s_prev(MAX_BINS), s_cur(MAX_BINS), s_next(MAX_BINS), dx_prev(MAX_BINS),
		  dx_cur(MAX_BINS), df_cur(MAX_BINS), phase_prev(MAX_BINS), phase(MAX_BINS), past(MAX_BINS), done(MAX_BINS), party(MAX_BINS), rng(seed | 1) {
		heap.data.reserve(2 * MAX_BINS + 8);
		edges.data.reserve(2 * MAX_BINS + 8);
		order.reserve(MAX_BINS);
		still.reserve(MAX_BINS);
		rest.reserve(MAX_BINS);
	}

	// Whole numbers in the order of the floats.
	static int32_t loudness(float s) {
		int32_t b = (int32_t) bits(s);
		return b ^ (int32_t) ((uint32_t) (b >> 31) >> 1);
	}
	static uint64_t pack(float s, uint32_t idx) { return (uint64_t) ((uint32_t) loudness(s) ^ (1u << 31)) << 32 | idx; }

	void configure(int m_, int hop_) {
		m = m_;
		hop = hop_;
		bins = m / 2 + 1;
		lambda = 0.25645f * (float) (m * m);
		reset();
		std::fill(done.begin(), done.begin() + bins, 0);
		by_heap(ln_floor, bins);
		still.assign(order.begin(), order.end());
	}
	void reset() {
		for (std::vector<float>* v : {&s_prev, &s_cur, &s_next}) std::fill(v->begin(), v->end(), ln_floor);
		for (std::vector<float>* v : {&dx_prev, &dx_cur, &df_cur, &phase_prev, &phase}) std::fill(v->begin(), v->end(), 0.f);
		prev_max = 0.f;
		tied = false;
	}
	float rand_phase() {
		uint32_t x = rng;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		rng = x;
		return ((float) x / (float) UINT32_MAX) * TAU_F - PI_F;
	}

	// Feed the magnitudes of the newest column. Gives the phase of the column before it (`phase`), whose
	// magnitudes `cur_mag` gives back: the output lags the input by one column.
	void push(const float* next_mag) {
		const int b = bins;
		s_prev.swap(s_cur);
		s_cur.swap(s_next);
		dx_prev.swap(dx_cur);
		phase_prev.swap(phase);
		for (int k = 0; k < b; k++) s_next[k] = next_mag[k] > FLOOR ? std::log(next_mag[k]) : ln_floor;

		const float mf = (float) m, a = (float) hop;
		for (int k = 0; k < b; k++) dx_cur[k] = TAU_F * k / mf;
		for (int k = 1; k + 1 < b; k++) dx_cur[k] += (s_cur[k + 1] - s_cur[k - 1]) * mf * 0.5f / lambda;
		for (int k = 0; k < b; k++) df_cur[k] = -lambda * ((s_next[k] - s_prev[k]) / (2.f * a));
		for (int k = 0; k < b; k++) past[k] = phase_prev[k] + a * 0.5f * (dx_prev[k] + dx_cur[k]);

		float cur_max = -3.4028235e38f;
		for (int k = 0; k < b; k++) cur_max = std::max(cur_max, s_cur[k]);
		float tol = cur_max + ln_tol;
		float prev_tol = std::max(cur_max, prev_max) + ln_tol;
		bool silent = cur_max == ln_floor && prev_max == ln_floor;
		prev_max = cur_max;

		// Quiet bins: integrate in time, out of the heap.
		int left = mark_quiet(tol);
		for (int k = 0; k < b; k++)
			if (done[k]) phase[k] = past[k];
		if (left == 0) return;

		if (silent) order.assign(still.begin(), still.end());
		else if (tied || !by_edges(prev_tol, left)) {
			tied = !tied;
			mark_quiet(tol);
			by_heap(prev_tol, left);
		}

		// Now the phases, in that order.
		const float half = 1.f / mf * 0.5f;
		for (uint32_t o : order) {
			int k = (int) (o & ~FROM);
			switch (o & FROM) {
				case PAST: phase[k] = past[k]; break;
				case BELOW: phase[k] = phase[k - 1] + half * (df_cur[k - 1] + df_cur[k]); break;
				case ABOVE: phase[k] = phase[k + 1] - half * (df_cur[k + 1] + df_cur[k]); break;
				default: phase[k] = rand_phase(); break;
			}
		}
		// Keep phases small so floats keep their precision.
		for (int k = 0; k < b; k++) phase[k] -= TAU_F * std::round(phase[k] / TAU_F);
	}

	// Bins too quiet for the heap are done from the start. Returns how many are left.
	int mark_quiet(float tol) {
		int left = 0;
		for (int k = 0; k < bins; k++) {
			done[k] = s_cur[k] < tol;
			left += !done[k];
		}
		return left;
	}

	// The loudest bin left (the lowest of equals), when there is nothing to grow from.
	int loudest_left(bool& fresh) {
		if (fresh) {
			fresh = false;
			rest.clear();
			for (int k = 0; k < bins; k++)
				if (!done[k]) rest.push_back(pack(s_cur[k], ~(uint32_t) k));
			std::sort(rest.begin(), rest.end());
		}
		for (;;) {
			int k = rest.empty() ? 0 : (int) ~(uint32_t) rest.back();
			if (!rest.empty()) rest.pop_back();
			if (!done[k] || rest.empty()) return k;
		}
	}

	void take(uint32_t k, uint32_t from, int& left) {
		order.push_back(k | from);
		done[k] = 1;
		left--;
	}

	// The order as RTPGHI has it: every bin of both columns goes through the heap.
	void by_heap(float prev_tol, int left) {
		const int b = bins;
		order.clear();
		heap.data.clear();
		for (int k = 0; k < b; k++)
			if (s_prev[k] >= prev_tol) heap.push(Entry{loudness(s_prev[k]), (uint32_t) k | PREV});
		auto reach = [&](int k, uint32_t from) {
			take(k, from, left);
			heap.push(Entry{loudness(s_cur[k]), (uint32_t) k});
		};
		bool fresh = true;
		while (left > 0) {
			if (heap.data.empty()) {
				// Everything the previous column reaches is done, so what is left is new.
				reach(loudest_left(fresh), NOWHERE);
				continue;
			}
			Entry e = heap.pop();
			int k = (int) (e.idx & ~PREV);
			if (e.idx & PREV) {
				if (!done[k]) reach(k, PAST);
				continue;
			}
			if (k + 1 < b && !done[k + 1]) reach(k + 1, BELOW);
			if (k > 0 && !done[k - 1]) reach(k - 1, ABOVE);
		}
	}

	// The same order with far fewer entries (see pghi.rs): a bin's past is left out when a neighbour, louder in
	// both columns, is sure to reach the bin first, and a bin just reached passes on at once when nothing that
	// waits is louder. Equally loud entries that get in each other's way make this return false.
	bool by_edges(float prev_tol, int left) {
		const int b = bins;
		order.clear();
		edges.data.clear();
		std::fill(party.begin(), party.begin() + b, 0);
		for (int k = 0; k < b; k++) {
			float p = s_prev[k];
			if (done[k] || p < prev_tol) continue;
			auto first = [&](int n) { return !done[n] && s_prev[n] > p && s_cur[n] > p; };
			if ((k > 0 && first(k - 1)) || (k + 1 < b && first(k + 1))) continue;
			edges.push(pack(p, (uint32_t) k | PREV));
		}
		bool fresh = true, held = false;
		uint64_t hand = 0;  // the entry just made, not in the heap yet
		auto hold = [&](int k) {
			hand = pack(s_cur[k], (uint32_t) k);
			held = true;
		};
		// Parties so far, the first one of the present loudness, and that loudness.
		uint32_t parties = 0, first = 0, level = UINT32_MAX;
		for (;;) {
			// The loudest of what waits and what is in hand.
			uint64_t e;
			if (held) {
				held = false;
				e = hand;
				if (!edges.data.empty() && edges.data[0] > hand) {
					e = edges.data[0];
					edges.replace(hand);
				}
			}
			else if (!edges.data.empty()) e = edges.pop();
			else if (left == 0) return true;
			else {
				int k = loudest_left(fresh);
				take(k, NOWHERE, left);
				hold(k);
				level = UINT32_MAX;
				continue;
			}
			int k = (int) ((uint32_t) e & ~PREV);
			uint32_t loud = (uint32_t) (e >> 32);
			if (loud < level) {
				// All have their phase, and nobody as loud as the last of them still waits for one.
				if (left == 0) return true;
				level = loud;
				first = parties + 1;
			}
			if ((uint32_t) e & PREV) {
				if (done[k]) {
					if (party[k] >= first) return false;
					continue;
				}
				take(k, PAST, left);
				party[k] = ++parties;
				hold(k);
				continue;
			}
			// A bin taken at this loudness goes on for its party, any other starts one.
			uint32_t me = party[k];
			if (me < first) me = ++parties;
			if (k + 1 < b) {
				if (!done[k + 1]) {
					take(k + 1, BELOW, left);
					party[k + 1] = me;
					hold(k + 1);
				}
				else if (party[k + 1] >= first && party[k + 1] != me) return false;
			}
			if (k > 0) {
				if (!done[k - 1]) {
					take(k - 1, ABOVE, left);
					party[k - 1] = me;
					if (held) edges.push(hand);
					hold(k - 1);
				}
				else if (party[k - 1] >= first && party[k - 1] != me) return false;
			}
		}
	}

	float cur_mag(int k) const { return s_cur[k] <= ln_floor + 1e-3f ? 0.f : std::exp(s_cur[k]); }
};

// ---------------------------------------------------------------- one channel (engine.rs)
inline int hop_for(int m) { return m / 8; }
template <int SLOTS>
inline int latency_for(int m) { return m + (SLOTS * LOOK + 1) * hop_for(m); }

template <int SLOTS>
struct HopInput {
	SlotSettings slots[SLOTS];
	const uint8_t* stamps[SLOTS];  // each slot's mask stamp
	double beats_per_sample = 2.0 / 48000.0, bar_beats = 4.0;
	uint32_t mosh = 0;
};

// Both FFT sizes, made once. Unnormalised both ways: forward Σ x·e^(−iωn), inverse Σ X·e^(+iωn). A spectrum is
// pffft's: DC, Nyquist, then re and im of each bin.
struct Fft {
	PFFFT_Setup* setups[2];
	float* work;
	Fft() {
		setups[0] = pffft_new_setup(1024, PFFFT_REAL);
		setups[1] = pffft_new_setup(2048, PFFFT_REAL);
		work = (float*) pffft_aligned_malloc(MAX_M * sizeof(float));
	}
	~Fft() {
		for (PFFFT_Setup* s : setups) pffft_destroy_setup(s);
		pffft_aligned_free(work);
	}
	Fft(const Fft&) = delete;
	Fft& operator=(const Fft&) = delete;
	void run(int m, float* x, bool inverse) {
		SKL_PFFFT_TRANSFORM_ORDERED(setups[m == 1024 ? 0 : 1], x, x, work, inverse ? PFFFT_BACKWARD : PFFFT_FORWARD);
	}
};

template <int SLOTS>
struct Engine {
	// Columns between a sound coming in and `last_column` showing it, and one to spare.
	static const int CLEAN_COLS = SLOTS * LOOK + 2;

	int m = 0, hop = 0;
	Geo geo;
	Fft fft;
	std::vector<float> window, input, output, mag, fb;
	float* frame;                 // the samples of one frame, or its spectrum
	float ola_gain = 1.f;
	int in_pos = 0, out_pos = 0, since_hop = 0;
	int silent = MAX_M;           // silent samples in a row, up to a whole frame of them
	Ring rings[SLOTS + 1];
	std::vector<Slot> slots;
	Pghi pghi;
	std::vector<float> clean;     // the sound's own last columns, before any echo joins them: for the screen only
	float playing[CLEAN_COLS];    // for the same columns: is a sound coming in (1), or how far its hold has faded
	uint32_t since_sound = UINT32_MAX;
	uint64_t newest = 0;
	float ref_energy = 0.f;       // recent input energy (peak hold), for the level guard
	int fb_slot = -1;             // which slot Feedback listens to, and the first column it heard
	uint64_t fb_from = 0;

	explicit Engine(uint32_t seed)
		: window(MAX_M), input(MAX_M), output(MAX_M), mag(MAX_BINS), fb((size_t) FB_COLS * MAX_BINS),
		  frame((float*) pffft_aligned_malloc(MAX_M * sizeof(float))), pghi(seed ^ 0x5bd1e995u), clean((size_t) CLEAN_COLS * MAX_BINS) {
		for (int i = 0; i < SLOTS; i++) slots.emplace_back(seed ^ ((uint32_t) (i + 1) * 0x9E3779B9u));
		configure(2048, 48000.f);
	}
	~Engine() { pffft_aligned_free(frame); }
	Engine(const Engine&) = delete;
	Engine& operator=(const Engine&) = delete;

	// Change the FFT size (1024 or 2048). Doesn't allocate.
	void configure(int m_, float sr) {
		m = m_;
		hop = hop_for(m);
		geo.configure(m, hop, sr);
		for (int j = 0; j < m; j++) window[j] = 0.5f - 0.5f * std::cos(TAU_F * j / m);
		// Σ w² over the overlapping frames, so analysis × synthesis sums to one.
		float sum = 0.f;
		for (int j = 0; j < m; j += hop) sum += window[j] * window[j];
		ola_gain = 1.f / (sum * m);
		pghi.configure(m, hop);
		reset();
	}

	void reset() {
		std::fill(input.begin(), input.end(), 0.f);
		std::fill(output.begin(), output.end(), 0.f);
		in_pos = out_pos = since_hop = 0;
		silent = MAX_M;
		for (Ring& r : rings) r.clear();
		for (Slot& s : slots) s.reset();
		pghi.reset();
		std::fill(clean.begin(), clean.end(), 0.f);
		for (float& p : playing) p = 0.f;
		since_sound = UINT32_MAX;
		// Far from zero, so c − n never wraps.
		newest = 1 << 20;
		ref_energy = 0.f;
		fb_slot = -1;
	}

	// The next sample makes a column: only then is the input of `process` looked at.
	bool due() const { return since_hop + 1 >= hop; }

	// One sample in, one out. `beat` is the song position (in beats) of this sample.
	float process(float x, const HopInput<SLOTS>& in, double beat) {
		float y = output[out_pos];
		output[out_pos] = 0.f;
		if (++out_pos == m) out_pos = 0;
		input[in_pos] = x;
		if (++in_pos == m) in_pos = 0;
		silent = x == 0.f ? std::min(silent + 1, MAX_M) : 0;
		if (++since_hop >= hop) {
			since_hop = 0;
			hop_once(in, beat);
		}
		return y;
	}

	void hop_once(const HopInput<SLOTS>& in, double beat) {
		const int bins = geo.bins;
		const uint64_t t = ++newest;
		{
			float* col = rings[0].col(t);
			// Nothing in the whole frame?
			if (silent >= m) std::fill(col, col + bins, 0.f);
			else {
				// Analysis: the last M samples, oldest first.
				int old = m - in_pos;
				for (int j = 0; j < old; j++) frame[j] = input[in_pos + j] * window[j];
				for (int j = old; j < m; j++) frame[j] = input[j - old] * window[j];
				fft.run(m, frame, false);
				// A full-scale sine reads 0 dB.
				float norm = 4.f / m;
				// Under −100 dB (with some room for rounding) is black: no need to know how far under.
				float black = (0.99e-5f / norm) * (0.99e-5f / norm);
				for (int k = 0; k < bins; k++) {
					float re = k == 0 ? frame[0] : k == bins - 1 ? frame[1] : frame[2 * k];
					float im = k == 0 || k == bins - 1 ? 0.f : frame[2 * k + 1];
					float sq = re * re + im * im;
					col[k] = sq >= black ? db_to_v(20.f * std::log10(std::max(std::sqrt(sq) * norm, 1e-12f))) : 0.f;
				}
			}
			size_t i = (size_t) (t % CLEAN_COLS);
			std::copy(col, col + bins, &clean[i * MAX_BINS]);
			const float loud = db_to_v(PLAYING_DB);
			bool sound = false;
			for (int k = 0; k < bins && !sound; k++) sound = col[k] > loud;
			since_sound = sound ? 0 : since_sound == UINT32_MAX ? UINT32_MAX : since_sound + 1;
			float seconds = since_sound * (float) hop / (geo.bin_hz * m);
			playing[i] = clamp01(1.f - (seconds - PLAYING_HOLD) / PLAYING_FADE);
		}

		// Feedback: the first Feedback slot that is on sends its output, `delay` columns old, back into slot 1's
		// picture, so the slots before it edit every repeat.
		const double cols_per_beat = 1.0 / (in.beats_per_sample * hop);
		int fbs = -1;
		for (int s = 0; s < SLOTS && fbs < 0; s++)
			if (in.slots[s].fx == FEEDBACK && in.slots[s].on) fbs = s;
		if (fbs != fb_slot) {
			fb_slot = fbs;
			fb_from = t - (uint64_t) ((fbs + 1) * LOOK);  // older columns are not this one's (the plugin blacks them all)
		}
		if (fbs >= 0) {
			const SlotSettings& st = in.slots[fbs];
			float gain = feedback_gain(st.b) * st.amount;
			double beats = synced_beats(FEEDBACK_TIMES[step(st.a, 7)], in.bar_beats);
			// Its output for column t − delay was written last hop or earlier: delay > the slot's lag.
			double d = std::min(std::max(std::round(beats * cols_per_beat), (double) ((fbs + 1) * LOOK + 1)), (double) (FB_COLS - 1));
			uint64_t from = t - (uint64_t) d;
			if (gain > 0.f) {
				const bool heard = from >= fb_from;
				const float* echo = &fb[(size_t) (from % FB_COLS) * MAX_BINS];
				float* col = rings[0].col(t);
				for (int k = 0; k < bins; k++) {
					float p = heard ? v_to_power(echo[k]) * gain : 0.f;
					col[k] = power_to_v(v_to_power(col[k]) + p / (1.f + p / FB_CEIL));
				}
			}
		}

		// The slots, each LOOK columns behind the one before.
		for (int s = 0; s < SLOTS; s++) {
			uint64_t c = t - (uint64_t) ((s + 1) * LOOK);
			// The song position of this column's moment.
			double age = (double) (m / 2 + (int) (t - c) * hop);
			SlotCtx ctx = {in.stamps[s], beat - age * in.beats_per_sample, in.bar_beats, cols_per_beat, in.mosh, playing[c % CLEAN_COLS]};
			float* out = rings[s + 1].col(c);
			slots[s].process(in.slots[s], rings[s], out, c, geo, ctx);
			if (fbs == s) std::copy(out, out + bins, &fb[(size_t) (c % FB_COLS) * MAX_BINS]);
		}

		// Back to magnitudes, then a phase for the column before it. Level guard: an edited picture may not be
		// much louder than the input has recently been.
		const uint64_t c_out = t - (uint64_t) (SLOTS * LOOK);
		{
			const float* col = rings[SLOTS].col(c_out);
			const float* inp = rings[0].col(c_out);
			const float scale = m / 4.f;
			auto amp = [&](float v) { return v <= 0.f ? 0.f : std::pow(10.f, v_to_db(v) / 20.f) * scale; };
			float e_in = 0.f, e_out = 0.f;
			for (int k = 0; k < bins; k++) {
				mag[k] = amp(col[k]);
				float a = inp[k] == col[k] ? mag[k] : amp(inp[k]);
				e_in += a * a;
			}
			// Peak hold, falling about 10 dB per second; never below a −30 dB tone, so a Mask can paint over a
			// very quiet sound.
			float fall = std::exp(-(float) hop / (0.45f * geo.bin_hz * m));
			ref_energy = std::max(ref_energy * fall, e_in);
			float floor = (0.0316f * scale) * (0.0316f * scale);
			for (int k = 0; k < bins; k++) e_out += mag[k] * mag[k];
			float limit = std::max(ref_energy, floor) * GUARD;
			if (e_out > limit && e_out > 0.f) {
				float g = std::sqrt(limit / e_out);
				for (int k = 0; k < bins; k++) mag[k] *= g;
			}
		}
		pghi.push(mag.data());
		bool any = false;
		for (int k = 0; k < bins; k++) {
			float r = pghi.cur_mag(k), re = 0.f, im = 0.f;
			if (r != 0.f) {
				any = true;
				// Phases are for frames centred on their time; the FFT's origin is the frame start.
				float sign = k % 2 == 0 ? 1.f : -1.f;
				re = r * std::cos(pghi.phase[k]) * sign;
				im = r * std::sin(pghi.phase[k]) * sign;
			}
			if (k == 0) frame[0] = re;
			else if (k == bins - 1) frame[1] = re;
			else {
				frame[2 * k] = re;
				frame[2 * k + 1] = im;
			}
		}
		if (!any) return;  // An empty column adds nothing.
		fft.run(m, frame, true);
		int soon = m - out_pos;
		for (int j = 0; j < soon; j++) output[out_pos + j] += frame[j] * window[j] * ola_gain;
		for (int j = soon; j < m; j++) output[j - soon] += frame[j] * window[j] * ola_gain;
	}

	// How long ago (in samples) the moment of `last_column` came in.
	int column_age() const { return m / 2 + (SLOTS * LOOK + 1) * hop; }

	// The column just turned into sound, as it was after `stage` slots. 0 = what came in, without Feedback's
	// echoes: those join at slot 1, so its picture is the first with them.
	const float* last_column(int stage) const {
		uint64_t c = newest - (uint64_t) (SLOTS * LOOK) - 1;
		return stage == 0 ? &clean[(size_t) (c % CLEAN_COLS) * MAX_BINS] : rings[stage].col(c);
	}
};

// ---------------------------------------------------------------- limiter (limiter.rs)
struct Limiter {
	static constexpr float KNEE = 0.841f, CEILING = 0.966f, AHEAD = 0.0015f, HOLD = 0.02f, RELEASE = 0.2f;
	struct Mean {
		std::vector<double> values;
		size_t at = 0;
		double sum = 0;
		void init(size_t n) {
			values.assign(n, 1.0);
			at = 0;
			sum = (double) n;
		}
		double tick(double x) {
			sum += x - values[at];
			values[at] = x;
			at = (at + 1) % values.size();
			return sum / values.size();
		}
	};
	std::vector<float> aheadL, aheadR;
	size_t at = 0;
	// sliding minimum: (time, gain), lowest first
	std::vector<std::pair<uint64_t, float>> low;
	size_t lowHead = 0;
	uint64_t window = 1, now = 0;
	float gain = 1.f, release = 0.f;
	float reduction = 1.f;  // the lowest gain since somebody last looked
	Mean smooth[2];

	static int latency(float sr) { return std::max((int) std::lround(AHEAD * sr), 1); }
	static float limited(float peak) {
		float over = std::max(peak - KNEE, 0.f) / (CEILING - KNEE);
		return std::min(peak, +KNEE) + (CEILING - KNEE) * std::tanh(over);
	}
	void init(float sr) {
		int lat = latency(sr);
		window = (uint64_t) (lat + 1 + (int) (HOLD * sr));
		aheadL.assign(lat, 0.f);
		aheadR.assign(lat, 0.f);
		at = 0;
		low.clear();
		low.reserve(window * 2 + 8);
		lowHead = 0;
		now = 0;
		gain = reduction = 1.f;
		release = 1.f - std::exp(-1.f / (RELEASE * sr));
		smooth[0].init(lat / 2 + 1);
		smooth[1].init(lat - lat / 2 + 1);
	}
	void tick(float& l, float& r) {
		if (!std::isfinite(l)) l = 0.f;
		if (!std::isfinite(r)) r = 0.f;
		float peak = std::max(std::fabs(l), std::fabs(r));
		float need = peak > KNEE ? limited(peak) / peak : 1.f;
		now++;
		while (low.size() > lowHead && low.back().second >= need) low.pop_back();
		low.push_back({now, need});
		while (low[lowHead].first + window <= now) lowHead++;
		if (lowHead > window) {  // compact the deque now and then
			low.erase(low.begin(), low.begin() + lowHead);
			lowHead = 0;
		}
		gain += (1.f - gain) * release;
		gain = std::min(gain, low[lowHead].second);
		float g = (float) smooth[1].tick(smooth[0].tick(gain));
		reduction = std::min(reduction, g);
		float ol = aheadL[at], orr = aheadR[at];
		aheadL[at] = l;
		aheadR[at] = r;
		at = (at + 1) % aheadL.size();
		l = std::min(std::max(ol * g, -CEILING), +CEILING);  // (+: a copy, C++11 has no address for it)
		r = std::min(std::max(orr * g, -CEILING), +CEILING);
	}
};

}  // namespace raster
