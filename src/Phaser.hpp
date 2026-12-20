// PHASER's engine, ported line for line from the plugin (../phaser 18abf42: src/phaser.rs and the
// parts of src/dsp.rs it uses). tests/phaser_match.cpp checks it against the Rust, bit for bit.
//
// A chain of first-order TPT allpass stages with the feedback solved in the same sample, each
// stage at its own ratio of the sweep (SPREAD) and wandering on its own (DRIFT); DUAL adds a
// second chain 2.3x higher. IRON (input transformer), ROUND (the darker saturating loop), DARK TOP
// (6 kHz on the phased sound), ORBIT (the phased sound leans side to side) and SPACE (close
// reflections). Silence in, silence out.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>
#include <algorithm>

namespace phaser {

static const float TAU = 6.28318530717958647692f;
static const float PI = 3.14159265358979323846f;

// ---------------------------------------------------------------- dsp.rs

struct Rng {
	uint32_t s;
	explicit Rng(uint32_t seed = 1) : s(seed < 1 ? 1 : seed) {}
	uint32_t nextU32() {
		uint32_t x = s;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		s = x;
		return x;
	}
	float uniform() { return (float) (nextU32() >> 8) / (float) (1u << 24); }
	float bipolar() { return uniform() * 2.f - 1.f; }
	float range(float a, float b) { return a + (b - a) * uniform(); }
	bool chance(float p) { return uniform() < p; }
};

enum Kind { LP, HP, BP, PEAK, LOW_SHELF, HIGH_SHELF, AP };

struct Biquad {
	float c[5] = {1.f, 0.f, 0.f, 0.f, 0.f};
	float z1 = 0.f, z2 = 0.f;
	void set(Kind kind, float sr, float f, float q, float db) {
		f = std::min(std::max(f, 10.f), sr * 0.45f);
		float w = TAU * f / sr;
		float s = std::sin(w), co = std::cos(w);
		float alpha = s / (2.f * std::max(q, 0.05f));
		float a = std::pow(10.f, db / 40.f);
		float b0, b1, b2, a0, a1, a2;
		switch (kind) {
			case LP: b0 = (1.f - co) / 2.f; b1 = 1.f - co; b2 = (1.f - co) / 2.f; a0 = 1.f + alpha; a1 = -2.f * co; a2 = 1.f - alpha; break;
			case HP: b0 = (1.f + co) / 2.f; b1 = -(1.f + co); b2 = (1.f + co) / 2.f; a0 = 1.f + alpha; a1 = -2.f * co; a2 = 1.f - alpha; break;
			case BP: b0 = alpha; b1 = 0.f; b2 = -alpha; a0 = 1.f + alpha; a1 = -2.f * co; a2 = 1.f - alpha; break;
			case PEAK: b0 = 1.f + alpha * a; b1 = -2.f * co; b2 = 1.f - alpha * a; a0 = 1.f + alpha / a; a1 = -2.f * co; a2 = 1.f - alpha / a; break;
			case AP: b0 = 1.f - alpha; b1 = -2.f * co; b2 = 1.f + alpha; a0 = 1.f + alpha; a1 = -2.f * co; a2 = 1.f - alpha; break; // prism's dsp.rs
			default: {
				// shelves, slope 1 (the compressor's dsp.rs)
				float s2 = 2.f * std::sqrt(a) * (s / 2.f * 1.41421356237309504880f);
				if (kind == LOW_SHELF) {
					b0 = a * ((a + 1.f) - (a - 1.f) * co + s2); b1 = 2.f * a * ((a - 1.f) - (a + 1.f) * co); b2 = a * ((a + 1.f) - (a - 1.f) * co - s2);
					a0 = (a + 1.f) + (a - 1.f) * co + s2; a1 = -2.f * ((a - 1.f) + (a + 1.f) * co); a2 = (a + 1.f) + (a - 1.f) * co - s2;
				}
				else {
					b0 = a * ((a + 1.f) + (a - 1.f) * co + s2); b1 = -2.f * a * ((a - 1.f) + (a + 1.f) * co); b2 = a * ((a + 1.f) + (a - 1.f) * co - s2);
					a0 = (a + 1.f) - (a - 1.f) * co + s2; a1 = 2.f * ((a - 1.f) - (a + 1.f) * co); a2 = (a + 1.f) - (a - 1.f) * co - s2;
				}
				break;
			}
		}
		c[0] = b0 / a0; c[1] = b1 / a0; c[2] = b2 / a0; c[3] = a1 / a0; c[4] = a2 / a0;
	}
	Biquad() {}
	Biquad(Kind kind, float sr, float f, float q, float db) { set(kind, sr, f, q, db); }
	float run(float x) {
		float y = c[0] * x + z1;
		z1 = c[1] * x - c[3] * y + z2;
		z2 = c[2] * x - c[4] * y;
		if (!std::isfinite(y)) {
			reset();
			return 0.f;
		}
		return y;
	}
	void reset() { z1 = z2 = 0.f; }
};

inline float coef(float sr, float seconds) { return 1.f - std::exp(-1.f / (sr * std::max(seconds, 1e-5f))); }

// ---------------------------------------------------------------- phaser.rs

static const int MAX_STAGES = 12;
static const float MAX_FEEDBACK = 0.9f;
static const float SPAN = 64.f;
static const float SPREAD[MAX_STAGES] = {0.62f, 1.30f, 0.85f, 1.55f, 0.72f, 1.12f, 0.93f, 1.40f, 0.78f, 1.22f, 0.68f, 1.48f};
static const float DUAL_RATIO = 2.3f;
static const float DRIFT_MAX = 0.24f;
static const uint32_t COEF_EVERY = 4;
static const float ATTACK = 0.006f;
static const float REF = 0.6095f;
static const float IRON_HZ = 180.f;
static const float IRON_DRIVE = 3.f / REF;
static const float IRON_GAIN = 1.35f;
static const float ROUND_HZ = 7000.f;
static const float ROUND_DRIVE = 1.2f / REF;
static const float DARK_HZ = 6000.f;
static const float ORBIT_MAX = 0.7f;
static const float ORBIT_HITS_HZ = 0.25f;
struct Tap { float ms, gain; bool cross; };
static const Tap SPACE_TAPS[2][3] = {{{11.f, 0.5f, true}, {19.f, 0.35f, false}, {29.f, 0.25f, true}}, {{13.f, 0.5f, true}, {23.f, 0.35f, false}, {31.f, 0.25f, true}}};
static const float SPACE_HZ = 5000.f;
static const float TRIM = 1.0f;
static const float DUAL_POWER = 0.45f;
static const float SPACE_POWER = 0.9f;
static const float ROUND_RING = 0.6f;
static const float LIMIT = 1.0f;
static const float LIMIT_RELEASE = 0.1f;

enum Motion { FREE, SYNC, HITS };

struct Controls {
	Motion motion = SYNC;
	float rate = 0.2f;
	float beats = 8.f;
	float depth = 0.76f;
	float centre = 725.f;
	float feedback = 0.6f;
	int stages = 8;
	bool dual = false;
	float drift = 0.5f;
	float cross = 1.f;
	float sens = 0.25f;
	float glide = 0.4f;
	float mix = 0.5f;
	float output = 1.f;
	float space = 0.f;
	float orbit = 0.f;
	bool iron = false;
	bool round = false;
	bool dark = false;
};

struct Transport {
	float tempo = 120.f;
	bool playing = false;
	double beat = 0.0;
};

struct Now {
	float fc[2][2 * MAX_STAGES];
	float base[2] = {725.f, 725.f};
	float env = 0.f;
	Now() {
		for (int s = 0; s < 2; s++)
			for (int k = 0; k < 2 * MAX_STAGES; k++) fc[s][k] = 725.f;
	}
};

inline float sweepHz(float u, float depth, float centre) { return centre * std::pow(SPAN, depth * (u - 0.5f)); }

// The response at f Hz as the engine mixes it (dry a + phased b), relative to 0 Hz. For the screen.
inline float response(float f, const float* fc, int n, bool dual, float g, float a, float b, float sr, bool dark) {
	float tf = std::tan(PI * std::min(f, sr * 0.49f) / sr);
	auto chain = [&](const float* list, float& outR, float& outI) {
		float ph = 0.f;
		for (int k = 0; k < n; k++) ph += -2.f * std::atan(tf / std::tan(PI * std::min(list[k], sr * 0.45f) / sr));
		float hr = std::cos(ph), hi = std::sin(ph);
		float dr = 1.f - g * hr, di = -g * hi;
		float den = dr * dr + di * di;
		outR = (hr * dr + hi * di) / den;
		outI = (hi * dr - hr * di) / den;
	};
	float wr, wi;
	if (dual) {
		float ar, ai, br, bi;
		chain(fc, ar, ai);
		chain(fc + n, br, bi);
		wr = (ar + br) / 2.f;
		wi = (ai + bi) / 2.f;
	}
	else
		chain(fc, wr, wi);
	if (dark) {
		float q = f / DARK_HZ, den = 1.f + q * q;
		float r2 = (wr + wi * q) / den, i2 = (wi - wr * q) / den;
		wr = r2;
		wi = i2;
	}
	float r = a + b * wr, i = b * wi;
	float dc = std::max(std::fabs(a + b / (1.f - g)), 1e-6f);
	return std::sqrt(r * r + i * i) / dc;
}

struct Wander {
	float a = 0.f, b = 0.f, ph = 0.f, rate = 0.f;
	Rng rng;
	Wander() {}
	Wander(float rate_, uint32_t seed) : rate(rate_), rng(seed) {
		a = rng.uniform();
		b = rng.uniform();
		ph = rng.uniform();
	}
	float next(float dt) {
		ph += rate * dt;
		while (ph >= 1.f) {
			ph -= 1.f;
			a = b;
			b = rng.uniform();
		}
		float s = ph * ph * (3.f - 2.f * ph);
		return 2.f * (a + (b - a) * s) - 1.f;
	}
};

struct Chain {
	float s[MAX_STAGES] = {};
	float g[MAX_STAGES];
	float prev = 0.f, fbLp = 0.f;
	Chain() {
		for (int k = 0; k < MAX_STAGES; k++) g[k] = 0.5f;
	}
	void reset() {
		for (int k = 0; k < MAX_STAGES; k++) s[k] = 0.f;
		prev = 0.f;
		fbLp = 0.f;
	}
	// round: use the ROUND loop with this low-pass coefficient.
	float run(float x, int n, float fb, bool round, float aLp) {
		float u;
		if (round) {
			fbLp = (1.f - aLp) * prev + aLp * fbLp;
			u = std::tanh((x + fb * fbLp) * ROUND_DRIVE) / ROUND_DRIVE;
		}
		else {
			float a = 1.f, b = 0.f;
			for (int k = 0; k < n; k++) {
				float ak = 2.f * g[k] - 1.f;
				a *= ak;
				b = ak * b + 2.f * (1.f - g[k]) * s[k];
			}
			u = (x + fb * b) / (1.f - fb * a);
		}
		float v = u;
		for (int k = 0; k < n; k++) {
			float w = g[k] * (v - s[k]);
			float lp = w + s[k];
			s[k] = lp + w;
			v = 2.f * lp - v;
		}
		if (!std::isfinite(v)) {
			reset();
			return 0.f;
		}
		prev = v;
		return v;
	}
};

inline size_t nextPow2(size_t n) {
	size_t p = 1;
	while (p < n) p <<= 1;
	return p;
}

struct Side {
	Chain chains[2];
	Wander wander[2 * MAX_STAGES];
	float drift[2 * MAX_STAGES] = {};
	Biquad ironLp, ironBell;
	float dark = 0.f;
	std::vector<float> line;
	float spaceLp = 0.f;
	void init(uint32_t seed, float sr) {
		ironLp.set(LP, sr, IRON_HZ, 0.70710678118654752440f, 0.f);
		ironBell.set(PEAK, sr, 90.f, 0.8f, 1.5f);
		line.assign(nextPow2((size_t) (sr * 0.033f) + 8), 0.f);
		for (int k = 0; k < 2 * MAX_STAGES; k++)
			wander[k] = Wander(0.35f + 0.11f * (float) (k % MAX_STAGES), seed * 31u + ((uint32_t) k * 7919u + 1u));
	}
};

// Euclidean remainder by 1 for f64, as Rust's rem_euclid(1.).
inline double rem1(double p) {
	double r = std::fmod(p, 1.0);
	return r < 0.0 ? r + 1.0 : r;
}

struct Engine {
	float sr;
	Side sides[2];
	double phase = 0.0;
	float env = 0.f, att;
	uint32_t tick = 0;
	float ironM = 0.f, darkM = 0.f, fade;
	float aRound, aDark, aSpace;
	double orbitPh = 0.0;
	size_t w = 0;
	// Speed-ups as the plugin's (490d53e): the Hits glide coefficient and the output trim are kept
	// for the controls they were worked out for.
	// (Flags, not NaN, so fast-math builds can't fold the first check away.)
	bool glideSet = false, trimSet = false;
	float glideFor = 0.f, glideK = 0.f;
	float trimMix = 0.f, trimG = 0.f, trimSpace = 0.f, trim = 1.f;
	bool trimRound = false, trimDual = false;
	// Safety limit (phaser 0.0.3+): the output never goes over `limit`; below it nothing changes,
	// above it the gain drops at once and comes back over LIMIT_RELEASE. The plugin's ceiling is
	// LIMIT (0 dBFS); the module raises it (1.0 here is 5 V).
	float peak = 0.f, aLimit;
	float limit = LIMIT;
	Now now;

