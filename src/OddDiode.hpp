#pragma once
// ODD DIODE's engine, ported line for line from the plugin (SpacekidLabs/odd-diode: src/diode.rs,
// src/engine.rs, src/dsp.rs Biquad) so the module sounds the same. tests/odddiode_match.cpp
// checks it against the Rust engine sample for sample (tests/README.md).
//
// An RC low-pass into a pair of diodes to ground, a different diode per side of the wave
// (backward Euler + Newton per sample), side by side with odd Chebyshev harmonics (Blend), all
// 4x (Low) or 8x (High) oversampled; then a DC block, Tone, and Mix against the dry sound
// delayed by the same 16 samples.
#include <algorithm>
#include <cmath>
#include <cstring>

namespace odddiode {

static const float VT = 0.02585f;
static const float R = 2200.f;

enum Kind { SILICON, GERMANIUM, LED };

inline void model(Kind k, float& is, float& n) {
	switch (k) {
		case SILICON: is = 2.52e-9f; n = 1.752f; break;
		case GERMANIUM: is = 2.0e-6f; n = 1.3f; break;
		default: is = 1.0e-18f; n = 1.9f; break;
	}
}
inline float knee(Kind k) {
	float is, n;
	model(k, is, n);
	return n * VT * std::log(1e-3f / is);
}

struct Side {
	Kind kind;
	float cap; // farads
};

struct Clipper {
	float v = 0.f;
	void reset() { v = 0.f; }
	float process(float vin, const Side& up, const Side& down, float dt) {
		float is_p, n_p, is_n, n_n;
		model(up.kind, is_p, n_p);
		model(down.kind, is_n, n_n);
		float vp = v;
		float c = vp >= 0.f ? up.cap : down.cap;
		float rc = R * c;
		float x = vp;
		for (int k = 0; k < 8; k++) {
			float ep = std::exp(std::min(x / (n_p * VT), 80.f));
			float en = std::exp(std::min(-x / (n_n * VT), 80.f));
			float i = is_p * (ep - 1.f) - is_n * (en - 1.f);
			float di = is_p * ep / (n_p * VT) + is_n * en / (n_n * VT);
			float f = (x - vp) - dt * ((vin - x) / rc - i / c);
			float df = 1.f + dt * (1.f / rc + di / c);
			float step = f / df;
			x -= step;
			if (std::fabs(step) < 1e-7f) break;
		}
		if (!std::isfinite(x)) x = 0.f;
		v = x;
		return x;
	}
	// process() for two channels side by side, each with exactly its own steps (a channel that has
	// settled stops while the other goes on): the same sound as two process() calls, faster.
	static void process2(Clipper& a, Clipper& b, const float vin[2], const Side& up, const Side& down, float dt, float out[2]) {
		float is_p, n_p, is_n, n_n;
		model(up.kind, is_p, n_p);
		model(down.kind, is_n, n_n);
		Clipper* cl[2] = {&a, &b};
		float vp[2] = {a.v, b.v};
		float c[2], rc[2], x[2];
		bool go[2] = {true, true};
		for (int k = 0; k < 2; k++) {
			c[k] = vp[k] >= 0.f ? up.cap : down.cap;
			rc[k] = R * c[k];
			x[k] = vp[k];
		}
		for (int it = 0; it < 8; it++) {
			for (int k = 0; k < 2; k++) {
				if (!go[k]) continue;
				float ep = std::exp(std::min(x[k] / (n_p * VT), 80.f));
				float en = std::exp(std::min(-x[k] / (n_n * VT), 80.f));
				float i = is_p * (ep - 1.f) - is_n * (en - 1.f);
				float di = is_p * ep / (n_p * VT) + is_n * en / (n_n * VT);
				float f = (x[k] - vp[k]) - dt * ((vin[k] - x[k]) / rc[k] - i / c[k]);
				float df = 1.f + dt * (1.f / rc[k] + di / c[k]);
				float step = f / df;
				x[k] -= step;
				if (std::fabs(step) < 1e-7f) go[k] = false;
			}
			if (!go[0] && !go[1]) break;
		}
		for (int k = 0; k < 2; k++) {
			if (!std::isfinite(x[k])) x[k] = 0.f;
			cl[k]->v = x[k];
			out[k] = x[k];
		}
	}
};

inline float cheby(int k, float u) {
	float a = 1.f, b = u;
	if (k == 0) return a;
	for (int i = 1; i < k; i++) {
		float c = 2.f * u * b - a;
		a = b;
		b = c;
	}
	return b;
}

inline float harmonics(float x, const float levels[5]) {
	const float SQ = 1.3f;
	float u = std::tanh(SQ * x) / std::tanh(SQ);
	u = std::max(-1.f, std::min(1.f, u));
	float y = 0.5f * u;
	for (int i = 0; i < 5; i++) y += levels[i] * cheby(3 + 2 * i, u);
	float sum = 0.f;
	for (int i = 0; i < 5; i++) sum += levels[i];
	return y / (0.5f + sum);
}

static const int MAX_OS = 8;
static const int MAX_TAPS = 16 * MAX_OS + 1;
static const int LATENCY = 16;
static const int HIST = 2 * (MAX_TAPS / 2 + 2);
// History slots up() reads (taps / OS + 1 = 17 in every quality).
static const int MAX_HIST = 17;

enum Quality { LOW, HIGH };

struct Oversampler {
	int os = 4, taps = 65;
	float h[MAX_TAPS] = {};
	// h laid out per history slot, one lane per high-rate phase (0 where a phase has no tap), so
	// up() sums every phase at once, in the same order as one phase at a time.
	float poly[MAX_HIST][MAX_OS] = {};
	float hist[HIST] = {};
	int histLen = 0, histPos = 0;
	float down_[2 * MAX_TAPS] = {};
	int downPos = 0;

