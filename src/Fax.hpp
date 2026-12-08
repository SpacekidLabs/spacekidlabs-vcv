// FAX: sends the sound down a fax or phone line as a 1-bit picture and plays back what
// prints. C++ port of fax/src/fax.rs and engine.rs (FAX 0.0.2). Keep the two in step.
//
// Scanner: each line of the page is lineLen samples; each dot is the level of one sample
// (or a few, at lower Resolution) as grey, then 1 bit, with error-carrying dither.
// Wire: the bits are sent as two tones (+-400 Hz), K samples per dot on a virtual 8 kHz
// line, with noise, crackle and dropouts, and heard back with an FM discriminator; the
// receiver's clock can drift (skew). Printer: the paper feed can slip. The printed line is
// read back by averaging the dots round each one, and played.
//
// Allocates only in init().
#pragma once
#include <vector>
#include <cmath>
#include <cstdint>
#include <algorithm>

namespace fax {

static const int MAX_DOTS = 512;
static const int K = 4;
static const float LINE_RATE = 8000.f;
static const float DEV = 400.f;
static const int FEED_LINES = 24;
static const int TAIL = 8;
static const float FLOOR = 0.001f;
static const float TAU = 6.28318530717958647692f;

inline int dotsFor(float r, int lineLen, float rate) {
	float least = std::max(std::ceil(lineLen * 2400.f / rate), 4.f);
	float most = (float) lineLen;
	r = std::min(std::max(r, 0.f), 1.f);
	int d = (int) std::round(least * std::pow(most / least, r));
	return std::min(std::max(d, (int) least), lineLen);
}

struct Rng {
	uint32_t s = 1;
	void seed(uint32_t v) { s = std::max(v, 1u); }
	float uniform() {
		uint32_t x = s;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		s = x;
		return (float) x / 4294967295.f;
	}
	float gauss() { return (uniform() + uniform() + uniform() + uniform() - 2.f) * 1.732f; }
};

struct Settings {
	// 0..1 each
	float dither = 0.f, resolution = 1.f, noise = 0.f, dropouts = 0.f, skew = 0.f, feed = 0.f;
};

struct Line {
	int dots = MAX_DOTS;
	bool ink[MAX_DOTS] = {};
};

struct Wire {
	Rng rng;
	float phase = 0.f;
	float prevRe = 1.f, prevIm = 0.f;
	int dropLeft = 0;
	float skewAt = 0.f;
	Line feed[FEED_LINES];
	int feedPos = 0;
	float feedT = 0.f, feedTarget = 0.f, feedLag = 0.f;
	float heard[MAX_DOTS];

	void init(uint32_t seed) {
		rng.seed(seed);
		phase = 0.f;
		prevRe = 1.f;
		prevIm = 0.f;
		feedPos = 0;
		feedT = feedTarget = 0.f;
		reset();
	}

	void reset() {
		dropLeft = 0;
		skewAt = 0.f;
		for (auto& l : feed) l = Line();
		feedLag = 0.f;
	}

	void send(const Line& line, const Settings& s, Line& out) {
		int dots = line.dots;
		float noise = s.noise * s.noise * 1.6f;
		float crackle = s.noise * 0.004f;
		float dropRate = std::pow(s.dropouts, 1.5f) * 0.3f;
		float step = TAU * DEV / LINE_RATE;
		int samples = dots * K;
		if (dropLeft == 0 && rng.uniform() < dropRate) {
			dropLeft = (int) ((0.1f + 1.4f * rng.uniform()) * samples);
			skewAt += rng.uniform() * dots * s.skew * 0.5f;
		}
		for (int j = 0; j < dots; j++) {
			float dir = line.ink[j] ? 1.f : -1.f;
			float sum = 0.f;
			for (int k = 0; k < K; k++) {
				phase = std::fmod(phase + dir * step, TAU);
				float gain = 1.f;
				if (dropLeft > 0) {
					dropLeft--;
					gain = 0.f;
				}
				float re = gain * std::cos(phase), im = gain * std::sin(phase);
				if (noise > 0.f) {
					re += noise * rng.gauss();
					im += noise * rng.gauss();
				}
				if (crackle > 0.f && rng.uniform() < crackle) {
					float a = 3.f + 6.f * rng.uniform();
					float t = TAU * rng.uniform();
					re += a * std::cos(t);
					im += a * std::sin(t);
				}
				sum += im * prevRe - re * prevIm;
				prevRe = re;
				prevIm = im;
			}
			heard[j] = sum;
		}
		skewAt = std::fmod(skewAt + s.skew * s.skew * dots * 0.015f, (float) dots);
		int shift = (int) skewAt;
		out.dots = dots;
		for (int j = 0; j < dots; j++) out.ink[j] = heard[(j + shift) % dots] > 0.f;
	}

