#pragma once
// WOUND's engine: a line for line port of the plugin's src/wound.rs, checked bit for bit
// against it (tests/README.md). Every cycle is wound around itself (a Blaschke product of the place
// played says which place is read), then ORDER: a fold after a smear minus the same smear after the
// same fold. Rack only: `limit` (the plugin stops at 1). Needs strict float maths (see the Makefile).
// `Read` is WEIRD FUZZ's (its src/wound.rs): two more ways to read a cycle than WOUND's spots.
// It works four numbers at a time and rests in silence, like the plugin: the same bits, faster.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "Lanes.hpp"

namespace wound {

using lanes::F4;
using lanes::D2;

static const float PI_F32 = 3.14159265358979323846f, TAU_F32 = 6.28318530717958647693f;
static const double PI_F64 = 3.14159265358979323846, TAU_F64 = 6.28318530717958647693;

static const float MAX_R = 0.8f; // tightest a spot can get
static const float MAX_CYCLE = 0.025f, MIN_CYCLE = 0.0025f, JOIN = 0.001f;
static const int OS = 4, TAPS = 32;
static const int FIR_WOUND = TAPS / 2, FIR_ORDER = TAPS;
static const int SCOPE_LATE = FIR_WOUND + FIR_ORDER;
static const int LINE = 64, MARKS = 64;

inline float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
inline double clampd(double x, double a, double b) { return x < a ? a : x > b ? b : x; }
inline float rem1(float x) { float r = std::fmod(x, 1.f); return r < 0.f ? r + 1.f : r; }
inline double rem1(double x) { double r = std::fmod(x, 1.); return r < 0. ? r + 1. : r; }
inline float tidy(float x) { return std::fabs(x) < 1e-15f ? 0.f : x; }

// How a cycle is read.
enum Read {
	SPOTS,   // WOUND: slowly far from the spots, fast near them
	RESTART, // `how` times too fast, starting again with every cycle (hard sync); 1 = untouched
	BACK,    // forwards until `how` (0..1), then backwards to where it began
};

struct Controls {
	Read read = SPOTS;
	float how = 0.f; // for RESTART and BACK
	float wind = 0.78f, hits = 0.f, order = 0.f, mix = 1.f; // 0..1
	int spots = 3;                                          // 1..3
	bool both = false;                                      // the last spot winds backwards, twice
	bool steps = false;                                     // steps instead of drift
	float rate = 0.f;                                       // beats per drift or step; 0 stands still
	float tune = 0.f;                                       // Hz ORDER rings on; 0 = off
	float place[3] = {0.08f, 0.40f, 0.71f};
	float tight[3] = {0.8f, 0.8f, 0.8f};

	bool sameButMix(const Controls& o) const {
		if (read != o.read || how != o.how || wind != o.wind || hits != o.hits || order != o.order || spots != o.spots || both != o.both || steps != o.steps
			|| rate != o.rate || tune != o.tune) return false;
		for (int i = 0; i < 3; i++)
			if (place[i] != o.place[i] || tight[i] != o.tight[i]) return false;
		return true;
	}
};

struct Spot {
	float place = 0.f, r = 0.f;
	int way = 0; // turns this spot adds: 1, or -2 backwards
	float cos = 0.f, sin = 0.f;
};

// Where every moment of a cycle is read from.
struct Winding {
	Spot spots[3];
	int n = 0;
	Read kind = SPOTS;
	float how = 0.f;
	float turns = 0.f, zero = 0.f;

	Winding() {}
	Winding(const Controls& c, int side, double beat, float loud) {
		n = std::min(std::max(c.spots, 1), 3);
		kind = c.read;
		how = c.how;
		turns = c.both ? 1.f : 0.f;
		float hit = 1.f - c.hits + c.hits * std::pow(clampf(loud, 0.f, 1.f), 1.7f);
		for (int h = 0; h < n; h++) {
			float place = c.place[h], r = MAX_R * c.wind * c.tight[h] * hit;
			if (c.rate > 0.f) {
				double t = beat / (double) c.rate;
				if (c.steps) {
					int64_t k = (int64_t) std::floor(t);
					int64_t m = (k * (3 + 2 * h) + side) % 4;
					float accent = (float) (m < 0 ? m + 4 : m);
					place += (float) rem1((double) (k + 3 * side) * 0.618);
					r *= 0.55f + 0.25f * accent;
				}
				else {
					float swing = 0.3f * (float) std::sin(TAU_F64 * rem1(t * (double) (1 + h)));
					place += side == 0 ? swing : -swing;
				}
			}
			int way = c.both && h == n - 1 ? -2 : 1;
			turns += (float) way;
			set(spots[h], rem1(place), r, way);
		}
		zero = raw(0.f);
	}
	static void set(Spot& s, float place, float r, int way) {
		s.place = place;
		s.r = clampf(r, 0.f, MAX_R);
		s.way = way;
		s.cos = std::cos(TAU_F32 * place);
		s.sin = std::sin(TAU_F32 * place);
	}
	// The same spots, elsewhere. For the screen.
	void move(int i, float place, float r) { set(spots[i], place, r, spots[i].way); }
	void moved() { zero = raw(0.f); }

