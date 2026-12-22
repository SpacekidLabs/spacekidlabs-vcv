#pragma once
// PV SYNTH for VCV Rack: the sound side. A port of PV Synth's phase vocoder (SpacekidLabs/pv-synth,
// src/analysis.rs, src/engine.rs, src/stft.rs, src/loader.rs) to C++, with one voice per Rack
// channel instead of a pool of MIDI notes. Left out: gesture paths, drone mode, mono/glide,
// MTS-ESP, velocity, pitch detection (B moves by a set number of semitones instead).
//
// Analysis (offline, allocates): STFT at 75 % overlap, magnitudes, horizontal and vertical phase
// gradients, a "true envelope" per frame and spectral-flux onsets.
// Engine (audio thread, never allocates): per voice a fractional playhead, phase accumulation,
// onset re-alignment, noise / smear phase randomising, peak-locked pitch shifting, formant
// correction, morph towards sample B, unison copies and overlap-add.
#include <rack.hpp>
#include <pffft.h>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace pvs {

static const int OVERLAP = 4;
static const int MAX_FFT = 4096;
static const int MAX_BINS = MAX_FFT / 2 + 1;
static const int ENV_POINTS = 257;
static const int MAX_UNISON = 4;
static const int MAX_VOICES = 16;
static const float MAX_SECONDS = 180.f;
static const float PI_F = 3.14159265358979f;
static const float TAU_F = 6.28318530717959f;
static const float LN10 = 2.30258509299405f;
static const float FADE_SECONDS = 0.005f;
static const float FORMANT_MAX_BOOST_DB = 30.f;
static const float MORPH_SHAPE_DB = 12.f;
static const double UNISON_OFFSET_FRAMES = 0.3;

enum LoopMode { LOOP, PING_PONG, ONE_SHOT };

template <class T>
inline T clampT(T x, T lo, T hi) { return std::max(lo, std::min(hi, x)); }

inline int hopSize(int n) { return n / OVERLAP; }
inline int numBins(int n) { return n / 2 + 1; }

// Wraps any angle into (-pi, pi].
inline float princarg(float phase) {
	float w = phase - TAU_F * std::floor((phase + PI_F) / TAU_F);
	return w <= -PI_F ? w + TAU_F : w;
}

inline std::vector<float> hann(int n) {
	std::vector<float> w(n);
	for (int i = 0; i < n; i++) w[i] = 0.5f - 0.5f * std::cos(TAU_F * i / n);
	return w;
}

// A float buffer pffft can use (16-byte aligned).
struct Aligned {
	float* p = nullptr;
	int n = 0;
	explicit Aligned(int size) : n(size) {
		p = (float*) pffft_aligned_malloc(sizeof(float) * size);
		std::memset(p, 0, sizeof(float) * size);
	}
	~Aligned() { pffft_aligned_free(p); }
	Aligned(const Aligned&) = delete;
	Aligned& operator=(const Aligned&) = delete;
	float& operator[](int i) { return p[i]; }
};

// Real FFT of one size with realfft's conventions: forward gives n/2+1 bins (re, im), inverse is
// unnormalised (n times too loud) and ignores the imaginary parts of DC and Nyquist.
struct Fft {
	int n;
	rack::dsp::RealFFT fft;
	Aligned in, out;
	explicit Fft(int size) : n(size), fft(size), in(size), out(size) {}

	// time[n] -> re[n/2+1], im[n/2+1]
	void forward(const float* time, float* re, float* im) {
		std::memcpy(in.p, time, sizeof(float) * n);
		fft.rfft(in.p, out.p);
		re[0] = out[0];
		im[0] = 0.f;
		re[n / 2] = out[1];
		im[n / 2] = 0.f;
		for (int k = 1; k < n / 2; k++) {
			re[k] = out[2 * k];
			im[k] = out[2 * k + 1];
		}
	}
	void inverse(const float* re, const float* im, float* time) {
		in[0] = re[0];
		in[1] = re[n / 2];
		for (int k = 1; k < n / 2; k++) {
			in[2 * k] = re[k];
			in[2 * k + 1] = im[k];
		}
		// pffft needs 16-byte aligned input and output. On Intel (SSE) an unaligned `time` crashes
		// (Apple Silicon's NEON doesn't mind), and callers pass plain float arrays inside structs,
		// so the result goes to our own aligned buffer first (spacekidlabs-vcv#1, #2).
		fft.irfft(in.p, out.p);
		std::memcpy(time, out.p, sizeof(float) * n);
	}
};

// ---------------------------------------------------------------- loading

// Band-limited resampling with a Kaiser-windowed sinc (loader.rs).
inline double besselI0(double x) {
	double sum = 1.0, term = 1.0;
	for (int k = 1; k < 60; k++) {
		term *= (x / (2.0 * k)) * (x / (2.0 * k));
		sum += term;
		if (term < sum * 1e-12) break;
	}
	return sum;
}

inline size_t gcdOf(size_t a, size_t b) { return b == 0 ? a : gcdOf(b, a % b); }

