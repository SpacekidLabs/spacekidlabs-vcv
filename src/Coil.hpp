#pragma once
// COIL's sound as a raw oscillator: a port of the oscillator part of the COIL plugin
// (coil/src/engine.rs). Harmonic n = 1, 2, 3… has the level n^-σ and its phase turned by
// −τ·log n: the Dirichlet series term n^-s with s = σ + iτ, used as a waveform.
//  - TWIST is τ. A held twist barely changes the sound; while τ MOVES, harmonic n is pushed
//    off its place by −dτ/dt · log n / 2π Hz, so the harmonics chirp apart and snap back.
//  - SPIN is a steady twist speed: harmonic n sits Spin · log n Hz off its place.
//  - BRIGHT sets σ (up = the high harmonics stay loud).
//  - STRETCH puts harmonic n at f · n^(1 + 0.08 · stretch); RIPPLE is a comb over log n.
//  - SERIES: all harmonics, every third gone, or the Möbius ones (square-free, signed).
// The plugin's envelopes, LFO, velocity, voices and filter are left out: in Rack those are
// patched into the CV inputs.
#include <cmath>
#include <cstdint>
#include <simd/Vector.hpp>
#include <simd/functions.hpp>

namespace coil {

namespace simd = rack::simd;
using rack::simd::float_4;

static const int HARMONICS = 128;
// Samples between control updates; the twist and levels are ramped across each.
static const int STEP = 16;
// Harmonics fade out between these shares of the sample rate (none reach Nyquist).
static const float FADE_LO = 0.38f;
static const float FADE_HI = 0.45f;
// Control steps between bringing the phasors back in line with the phases (~10 ms at 48 kHz).
static const int SYNC = 32;
static const float TAU_F = 6.28318530717959f;
// The editor draws this many harmonics.
static const int SHOWN = 12;

enum Series { ALL = 0, NO_THIRDS = 1, MOBIUS = 2 };

// μ(n): 0 if a square divides n, else −1 or 1 for an odd or even count of prime factors.
inline int mobius(int n) {
	int m = n, p = 2, k = 0;
	while (p * p <= m) {
		if (m % p == 0) {
			m /= p;
			if (m % p == 0) return 0;
			k++;
		}
		p++;
	}
	if (m > 1) k++;
	return k % 2 == 1 ? -1 : 1;
}

// Harmonic n's sign in a series (0 = not there).
inline float seriesSign(int series, int n) {
	switch (series) {
		case NO_THIRDS: return n % 3 == 0 ? 0.f : 1.f;
		case MOBIUS: return (float) mobius(n);
		default: return 1.f;
	}
}

// Stretch −1…1 → the exponent harmonic n's place is n to: 0.92 (squeezed) … 1.08 (stretched).
inline float stretchExponent(float stretch) {
	return 1.f + 0.08f * std::fmax(-1.f, std::fmin(1.f, stretch));
}

// The plugin's Bright (0…1) → σ.
inline float sigmaOf(float bright) {
	return std::fmax(0.3f, std::fmin(4.f, 2.8f - 2.3f * bright));
}

// Tables shared by every oscillator: log n and each harmonic's sign per series.
struct Tables {
	float ln[HARMONICS];
	float sign[3][HARMONICS];
	Tables() {
		for (int k = 0; k < HARMONICS; k++) {
			ln[k] = std::log((float) (k + 1));
			for (int s = 0; s < 3; s++) sign[s][k] = seriesSign(s, k + 1);
		}
	}
};
inline const Tables& tables() {
	static const Tables t;
	return t;
}

// Harmonic n's place left or right (the fundamental in the middle), as far out as Spread says;
// equal power.
struct Pans {
	float l[HARMONICS], r[HARMONICS];
	float spread = -1.f;
	void set(float s) {
		if (std::fabs(s - spread) < 1e-4f) return;
		spread = s;
		for (int n = 0; n < HARMONICS; n++) {
			float side = n == 0 ? 0.f : std::sin((n + 1.f) * 2.39f + 0.7f);
			float a = 0.78539816f * (1.f + side * std::fmax(0.f, std::fmin(1.f, s)));
			l[n] = std::cos(a) * 1.41421356f;
			r[n] = std::sin(a) * 1.41421356f;
		}
	}
};

// What one control step needs.
struct Controls {
	float hz = 261.63f;
	float tau = 0.f;
	float sigma = 1.f;
	float spin = 0.f;
	float stretch = 0.f;
	float ripple = 0.f;
	float rippleDensity = 9.f;
	// The ripple's sweep position, cycles (shared by every channel).
	float ripplePhase = 0.f;
	int series = ALL;
};

// sin and cos of 2π·t for four harmonics (t in cycles, any size), to ~2e-7: a polynomial for
// the half angle, then doubled (the plugin's `rotation`).
inline void turns(float_4 t, float_4& s, float_4& c) {
	float_4 x = 3.14159265358979f * (t - simd::round(t));
	float_4 x2 = x * x;
	float_4 hs = x * (1.f + x2 * (-1.f / 6.f + x2 * (1.f / 120.f + x2 * (-1.f / 5040.f + x2 * (1.f / 362880.f - x2 * (1.f / 39916800.f))))));
	float_4 hc = 1.f + x2 * (-0.5f + x2 * (1.f / 24.f + x2 * (-1.f / 720.f + x2 * (1.f / 40320.f + x2 * (-1.f / 3628800.f + x2 * (1.f / 479001600.f))))));
	s = 2.f * hs * hc;
	c = 1.f - 2.f * hs * hs;
}

// Each harmonic is a rotating phasor, four side by side; a whole control step is rendered at
// once. Levels and places are kept from step to step and worked out again only when a control
// they hang on has moved.
struct Oscillator {
	// Running phase of each harmonic in cycles, its level now, and its change per sample
	// over this step.
	float q[HARMONICS] = {};
	float gain[HARMONICS] = {};
	float inc[HARMONICS] = {};
	float dgain[HARMONICS] = {};
	// The phasors: sin and cos of each phase, brought back in line with q every SYNC steps.
	float ps[HARMONICS] = {}, pc[HARMONICS] = {};
	int sync = 0;
	int count = 0, rampTo = 0, oldCount = 0;
	float tau = 0.f, sigma = 1.f, exponent = 1.f;
	bool fresh = true;
	int pos = STEP;
	float outL[STEP] = {}, outR[STEP] = {};