	float raw(float u) const {
		float s = std::sin(TAU_F32 * u), c = std::cos(TAU_F32 * u);
		float x = 1.f, y = 0.f;
		for (int i = 0; i < n; i++) {
			const Spot& p = spots[i];
			float a = 1.f - p.r * (c * p.cos + s * p.sin), b = p.r * (s * p.cos - c * p.sin);
			if (p.way < 0) {
				float a2 = a * a - b * b, b2 = -2.f * a * b;
				a = a2;
				b = b2;
			}
			float nx = x * a - y * b, ny = x * b + y * a;
			x = nx;
			y = ny;
		}
		return turns * u + std::atan2(y, x) / PI_F32;
	}
	// The place read (0..1) when place `u` is played.
	float read(float u) const {
		float v;
		if (kind == SPOTS) v = raw(u) - zero;
		else if (kind == RESTART) v = u * how;
		else {
			// Just short of the end, which is the start again.
			u -= std::floor(u);
			v = 0.999f * (u < how ? u / how : (1.f - u) / (1.f - how));
		}
		return v - std::floor(v);
	}
	// `read` for four moments.
	F4 readAll(F4 u) const {
		F4 v;
		if (kind == SPOTS) {
			F4 s, c;
			for (int j = 0; j < OS; j++) {
				float a = TAU_F32 * u[j];
				s[j] = std::sin(a);
				c[j] = std::cos(a);
			}
			F4 x = lanes::all(1.f), y = lanes::all(0.f);
			for (int i = 0; i < n; i++) {
				const Spot& p = spots[i];
				F4 a = 1.f - p.r * (c * p.cos + s * p.sin), b = p.r * (s * p.cos - c * p.sin);
				if (p.way < 0) {
					F4 a2 = a * a - b * b, b2 = -2.f * a * b;
					a = a2;
					b = b2;
				}
				F4 nx = x * a - y * b, ny = x * b + y * a;
				x = nx;
				y = ny;
			}
			F4 angle;
			for (int j = 0; j < OS; j++) angle[j] = std::atan2(y[j], x[j]);
			v = turns * u + angle / PI_F32 - zero;
		}
		else if (kind == RESTART) v = u * how;
		else {
			for (int j = 0; j < OS; j++) u[j] -= std::floor(u[j]);
			v = 0.999f * lanes::pick(u < how, u / how, (1.f - u) / (1.f - how));
		}
		for (int j = 0; j < OS; j++) v[j] -= std::floor(v[j]);
		return v;
	}
	// How far this is from doing nothing, so that WIND at 0 is the untouched sound.
	float amount() const {
		if (kind == RESTART) return std::min(std::fabs(how - 1.f) / 0.02f, 1.f);
		if (kind == BACK) return 1.f;
		return n == 1 && spots[0].way == 1 ? std::min(spots[0].r / 0.05f, 1.f) : 1.f;
	}
};

// ---------------------------------------------------------------- parts

struct Follow {
	float e = 0.f, up, down;
	Follow(float sr, float at, float re) : up(1.f - std::exp(-1.f / (at * sr))), down(1.f - std::exp(-1.f / (re * sr))) {}
	float run(float x) {
		float a = std::fabs(x);
		e += (a > e ? up : down) * (a - e);
		if (e < 1e-12f) e = 0.f;
		return e;
	}
};

inline float lowG(float f, float sr) { return std::tan(PI_F32 * std::min(f / sr, 0.45f)); }
// A cutoff, and what `Low` needs of it.
struct Cutoff {
	float g = 0.f, kg = 0.f, under = 1.f;
	Cutoff() {}
	Cutoff(float f, float sr) {
		const float k = 1.41421356237309504880f;
		g = lowG(f, sr);
		kg = k + g;
		under = 1.f + g * (g + k);
	}
};
struct Low {
	float a = 0.f, b = 0.f;
	float run(float x, const Cutoff& c) {
		float h = (x - c.kg * a - b) / c.under;
		float band = c.g * h + a, low = c.g * band + b;
		a = tidy(c.g * h + band);
		b = tidy(c.g * band + low);
		return low;
	}
};

// The 4x resampling filter (linear phase): four points at a time and one at the end, and its four phases
// side by side. One for everybody.
struct Kernel {
	F4 taps[TAPS], phase[TAPS];
	float last;
	Kernel() {
		int n = OS * TAPS;
		auto bessel = [](double x) {
			double s = 1., t = 1.;
			for (int k = 1; k < 30; k++) {
				double q = x / (2. * k);
				t = t * (q * q);
				s = s + t;
			}
			return s;
		};
		std::vector<double> h;
		double sum = -0.;
		for (int i = 0; i <= n; i++) {
			double t = i - n / 2., x = 2. * 0.116 * t;
			double sinc = t == 0. ? 1. : std::sin(PI_F64 * x) / (PI_F64 * x);
			double q = 2. * t / n;
			h.push_back(sinc * bessel(7. * std::sqrt(std::max(1. - q * q, 0.))));
			sum += h.back();
		}
		for (int i = 0; i < n; i++) {
			float v = (float) (h[i] / sum);
			taps[i / OS][i % OS] = v;
			phase[i / OS][i % OS] = v * (float) OS;
		}
		last = (float) (h[n] / sum);
	}
	static const Kernel& get() {
		static const Kernel k;
		return k;
	}
};

// Every filter sums its products the same way: eight sums side by side, added up at the end, then the last
// point. The newest input is taken from where it is: reading back what was just written makes a chip wait.

struct Up {
	float x[2 * LINE] = {}; // the last inputs, newest first and in one piece (everything is written twice)
	int i = 0;
	F4 run(const Kernel& k, float in) {
		const float* past = x + i;
		F4 s[8];
		s[0] = k.phase[0] * in;
		for (int n = 1; n < 8; n++) s[n] = k.phase[n] * past[n - 1];
		for (int at = 8; at < TAPS; at += 8)
			for (int n = 0; n < 8; n++) s[n] += k.phase[at + n] * past[at + n - 1];
		F4 y = s[0];
		for (int n = 1; n < 8; n++) y += s[n];
		y += F4{k.last * (float) OS * past[TAPS - 1], -0.f, -0.f, -0.f};
		i = (i + LINE - 1) % LINE;
		x[i] = x[i + LINE] = in;
		return y;
	}
};

// Down-samples one side. The last inputs, four in one, newest first, written twice like `Up`'s.
struct Down {
	F4 x[2 * LINE] = {};
	F4 rest = {}; // the three after the last output wait here to go in with the next
	int i = 0;
	// One output per four inputs; it lines up with the first of them.
	float run(const Kernel& k, F4 in) {
		F4 now = {in[0], rest[3], rest[2], rest[1]};
		rest = in;
		i = (i + LINE - 1) % LINE;
		const F4* past = x + i;
		F4 a = k.taps[0] * now, b = k.taps[1] * past[1];
		for (int n = 2; n < TAPS; n += 2) {
			a += k.taps[n] * past[n];
			b += k.taps[n + 1] * past[n + 1];
		}
		float y = a[0] + a[1] + a[2] + a[3] + b[0] + b[1] + b[2] + b[3] + k.last * past[TAPS][0];
		x[i] = x[i + LINE] = now;
		return y;
	}
};

// Down-samples four signals next to each other.
struct Down4 {
	static const int WIDE = 256;
	F4 x[2 * WIDE] = {};
	int i = 0;
	// `in`: the oldest first.
	F4 run(const Kernel& k, const F4 in[OS]) {
		const F4* past = x + i;
		const float* t = (const float*) k.taps;
		F4 s[8];
		s[0] = t[0] * in[0];
		for (int n = 1; n < 8; n++) s[n] = t[n] * past[n - 1];
		for (int at = 8; at < OS * TAPS; at += 8)
			for (int n = 0; n < 8; n++) s[n] += t[at + n] * past[at + n - 1];
		F4 y = s[0];
		for (int n = 1; n < 8; n++) y += s[n];
		y += k.last * past[OS * TAPS - 1];
		i = (i + WIDE - OS) % WIDE;
		for (int j = 0; j < OS; j++) x[i + OS - 1 - j] = x[i + OS - 1 - j + WIDE] = in[j];
		return y;
	}
};

// Between-samples read, four points: `a` before, `c` and `e` around, `g` after.
inline F4 cubic(F4 a, F4 c, F4 e, F4 g, F4 f) {
	return c + 0.5f * f * (e - a + f * (2.f * a - 5.f * c + 4.f * e - g + f * (3.f * (c - e) + g - a)));
}

inline size_t nextPow2(size_t v) {
	size_t n = 1;
	while (n < v) n *= 2;
	return n;
}

// A chain of all-pass filters on each side: it moves things in time and leaves the tone colour alone.
struct Smear {
	// Per filter: in and out on the left, in and out on the right. The first three are there again after the
	// end, so that four in a row are always in one piece.
	std::vector<F4> line[4];
	size_t whole[4][2], len; // the delays, left and right: whole samples,
	F4 part[4] = {};         // and the rest (as the lanes of `line`)
	int n = 0;
	float g = 0.6f;
	size_t i = 0;