inline std::vector<float> resample(const std::vector<float>& input, float fromSr, float toSr) {
	const double ZEROS = 64.0, BETA = 9.0, CUTOFF = 0.955;
	if (std::fabs(fromSr - toSr) < 0.5f) return input;
	size_t from = (size_t) std::lround(fromSr), to = (size_t) std::lround(toSr);
	size_t div = gcdOf(from, to);
	size_t step = from / div, phases = to / div;
	double scale = std::min((double) to / from, 1.0);
	double half = ZEROS / scale;
	size_t reach = (size_t) std::ceil(half);
	size_t taps = 2 * reach;
	double cutoff = scale * CUTOFF;
	std::vector<float> rows(phases * taps);
	double i0beta = besselI0(BETA);
	for (size_t ph = 0; ph < phases; ph++) {
		double frac = (double) ph / phases;
		for (size_t i = 0; i < taps; i++) {
			double d = (double) i - ((double) reach - 1.0) - frac;
			double w = std::max(-1.0, std::min(1.0, d / half));
			double window = besselI0(BETA * std::sqrt(1.0 - w * w)) / i0beta;
			double x = M_PI * cutoff * d;
			double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(x) / x;
			rows[ph * taps + i] = (float) (cutoff * sinc * window);
		}
	}
	std::vector<float> padded(input.size() + taps + 1, 0.f);
	std::copy(input.begin(), input.end(), padded.begin() + reach);
	size_t outLen = std::max<size_t>(input.size() * phases / step, 1);
	std::vector<float> out(outLen);
	for (size_t j = 0; j < outLen; j++) {
		size_t pos = j * step;
		size_t start = pos / phases + 1;
		const float* row = &rows[(pos % phases) * taps];
		const float* x = &padded[start];
		float acc = 0.f;
		for (size_t t = 0; t < taps; t++) acc += x[t] * row[t];
		out[j] = acc;
	}
	return out;
}

// ---------------------------------------------------------------- analysis

// The smooth curve over the partials' peaks: the "true envelope" of Roebel & Rodet (2005).
struct EnvelopeEstimator {
	static constexpr float CUTOFF_SECONDS = 0.0012f;
	static const int MAX_ROUNDS = 12;
	static constexpr float CLOSE = 0.2f;
	static const int SIZE = 2 * (ENV_POINTS - 1);
	Fft fft{SIZE};
	float lifter[ENV_POINTS];
	float log[ENV_POINTS], target[ENV_POINTS];
	float mirrored[SIZE];
	float re[ENV_POINTS], im[ENV_POINTS];

	explicit EnvelopeEstimator(float sampleRate) {
		float cutoff = clampT(CUTOFF_SECONDS * sampleRate, 8.f, SIZE / 2.f);
		for (int q = 0; q < ENV_POINTS; q++) {
			float x = q / cutoff;
			float gain = x <= 0.8f ? 1.f : x < 1.2f ? 0.5f + 0.5f * std::cos(PI_F * (x - 0.8f) / 0.4f) : 0.f;
			lifter[q] = gain / SIZE;
		}
	}

	void estimate(const float* mag, int bins, float* env) {
		float peak = 0.f;
		for (int k = 0; k < bins; k++) peak = std::max(peak, mag[k]);
		if (peak < 1e-9f) {
			std::fill(env, env + ENV_POINTS, 0.f);
			return;
		}
		int perPoint = (bins - 1) / (ENV_POINTS - 1);
		for (int g = 0; g < ENV_POINTS; g++) {
			int k = g * perPoint;
			int lo = std::max(0, k - perPoint / 2), hi = std::min(k + perPoint / 2 + 1, bins);
			float m = peak * 1e-4f;
			for (int j = lo; j < hi; j++) m = std::max(m, mag[j]);
			log[g] = std::log(m);
		}
		std::copy(log, log + ENV_POINTS, target);
		for (int round = 0; round < MAX_ROUNDS; round++) {
			smooth(env);
			float gap = 0.f;
			for (int g = 0; g < ENV_POINTS; g++) gap = std::max(gap, log[g] - env[g]);
			if (gap < CLOSE) break;
			for (int g = 0; g < ENV_POINTS; g++) target[g] = std::max(target[g], env[g]);
		}
	}

	void smooth(float* env) {
		for (int i = 0; i < SIZE; i++) mirrored[i] = target[i < ENV_POINTS ? i : SIZE - i];
		fft.forward(mirrored, re, im);
		for (int q = 0; q < ENV_POINTS; q++) {
			re[q] *= lifter[q];
			im[q] *= lifter[q];
		}
		fft.inverse(re, im, mirrored);
		std::copy(mirrored, mirrored + ENV_POINTS, env);
	}
};

struct Analysis {
	int fftSize = 2048, hop = 512, bins = 1025, frames = 0, channels = 1;
	float sampleRate = 48000.f;
	std::vector<float> magT, dphiT, dphiF, framePeak, envelope, onset;

	const float* mag(int c, int m) const { return &magT[((std::min(c, channels - 1)) * frames + m) * bins]; }
	const float* dT(int c, int m) const { return &dphiT[((std::min(c, channels - 1)) * frames + m) * bins]; }
	const float* dF(int c, int m) const { return &dphiF[((std::min(c, channels - 1)) * frames + m) * bins]; }
	float peak(int c, int m) const { return framePeak[std::min(c, channels - 1) * frames + m]; }
	const float* env(int c, int m) const { return &envelope[((std::min(c, channels - 1)) * frames + m) * ENV_POINTS]; }

