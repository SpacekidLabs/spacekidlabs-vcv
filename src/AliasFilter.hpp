#pragma once
// ALIAS FILTER's engine, ported line for line from the plugin (alias-filter b1a415e, src/ceiling.rs):
// a digital ceiling that moves. The input is sampled at twice the ceiling with no anti-alias filter,
// then rebuilt with a windowed sinc on the same moving clock, so what is above the ceiling folds
// down below it, with no copies left above. Bit for bit the plugin's (tests/alias_filter_match.cpp).
// Rack only: `limit` (the plugin's is 1 = 0 dBFS) and `same`, which runs one side while both
// sides are equal.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aliasfilter {

static const float PI_F32 = 3.14159265358979323846f;
static const float TAU_F32 = 6.28318530717958647693f;
static const float MIN_CEILING = 100.f;
static const float MAX_CEILING = 20000.f;
static const float LATENCY_S = 512.f / 48000.f;
static const double HALF = 12.;
static const int READ = 16;
static const int STEPS = 512;
static const int WINDOW = 1024;
static const float WIDE_OCT = 0.16f / 0.3f;

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

struct Controls {
	float ceiling = 2400.f; // Hz
	float reso = 0.f;       // 0..1
	float wide = 0.f;
	float mix = 1.f;
	bool floor = false;
	float floorOct = 2.f; // how far the floor sits below the ceiling, in octaves (1..6)

	// The ceiling on one side: Wide moves left down and right up.
	float ceilingOf(int side, bool stereo, float sr) const {
		float w = !stereo ? 0.f : side == 0 ? -wide : wide;
		float c = w == 0.f ? ceiling : ceiling * std::exp2(w * WIDE_OCT);
		return clampf(c, MIN_CEILING * 0.5f, std::min(MAX_CEILING, sr * 0.46f));
	}
	float floorHz() const { return ceiling * std::exp2(-floorOct); }
};

// Where a frequency lands, and how many times it bounced (floor 0 = none). The screen draws with this.
inline float fold(float hz, float ceiling, float floor, int* bounces) {
	int n = (int) (hz / ceiling);
	float f = std::fmod(hz, 2.f * ceiling);
	if (f > ceiling) f = 2.f * ceiling - f;
	if (floor > 0.f && f < floor) {
		f = 2.f * floor - f;
		n++;
	}
	*bounces = n;
	return f;
}

inline double besselI0(double x) {
	double s = 1., t = 1.;
	for (int k = 1; k < 40; k++) {
		double q = x / 2. / (double) k;
		t *= q * q;
		s += t;
	}
	return s;
}
inline double kaiser(double u2, double beta) {
	return besselI0(beta * std::sqrt(std::max(1. - u2, 0.))) / besselI0(beta);
}

struct Tables {
	float read[STEPS + 1][2 * READ];
	float window[WINDOW + 2] = {};
	Tables() {
		const double PI_D = 3.14159265358979323846;
		for (int s = 0; s <= STEPS; s++) {
			double frac = (double) s / (double) STEPS, sum = 0.;
			for (int i = 0; i < 2 * READ; i++) {
				double d = (double) i - ((double) READ - 1.) - frac;
				double sinc = std::fabs(d) < 1e-9 ? 1. : std::sin(PI_D * d) / (PI_D * d);
				double q = d / (double) READ;
				double k = sinc * kaiser(q * q, 7.);
				read[s][i] = (float) k;
				sum += k;
			}
			for (float& v : read[s]) v /= (float) sum;
		}
		for (int i = 0; i <= WINDOW; i++) window[i] = (float) kaiser((double) i / (double) WINDOW, 6.5);
		window[WINDOW] = 0.f;
	}
	// One set for every voice of every module.
	static const Tables& shared() {
		static const Tables t;
		return t;
	}
};

struct Svf {
	float a = 0.f, b = 0.f;
	inline void run(float x, float g, float k, float& lp, float& bp, float& hp) {
		hp = (x - (g + k) * a - b) / (1.f + g * (g + k));
		bp = g * hp + a;
		lp = g * bp + b;
		a = g * hp + bp;
		b = g * bp + lp;
	}
};