	explicit Engine(float sr_) : sr(sr_) {
		sides[0].init(0x0a110001u, sr);
		sides[1].init(0x0b220002u, sr);
		att = coef(sr, ATTACK);
		fade = coef(sr, 0.03f);
		aRound = pole(ROUND_HZ);
		aDark = pole(DARK_HZ);
		aSpace = pole(SPACE_HZ);
		aLimit = std::exp(-1.f / (LIMIT_RELEASE * sr));
	}
	float pole(float hz) const { return std::exp(-TAU * std::min(hz, sr * 0.45f) / sr); }

	void reset() {
		for (Side& s : sides) {
			for (Chain& c : s.chains) c.reset();
			s.ironLp.reset();
			s.ironBell.reset();
			s.dark = 0.f;
			std::fill(s.line.begin(), s.line.end(), 0.f);
			s.spaceLp = 0.f;
		}
		env = 0.f;
		peak = 0.f;
	}

	void settle(const Controls& c) {
		tick = 0;
		ironM = c.iron ? 1.f : 0.f;
		darkM = c.dark ? 1.f : 0.f;
		float zero[2] = {0.f, 0.f}, u[2];
		positions(zero, c, Transport(), false, true, u);
		tune(u, c);
	}

	static float cosu(double p) { return 0.5f - 0.5f * std::cos(TAU * (float) rem1(p)); }