	// De-interleaved channels (1 or 2, equal length, at least one window long).
	static std::unique_ptr<Analysis> compute(const std::vector<std::vector<float>>& chans, int fftSize, float sampleRate) {
		auto a = std::unique_ptr<Analysis>(new Analysis);
		a->fftSize = fftSize;
		a->hop = hopSize(fftSize);
		a->bins = numBins(fftSize);
		a->sampleRate = sampleRate;
		a->channels = (int) chans.size();
		const int n = fftSize, hop = a->hop, bins = a->bins;
		const size_t len = chans[0].size();
		a->frames = (int) ((len > (size_t) n ? (len - n + hop - 1) / hop : 0) + 1);
		const int frames = a->frames, nch = a->channels;
		const size_t table = (size_t) nch * frames * bins;
		a->magT.assign(table, 0.f);
		a->dphiT.assign(table, 0.f);
		a->dphiF.assign(table, 0.f);
		a->framePeak.assign((size_t) nch * frames, 0.f);

		std::vector<float> window = hann(n), frame(n), re(bins), im(bins), prev(bins), phase(bins), expected(bins);
		for (int k = 0; k < bins; k++) expected[k] = TAU_F * k * (float) hop / n;
		Fft fft(n);
		for (int c = 0; c < nch; c++) {
			const std::vector<float>& sig = chans[c];
			for (int m = 0; m < frames; m++) {
				size_t start = (size_t) m * hop;
				for (int i = 0; i < n; i++) frame[i] = start + i < len ? sig[start + i] * window[i] : 0.f;
				fft.forward(frame.data(), re.data(), im.data());
				size_t row = ((size_t) c * frames + m) * bins;
				float pk = 0.f;
				for (int k = 0; k < bins; k++) {
					float mk = std::sqrt(re[k] * re[k] + im[k] * im[k]);
					float ph = std::atan2(im[k], re[k]);
					a->magT[row + k] = mk;
					pk = std::max(pk, mk);
					phase[k] = ph;
					a->dphiT[row + k] = m == 0 ? expected[k] : expected[k] + princarg(ph - prev[k] - expected[k]);
					a->dphiF[row + k] = k == 0 ? ph : princarg(ph - phase[k - 1]);
				}
				a->framePeak[(size_t) c * frames + m] = pk;
				prev = phase;
			}
			// Frame 0 borrows frame 1's measured advance (its own is only the bin-centre guess).
			if (frames > 1) {
				size_t row0 = (size_t) c * frames * bins;
				std::copy(a->dphiT.begin() + row0 + bins, a->dphiT.begin() + row0 + 2 * bins, a->dphiT.begin() + row0);
			}
		}

		a->envelope.assign((size_t) nch * frames * ENV_POINTS, 0.f);
		EnvelopeEstimator est(sampleRate);
		for (size_t r = 0; r < (size_t) nch * frames; r++)
			est.estimate(&a->magT[r * bins], bins, &a->envelope[r * ENV_POINTS]);

		a->detectOnsets();
		return a;
	}

	// Spectral flux, minus a moving average, local maxima only, normalised to [0, 1].
	void detectOnsets() {
		std::vector<float> flux(frames, 0.f);
		for (int c = 0; c < channels; c++)
			for (int m = 1; m < frames; m++) {
				const float* cur = mag(c, m);
				const float* pre = mag(c, m - 1);
				float s = 0.f;
				for (int k = 0; k < bins; k++) s += std::max(0.f, std::log(1.f + 100.f * cur[k]) - std::log(1.f + 100.f * pre[k]));
				flux[m] += s;
			}
		const int AVG = 8, PEAK = 3;
		std::vector<float> novelty(frames);
		for (int m = 0; m < frames; m++) {
			int lo = std::max(0, m - AVG), hi = std::min(m + AVG + 1, frames);
			float mean = 0.f;
			for (int j = lo; j < hi; j++) mean += flux[j];
			mean /= (hi - lo);
			novelty[m] = std::max(0.f, flux[m] - 1.5f * mean);
		}
		onset.assign(frames, 0.f);
		float best = 0.f;
		for (int m = 0; m < frames; m++) {
			if (novelty[m] <= 0.f) continue;
			int lo = std::max(0, m - PEAK), hi = std::min(m + PEAK + 1, frames);
			bool isPeak = true;
			for (int j = lo; j < m; j++) isPeak = isPeak && novelty[j] < novelty[m];
			for (int j = m + 1; j < hi; j++) isPeak = isPeak && novelty[j] <= novelty[m];
			if (isPeak) {
				onset[m] = novelty[m];
				best = std::max(best, novelty[m]);
			}
		}
		if (best > 0.f)
			for (float& v : onset) v /= best;
	}
};

// ---------------------------------------------------------------- engine

// Per-hop controls shared by all voices.
struct HopParams {
	bool freeze = false;
	float transient = 0.5f;   // 0 = never re-align, 1 = on every onset
	float noise = 0.f;        // bins under this fraction of the frame's peak get random phase
	float smear = 0.f;        // 0 = coherent, 1 = fully random phase
	float loopStart = 0.f, loopEnd = 1.f;
	LoopMode loopMode = LOOP;
	int unison = 1;
	float detune = 12.f;      // cents between the outermost copies and the note
	float width = 0.5f;
	bool morphColour = false;
	float morphShift = 0.f;   // semitones B moves by
	float spread = 0.f;       // how differently the channels run

	// The loop region in frames, at least one frame long.
	void region(double len, double& lo, double& hi) const {
		auto at = [&](float t) { return (double) clampT(t, 0.f, 1.f) * len; };
		lo = std::min(at(std::min(loopStart, loopEnd)), len - 1.0);
		hi = std::max(at(std::max(loopStart, loopEnd)), lo + 1.0);
	}
};