	// Kept between steps: n^e, n^-σ, and the series + ripple levels with their loudness.
	float place[HARMONICS], fall[HARMONICS], level[HARMONICS];
	float norm = 1.f;
	float placeE = -1.f, fallSigma = -1.f;
	// The ripple's comb at rest (cos and sin of density · log n): the sweep only turns it.
	float combC[HARMONICS], combS[HARMONICS];
	float combDensity = -1.f;
	int audible = HARMONICS;
	struct LevelKey {
		float sigma, ripple, density, phase;
		int series, n;
		bool operator==(const LevelKey& o) const {
			return sigma == o.sigma && ripple == o.ripple && density == o.density && phase == o.phase && series == o.series && n == o.n;
		}
	} levelKey = {-1.f, 0.f, 0.f, 0.f, 0, 0};

	void reset() {
		for (int k = 0; k < HARMONICS; k++) q[k] = gain[k] = inc[k] = dgain[k] = ps[k] = pc[k] = 0.f;
		count = rampTo = oldCount = 0;
		sync = 0;
		fresh = true;
		pos = STEP;
	}

	bool due() const { return pos >= STEP; }

	// Back from a rest (nothing was rendered): turn the phases to where the twist is now, so
	// the way there isn't heard as a chirp.
	void jump(float to) {
		if (!fresh) {
			const Tables& t = tables();
			float d = (to - tau) / TAU_F;
			for (int k = 0; k < HARMONICS; k++) {
				float qq = q[k] - d * t.ln[k];
				q[k] = qq - std::floor(qq);
			}
			tau = to;
		}
		sync = 0;
	}

