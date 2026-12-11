#pragma once
// ALIAS's sound as a raw oscillator: a port of the oscillator part of the ALIAS plugin
// (alias/src/engine.rs). A saw's harmonics k·f (k = 1…40, level 1/k^tilt), each folded back
// into 0…rate/2 at a virtual sample rate that moves: x = k·f mod rate, and x > rate/2 becomes
// rate − x. Each harmonic is its own sine with its own phase, so folding never clicks.
// The plugin's envelopes, LFO, voices and filter are left out: in Rack those are patched.
#include <cmath>
#include <cstdint>

namespace alias {

static const int HARMONICS = 40;
// Folds are worked out every BLOCK samples; frequencies glide in lines in between.
static const int BLOCK = 8;
// The lowest virtual rate (below it every harmonic sits under 20 Hz).
static const float MIN_RATE = 40.f;
// Level before the module's 5 V scaling (the plugin's voice gain).
static const float VOICE_GAIN = 0.45f;
static const float PI_F = 3.14159265358979f;

// Fixed: the rate in Hz. Tracked: the rate as a ratio of the note.
static const float RATE_HZ_MIN = 100.f, RATE_HZ_MAX = 20000.f;
static const float RATIO_MIN = 1.05f, RATIO_MAX = 40.f;
inline float rateHz(float knob) { return RATE_HZ_MIN * std::pow(RATE_HZ_MAX / RATE_HZ_MIN, knob); }
inline float ratio(float knob) { return RATIO_MIN * std::pow(RATIO_MAX / RATIO_MIN, knob); }

// Where harmonic frequency hz lands at virtual rate `rate`: folded into 0…rate/2.
inline float fold(float hz, float rate) {
	float x = std::fmod(hz, rate);
	if (x < 0.f) x += rate;
	return x > rate * 0.5f ? rate - x : x;
}

// A sine of p cycles (0…1), within about 0.1 %.
inline float sin01(float p) {
	float t = 2.f * p - 1.f;
	float y = 4.f * t * (1.f - std::fabs(t));
	return -(0.225f * (y * std::fabs(y) - y) + y);
}

struct Oscillator {
	float phases[HARMONICS] = {};
	float folded[HARMONICS] = {};
	float inc[HARMONICS] = {};
	float step[HARMONICS] = {};
	float levelL[HARMONICS] = {}, levelR[HARMONICS] = {};
	float tilt = -1.f, spread = -1.f;
	bool fresh = true;
	int pos = BLOCK;

	void reset() {
		for (int k = 0; k < HARMONICS; k++) phases[k] = folded[k] = inc[k] = step[k] = 0.f;
		fresh = true;
		pos = BLOCK;
	}

	// Harmonic levels (loudness kept about that of a plain saw) and their places in the
	// stereo field: the fundamental in the middle, the rest fanned out by the golden angle.
	void shape(float t, float s) {
		if (std::fabs(t - tilt) < 1e-3f && std::fabs(s - spread) < 1e-3f) return;
		tilt = t;
		spread = s;
		float level[HARMONICS], power = 0.f;
		for (int k = 0; k < HARMONICS; k++) {
			level[k] = 1.f / std::pow((float) (k + 1), t);
			power += level[k] * level[k];
		}
		float norm = VOICE_GAIN / std::sqrt(power);
		for (int k = 0; k < HARMONICS; k++) {
			float p = k == 0 ? 0.f : s * std::sin(k * 2.399963f);
			float a = (p + 1.f) * PI_F / 4.f;
			levelL[k] = level[k] * norm * std::cos(a);
			levelR[k] = level[k] * norm * std::sin(a);
		}
	}

	// True when the next sample starts a new block (time to read the knobs and CVs).
	bool due() const { return pos >= BLOCK; }

	// New targets for the next block: each harmonic glides from where it is to its fold.
	void retarget(float pitch, float rate, float sampleRate) {
		float inv = 1.f / sampleRate;
		for (int k = 0; k < HARMONICS; k++) {
			float to = fold((k + 1) * pitch, rate);
			float from = fresh ? to : folded[k];
			folded[k] = to;
			inc[k] = from * inv;
			step[k] = (to - from) * inv / BLOCK;
		}
		fresh = false;
		pos = 0;
	}

	void sample(float& l, float& r) {
		l = r = 0.f;
		for (int k = 0; k < HARMONICS; k++) {
			inc[k] += step[k];
			float ph = phases[k] + inc[k];
			if (ph >= 1.f) ph -= 1.f;
			phases[k] = ph;
			float x = sin01(ph);
			l += x * levelL[k];
			r += x * levelR[k];
		}
		pos++;
	}
};

} // namespace alias