// Per voice, per hop.
struct VoiceControls {
	float ratio = 1.f;     // pitch ratio
	float speed = 1.f;     // frames per hop (1 = the sample's own tempo)
	float position = 0.f;  // 0..1, where the playhead is offset to
	float formant = 0.f;   // semitones
	float morph = 0.f;     // 0..1
	float smear = 0.f;     // added to the shared smear
};

inline double remEuclid(double x, double m) {
	double r = std::fmod(x, m);
	return r < 0 ? r + m : r;
}

// A playhead in frames.
struct Head {
	double pos = 0.0;
	bool reversed = false, fresh = true, done = false;

	void settle(const HopParams& p, double speed, double len) {
		double lo, hi;
		p.region(len, lo, hi);
		bool restart = fresh && p.loopMode == ONE_SHOT && !p.freeze;
		pos = clampT(pos, lo, hi);
		if (restart) {
			if (speed > 0.0 && pos >= hi) pos = lo;
			else if (speed < 0.0 && pos <= lo) pos = hi;
		}
	}

	void advance(const HopParams& p, double speed, double len) {
		settle(p, speed, len);
		double lo, hi;
		p.region(len, lo, hi);
		if (p.loopMode != PING_PONG) reversed = false;
		if (p.loopMode != ONE_SHOT) done = false;
		if (p.freeze || done) return;
		if (p.loopMode == LOOP) pos = lo + remEuclid(pos - lo + speed, hi - lo);
		else if (p.loopMode == PING_PONG) {
			double span = hi - lo;
			double to = pos - lo + (reversed ? -speed : speed);
			double spans = std::floor(to / span);
			double within = to - spans * span;
			bool odd = remEuclid(spans, 2.0) == 1.0;
			pos = lo + (odd ? span - within : within);
			reversed = reversed != odd;
		}
		else {
			double to = pos + speed;
			done = (speed > 0.0 && to >= hi) || (speed < 0.0 && to <= lo);
			pos = clampT(to, lo, hi);
		}
		fresh = false;
	}
};

struct Voice {
	bool active = false;
	int ending = -1;          // the playhead stopped: hops left to play out the overlap-add
	Head head;
	int lastFrame = 0;
	bool pendingReset = true;
	float lastPosition = 0.f;
	float strayPhase = 0.f, straySpeed = 0.f;
	int copies = 1;
	std::vector<float> phase[MAX_UNISON][2];
	std::vector<float> accum[MAX_UNISON][2];
	float out[2][MAX_FFT / OVERLAP];
	int outPos = 1 << 30;
	// fading remains of a cut-off start
	float tail[2][MAX_FFT];
	int tailPos = 0, tailLeft = 0;
	float fadeIn = 1.f;  // rises from 0 after a start, so a restart doesn't click

	Voice() {
		for (int u = 0; u < MAX_UNISON; u++)
			for (int c = 0; c < 2; c++) {
				phase[u][c].assign(MAX_BINS, 0.f);
				accum[u][c].assign(MAX_FFT, 0.f);
			}
		std::memset(out, 0, sizeof(out));
		std::memset(tail, 0, sizeof(tail));
	}
	void clearDsp() {
		for (int u = 0; u < MAX_UNISON; u++)
			for (int c = 0; c < 2; c++) {
				std::fill(phase[u][c].begin(), phase[u][c].end(), 0.f);
				std::fill(accum[u][c].begin(), accum[u][c].end(), 0.f);
			}
		std::memset(out, 0, sizeof(out));
		outPos = 1 << 30;
		pendingReset = true;
	}
	float spot(int u) const { return copies <= 1 ? 0.f : 2.f * u / (copies - 1) - 1.f; }
	float copyGain(int u, int c, float width) const {
		float angle = (PI_F / 4.f) * (1.f + clampT(width, 0.f, 1.f) * spot(u));
		float pan = std::sqrt(2.f) * (c == 0 ? std::cos(angle) : std::sin(angle));
		return pan / std::sqrt((float) copies);
	}
};

// splitmix64 -> [0, 1): different for every start, the same in every render.
inline float strayRandom(uint64_t age, uint64_t n) {
	uint64_t x = (age * 4 + n) * 0x9E3779B97F4A7C15ULL;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
	return (float) ((x ^ (x >> 31)) >> 40) / (float) (1ULL << 24);
}

inline bool isPeak(const float* mag, int bins, int k) {
	bool left = k == 0 || mag[k] > mag[k - 1];
	bool right = k + 1 >= bins || mag[k] >= mag[k + 1];
	return left && right;
}

// The log envelope (ENV_POINTS over the spectrum) at fractional bin.
inline float envAt(const float* env, float bin, int bins) {
	float x = std::min(bin * (ENV_POINTS - 1) / (float) (bins - 1), (float) (ENV_POINTS - 1));
	int g = std::min((int) x, ENV_POINTS - 2);
	float f = x - g;
	return env[g] + (env[g + 1] - env[g]) * f;
}

struct Engine {
	struct Tables {
		Fft fft;
		std::vector<float> window;
		float outGain;
		explicit Tables(int n) : fft(n), window(hann(n)) {
			float energy = 0.f;
			for (float w : window) energy += w * w;
			outGain = ((float) hopSize(n) / energy) / n;
		}
	};
	const Analysis* a = nullptr;
	const Analysis* b = nullptr;
	Tables t2048{2048}, t4096{4096};
	Voice voices[MAX_VOICES];
	uint64_t nextAge = 1;
	uint32_t rng = 0x9E3779B9u;
	float width = 0.5f;  // the last Width, for fading out a cut voice's copies