	const Line& print(const Line& received, float feedAmt) {
		feedPos = (feedPos + 1) % FEED_LINES;
		feed[feedPos] = received;
		if (feedAmt <= 0.f) {
			feedLag = 0.f;
			return feed[feedPos];
		}
		feedT += 1.f;
		if (feedT >= 3.f + 6.f * rng.uniform()) {
			feedT = 0.f;
			feedTarget = rng.uniform() * feedAmt * (FEED_LINES - 2);
		}
		float speed = 0.25f + 0.75f * rng.uniform();
		feedLag += (feedTarget - feedLag) * speed;
		int lag = std::min((int) std::round(feedLag), FEED_LINES - 1);
		return feed[(feedPos + FEED_LINES - lag) % FEED_LINES];
	}
};

struct Machine {
	int lineLen = 256;
	float rate = 48000.f;
	Wire wire;
	std::vector<float> input, output;
	int pos = 0;
	float peak = FLOOR, fall = 0.f;
	float peaks[MAX_DOTS];
	float err = 0.f;
	float tail[TAIL] = {};
	Line printed, scan, got;
	uint64_t lines = 0;

	void init(float r, int len, uint32_t seed) {
		rate = r;
		lineLen = std::min(len, MAX_DOTS);
		wire.init(seed);
		input.assign(lineLen, 0.f);
		output.assign(lineLen, 0.f);
		fall = std::exp(-1.f / (0.05f * rate));
		for (float& p : peaks) p = FLOOR;
		printed = Line();
		lines = 0;
		reset();
	}

	void reset() {
		wire.reset();
		std::fill(input.begin(), input.end(), 0.f);
		std::fill(output.begin(), output.end(), 0.f);
		pos = 0;
		peak = FLOOR;
		err = 0.f;
		std::fill(tail, tail + TAIL, 0.f);
	}

	float process(float x, const Settings& s) {
		float y = output[pos];
		input[pos] = x;
		if (++pos == lineLen) {
			pos = 0;
			runLine(s);
		}
		return y;
	}

private:
	float bit(int j, const Line& p) const {
		if (j >= 0) return p.ink[j] ? 1.f : -1.f;
		return tail[std::max(TAIL + j, 0)];
	}

