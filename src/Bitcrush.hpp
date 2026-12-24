#pragma once
// BITCRUSH's engine, ported line for line from the plugin (its src/crush.rs and
// the Lp part of src/dsp.rs) and checked against it sample for sample.
//
// Codec: an adaptive (IMA-style) ADPCM codec, 4, 3 or 2 bits a sample, run at its own rate and held.
// Bits: plain mid-tread bit depth at a sample-and-hold rate. Rate free, or stepping per 1/16
// through the SYNCED pattern. Then Tone (4-pole low-pass), a 20 Hz DC block, Mix, Output.
// A gate fades the crushed sound out after 60 ms of silent input and clears the codec.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bitcrush {

static const float STEPS[89] = {7., 8., 9., 10., 11., 12., 13., 14., 16., 17., 19., 21., 23., 25., 28., 31., 34., 37., 41., 45., 50., 55., 60., 66., 73.,
	80., 88., 97., 107., 118., 130., 143., 157., 173., 190., 209., 230., 253., 279., 307., 337., 371., 408., 449., 494., 544., 598., 658., 724.,
	796., 876., 963., 1060., 1166., 1282., 1411., 1552., 1707., 1878., 2066., 2272., 2499., 2749., 3024., 3327., 3660., 4026., 4428., 4871., 5358.,
	5894., 6484., 7132., 7845., 8630., 9493., 10442., 11487., 12635., 13899., 15289., 16818., 18500., 20350., 22385., 24623., 27086., 29794., 32767.};

static const float SYNC_PATTERN[8] = {24000., 3000., 12000., 6000., 24000., 2000., 8000., 4000.};
static const float SYNC_REF = 24000.f;
static const float TONE_OPEN = 19900.f;

enum Type { CODEC, BITS };

struct Controls {
	Type kind = CODEC;
	unsigned bits = 4;     // codec 2..4, bits 1..16
	float rate = 16000.f;  // Hz; at or above the sample rate no hold
	bool sync = false;
	float drive = 1.f;
	float tone = 7500.f;
	float mix = 1.f;
	float output = 1.f;
};

struct Codec {
	float pred = 0.f;
	int idx = 0;
	float run(float x, unsigned bits) {
		int l = 1 << (std::max(2u, std::min(4u, bits)) - 1);
		float s = std::max(-1.f, std::min(1.f, x)) * 32767.f;
		float st = STEPS[idx];
		float d = s - pred;
		bool neg = d < 0.f;
		if (neg) d = -d;
		int q = (int) std::min(d * (float) l / (2.f * st), (float) (l - 1));
		float diff = 2.f * st * ((float) q + 0.5f) / (float) l;
		pred = std::max(-32768.f, std::min(32767.f, neg ? pred - diff : pred + diff));
		int a = q < l / 2 ? -1 : 2 * (q - l / 2 + 1);
		idx = std::max(0, std::min(88, idx + a));
		return pred / 32767.f;
	}
	float step() const { return STEPS[idx] / 32767.f; }
	void reset() {
		pred = 0.f;
		idx = 0;
	}
};

inline float bitsQ(float x, unsigned b) {
	float l = (float) (1u << (std::max(1u, std::min(16u, b)) - 1));
	return std::max(-1.f, std::min(1.f, std::round(x * l) / l));
}

// RBJ low-pass, transposed direct form II (the plugin's dsp::Biquad).
struct Biquad {
	float c[5] = {1.f, 0.f, 0.f, 0.f, 0.f};
	float z1 = 0.f, z2 = 0.f;
	void flat() {
		c[0] = 1.f;
		c[1] = c[2] = c[3] = c[4] = 0.f;
		z1 = z2 = 0.f;
	}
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

struct Channel {
	Codec codec;
	float ph = 1.f, held = 0.f;
	Biquad tone[2];
	float dcX = 0.f, dcY = 0.f;
	void reset() {
		codec.reset();
		ph = 1.f;
		held = 0.f;
		tone[0].reset();
		tone[1].reset();
		dcX = dcY = 0.f;
	}
};

// What the screen shows of the last sample.
struct Now {
	float step = 0.f; // codec step size (left), 0 for Bits
	float rate = 0.f;
	float held = 0.f; // crushed sample held (left, before Tone and Mix), input units
};

static const float SILENT = 1e-5f;

struct Engine {
	float sr;
	Channel ch[2];
	float toneHz = 0.f;
	uint32_t quiet = UINT32_MAX / 2;
	float gate = 0.f;
	bool cleared = true;
	Now now;

	explicit Engine(float sampleRate = 48000.f) : sr(sampleRate) {}

	void reset() {
		for (auto& c : ch) c.reset();
		quiet = UINT32_MAX / 2;
		gate = 0.f;
		cleared = true;
	}

	void setTone(float hz) {
		if (std::fabs(hz - toneHz) < 0.5f) return;
		toneHz = hz;
		for (auto& c : ch) {
			if (hz >= TONE_OPEN) {
				c.tone[0].flat();
				c.tone[1].flat();
			}
			else {
				c.tone[0].setLp(sr, hz, 0.5411961f);
				c.tone[1].setLp(sr, hz, 1.306563f);
			}
		}
	}

	static float rateFor(const Controls& c, size_t step) { return c.sync ? SYNC_PATTERN[step % 8] * c.rate / SYNC_REF : c.rate; }

	void process(const float x[2], int n, const Controls& c, size_t step, float y[2]) {
		setTone(c.tone);
		float rate = rateFor(c, step);
		now.rate = std::min(rate, sr);
		float adv = rate / sr;

		float lvl = std::max(std::fabs(x[0]), n > 1 ? std::fabs(x[1]) : 0.f);
		if (lvl > SILENT) quiet = 0;
		else if (quiet < UINT32_MAX) quiet++;
		bool open = quiet < (uint32_t) (0.06f * sr);
		float target = open ? 1.f : 0.f;
		gate += (target - gate) * (1.f - std::exp(-1.f / (0.01f * sr)));
		if (!open && gate < 1e-4f) {
			gate = 0.f;
			if (!cleared) {
				for (auto& k : ch) k.reset();
				cleared = true;
			}
		}
		else cleared = false;

		y[0] = y[1] = 0.f;
		for (int i = 0; i < std::min(n, 2); i++) {
			Channel& k = ch[i];
			float v = x[i] * c.drive;
			if (adv >= 1.f) {
				k.ph = 1.f;
				k.held = c.kind == CODEC ? k.codec.run(v, c.bits) : bitsQ(v, c.bits);
			}
			else {
				k.ph += adv;
				if (k.ph >= 1.f) {
					k.ph -= std::floor(k.ph);
					k.held = c.kind == CODEC ? k.codec.run(v, c.bits) : bitsQ(v, c.bits);
				}
			}
			float w = k.held / c.drive;
			w = k.tone[0].run(w);
			w = k.tone[1].run(w);
			float r = 1.f - 2.f * (float) M_PI * 20.f / sr;
			float d = w - k.dcX + r * k.dcY;
			k.dcX = w;
			k.dcY = d;
			float wet = d * gate;
			y[i] = ((1.f - c.mix) * x[i] + c.mix * wet) * c.output;
			if (!std::isfinite(y[i])) {
				k.reset();
				y[i] = 0.f;
			}
		}
		if (n < 2) y[1] = y[0];
		now.held = ch[0].held / c.drive * gate;
		now.step = c.kind == CODEC ? ch[0].codec.step() / c.drive : 0.f;
	}
};

} // namespace bitcrush