	// scratch (one voice synthesises at a time)
	float sMag[MAX_BINS], sAdv[MAX_BINS], sSrcPhase[MAX_BINS];
	float mapMag[MAX_BINS], mapAdv[MAX_BINS], mapBest[MAX_BINS];
	uint32_t mapSrc[MAX_BINS];
	float envSrc[MAX_BINS], envDst[MAX_BINS];
	float envCur[ENV_POINTS], envB[ENV_POINTS];
	bool fromB[MAX_BINS];
	float randNoise[MAX_BINS], randIncoh[MAX_BINS];
	float specRe[MAX_BINS], specIm[MAX_BINS];
	float frame[MAX_FFT];

	float randBipolar() {
		uint32_t x = rng;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		rng = x;
		return (float) (x >> 8) * (2.f / (float) (1u << 24)) - 1.f;
	}

	Tables& tables() { return a && a->fftSize == 4096 ? t4096 : t2048; }
	int hop() const { return a ? a->hop : 512; }
	double loopLen() const { return a ? (double) std::max(a->frames - 1, 1) : 1.0; }

	// Swap in a new sample A (or B). Returns the old one, to be freed off the audio thread.
	const Analysis* setA(const Analysis* next) {
		const Analysis* old = a;
		a = next;
		for (Voice& v : voices) {
			v.active = false;
			v.clearDsp();
			v.tailLeft = 0;
		}
		return old;
	}
	const Analysis* setB(const Analysis* next) {
		const Analysis* old = b;
		b = next;
		return old;
	}

	// Playhead of voice vi as 0..1 of the sample, or -1 when it is silent.
	float position(int vi) const {
		const Voice& v = voices[vi];
		return v.active && v.ending < 0 ? (float) (v.head.pos / loopLen()) : -1.f;
	}

	// Stop a voice at once, leaving a short fade of what it would have played next.
	void cut(int vi, float gain) {
		Voice& v = voices[vi];
		const int hp = hop();
		if (!a || !v.active || v.outPos > hp) {
			v.active = false;
			return;
		}
		const int fade = clampT((int) (FADE_SECONDS * a->sampleRate), 1, MAX_FFT);
		for (int c = 0; c < 2; c++) {
			int src = std::min(c, a->channels - 1);
			for (int j = 0; j < fade; j++) {
				int at = v.outPos + j;
				float x;
				if (at < hp) x = v.out[c][at] * v.fadeIn;
				else if (v.copies == 1) x = v.accum[0][src][at - hp];
				else {
					x = 0.f;
					for (int u = 0; u < v.copies; u++) x += v.accum[u][src][at - hp] * v.copyGain(u, c, width);
				}
				v.tail[c][(v.tailPos + j) % MAX_FFT] += x * gain * (1.f - (float) j / fade);
			}
		}
		v.tailLeft = std::max(v.tailLeft, fade);
		v.active = false;
	}

	// Start voice vi from its controls' position (gate, reset). `gain` = its level now, for the
	// fade of what was sounding.
	void start(int vi, const HopParams& p, const VoiceControls& vc, float gain) {
		cut(vi, gain);
		if (!a) return;
		Voice& v = voices[vi];
		const double len = loopLen();
		uint64_t age = nextAge++;
		v.strayPhase = strayRandom(age, 0);
		v.straySpeed = strayRandom(age, 1) * 2.f - 1.f;
		v.clearDsp();
		v.active = true;
		v.ending = -1;
		double lo, hi;
		p.region(len, lo, hi);
		double pos = clampT(vc.position, 0.f, 1.f) * len;
		if (p.spread > 0.f) pos = lo + remEuclid(clampT(pos, lo, hi) - lo + p.spread * v.strayPhase * (hi - lo), hi - lo);
		v.head = Head();
		v.head.pos = pos;
		v.head.settle(p, voiceSpeed(v, vc, p), len);
		v.lastPosition = vc.position;
		v.lastFrame = (int) v.head.pos;
		v.copies = clampT(p.unison, 1, MAX_UNISON);
		for (int u = 1; u < v.copies; u++)
			for (int k = 0; k < a->bins; k++) {
				float ph = randBipolar() * PI_F;
				v.phase[u][0][k] = ph;
				v.phase[u][1][k] = ph;
			}
		// Prime the overlap-add so the voice speaks at full level at once.
		HopParams held = p;
		held.freeze = true;
		for (int i = 0; i < OVERLAP - 1; i++) synthesize(vi, held, vc);
		v.outPos = 1 << 30;
		v.fadeIn = 0.f;
	}

	// Silence a voice that has faded out (its envelope reached zero).
	void stop(int vi) { voices[vi].active = false; }

	double voiceSpeed(const Voice& v, const VoiceControls& vc, const HopParams& p) const {
		double s = vc.speed;
		if (p.spread > 0.f) s *= std::pow(2.0, (double) (v.straySpeed * 0.5f * p.spread));
		return s;
	}