	// `want`: work the positions out (only needed when the stages are tuned, every COEF_EVERY
	// samples); without it only the LFO / envelope moves on.
	void positions(const float* x, const Controls& c, const Transport& t, bool advance, bool want, float* u) {
		switch (c.motion) {
			case FREE:
				if (advance) phase = rem1(phase + (double) c.rate / (double) sr);
				if (!want) break;
				u[0] = cosu(phase);
				u[1] = cosu(phase + (double) c.cross * 0.5);
				break;
			case SYNC: {
				double beats = (double) std::max(c.beats, 0.1f);
				if (advance) {
					if (t.playing) phase = rem1(t.beat / beats);
					else phase = rem1(phase + (double) std::max(t.tempo, 20.f) / 60.0 / beats / (double) sr);
				}
				if (!want) break;
				u[0] = cosu(phase);
				u[1] = cosu(phase + (double) c.cross * 0.5);
				break;
			}
			default: {
				if (advance) {
					float level = std::max(std::fabs(x[0]), std::fabs(x[1]));
					float k = att;
					if (!(level > env)) {
						if (!glideSet || glideFor != c.glide) {
							glideSet = true;
							glideFor = c.glide;
							glideK = coef(sr, c.glide);
						}
						k = glideK;
					}
					env += (level - env) * k;
				}
				if (!want) break;
				float e = std::pow(std::min(env / std::max(c.sens, 1e-4f), 1.f), 0.7f);
				float r = e * 0.9f + 0.05f;
				u[0] = e;
				u[1] = r + (1.f - e - r) * c.cross;
				break;
			}
		}
	}