	void runLine(const Settings& s) {
		int n = lineLen;
		int dots = dotsFor(s.resolution, n, rate);
		float per = (float) n / dots;
		scan.dots = dots;
		for (int j = 0; j < dots; j++) {
			int a = (int) (j * per);
			int b = std::min(std::max((int) ((j + 1) * per), a + 1), n);
			float v = 0.f;
			for (int i = a; i < b; i++) v += input[i];
			v /= (b - a);
			peak = std::max(std::max(peak * std::pow(fall, (float) (b - a)), std::fabs(v)), FLOOR);
			peaks[j] = peak;
			float grey = std::min(std::max(v / peak * 0.5f + 0.5f, 0.f), 1.f);
			float q = grey + s.dither * err;
			bool ink = q > 0.5f;
			err = q - (ink ? 1.f : 0.f);
			scan.ink[j] = ink;
		}
		wire.send(scan, s, got);
		printed = wire.print(got, s.feed);
		lines++;
		int width = 1 + (int) std::round(s.dither * 5.f);
		int pd = std::min(printed.dots, dots);
		float level[MAX_DOTS];
		for (int j = 0; j < pd; j++) {
			float sum = 0.f;
			for (int w = 0; w < width; w++) sum += bit(j - w, printed);
			// Silence in, silence out: a dot scanned at the floor contrast (no sound) prints
			// nothing, so line noise can't turn silence into hiss. (Not in the plugin yet.)
			level[j] = peaks[j] <= FLOOR * 1.0001f ? 0.f : sum / width * peaks[j];
		}
		for (int i = 0; i < n; i++) {
			int j = std::min((int) (i / per), pd - 1);
			output[i] = level[j];
		}
		float newTail[TAIL];
		for (int t = 0; t < TAIL; t++) newTail[t] = bit(pd - TAIL + t, printed);
		std::copy(newTail, newTail + TAIL, tail);
	}
};

// ---------------------------------------------------------------- engine.rs

static const int FAX_LINE = 256;
static const int PHONE_LINE = 64;
static const float PHONE_RATE = 8000.f;

struct Biquad {
	float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
	float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
	void set(bool lowPass, float f, float rate) {
		float w = TAU * std::min(f, rate * 0.45f) / rate;
		float c = std::cos(w), sn = std::sin(w);
		float alpha = sn / (2.f * 0.70710678f);
		float B0, B1, B2;
		if (lowPass) {
			B0 = (1 - c) / 2; B1 = 1 - c; B2 = (1 - c) / 2;
		}
		else {
			B0 = (1 + c) / 2; B1 = -(1 + c); B2 = (1 + c) / 2;
		}
		float a0 = 1 + alpha;
		b0 = B0 / a0; b1 = B1 / a0; b2 = B2 / a0; a1 = -2 * c / a0; a2 = (1 - alpha) / a0;
		reset();
	}
	float run(float x) {
		float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
		x2 = x1; x1 = x; y2 = y1; y1 = y;
		return y;
	}
	void reset() { x1 = x2 = y1 = y2 = 0; }
};

struct Band {
	Biquad f[3];
	void set(float rate) {
		f[0].set(true, 3400, rate);
		f[1].set(true, 3400, rate);
		f[2].set(false, 300, rate);
	}
	float run(float x) {
		for (auto& b : f) x = b.run(x);
		return x;
	}
	void reset() { for (auto& b : f) b.reset(); }
};

struct Delay {
	std::vector<float> buf;
	int pos = 0;
	void init(int n) {
		buf.assign(std::max(n, 0), 0.f);
		pos = 0;
	}
	float run(float x) {
		if (buf.empty()) return x;
		float y = buf[pos];
		buf[pos] = x;
		pos = (pos + 1) % (int) buf.size();
		return y;
	}
	void reset() { std::fill(buf.begin(), buf.end(), 0.f); }
};

struct Controls {
	Settings fax;
	bool phone = false;
	float mix = 1.f;
	float output = 1.f;
};

inline float softCeiling(float x) {
	float a = std::fabs(x);
	if (a < 0.9f) return x;
	return (x < 0 ? -1.f : 1.f) * (0.9f + 0.1f * std::tanh((a - 0.9f) / 0.1f));
}

struct Channel {
	Machine faxM, phoneM;
	Band bandIn, bandOut;
	float tick = 0.f, up0 = 0.f, up1 = 0.f;
	Delay faxDelay, phoneDelay, dry;
	float dc0 = 0.f, dc1 = 0.f;
	float sent = 0.f, got = 0.f, gain = 1.f;
};

// One poly voice: two channels (L, R), both lines always running.
struct Engine {
	Channel ch[2];
	int latency = 0;
	float blend = 0.f, blendStep = 0.f, agcCoef = 0.f, step8 = 0.f;