	// One output frame of voice vi (before its envelope).
	void next(int vi, const HopParams& p, const VoiceControls& vc, float& l, float& r) {
		Voice& v = voices[vi];
		width = p.width;
		l = r = 0.f;
		if (v.tailLeft > 0) {
			l += v.tail[0][v.tailPos];
			r += v.tail[1][v.tailPos];
			v.tail[0][v.tailPos] = v.tail[1][v.tailPos] = 0.f;
			v.tailPos = (v.tailPos + 1) % MAX_FFT;
			v.tailLeft--;
		}
		if (!a || !v.active) return;
		const int hp = hop();
		if (v.outPos >= hp) {
			if (v.ending == 0) {
				v.active = false;
				return;
			}
			follow(v, p, vc);
			synthesize(vi, p, vc);
			v.outPos = 0;
		}
		float g = v.fadeIn;
		if (g < 1.f) v.fadeIn = std::min(1.f, g + 1.f / (FADE_SECONDS * a->sampleRate));
		l += v.out[0][v.outPos] * g;
		r += v.out[1][v.outPos] * g;
		v.outPos++;
	}

	// Position moves the playhead live: by as much as it turned since the last hop.
	void follow(Voice& v, const HopParams& p, const VoiceControls& vc) {
		float d = vc.position - v.lastPosition;
		v.lastPosition = vc.position;
		if (d == 0.f) return;
		const double len = loopLen();
		double lo, hi;
		p.region(len, lo, hi);
		double moved = d * len;
		double to = v.head.pos + moved;
		if (p.loopMode == LOOP) to = lo + remEuclid(to - lo, hi - lo);
		v.head.pos = clampT(to, lo, hi);
		v.head.fresh = true;
		if (p.loopMode == ONE_SHOT && v.head.done) {
			v.head.done = false;
			v.ending = -1;
		}
		if (std::fabs(moved) > 2.0) v.pendingReset = true;
	}