	Oversampler(Quality q = LOW) { init(q); }
	void init(Quality q) {
		os = q == LOW ? 4 : 8;
		taps = 16 * os + 1;
		std::memset(h, 0, sizeof(h));
		double fc = 0.45 / os;
		double mid = (taps - 1) / 2.0;
		double sum = 0.0;
		const double tau = 2.0 * M_PI;
		for (int i = 0; i < taps; i++) {
			double t = i - mid;
			double sinc = t == 0.0 ? 2.0 * fc : std::sin(tau * fc * t) / (M_PI * t);
			double n = taps - 1;
			double w = 0.42 - 0.5 * std::cos(tau * i / n) + 0.08 * std::cos(2.0 * tau * i / n);
			h[i] = (float) (sinc * w);
			sum += sinc * w;
		}
		// The plugin rounds to f32 first, then divides in f64.
		for (int i = 0; i < taps; i++) h[i] = (float) ((double) h[i] / sum);
		histLen = taps / os + 1;
		std::memset(poly, 0, sizeof(poly));
		for (int j = 0; j < os; j++) {
			// The newest sample sits at high-rate phase OS - 1 (so down() lines up whole).
			int t = j == os - 1 ? 0 : j + 1;
			int q = j == os - 1 ? 0 : 1;
			for (; t < taps; t += os, q++) poly[q][j] = h[t];
		}
		reset();
	}
	void reset() {
		std::memset(hist, 0, sizeof(hist));
		std::memset(down_, 0, sizeof(down_));
		histPos = 0;
		downPos = 0;
	}
	void up(float x, float out[MAX_OS]) {
		int len = histLen;
		histPos = histPos == 0 ? len - 1 : histPos - 1;
		hist[histPos] = x * (float) os;
		hist[histPos + len] = x * (float) os;
		const float* xs = hist + histPos; // xs[q] = x[n - q] * OS
		// Each lane is one phase's sum, term by term in the old order (a phase's missing first tap
		// adds 0 * x to 0, which leaves it 0).
		for (int j = 0; j < MAX_OS; j++) out[j] = 0.f;
		for (int q = 0; q < MAX_HIST; q++) {
			float v = xs[q];
			for (int j = 0; j < MAX_OS; j++) out[j] += poly[q][j] * v;
		}
	}
	void pushDown(const float x[MAX_OS]) {
		for (int i = 0; i < os; i++) {
			downPos = downPos == 0 ? taps - 1 : downPos - 1;
			down_[downPos] = x[i];
			down_[downPos + taps] = x[i];
		}
	}
	float down(const float x[MAX_OS]) {
		pushDown(x);
		const float* d = down_ + downPos;
		float s = -0.f; // Rust's f32 sum starts at -0.0
		for (int i = 0; i < taps; i++) s += h[i] * d[i];
		return s;
	}
	// down() for two channels at once (the same sums, side by side).
	static void down2(Oversampler& a, Oversampler& b, const float xa[MAX_OS], const float xb[MAX_OS], float out[2]) {
		a.pushDown(xa);
		b.pushDown(xb);
		const float* da = a.down_ + a.downPos;
		const float* db = b.down_ + b.downPos;
		float sa = -0.f, sb = -0.f;
		for (int t = 0; t < a.taps; t++) {
			sa += a.h[t] * da[t];
			sb += b.h[t] * db[t];
		}
		out[0] = sa;
		out[1] = sb;
	}
};

// RBJ low-pass, transposed direct form II (the plugin's dsp::Biquad, Lp only).
struct Biquad {
	float c[5] = {1.f, 0.f, 0.f, 0.f, 0.f};
	float z1 = 0.f, z2 = 0.f;
	void setLp(float sr, float f, float q) {
		f = std::max(10.f, std::min(f, sr * 0.45f));
		float w = 2.f * (float) M_PI * f / sr;
		float s = std::sin(w), cs = std::cos(w);
		float alpha = s / (2.f * std::max(q, 0.05f));
		float b0 = (1.f - cs) / 2.f, b1 = 1.f - cs, b2 = (1.f - cs) / 2.f, a0 = 1.f + alpha, a1 = -2.f * cs, a2 = 1.f - alpha;
		c[0] = b0 / a0;
		c[1] = b1 / a0;
		c[2] = b2 / a0;
		c[3] = a1 / a0;
		c[4] = a2 / a0;
	}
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

struct Controls {
	Side up{GERMANIUM, 22e-9f}, down{LED, 22e-9f};
	float drive = 8.f;  // gain into the diodes
	float bias = 0.f;   // volts before the diodes
	float levels[5] = {0.8f, 0.7f, 0.6f, 0.45f, 0.35f};
	float hDrive = 4.f; // gain into the harmonics
	float blend = 0.35f; // 0 all diode .. 1 all harmonics
	float tone = 8200.f;
	float mix = 1.f;
	float output = 1.f;
};

struct Channel {
	Oversampler os;
	Clipper clip;
	float dcX = 0.f, dcY = 0.f;
	Biquad tone;
	float dry[LATENCY] = {};
	int pos = 0;
	void reset() {
		os.reset();
		clip.reset();
		dcX = dcY = 0.f;
		tone.reset();
		std::memset(dry, 0, sizeof(dry));
	}
};

struct Engine {
	float sr = 48000.f;
	Channel ch[2];
	float dcR = 0.f;
	float toneHz = 0.f;
	float norm = 1.f;
	Quality quality = LOW;
	// Auto-gain: scales the fuzzed sound only (1 = as it is), before Mix (OddDiodeAutogain.hpp).
	float trim = 1.f, trimStep = 0.f;
	int trimLeft = 0;