	explicit Smear(float sr) : len(nextPow2((size_t) (sr * 0.026f) + 8)) {
		for (int h = 0; h < 4; h++) {
			line[h].assign(len + 3, F4{});
			whole[h][0] = whole[h][1] = 100;
		}
	}
	void set(float sr, float tune) {
		// The note, a fifth, an octave; on the right a fourth and an octave and a fifth.
		static const float r[2][3] = {{1.f, 1.4983f, 2.f}, {1.f, 1.3348f, 2.9966f}};
		static const float ms[2][4] = {{0.0031f, 0.0072f, 0.0127f, 0.0211f}, {0.0037f, 0.0066f, 0.0139f, 0.0197f}};
		for (auto& b : line) std::fill(b.begin(), b.end(), F4{});
		n = tune > 0.f ? 3 : 4;
		g = tune > 0.f ? 0.85f : 0.6f;
		for (int h = 0; h < n; h++)
			for (int side = 0; side < 2; side++) {
				float d = tune > 0.f ? sr / (tune * r[side][h]) : ms[side][h] * sr;
				whole[h][side] = (size_t) std::floor(d);
				part[h][2 * side] = part[h][2 * side + 1] = d - std::floor(d);
			}
	}
	void run(float s[2]) {
		i++;
		size_t at = i & (len - 1);
		for (int h = 0; h < n; h++) {
			F4* b = line[h].data();
			const F4 *l = b + ((i + len - whole[h][0] - 2) & (len - 1)), *r = b + ((i + len - whole[h][1] - 2) & (len - 1));
			F4 p[4];
			for (int k = 0; k < 4; k++) p[k] = SKL_SHUFFLE(l[k], r[k], 0, 1, 6, 7);
			F4 old = cubic(p[3], p[2], p[1], p[0], part[h]);
			float o0 = tidy(g * s[0] + old[0] - g * old[1]), o1 = tidy(g * s[1] + old[2] - g * old[3]);
			F4 now = {s[0], o0, s[1], o1};
			b[at] = now;
			if (at < 3) b[len + at] = now;
			s[0] = o0;
			s[1] = o1;
		}
	}
	// The last sample went in as zero and came out as zero, all the way through.
	bool silent() const {
		for (int h = 0; h < n; h++) {
			F4 v = line[h][i & (len - 1)];
			if (v[0] != 0.f || v[1] != 0.f || v[2] != 0.f || v[3] != 0.f) return false;
		}
		return true;
	}
};

struct Order {
	Smear first, second;
	Up up[4]; // smeared left and right, then not smeared left and right
	Down4 down;
	Low pre[2], post[2];
	// For how many samples nothing has gone in or moved. When that is longer than its lines, everything in
	// here is zero, and running it would change nothing.
	size_t still = 0;
	explicit Order(float sr) : first(sr), second(sr) {}