	void synthesize(int vi, const HopParams& p, const VoiceControls& vc) {
		Voice& v = voices[vi];
		const int n = a->fftSize, hp = a->hop, bins = a->bins, nch = a->channels;
		const double len = loopLen();
		double lo, hi;
		p.region(len, lo, hi);
		Tables& tb = tables();
		const float ratio = vc.ratio;

		// --- 1. Playhead
		if (v.ending < 0 && v.head.done) v.ending = OVERLAP - 1;
		if (v.ending >= 0) {
			v.ending = std::max(0, v.ending - 1);
			if (v.copies > 1) {
				std::memset(v.out, 0, sizeof(v.out));
				for (int u = 0; u < v.copies; u++)
					for (int c = 0; c < std::min(nch, 2); c++) mixCopy(v, u, c, nch, p.width, hp, n);
				return;
			}
			for (int c = 0; c < 2; c++) {
				float* acc = v.accum[0][std::min(c, nch - 1)].data();
				std::copy(acc, acc + hp, v.out[c]);
				if (c + 1 >= std::min(nch, 2) && c + 1 < 2) continue;  // mono: the next reads the same
				std::memmove(acc, acc + hp, sizeof(float) * (n - hp));
				std::fill(acc + n - hp, acc + n, 0.f);
			}
			return;
		}
		const double speed = voiceSpeed(v, vc, p);
		v.head.advance(p, speed, len);
		int i0 = std::min((int) std::floor(v.head.pos), a->frames - 1);

		// --- 2. Did we cross an onset?
		int resetFrame = v.pendingReset ? i0 : -1;
		if (resetFrame < 0 && p.transient > 0.f && i0 != v.lastFrame) {
			float threshold = 1.f - p.transient;
			int nf = a->frames;
			bool forward = p.loopMode == LOOP ? speed >= 0.0 : i0 > v.lastFrame;
			bool wrapped = forward ? i0 < v.lastFrame : i0 > v.lastFrame;
			if (wrapped && hi - lo < len) v.lastFrame = forward ? ((int) std::ceil(lo) + nf - 1) % nf : ((int) std::floor(hi) + 1) % nf;
			int steps = forward ? (i0 + nf - v.lastFrame) % nf : (v.lastFrame + nf - i0) % nf;
			float best = 0.f;
			for (int step = 1; step <= std::min(steps, 8); step++) {
				int m = forward ? (v.lastFrame + step) % nf : (v.lastFrame + nf - step) % nf;
				float s = a->onset[m];
				if (s > 0.f && s >= threshold && s > best) {
					best = s;
					resetFrame = m;
				}
			}
		}
		v.lastFrame = i0;
		v.pendingReset = false;

		const bool needNoise = p.noise > 0.f;
		const float incoherence = std::min(p.smear + vc.smear, 1.f);
		const bool needIncoh = incoherence > 0.f;
		for (int k = 0; k < bins; k++) {
			randNoise[k] = needNoise ? randBipolar() : 0.f;
			randIncoh[k] = needIncoh ? randBipolar() : 0.f;
		}

		const int copies = v.copies;
		const float morph = clampT(vc.morph, 0.f, 1.f);
		const Analysis* bb = (b && morph > 0.f && b->fftSize == n && b->frames > 1 && b->sampleRate == a->sampleRate) ? b : nullptr;
		const float shift = std::pow(2.f, clampT(p.morphShift, -36.f, 36.f) / 12.f);
		if (copies > 1) std::memset(v.out, 0, sizeof(v.out));
		const int render = std::min(nch, 2);
		const float formantRatio = std::pow(2.f, vc.formant / 12.f);
		const float maxBoost = FORMANT_MAX_BOOST_DB * LN10 / 20.f;
		for (int u = 0; u < copies; u++) {
			float rU = copies == 1 ? ratio : ratio * std::pow(2.f, p.detune * v.spot(u) / 1200.f);
			double pos = std::max(v.head.pos - u * UNISON_OFFSET_FRAMES, 0.0);
			int j0 = std::min((int) std::floor(pos), a->frames - 1);
			int j1 = std::min(j0 + 1, a->frames - 1);
			float frac = (float) (pos - j0);
			bool identity = std::fabs(rU - 1.f) < 1e-5f;
			bool shape = !identity || vc.formant != 0.f;
			for (int c = 0; c < render; c++) {
				// --- 3. magnitude and phase advance at the fractional playhead
				const float *m0 = a->mag(c, j0), *m1 = a->mag(c, j1), *d0 = a->dT(c, j0), *d1 = a->dT(c, j1);
				for (int k = 0; k < bins; k++) {
					sMag[k] = m0[k] + (m1[k] - m0[k]) * frac;
					sAdv[k] = d0[k] + (d1[k] - d0[k]) * frac;
				}
				float peak = a->peak(c, j0) + (a->peak(c, j1) - a->peak(c, j0)) * frac;
				float noiseFloor = p.noise * peak;
				float* phase = v.phase[u][c].data();

				if (resetFrame >= 0) {
					const float* df = a->dF(c, resetFrame);
					sSrcPhase[0] = princarg(phase[0] + sAdv[0]);
					for (int k = 1; k < bins; k++) sSrcPhase[k] = princarg(sSrcPhase[k - 1] + df[k]);
				}
				if (shape || bb) {
					const float *e0 = a->env(c, j0), *e1 = a->env(c, j1);
					for (int g = 0; g < ENV_POINTS; g++) envCur[g] = e0[g] + (e1[g] - e0[g]) * frac;
				}
				int frameB = 0;
				if (bb) {
					double posB = pos / std::max(a->frames - 1, 1) * (bb->frames - 1);
					frameB = morphFrame(bins, bb, std::min(c, bb->channels - 1), posB, morph, p.morphColour, shift);
				}
				if (shape) {
					for (int k = 0; k < bins; k++) {
						envSrc[k] = envAt(envCur, (float) k, bins);
						envDst[k] = envAt(envCur, k / formantRatio, bins);
					}
				}
				float powerIn = 0.f, powerOut = 0.f;

				// --- 4. pitch: peak-locked shifting
				if (identity) {
					std::copy(sMag, sMag + bins, mapMag);
					std::copy(sAdv, sAdv + bins, mapAdv);
					for (int k = 0; k < bins; k++) mapSrc[k] = k;
					if (shape)
						for (int k = 0; k < bins; k++) {
							powerIn += sMag[k] * sMag[k];
							mapMag[k] *= std::exp(std::min(envDst[k] - envSrc[k], maxBoost));
							powerOut += mapMag[k] * mapMag[k];
						}
				}
				else {
					for (int t = 0; t < bins; t++) {
						mapMag[t] = 0.f;
						mapBest[t] = -1.f;
						mapAdv[t] = TAU_F * t * (float) hp / n;
						mapSrc[t] = UINT32_MAX;
					}
					int k = 0;
					int peakAt = -1;
					while (k < bins) {
						if (peakAt < k) {
							peakAt = bins - 1;
							for (int j = k; j < bins; j++)
								if (isPeak(sMag, bins, j)) {
									peakAt = j;
									break;
								}
						}
						int nextPeak = bins;
						for (int j = peakAt + 1; j < bins; j++)
							if (isPeak(sMag, bins, j)) {
								nextPeak = j;
								break;
							}
						int end = nextPeak == bins ? bins : (peakAt + nextPeak + 1) / 2;
						int sh = (int) std::round(peakAt * rU) - peakAt;
						float extra = (rU - 1.f) * sAdv[peakAt];
						for (int j = k; j < end; j++) {
							int t = j + sh;
							if (t < 0 || t >= bins) continue;
							float m = sMag[j] * std::exp(std::min(envDst[t] - envSrc[j], maxBoost));
							powerIn += sMag[j] * sMag[j];
							powerOut += m * m;
							mapMag[t] += m;
							if (m > mapBest[t]) {
								mapBest[t] = m;
								mapAdv[t] = sAdv[j] + extra;
								mapSrc[t] = (uint32_t) j;
							}
						}
						k = end;
						peakAt = nextPeak;
					}
				}
				if (shape && powerOut > 0.f) {
					float level = std::sqrt(powerIn / powerOut);
					for (int t = 0; t < bins; t++) mapMag[t] *= level;
				}

				// --- 5. phase, 6. noise bins and smear
				for (int t = 0; t < bins; t++) {
					uint32_t src = mapSrc[t];
					phase[t] = (resetFrame >= 0 && src != UINT32_MAX) ? sSrcPhase[src] : princarg(phase[t] + mapAdv[t]);
				}
				if (bb && !p.morphColour) lockPhases(phase, bins, a->dF(c, j0), bb->dF(std::min(c, bb->channels - 1), frameB), shift);
				for (int t = 0; t < bins; t++) {
					if (mapMag[t] < noiseFloor) phase[t] = randNoise[t] * PI_F;
					if (needIncoh) phase[t] = princarg(phase[t] + incoherence * randIncoh[t] * PI_F);
					specRe[t] = mapMag[t] * std::cos(phase[t]);
					specIm[t] = mapMag[t] * std::sin(phase[t]);
				}

				// --- 7. IFFT, window, overlap-add
				tb.fft.inverse(specRe, specIm, frame);
				float* acc = v.accum[u][c].data();
				const float* w = tb.window.data();
				for (int i = 0; i < n; i++) acc[i] += frame[i] * w[i] * tb.outGain;
				if (copies > 1) {
					mixCopy(v, u, c, nch, p.width, hp, n);
					continue;
				}
				std::copy(acc, acc + hp, v.out[c]);
				std::memmove(acc, acc + hp, sizeof(float) * (n - hp));
				std::fill(acc + n - hp, acc + n, 0.f);
			}
		}
		if (copies == 1)
			for (int c = render; c < 2; c++) std::copy(v.out[0], v.out[0] + hp, v.out[c]);
	}