	void advance(int samples) {
		for (int k = 0; k < HARMONICS; k += 4) {
			float_4 qq = float_4::load(q + k) + float_4::load(inc + k) * (float) samples;
			(qq - simd::floor(qq)).store(q + k);
		}
	}

	// A resting voice's phases move on without sound (the screen keeps turning).
	void coast(int samples) {
		advance(samples);
		sync = 0;
	}

	// The control step (engine.rs render_step): levels and speeds for the next STEP samples.
	void control(const Controls& c, float sr) {
		const Tables& t = tables();
		// Harmonics that went over the top last step are silent now.
		for (int k = count; k < rampTo; k++) gain[k] = 0.f;
		float e = stretchExponent(c.stretch);
		float hz = std::fmax(c.hz, 1.f);
		float top = FADE_HI * sr;
		int n = (int) std::pow(top / hz, 1.f / e);
		n = n < 1 ? 1 : (n > HARMONICS ? HARMONICS : n);
		if (e != placeE) {
			for (int k = 0; k < HARMONICS; k += 4) simd::exp(e * float_4::load(t.ln + k)).store(place + k);
			placeE = e;
		}
		if (c.sigma != fallSigma) {
			for (int k = 0; k < HARMONICS; k += 4) simd::exp(-c.sigma * float_4::load(t.ln + k)).store(fall + k);
			// n^-σ only falls with n: harmonics under -100 dB (dark settings) are left out.
			audible = (int) std::fmin((float) HARMONICS, std::exp(std::fmin(11.5f / c.sigma, 10.f)));
			fallSigma = c.sigma;
		}
		if (n > audible) n = audible < 1 ? 1 : audible;
		// Levels: sign(n) · n^-σ · ripple(n), scaled so the sum of squares is 1 (the same
		// loudness in any series, at any ripple).
		int series = c.series < 0 || c.series > 2 ? 0 : c.series;
		LevelKey key = {c.sigma, c.ripple, c.rippleDensity, c.ripple > 0.f ? c.ripplePhase : 0.f, series, n};
		if (!(key == levelKey)) {
			const float* sign = t.sign[series];
			if (c.ripple > 0.f && c.rippleDensity != combDensity) {
				for (int k = 0; k < HARMONICS; k++) {
					combC[k] = std::cos(c.rippleDensity * t.ln[k]);
					combS[k] = std::sin(c.rippleDensity * t.ln[k]);
				}
				combDensity = c.rippleDensity;
			}
			float turnC = std::cos(TAU_F * c.ripplePhase), turnS = std::sin(TAU_F * c.ripplePhase);
			for (int k = 0; k < n; k += 4) {
				float_4 g = float_4::load(sign + k) * float_4::load(fall + k);
				if (c.ripple > 0.f) {
					float_4 cc = 0.5f + 0.5f * (float_4::load(combC + k) * turnC + float_4::load(combS + k) * turnS);
					g *= 1.f - c.ripple + c.ripple * cc * cc;
				}
				g.store(level + k);
			}
			float sum = 0.f;
			for (int k = 0; k < n; k++) sum += level[k] * level[k];
			norm = 1.f / std::fmax(std::sqrt(sum), 1e-9f);
			levelKey = key;
		}
		float tau0 = fresh ? c.tau : tau;
		float dtau = c.tau - tau0;
		float target[HARMONICS];
		float perSample = 1.f / sr, turn = dtau / (TAU_F * STEP), slope = 1.f / ((FADE_HI - FADE_LO) * sr);
		// Every harmonic's phase keeps running, heard or not, so one that comes back (the pitch
		// falls, Bright opens) is where it belongs in the wave.
		for (int k = 0; k < HARMONICS; k += 4) {
			float_4 ln = float_4::load(t.ln + k);
			float_4 f = float_4::load(place + k) * hz + c.spin * ln;
			// Cycles per sample: the harmonic's own, plus the twist's change spread over the step.
			(f * perSample - turn * ln).store(inc + k);
			if (k >= n) continue;
			float_4 fade = simd::clamp((top - simd::fabs(f)) * slope, 0.f, 1.f);
			(float_4::load(level + k) * norm * fade).store(target + k);
		}
		if (fresh) {
			for (int k = 0; k < HARMONICS; k++) {
				float p = -c.tau * t.ln[k] / TAU_F;
				q[k] = p - std::floor(p);
				if (k < n) gain[k] = target[k];
			}
			sync = 0;
			fresh = false;
		}
		oldCount = count;
		rampTo = n > count ? n : count;
		for (int k = 0; k < rampTo; k++) {
			float to = k < n ? target[k] : 0.f;
			dgain[k] = (to - gain[k]) / STEP;
		}
		count = n;
		tau = c.tau;
		sigma = c.sigma;
		exponent = e;
	}