	// Empty lines, for this note.
	void set(float sr, float tune) {
		first.set(sr, tune);
		second.set(sr, tune);
		// Nothing of the old note may reach the emptied lines.
		for (auto& u : up) u = Up();
		down = Down4();
		for (int i = 0; i < 2; i++) pre[i] = post[i] = Low();
	}
	// ab: smear then fold, ba: fold then smear; left and right. All folds go through the resamplers together.
	void run(const Kernel& k, const float x[2], int sides, float drive, float e, const Cutoff& c, float ab[2], float ba[2]) {
		float low[2] = {}, smeared[2];
		for (int side = 0; side < sides; side++) smeared[side] = low[side] = pre[side].run(x[side], c);
		if (sides < 2) smeared[1] = 0.f;
		first.run(smeared);
		F4 v[4] = {};
		float loud = 2.f * e;
		for (int at = 0; at < 4; at++) {
			if (at % 2 >= sides) continue;
			v[at] = up[at].run(k, at < 2 ? smeared[at] : low[at - 2]) / e * drive;
		}
		for (int at = 0; at < 4; at++) {
			if (at % 2 >= sides) continue;
			for (int j = 0; j < OS; j++) v[at][j] = std::sin(v[at][j]);
			v[at] = loud * v[at];
		}
		lanes::turn(v);
		F4 y = down.run(k, v);
		ab[0] = y[0];
		ab[1] = y[1];
		ba[0] = y[2];
		ba[1] = y[3];
		second.run(ba);
	}
	bool empty() const { return still > first.len + Down4::WIDE; }
	// After every sample that `nothing` went into.
	void rest(bool nothing) {
		auto zero = [](const Low* l) { return l[0].a == 0.f && l[0].b == 0.f && l[1].a == 0.f && l[1].b == 0.f; };
		still = nothing && zero(pre) && zero(post) && first.silent() && second.silent() ? still + 1 : 0;
	}
};

// How much louder (dB) the sound gets at ORDER 0, 12.5, 25 ... 100 %, with TUNE off and on.
inline float orderLevel(float k, bool tuned) {
	static const float db[2][9] = {
		{0.f, -1.1f, -1.7f, -0.8f, 0.1f, 0.9f, 1.6f, 2.3f, 2.9f},
		{0.f, -1.1f, -1.7f, -1.1f, -0.4f, 0.3f, 0.9f, 1.6f, 2.2f},
	};
	const float* t = db[tuned];
	float x = clampf(k, 0.f, 1.f) * 8.f;
	int i = std::min((int) x, 7);
	return std::pow(10.f, -(t[i] + (t[i + 1] - t[i]) * (x - (float) i)) / 20.f);
}

// Loudness weighting (BS.1770) at any sample rate.
struct Weigh {
	double b[2][3], a[2][2];
	explicit Weigh(float sr) {
		auto w = [&](double f) { return std::tan(PI_F64 * f / (double) sr); };
		double g = w(1681.97445), q = 0.70717524, top = std::pow(10., 3.99984385 / 20.);
		double mid = std::pow(top, 0.499666774);
		double n = 1. + g / q + g * g;
		double h = w(38.1354709), p = 0.50032704;
		double m = 1. + h / p + h * h;
		b[0][0] = (top + mid * g / q + g * g) / n;
		b[0][1] = 2. * (g * g - top) / n;
		b[0][2] = (top - mid * g / q + g * g) / n;
		b[1][0] = 1.;
		b[1][1] = -2.;
		b[1][2] = 1.;
		a[0][0] = 2. * (g * g - 1.) / n;
		a[0][1] = (1. - g / q + g * g) / n;
		a[1][0] = 2. * (h * h - 1.) / m;
		a[1][1] = (1. - h / p + h * h) / m;
	}
	double run(double z[2][2], float in) const {
		double x = in;
		for (int i = 0; i < 2; i++) {
			double y = b[i][0] * x + z[i][0];
			z[i][0] = b[i][1] * x - a[i][0] * y + z[i][1];
			z[i][1] = b[i][2] * x - a[i][1] * y;
			x = y;
		}
		return std::fabs(z[1][1]) < 1e-30 ? 0. : x;
	}
	// Two sounds at once.
	D2 run(D2 z[2][2], float one, float two) const {
		D2 x = {one, two};
		for (int i = 0; i < 2; i++) {
			D2 y = b[i][0] * x + z[i][0];
			z[i][0] = b[i][1] * x - a[i][0] * y + z[i][1];
			z[i][1] = b[i][2] * x - a[i][1] * y;
			x = y;
		}
		return lanes::pick(z[1][1] < 1e-30 & z[1][1] > -1e-30, D2{0., 0.}, x);
	}
};

// Keeps the output as loud as the dry sound, compared over the last seconds.
struct Match {
	double sr;
	Weigh weigh;
	D2 z[2][2][2] = {}; // left and right; dry and wet
	double dry = 0., wet = 0., both = 0., now = 0., seen = 0., heard = 0., fresh = 0.;
	Controls last;
	uint32_t tick = 0;
	float goal[2] = {1.f, 1.f};
	float gain[2] = {1.f, 1.f}; // for the wet sound, and for the mix of both