	void init(float rate, uint32_t salt = 0) {
		float ratio = rate / PHONE_RATE;
		int phoneLatency = (int) std::round((PHONE_LINE + 1) * ratio);
		latency = std::max(phoneLatency, FAX_LINE);
		const uint32_t seeds[2] = {0x2545f491u ^ salt, 0x9e3779b9u ^ salt};
		for (int i = 0; i < 2; i++) {
			Channel& c = ch[i];
			c.faxM.init(rate, FAX_LINE, seeds[i]);
			c.phoneM.init(PHONE_RATE, PHONE_LINE, seeds[i] * 31u);
			c.bandIn.set(rate);
			c.bandOut.set(rate);
			c.faxDelay.init(latency - FAX_LINE);
			c.phoneDelay.init(latency - phoneLatency);
			c.dry.init(latency);
		}
		blendStep = 1.f / (0.02f * rate);
		agcCoef = std::exp(-1.f / (0.3f * rate));
		step8 = PHONE_RATE / rate;
		reset();
	}

	void reset() {
		for (auto& c : ch) {
			c.faxM.reset();
			c.phoneM.reset();
			c.bandIn.reset();
			c.bandOut.reset();
			c.tick = c.up0 = c.up1 = 0.f;
			c.faxDelay.reset();
			c.phoneDelay.reset();
			c.dry.reset();
			c.dc0 = c.dc1 = 0.f;
			c.sent = c.got = 0.f;
			c.gain = 1.f;
		}
	}

	// The machine the switch points at (for the paper on screen).
	const Machine& machine(int i) const { return blend >= 0.5f ? ch[i].phoneM : ch[i].faxM; }

	void process(const float x[2], int n, const Controls& c, float y[2]) {
		float target = c.phone ? 1.f : 0.f;
		blend = blend < target ? std::min(blend + blendStep, target) : std::max(blend - blendStep, target);
		for (int i = 0; i < n; i++) {
			Channel& h = ch[i];
			float xi = x[i];
			float f = h.faxDelay.run(h.faxM.process(xi, c.fax));
			float banded = h.bandIn.run(xi);
			h.tick += step8;
			if (h.tick >= 1.f) {
				h.tick -= 1.f;
				float v = h.phoneM.process(banded, c.fax);
				h.up0 = h.up1;
				h.up1 = v;
			}
			float upv = h.up0 + (h.up1 - h.up0) * h.tick;
			float p = h.phoneDelay.run(h.bandOut.run(upv));
			float wet = f * (1.f - blend) + p * blend;
			float w = wet - h.dc0 + 0.995f * h.dc1;
			h.dc0 = wet;
			h.dc1 = w;
			float d = h.dry.run(xi);
			h.sent = h.sent * agcCoef + d * d * (1.f - agcCoef);
			h.got = h.got * agcCoef + w * w * (1.f - agcCoef);
			float want = h.got > 1e-10f ? std::min(std::max(std::sqrt(h.sent / h.got), 0.25f), 4.f) : h.gain;
			h.gain += (want - h.gain) * 0.0005f;
			y[i] = (d * (1.f - c.mix) + softCeiling(w * h.gain) * c.mix) * c.output;
		}
	}
};

struct Preset {
	const char* name;
	bool phone;
	float dither, resolution, noise, dropouts, skew, feed;  // percent
};

static const Preset FACTORY[] = {
	{"Office", false, 80, 100, 6, 0, 0, 0},
	{"Fine mode", false, 100, 100, 0, 0, 0, 0},
	{"Hard copy", false, 0, 100, 0, 0, 0, 0},
	{"Thermal grain", false, 45, 85, 12, 0, 0, 0},
	{"Standard mode", false, 70, 55, 5, 0, 0, 0},
	{"Twelve dots", false, 20, 0, 4, 0, 0, 0},
	{"Slanted page", false, 80, 95, 8, 0, 55, 0},
	{"Paper jam", false, 70, 90, 10, 10, 0, 70},
	{"Lost sync", false, 60, 80, 30, 70, 60, 15},
	{"Collect call", true, 100, 100, 4, 0, 0, 0},
	{"Hold music", true, 0, 90, 6, 0, 0, 0},
	{"Long distance", true, 75, 80, 40, 12, 0, 0},
	{"Storm on the line", true, 60, 70, 80, 45, 15, 20},
	{"Crossed wires", true, 60, 85, 15, 8, 45, 15},
};
static const int FACTORY_COUNT = sizeof(FACTORY) / sizeof(FACTORY[0]);

} // namespace fax