static const float BUTTER8[4] = {1.9615706f, 1.6629392f, 1.1111405f, 0.39018064f};

// Two copies 90 degrees apart (Olli Niemitalo's allpass chains).
struct Quadrature {
	double z[2][4][4] = {};
	double late = 0.;
	void run(float x, float& re, float& im) {
		static const double QUAD[2][4] = {
			{0.6923878, 0.9360654322959, 0.988229522686, 0.9987488452737},
			{0.4021921162426, 0.856171088242, 0.9722909545651, 0.9952884791278},
		};
		double out[2] = {(double) x, (double) x};
		for (int c = 0; c < 2; c++) {
			double v = out[c];
			for (int s = 0; s < 4; s++) {
				double* q = z[c][s];
				double a = QUAD[c][s];
				double y = a * a * (v + q[3]) - q[1];
				q[3] = q[2];
				q[2] = y;
				q[1] = q[0];
				q[0] = v;
				v = y;
			}
			out[c] = v;
		}
		double i = late;
		late = out[0];
		re = (float) i;
		im = (float) out[1];
	}
};

struct Side {
	std::vector<float> input;
	std::vector<double> clock; // the virtual clock at each past input sample
	double now = 0.;
	std::vector<float> points; // the virtual samples, by number
	Svf hp[4], lp[4];
	Quadrature quad;
	float turn = 0.f;
	Svf ring;
	float env = 0.f;
	explicit Side(size_t len = 0) : input(len, 0.f), clock(len, 0.), points(len, 0.f) {}
};

struct Engine {
	float sr;
	size_t latency, mask, pos = 0;
	const Tables& t;
	Side sides[2];
	float floorIn = 0.f; // how far the floor has faded in (0..1)
	float fade, envFall, peak = 0.f, aLimit;
	float limit = 1.f;
	// Side 1 is still a copy of side 0 and has not been run (see `same`).
	bool twin = true;

	explicit Engine(float sr_) : sr(sr_), t(Tables::shared()) {
		latency = latencyFor(sr);
		size_t need = latency + 2 * READ + 4, len = 1;
		while (len < need) len <<= 1;
		mask = len - 1;
		sides[0] = Side(len);
		sides[1] = Side(len);
		fade = 1.f / (0.02f * sr);
		envFall = std::exp(-1.f / (0.1f * sr));
		aLimit = std::exp(-1.f / (0.1f * sr));
	}
	static size_t latencyFor(float sr) { return (size_t) std::round(LATENCY_S * sr); }

	void reset() {
		sides[0] = Side(mask + 1);
		sides[1] = Side(mask + 1);
		pos = 0;
		peak = 0.f;
		twin = true;
	}
	// Start with the switches where the controls say, no fade.
	void settle(const Controls& c) { floorIn = c.floor ? 1.f : 0.f; }

	// The input as it was `latency` samples ago, in time with the output.
	float dry(int side) const { return sides[side].input[(pos - 1 - latency) & mask]; }

	// `same`: the caller knows both inputs are equal. While Wide is 0 too, only side 0 runs; the
	// first time the sides can differ side 1 starts as its copy, exactly where it would have been.
	void process(const float in[2], int channels, const Controls& c, float y[2], bool same = false) {
		bool stereo = channels == 2;
		if (twin && stereo && !(same && c.wide == 0.f)) {
			sides[1] = sides[0];
			twin = false;
		}
		int run = twin ? 1 : std::min(channels, 2);
		float target = c.floor ? 1.f : 0.f;
		floorIn += clampf(target - floorIn, -fade, fade);
		y[0] = y[1] = 0.f;
		for (int i = 0; i < run; i++) {
			float ceiling = c.ceilingOf(i, stereo, sr);
			float x = std::isfinite(in[i]) ? in[i] : 0.f;
			y[i] = foldSide(i, x, ceiling);
			if (floorIn > 0.f)
				y[i] = floorSide(i, y[i], std::max(ceiling * std::exp2(-std::max(c.floorOct, 1.f)), 15.f));
			if (c.reso > 0.f) y[i] += ringSide(i, y[i], ceiling, c.reso);
		}
		pos = (pos + 1) & mask;
		for (int i = 0; i < run; i++) y[i] = dry(i) * (1.f - c.mix) + y[i] * c.mix;
		if (run == 1) y[1] = y[0];
		float p = std::max(std::fabs(y[0]), std::fabs(y[1]));
		peak = p > peak ? p : peak * aLimit;
		if (peak > limit) {
			float g = limit / peak;
			for (int i = 0; i < 2; i++) y[i] = clampf(y[i] * g, -limit, limit);
		}
	}