	// Morph this frame of A (sMag, sAdv, envCur) towards B's frame at posB. Returns the B frame.
	int morphFrame(int bins, const Analysis* bb, int cb, double posB, float m, bool colour, float shift) {
		int j0 = std::min((int) std::floor(posB), bb->frames - 1);
		int j1 = std::min(j0 + 1, bb->frames - 1);
		float fb = (float) (posB - j0);
		const float *e0 = bb->env(cb, j0), *e1 = bb->env(cb, j1);
		for (int g = 0; g < ENV_POINTS; g++) envB[g] = e0[g] + (e1[g] - e0[g]) * fb;
		const float *m0 = bb->mag(cb, j0), *m1 = bb->mag(cb, j1), *d0 = bb->dT(cb, j0), *d1 = bb->dT(cb, j1);
		const float limit = MORPH_SHAPE_DB * LN10 / 20.f;
		float powerA = 0.f, powerB = 0.f, powerOut = 0.f;
		for (int k = 0; k < bins; k++) {
			float envA = envAt(envCur, (float) k, bins);
			float envBk = envAt(envB, (float) k, bins);
			float env = envA + (envBk - envA) * m;
			if (colour) {
				sMag[k] *= std::exp(env - envA);
				continue;
			}
			float src = k / shift;
			float magB = 0.f, advB = 0.f;
			if (src < (float) (bins - 1)) {
				int j = (int) src;
				float t = src - j;
				float ma = m0[j] + (m1[j] - m0[j]) * fb, da = d0[j] + (d1[j] - d0[j]) * fb;
				float mb = m0[j + 1] + (m1[j + 1] - m0[j + 1]) * fb, db = d0[j + 1] + (d1[j + 1] - d0[j + 1]) * fb;
				magB = ma + (mb - ma) * t;
				advB = (da + (db - da) * t) * shift;
			}
			float magA = sMag[k];
			powerA += magA * magA;
			powerB += magB * magB;
			float shapedA = magA * std::exp(clampT(env - envA, -limit, limit));
			float shapedB = magB * std::exp(clampT(env - envAt(envB, src, bins), -limit, limit));
			float wa = (1.f - m) * shapedA * shapedA;
			float wb = m * shapedB * shapedB;
			sMag[k] = std::sqrt(wa + wb);
			powerOut += wa + wb;
			fromB[k] = wb > wa;
			if (wb > wa) sAdv[k] = advB;
		}
		if (!colour && powerOut > 0.f) {
			float level = std::sqrt(((1.f - m) * powerA + m * powerB) / powerOut);
			for (int k = 0; k < bins; k++) sMag[k] *= level;
		}
		for (int g = 0; g < ENV_POINTS; g++) envCur[g] += (envB[g] - envCur[g]) * m;
		return j0;
	}

	// Identity phase locking for a blended frame (Laroche & Dolson).
	void lockPhases(float* phase, int bins, const float* dfA, const float* dfB, float shift) {
		auto step = [&](bool sideB, int k) -> float {
			if (sideB) return dfB[std::min((int) std::round(k / shift), bins - 1)];
			return dfA[k];
		};
		int k = 0;
		while (k < bins) {
			int peak = bins - 1;
			for (int j = k; j < bins; j++)
				if (isPeak(mapMag, bins, j)) {
					peak = j;
					break;
				}
			int nextPeak = bins;
			for (int j = peak + 1; j < bins; j++)
				if (isPeak(mapMag, bins, j)) {
					nextPeak = j;
					break;
				}
			int end = nextPeak == bins ? bins : (peak + nextPeak + 1) / 2;
			uint32_t sp = mapSrc[peak];
			if (sp != UINT32_MAX && mapMag[peak] > 0.f) {
				bool side = fromB[sp];
				float up = phase[peak];
				int prev = (int) sp;
				for (int t = peak + 1; t < end; t++) {
					if ((int) mapSrc[t] != prev + 1) break;
					prev++;
					up += step(side, prev);
					phase[t] = princarg(up);
				}
				float down = phase[peak];
				prev = (int) sp;
				for (int t = peak - 1; t >= k; t--) {
					if (mapSrc[t] == UINT32_MAX || (int) mapSrc[t] + 1 != prev) break;
					down -= step(side, prev);
					prev--;
					phase[t] = princarg(down);
				}
			}
			k = end;
		}
	}

	// Add a hop of unison copy u's channel c to the voice's output, panned, and move its
	// overlap-add on. A mono source's one channel goes to both sides.
	void mixCopy(Voice& v, int u, int c, int sourceChannels, float width, int hp, int n) {
		int t0 = sourceChannels == 1 ? 0 : c, t1 = sourceChannels == 1 ? 2 : c + 1;
		float* acc = v.accum[u][c].data();
		for (int t = t0; t < t1; t++) {
			float g = v.copyGain(u, t, width);
			for (int i = 0; i < hp; i++) v.out[t][i] += acc[i] * g;
		}
		std::memmove(acc, acc + hp, sizeof(float) * (n - hp));
		std::fill(acc + n - hp, acc + n, 0.f);
	}
};

} // namespace pvs