	// The step's STEP stereo samples, about ±1 RMS-ish before the module's scaling.
	void render(const Pans& p) {
		pos = 0;
		int lanes = (rampTo + 7) & ~7;
		// Silent lanes up to a whole group of 8.
		for (int k = rampTo; k < lanes; k++) gain[k] = dgain[k] = 0.f;
		bool resync = sync <= 0;
		sync = resync ? SYNC : sync - 1;
		// In line with q now; harmonics that just came in start from their phase too.
		for (int k = resync ? 0 : (oldCount & ~3); k < rampTo; k += 4) {
			float_4 s, c;
			turns(float_4::load(q + k), s, c);
			s.store(ps + k);
			c.store(pc + k);
		}
		float_4 accL[STEP], accR[STEP];
		for (int i = 0; i < STEP; i++) accL[i] = accR[i] = 0.f;
		// Eight harmonics at a time stay in registers for the whole step.
		for (int k = 0; k < lanes; k += 8) {
			float_4 s0 = float_4::load(ps + k), s1 = float_4::load(ps + k + 4);
			float_4 c0 = float_4::load(pc + k), c1 = float_4::load(pc + k + 4);
			float_4 g0 = float_4::load(gain + k), g1 = float_4::load(gain + k + 4);
			const float_4 d0 = float_4::load(dgain + k), d1 = float_4::load(dgain + k + 4);
			const float_4 l0 = float_4::load(p.l + k), l1 = float_4::load(p.l + k + 4);
			const float_4 r0 = float_4::load(p.r + k), r1 = float_4::load(p.r + k + 4);
			const float_4 i0 = float_4::load(inc + k), i1 = float_4::load(inc + k + 4);
			float_4 rs0, rc0, rs1, rc1;
			turns(i0, rs0, rc0);
			turns(i1, rs1, rc1);
			for (int i = 0; i < STEP; i++) {
				float_4 n0 = s0 * rc0 + c0 * rs0, n1 = s1 * rc1 + c1 * rs1;
				c0 = c0 * rc0 - s0 * rs0;
				c1 = c1 * rc1 - s1 * rs1;
				s0 = n0;
				s1 = n1;
				g0 += d0;
				g1 += d1;
				float_4 o0 = s0 * g0, o1 = s1 * g1;
				accL[i] += o0 * l0 + o1 * l1;
				accR[i] += o0 * r0 + o1 * r1;
			}
			s0.store(ps + k);
			s1.store(ps + k + 4);
			c0.store(pc + k);
			c1.store(pc + k + 4);
			g0.store(gain + k);
			g1.store(gain + k + 4);
		}
		advance(STEP);
		for (int i = 0; i < STEP; i++) {
			outL[i] = accL[i][0] + accL[i][1] + accL[i][2] + accL[i][3];
			outR[i] = accR[i][0] + accR[i][1] + accR[i][2] + accR[i][3];
		}
	}

	void sample(float& l, float& r) {
		l = outL[pos];
		r = outR[pos];
		pos++;
	}
};

} // namespace coil