	bool look = true; // `c` may differ from `last`
	// What stays the same.
	double nowTime, longTime, shortTime;
	float glide;

	explicit Match(float r) : sr(r), weigh(r), nowTime(0.05 * sr), longTime(1.5 * sr), shortTime(0.15 * sr), glide((float) (1. / (0.02 * sr))) {}
	void run(const float dryIn[2], const float wetIn[2], int channels, const Controls& c, bool wait) {
		const double SHORT = 0.15;
		if (look && !c.sameButMix(last)) {
			last = c;
			fresh = 4. * SHORT * sr;
		}
		double d = 0., w = 0., b = 0.;
		for (int ch = 0; ch < std::min(channels, 2); ch++) {
			D2 v = weigh.run(z[ch], dryIn[ch], wetIn[ch]);
			double x = v[0], y = v[1];
			d += x * x;
			w += y * y;
			b += x * y;
		}
		now += (d - now) / nowTime;
		if (!wait && now > 1e-9 && now > 1e-4 * dry) {
			heard += 1.;
			fresh = std::max(fresh - 1., 0.);
			seen = std::min(seen + 1., fresh > 0. ? shortTime : longTime);
			dry += (d - dry) / seen;
			wet += (w - wet) / seen;
			both += (b - both) / seen;
		}
		tick = (tick + 1) % 16;
		if (tick == 0 && dry > 0.) {
			double sure = std::min(heard / (0.1 * sr), 1.);
			double g = clampd(std::pow(dry / std::max(wet, 1e-3 * dry), 0.5 * sure), 0.18, 5.6);
			double m = c.mix;
			double mixed = (1. - m) * (1. - m) * dry + (m * g) * (m * g) * wet + 2. * m * (1. - m) * g * both;
			double all = m >= 1. ? 1. : std::pow(dry / std::max(mixed, 0.25 * dry), 0.5 * sure);
			goal[0] = (float) g;
			goal[1] = (float) all;
		}
		for (int i = 0; i < 2; i++) gain[i] = std::fabs(goal[i] - gain[i]) < 1e-5f ? goal[i] : gain[i] + (goal[i] - gain[i]) * glide;
		look = false;
	}
};

// ---------------------------------------------------------------- the engine

struct Mark {
	int64_t at = 0;
	double exact = 0.; // where the crossing really is, up to one sample before `at`
	float loud = 0.f;
	double beat = 0.;
};
struct Cycle {
	Mark start;
	double len = 0.;
	Winding w[2];
	bool same = false; // left and right are read in the same places
};

// Straight up to 0.8, then bends so it never passes 1.
inline float bend(float x) {
	float a = std::fabs(x);
	return a <= 0.8f ? x : std::copysign(1.f, x) * (0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f));
}