	explicit Engine(float sampleRate = 48000.f) { setSampleRate(sampleRate); }
	void setSampleRate(float s) {
		sr = s;
		dcR = 1.f - 2.f * (float) M_PI * 10.f / s;
		toneHz = 0.f;
		normUp = normDown = -1;
		for (auto& c : ch) {
			c = Channel();
			c.os.init(quality);
		}
	}
	void reset() {
		for (auto& c : ch) c.reset();
	}
	void setQuality(Quality q) {
		if (q != quality) {
			quality = q;
			for (auto& c : ch) c.os.init(q);
		}
	}
	void prepare(const Controls& c) {
		if (std::fabs(c.tone - toneHz) > 1.f) {
			toneHz = c.tone;
			for (auto& k : ch) k.tone.setLp(sr, c.tone, 0.707f);
		}
		if ((int) c.up.kind != normUp || (int) c.down.kind != normDown) {
			normUp = c.up.kind;
			normDown = c.down.kind;
			norm = 1.f / (knee(c.up.kind) + knee(c.down.kind));
		}
	}
	int normUp = -1, normDown = -1; // the pair norm was made for
	// Moves the auto-gain to gain in a straight line over `over` frames (no steps when knobs move).
	void setTrim(float gain, int over) {
		if (over == 0) {
			trim = gain;
			trimLeft = 0;
		} else {
			trimStep = (gain - trim) / (float) over;
			trimLeft = over;
		}
	}
	void process(const float x[2], int n, const Controls& c, float y[2]) {
		if (trimLeft > 0) {
			trim += trimStep;
			trimLeft--;
		}
		int os = ch[0].os.os;
		float dt = 1.f / (sr * (float) os);
		int chans = std::min(n, 2);
		float outs[2][MAX_OS] = {};
		float wets[2] = {0.f, 0.f};
		if (chans == 2) {
			// Both channels' solvers side by side (each exactly as alone).
			Channel& a = ch[0];
			Channel& b = ch[1];
			float hi[2][MAX_OS];
			a.os.up(x[0], hi[0]);
			b.os.up(x[1], hi[1]);
			for (int j = 0; j < os; j++) {
				float s[2] = {hi[0][j], hi[1][j]};
				float vin[2] = {s[0] * c.drive * 0.5f + c.bias, s[1] * c.drive * 0.5f + c.bias};
				float d[2];
				Clipper::process2(a.clip, b.clip, vin, c.up, c.down, dt, d);
				for (int k = 0; k < 2; k++) {
					float dk = d[k] * norm;
					float h = 0.5f * harmonics(s[k] * c.hDrive, c.levels);
					outs[k][j] = dk * (1.f - c.blend) + h * c.blend;
				}
			}
			Oversampler::down2(a.os, b.os, outs[0], outs[1], wets);
		} else {
			Channel& k = ch[0];
			float hi[MAX_OS];
			k.os.up(x[0], hi);
			for (int j = 0; j < os; j++) {
				float s = hi[j];
				float d = k.clip.process(s * c.drive * 0.5f + c.bias, c.up, c.down, dt) * norm;
				float h = 0.5f * harmonics(s * c.hDrive, c.levels);
				outs[0][j] = d * (1.f - c.blend) + h * c.blend;
			}
			wets[0] = k.os.down(outs[0]);
		}
		y[0] = y[1] = 0.f;
		for (int i = 0; i < chans; i++) {
			Channel& k = ch[i];
			float wet = wets[i];
			float b = wet - k.dcX + dcR * k.dcY;
			k.dcX = wet;
			k.dcY = std::fabs(b) < 1e-20f ? 0.f : b;
			wet = k.tone.run(b) * trim;
			float late = k.dry[k.pos];
			k.dry[k.pos] = x[i];
			k.pos = (k.pos + 1) % LATENCY;
			y[i] = (late * (1.f - c.mix) + wet * c.mix) * c.output;
		}
	}
};

} // namespace odddiode