	void tune(const float* u, const Controls& c) {
		int n = std::min(std::max(c.stages, 1), MAX_STAGES);
		float dt = (float) COEF_EVERY / sr;
		float amp = DRIFT_MAX * std::min(std::max(c.drift, 0.f), 1.f);
		float top = sr * 0.45f;
		for (int side = 0; side < 2; side++) {
			float base = sweepHz(u[side], c.depth, c.centre);
			now.base[side] = base;
			Side& s = sides[side];
			for (int k = 0; k < 2 * MAX_STAGES; k++) s.drift[k] = s.wander[k].next(dt);
			for (int ch = 0; ch < (c.dual ? 2 : 1); ch++) {
				float mult = ch == 1 ? DUAL_RATIO : 1.f;
				for (int k = 0; k < n; k++) {
					float f = std::min(std::max(base * mult * SPREAD[k] * (1.f + amp * s.drift[ch * MAX_STAGES + k]), 10.f), top);
					float g = std::tan(PI * f / sr);
					s.chains[ch].g[k] = g / (1.f + g);
					now.fc[side][ch * n + k] = f;
				}
			}
		}
	}

	void process(const float* xin, int channels, const Controls& c, const Transport& t, float* y) {
		float input[2] = {xin[0], channels == 1 ? xin[0] : xin[1]};
		float u[2];
		positions(input, c, t, true, tick == 0, u);
		if (tick == 0) tune(u, c);
		tick = (tick + 1) % COEF_EVERY;
		int n = std::min(std::max(c.stages, 1), MAX_STAGES);
		float g = std::min(std::max(c.feedback, 0.f), MAX_FEEDBACK);
		float a = std::min(2.f * (1.f - c.mix), 1.f);
		float b = std::min(2.f * c.mix, 1.f);
		float space = std::min(std::max(c.space, 0.f), 1.f);
		if (!trimSet || trimMix != c.mix || trimG != g || trimSpace != space || trimRound != c.round || trimDual != c.dual) {
			float ring = std::pow(1.f - g * g, c.round ? ROUND_RING : 1.f);
			float wetPower = (c.dual ? DUAL_POWER : 1.f) / ring * (1.f + SPACE_POWER * space * space);
			trim = TRIM / std::max(std::sqrt(a * a + b * b * wetPower), 0.3f);
			trimSet = true; trimMix = c.mix; trimG = g; trimSpace = space; trimRound = c.round; trimDual = c.dual;
		}
		ironM += ((c.iron ? 1.f : 0.f) - ironM) * fade;
		darkM += ((c.dark ? 1.f : 0.f) - darkM) * fade;
		bool stereo = channels >= 2;
		float dry[2] = {input[0], input[1]};
		float wet[2] = {0.f, 0.f};
		for (int k = 0; k < (stereo ? 2 : 1); k++) {
			Side& s = sides[k];
			if (ironM > 1e-4f) {
				float lo = s.ironLp.run(input[k]);
				float z = std::tanh(lo * IRON_DRIVE) / IRON_DRIVE * IRON_GAIN + (input[k] - lo);
				dry[k] = input[k] + (s.ironBell.run(z) - input[k]) * ironM;
			}
			float w1 = s.chains[0].run(dry[k], n, g, c.round, aRound);
			float wv = c.dual ? 0.5f * (w1 + s.chains[1].run(dry[k], n, g, c.round, aRound)) : w1;
			s.dark = (1.f - aDark) * wv + aDark * s.dark;
			wet[k] = wv + (s.dark - wv) * darkM;
		}
		if (!stereo) {
			wet[1] = wet[0];
			dry[1] = dry[0];
		}
		if (stereo && c.orbit > 0.f) {
			double ph;
			if (c.motion == HITS) {
				orbitPh = rem1(orbitPh + (double) (ORBIT_HITS_HZ / sr));
				ph = orbitPh;
			}
			else
				ph = phase;
			float p = ORBIT_MAX * std::min(c.orbit, 1.f) * std::cos(TAU * (float) ph);
			wet[0] *= 1.f + p;
			wet[1] *= 1.f - p;
		}
		size_t m = sides[0].line.size() - 1;
		size_t wi = w;
		sides[0].line[wi] = wet[0];
		sides[1].line[wi] = wet[1];
		if (space > 0.f) {
			for (int k = 0; k < 2; k++) {
				float r = 0.f;
				for (const Tap& tp : SPACE_TAPS[k]) {
					size_t d = (size_t) (tp.ms * sr / 1000.f);
					r += tp.gain * sides[tp.cross ? 1 - k : k].line[(wi - d) & m];
				}
				Side& s = sides[k];
				s.spaceLp = (1.f - aSpace) * r + aSpace * s.spaceLp;
				wet[k] += space * s.spaceLp;
			}
		}
		w = (wi + 1) & m;
		for (int k = 0; k < 2; k++) y[k] = (a * dry[k] + b * wet[k]) * trim * c.output;
		float pk = std::max(std::fabs(y[0]), std::fabs(y[1]));
		peak = pk > peak ? pk : peak * aLimit;
		if (peak > limit) {
			float gl = limit / peak;
			y[0] = std::min(std::max(y[0] * gl, -limit), limit);
			y[1] = std::min(std::max(y[1] * gl, -limit), limit);
		}
		if (!stereo) y[1] = y[0];
		now.env = std::min(env / std::max(c.sens, 1e-4f), 1.f);
	}
};

} // namespace phaser