struct Engine {
	float sr;
	const Kernel& k;
	std::vector<float> x[2]; // the first three samples are there again after the end, so that four in a row are always in one piece
	size_t mask;
	int64_t n = 0;
	// finding the cycles
	Low low;
	Cutoff lowCut;
	float lastLow = 0.f;
	Follow lowEnv;
	bool armed = false;
	Follow loud, peak;
	Mark marks[MARKS];
	size_t found = 1, used = 0;
	Cycle cur, prev;
	int64_t joined = 0;
	int64_t longest, shortest, join, delay; // samples
	// How many samples of exact silence have come in, and how many it takes until nothing else can be read.
	int64_t zeros = 0, clear;
	Down down[2];
	// ORDER
	Order order;
	Cutoff pre, post; // its low-passes before and after, for how tight the cycle being played is
	double square = 0., root = 0., seen = 0.; // `root`: the square root of `square`
	float tune = -1.f, duck = 0.f, feed = 0.f;
	bool awake = false;
	float level = 1.f;
	Match matched;
	float wound[2][LINE] = {};
	float kSmooth = 0.f;
	// For the screen: the two orders on the left, and a cycle's length when one starts (else 0).
	float scopeAb = 0.f, scopeBa = 0.f, started = 0.f;
	// Rack only: the output stops here (1 = 5 V).
	float limit = 1.f;

	static int64_t windDelay(float sr) { return (int64_t) (MAX_CYCLE * sr) + (int64_t) (JOIN * sr) + 4; }
	static int latencyFor(float sr) { return (int) windDelay(sr) + FIR_WOUND + FIR_ORDER; }

	explicit Engine(float r) : sr(r), k(Kernel::get()), mask(nextPow2((size_t) windDelay(r) * 3) - 1), lowCut(350.f, r), lowEnv(r, 0.002f, 0.06f), loud(r, 0.002f, 0.05f), peak(r, 0.01f, 4.f),
		longest((int64_t) (MAX_CYCLE * r)), shortest((int64_t) (MIN_CYCLE * r)), join((int64_t) (JOIN * r)), delay(windDelay(r)), clear(delay + 3 * longest + 4 * LINE),
		order(r), matched(r), duckStep(1.f / (0.008f * r)), kStep(std::min(1.f / (0.01f * r), 1.f)), levelStep(1.f / (0.01f * r)) {
		for (auto& b : x) b.assign(mask + 1 + 3, 0.f);
	}

	// Start with these controls, without fading in from others.
	void settle(const Controls& c) {
		matched = Match(sr);
		matched.last = c;
		retune(c.tune);
		kSmooth = c.order;
		awake = c.order > 0.f;
		level = orderLevel(c.order, c.tune > 0.f);
		duck = 1.f;
		feed = 1.f;
	}

	void retune(float t) {
		tune = t;
		order.set(sr, t);
	}

	// The left side's state for the right one too, when until now they were the same (ORDER asleep).
	void split() {
		x[1] = x[0];
		down[1] = down[0];
		std::copy(wound[0], wound[0] + LINE, wound[1]);
		std::memcpy(matched.z[1], matched.z[0], sizeof(matched.z[0]));
	}

	// The sound on one side at four places, between samples.
	F4 atAll(int ch, const double p[OS]) const {
		const float* b = x[ch].data();
		F4 r[OS], f;
		for (int j = 0; j < OS; j++) {
			double w = std::floor(p[j]);
			f[j] = (float) (p[j] - w);
			r[j] = lanes::load(b + ((size_t) ((int64_t) w - 1) & mask));
		}
		lanes::turn(r);
		return cubic(r[0], r[1], r[2], r[3], f);
	}