	float foldSide(int i, float x, float ceiling) {
		Side& s = sides[i];
		s.input[pos] = x;
		// Turn the virtual clock; when it passes a whole number, take a sample there.
		double step = (double) (2.f * ceiling / sr);
		double before = s.now;
		s.now += step;
		s.clock[pos] = s.now;
		double n = std::floor(s.now);
		if (n > std::floor(before)) {
			double r = (n - before) / step;
			float frac = (float) (r < 0. ? 0. : r > 1. ? 1. : r) * (float) STEPS;
			int k = std::min((int) frac, STEPS - 1);
			float f = frac - (float) k;
			const float* a = t.read[k];
			const float* b = t.read[k + 1];
			size_t first = pos - 2 * READ;
			float v = 0.f;
			for (int j = 0; j < 2 * READ; j++) v += s.input[(first + j) & mask] * (a[j] + f * (b[j] - a[j]));
			s.points[(size_t) (int64_t) n & mask] = v;
		}
		// Rebuild at the output's moment.
		double at = s.clock[(pos - (latency - READ)) & mask];
		double half = std::min(s.now - at, HALF);
		if (half <= 0.) return 0.f;
		int64_t lo = (int64_t) std::ceil(at - half);
		int64_t hi = (int64_t) std::floor(at + half);
		float scale = (float) WINDOW / (float) (half * half);
		double atFloor = std::floor(at);
		float sn = (float) std::sin((double) PI_F32 * (at - atFloor));
		// sin(pi(at - n)) only changes sign from one n to the next.
		float sign = (((int64_t) atFloor - lo) & 1) == 0 ? sn : -sn;
		float y = 0.f;
		for (int64_t m = lo; m <= hi; m++) {
			float d = (float) (at - (double) m);
			float u = std::min(d * d * scale, (float) WINDOW);
			int k = (int) u;
			float w = t.window[k] + (u - (float) k) * (t.window[k + 1] - t.window[k]);
			float sinc = std::fabs(d) < 1e-4f ? 1.f : sign / (PI_F32 * d);
			y += s.points[(size_t) m & mask] * sinc * w;
			sign = -sign;
		}
		return y;
	}

	// Lows under the floor bounce up: f becomes 2 x floor - f.
	float floorSide(int i, float x, float floor) {
		Side& s = sides[i];
		float g = std::tan(PI_F32 * floor / sr);
		float hi = x, lo = x, a, b, c;
		for (int k = 0; k < 4; k++) {
			s.hp[k].run(hi, g, BUTTER8[k], a, b, c);
			hi = c;
			s.lp[k].run(lo, g, BUTTER8[k], a, b, c);
			lo = a;
		}
		float turn = s.turn + 2.f * floor / sr;
		s.turn = turn - std::trunc(turn);
		float re, im;
		s.quad.run(lo, re, im);
		float ph = TAU_F32 * s.turn;
		float up = re * std::cos(ph) - im * std::sin(ph);
		return x + (hi + up - x) * floorIn;
	}

	// What touches the ceiling rings: a peak just under it, held to the sound's own level.
	float ringSide(int i, float x, float ceiling, float reso) {
		Side& s = sides[i];
		s.env = std::max(std::fabs(x), s.env * envFall);
		if (s.env < 1e-7f) {
			s.env = 0.f;
			s.ring = Svf();
			return 0.f;
		}
		float k = 1.f / (4.f + 8.333f * reso);
		float g = std::tan(PI_F32 * (ceiling * 0.94f) / sr);
		float lp, bp, hp;
		s.ring.run(x, g, k, lp, bp, hp);
		bp *= k;
		float top = 1.6f * s.env;
		return 2.5f * reso * top * std::tanh(bp * 3.5f / top);
	}
};

} // namespace aliasfilter