	// Four moments of a cycle from sample `t` on, a quarter of a sample apart, on each side.
	void play(const Cycle& c, int sides, double t, F4 out[2]) const {
		double start = c.start.exact, len = c.len, q[OS], p[OS];
		for (int j = 0; j < OS; j++) q[j] = t + (double) j / (double) OS;
		F4 u, v = {};
		for (int j = 0; j < OS; j++) u[j] = (float) ((q[j] - start) / len);
		for (int side = 0; side < sides; side++) {
			float a = c.w[side].amount();
			if (a == 0.f) {
				out[side] = atAll(side, q);
				continue;
			}
			if (side == 0 || !c.same) v = c.w[side].readAll(u);
			for (int j = 0; j < OS; j++) p[j] = start + (double) v[j] * len;
			F4 y = atAll(side, p);
			// (as doubles: 0.7f is not 0.7)
			if ((double) v[0] >= 0.7 || (double) v[1] >= 0.7 || (double) v[2] >= 0.7 || (double) v[3] >= 0.7) {
				// The end of the cycle turns into what came before its start, so it closes.
				for (int j = 0; j < OS; j++) p[j] = start + ((double) v[j] - 1.) * len;
				F4 before = atAll(side, p), s;
				for (int j = 0; j < OS; j++) s[j] = (double) v[j] < 0.7 ? 0.f : (float) (((double) v[j] - 0.7) / 0.3);
				s = s * s * (3.f - 2.f * s);
				y = y + s * (before - y);
			}
			if (a < 1.f) {
				F4 d = atAll(side, q);
				y = d + a * (y - d);
			}
			out[side] = y;
		}
	}

	void listen(const float in[2], double beat) {
		size_t at = (size_t) n & mask;
		for (int ch = 0; ch < 2; ch++) {
			x[ch][at] = in[ch];
			if (at < 3) x[ch][mask + 1 + at] = in[ch];
		}
		zeros = in[0] == 0.f && in[1] == 0.f ? zeros + 1 : 0;
		float mid = 0.5f * (in[0] + in[1]);
		float env = loud.run(mid);
		float pk = std::max(peak.run(env), 1e-4f);
		float l = low.run(mid, lowCut);
		float e = lowEnv.run(l);
		if (l < -0.12f * e) armed = true;
		int64_t since = n - lastAt;
		bool crossed = armed && lastLow < 0.f && l >= 0.f && since > shortest;
		if (crossed || since >= longest) {
			double back = lastLow < 0.f && l >= 0.f ? (double) (l / (l - lastLow)) : 0.;
			Mark& to = marks[found % MARKS];
			to.at = lastAt = n;
			to.exact = (double) n - back;
			to.loud = env / pk;
			to.beat = beat;
			found++;
			armed = false;
		}
		lastLow = l;
		n++;
	}

	void process(const float in[2], int channels, const Controls& c, double beat, float out[2]) {
		hear(in, beat);
		sound(n, channels, c, out);
		wind();
	}

	void hear(const float in[2], double beat) {
		listen(in, beat);
		// ORDER's level reference: how loud the sound has been over about a second and a half.
		if (n - 1 - delay >= 0 && loud.e > 1e-4f && (double) loud.e > 0.05 * root) {
			double mid = 0.5 * ((double) in[0] + (double) in[1]);
			seen = std::min(seen + 1., 1.5 * (double) sr);
			square += (mid * mid - square) / seen;
			root = std::sqrt(square);
		}
	}

	// The wound sound of this moment. Without ORDER it is heard FIR_ORDER samples later, so it can be left until
	// something else has been started that takes its time.
	void wind() {
		if (!later.due) return;
		later.due = false;
		F4 w[2];
		play(cur, later.sides, (double) later.t, w);
		if (later.joining) {
			F4 old[2], f;
			play(prev, later.sides, (double) later.t, old);
			for (int j = 0; j < OS; j++) f[j] = ((float) later.fade + (float) j / (float) OS) / (float) join;
			f = f * f * (3.f - 2.f * f);
			for (int side = 0; side < later.sides; side++) w[side] = old[side] * (1.f - f) + w[side] * f;
		}
		for (int side = 0; side < later.sides; side++) wound[side][later.slot] = down[side].run(k, w[side]);
	}

	// The sound once `now` samples have come in; call `wind` after it. The last of them is too new to matter: it may come in after
	// this (`listen`), as long as ORDER is asleep. `known`: `c` is what it was the last time.
	void sound(int64_t now, int channels, const Controls& c, float out[2], bool known = false) {
		int64_t t = now - 1 - delay;
		started = 0.f;
		if (!known) matched.look = true;
		if (t < 0) {
			out[0] = out[1] = 0.f;
			return;
		}
		// The next cycle starts: its end is already known, since the delay is longer than any cycle.
		if (used + 1 < found && t >= marks[used % MARKS].at) {
			const Mark &a = marks[used % MARKS], &b = marks[(used + 1) % MARKS];
			prev = cur;
			cur.start = a;
			cur.len = b.exact - a.exact;
			cur.same = !(c.rate > 0.f);
			cur.w[0] = Winding(c, 0, a.beat, a.loud);
			cur.w[1] = cur.same ? cur.w[0] : Winding(c, 1, a.beat, a.loud);
			used++;
			joined = t;
			started = (float) cur.len;
		}
		int64_t fade = t - joined;
		bool joining = fade < join && prev.len > 0.;
		// A new note for ORDER: fade it out, change, fade back.
		if (c.tune != tune) {
			duck -= duckStep;
			if (duck <= 0.f) {
				retune(c.tune);
				duck = 0.f;
				feed = 0.f;
			}
		}
		else duck = feed > 0.3f ? std::min(duck + duckStep, 1.f) : 0.f;
		kSmooth += (c.order - kSmooth) * kStep;
		if (c.order == 0.f && kSmooth < 1e-4f) kSmooth = 0.f;
		float kk = kSmooth;
		// At zero ORDER sleeps; it wakes up with empty lines, and fades in.
		bool wake = kk > 0.f;
		if (wake && !awake) {
			retune(c.tune);
			duck = 0.f;
			feed = 0.f;
		}
		awake = wake;
		feed = std::min(feed + duckStep, 1.f);
		if (kk != levelK || (tune > 0.f) != levelTuned) {
			levelK = kk;
			levelTuned = tune > 0.f;
			levelTo = orderLevel(kk, levelTuned);
		}
		level += (levelTo - level) * levelStep;
		size_t slot = (size_t) now % LINE;
		int sides = std::min(channels, 2);
		float wet[2] = {}, dr[2] = {}, y[2] = {};
		// After a long silence there are only zeros to read, wind and fold: the same zeros come out without the work.
		bool nothing = zeros > clear;
		later = {!nothing, joining, sides, slot, t, fade};
		if (awake) wind();
		for (int side = 0; side < sides; side++) {
			dr[side] = x[side][(size_t) (now - 1 - delay - (FIR_WOUND + FIR_ORDER)) & mask]; // in time with the output
			if (nothing) wound[side][slot] = 0.f;
			y[side] = wound[side][slot]; // (only ORDER needs it now)
			wet[side] = wound[side][(slot + LINE - FIR_ORDER) % LINE];
		}
		if (!awake) scopeAb = scopeBa = wet[0];
		else {
			// Tightly wound sound is bright: ORDER then takes less of the top.
			float tightest = 0.f;
			for (const Spot& s : cur.w[0].spots) tightest = std::max(tightest, s.r);
			// Restarted and turned round cycles are as bright.
			float tight = c.read == SPOTS ? std::min(tightest / 0.45f, 1.f) : 1.f;
			if (tight != tightWas) {
				tightWas = tight;
				post = Cutoff(9000.f - 4000.f * tight, sr);
				pre = Cutoff(20000.f - 15000.f * tight, sr);
			}
			float e = std::max((float) root, 1e-4f), fd = feed * feed * (3.f - 2.f * feed), gn = std::min(kk / 0.4f, 1.f) * duck;
			float ab[2] = {}, ba[2] = {}, left[2] = {}, in[2] = {y[0] * fd, y[1] * fd};
			if (!(nothing && order.empty())) {
				order.run(k, in, sides, 0.5f + 1.1f * kk, e, pre, ab, ba);
				for (int side = 0; side < sides; side++) left[side] = order.post[side].run(ab[side] - ba[side], post);
				order.rest(nothing);
			}
			scopeAb = wet[0] * (1.f - kk) + ab[0] * kk;
			scopeBa = wet[0] * (1.f - kk) + ba[0] * kk;
			for (int side = 0; side < sides; side++) wet[side] = (wet[side] * (1.f - kk * duck) + left[side] * gn) * level;
		}
		matched.run(dr, wet, channels, c, awake && (duck < 1.f || feed < 1.f));
		float g = matched.gain[0], all = matched.gain[1];
		for (int i = 0; i < 2; i++) out[i] = dr[i] * (1.f - c.mix) * all + limit * bend(wet[i] * g * all / limit) * c.mix;
		if (channels < 2) out[1] = out[0];
	}

private:
	struct Later {
		bool due, joining;
		int sides;
		size_t slot;
		int64_t t, fade;
	};
	Later later = {false, false, 0, 0, 0, 0};
	int64_t lastAt = 0; // the last mark's `at`
	float duckStep, kStep, levelStep;
	// Remembered so they are only worked out when they change.
	float tightWas = -1.f;
	float levelK = -1.f, levelTo = 1.f;
	bool levelTuned = false;
};

} // namespace wound
