// GENDY engine: a C++ port of gendy/crates/gendy-dsp (1.1.x), one oscillator, no Interact.
// Keep in step with the Rust crate: tests/gendy_match.cpp checks it sample for sample.
// No Rack headers here, so the test can build it alone.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gendy {

static const int MAX_POINTS = 24;
static const int OVERSAMPLING = 4;
static const float TAU_F = 6.28318530717958647692f;
static const float FRAC_PI_2_F = 1.57079632679489661923f;
static const float DECLICK = 0.005f;
static const float DC_CUTOFF = 5.f;

inline float remEuclid(float a, float b) {
	float r = std::fmod(a, b);
	return r < 0.f ? r + std::fabs(b) : r;
}
inline float clampf(float x, float lo, float hi) { return std::min(std::max(x, lo), hi); }

enum Distribution { UNIFORM, GAUSSIAN, CAUCHY, LOGISTIC, HENON, NUM_DISTRIBUTIONS };
static const char* const DISTRIBUTION_NAMES[NUM_DISTRIBUTIONS] = {"uniform", "gaussian", "cauchy", "logistic", "hénon"};
inline bool chaotic(int d) { return d == LOGISTIC || d == HENON; }

enum Barrier { REFLECT, WRAP, FOLD, NUM_BARRIERS };

inline float reflect(float value, float low, float high) {
	float span = high - low;
	float x = remEuclid(value - low, 2.f * span);
	return low + (x > span ? 2.f * span - x : x);
}

inline float bound(int barrier, float value, float low, float high) {
	if (value >= low && value <= high) return value;
	float bounded;
	if (barrier == REFLECT) bounded = reflect(value, low, high);
	else if (barrier == WRAP) bounded = low + remEuclid(value - low, high - low);
	else {
		float half = (high - low) * 0.5f;
		bounded = low + half + half * std::sin(FRAC_PI_2_F * (value - low - half) / half);
	}
	if (std::isfinite(bounded)) return clampf(bounded, low, high);
	return low;
}

struct Rng {
	uint64_t s;
	explicit Rng(uint64_t seed = 1) : s(seed) {}
	float next() {
		uint64_t x = s;
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		s = x;
		return ((float) (x >> 40) + 0.5f) / 16777216.f;
	}
	float step(int distribution) {
		switch (distribution) {
			case GAUSSIAN: {
				float a = next(), b = next(), c = next(), d = next();
				return (a + b + c + d - 2.f) * 0.6f;
			}
			case CAUCHY: return std::tan((next() - 0.5f) * 2.9f) * 0.15f;
			default: return next() * 2.f - 1.f;
		}
	}
};

// ---------------------------------------------------------------- walk

static const float HEIGHTS[2] = {-1.f, 1.f};
static const float DURATIONS[2] = {0.25f, 2.f};

struct Walk {
	float smoothness = 0.f;
	float range = 1.f;
	float inertia() const { return clampf(smoothness, 0.f, 1.f) * 0.98f; }
};

struct Track {
	float home[MAX_POINTS] = {};
	float steps[MAX_POINTS] = {};
	void start(const float* h) {
		std::memcpy(home, h, sizeof(home));
		forget();
	}
	void forget() { std::fill(steps, steps + MAX_POINTS, 0.f); }
	void follow(const Track& o) { *this = o; }
	void resize(int from, int to) {
		float old[MAX_POINTS];
		std::memcpy(old, home, sizeof(old));
		for (int i = 0; i < to; i++) {
			float position = (float) i * (float) from / (float) to;
			int at = std::min((int) position, from - 1);
			home[i] = old[at] + (old[(at + 1) % from] - old[at]) * (position - (float) at);
		}
		forget();
	}
	float advance(int i, float value, float step, float size, Walk walk, const float* full, int barrier) {
		float inertia = walk.inertia();
		step = step * (1.f - inertia) + steps[i] * inertia;
		steps[i] = step;
		float h = clampf(home[i], full[0], full[1]);
		float reach = clampf(walk.range, 0.02f, 1.f) * (full[1] - full[0]);
		float low = std::max(h - reach, full[0]);
		float high = std::min(h + reach, full[1]);
		float next = clampf(value, low, high) + step * size;
		if (barrier == REFLECT && !(next >= low && next <= high)) steps[i] = -step;
		return bound(barrier, next, low, high);
	}
};

// ---------------------------------------------------------------- chaos

static const float LOGISTIC_R = 3.7f;
static const float HENON_A = 1.4f;
static const float HENON_B = 0.3f;

struct Chaos {
	struct Point {
		float x = 0.f, y = 0.f, mean = 0.f;
	};
	int map = -1;
	Point points[MAX_POINTS];

	void restart() { map = -1; }
	static float scale(int m) { return m == LOGISTIC ? 0.577f / 0.2034f : 0.577f / 0.7211f; }
	static Point seed(int m, Rng& rng) {
		float r = rng.next();
		Point p;
		if (m == LOGISTIC) {
			p.x = 0.3f + 0.6f * r;
			p.mean = 0.6678f;
		}
		else {
			p.x = r - 0.5f;
			p.mean = 0.2567f;
		}
		return p;
	}
	float step(int m, int point, Rng& rng) {
		if (map != m) {
			map = m;
			for (auto& p : points) p = seed(m, rng);
		}
		Point& p = points[point];
		float nudge = (rng.next() - 0.5f) * 2e-5f;
		float value;
		if (m == LOGISTIC) {
			p.x = LOGISTIC_R * p.x * (1.f - p.x) + nudge;
			if (!(p.x >= 0.2f && p.x < 0.95f)) p = seed(m, rng);
			value = p.x;
		}
		else {
			float x = 1.f - HENON_A * p.x * p.x + p.y + nudge;
			p.y = HENON_B * p.x;
			p.x = x;
			if (!(p.x >= -1.4f && p.x < 1.4f)) p = seed(m, rng);
			value = p.x;
		}
		p.mean += (value - p.mean) / 256.f;
		return (value - p.mean) * scale(m);
	}
	float previous(int point) const {
		const Point& p = points[point];
		return (p.y / HENON_B - p.mean) * scale(HENON);
	}
};

// ---------------------------------------------------------------- shapes

enum Shape { SINE, TRIANGLE, SAW, PULSE, RANDOM, NOISE, NUM_SHAPES };
static const char* const SHAPE_NAMES[NUM_SHAPES] = {"Sine", "Triangle", "Saw", "Pulse", "Random", "Noise"};

inline void shapePoints(int shape, int n, uint64_t seed, float* a, float* d) {
	Rng rng(std::max(seed, (uint64_t) 1));
	for (int k = 0; k < 8; k++) rng.next();
	std::fill(d, d + n, 1.f);
	if (shape == SINE && n == 4) {
		const float h[4] = {0.7f, 0.7f, -0.7f, -0.7f};
		const float l[4] = {2.f / 3.f, 4.f / 3.f, 2.f / 3.f, 4.f / 3.f};
		std::memcpy(a, h, sizeof(h));
		std::memcpy(d, l, sizeof(l));
	}
	else if (shape == SINE) {
		for (int i = 0; i < n; i++) a[i] = std::sin((float) i / (float) n * TAU_F) * 0.75f;
	}
	else if (shape == TRIANGLE) {
		int rise = n / 2;
		for (int i = 0; i < n; i++) {
			int position = i < rise ? i : i - rise;
			int count = i < rise ? rise : n - rise;
			float height = (float) position / (float) count * 2.f - 1.f;
			a[i] = (i < rise ? height : -height) * 0.95f;
			d[i] = 0.5f * (float) n / (float) count;
		}
	}
	else if (shape == SAW) {
		for (int i = 0; i < n; i++) a[i] = ((float) i / (float) (n - 1) * 2.f - 1.f) * 0.85f;
		d[n - 1] = 0.25f;
	}
	else if (shape == PULSE) {
		int high = std::max(n / 3, 2);
		for (int i = 0; i < n; i++) a[i] = i < high ? 0.6f : -0.6f;
		d[high - 1] = 0.25f;
		d[n - 1] = 0.25f;
	}
	else if (shape == RANDOM) {
		for (int i = 0; i < n; i++) {
			a[i] = (rng.next() * 2.f - 1.f) * 0.9f;
			d[i] = 0.4f + 1.2f * rng.next();
		}
	}
	else {
		for (int i = 0; i < n; i++) {
			float side = i % 2 == 0 ? 1.f : -1.f;
			a[i] = side * (0.5f + 0.45f * rng.next());
			float r1 = rng.next();
			float r2 = rng.next();
			d[i] = 0.25f + 1.75f * r1 * r2;
		}
	}
	float total = -0.f;
	for (int i = 0; i < n; i++) total += d[i];
	float mean = -0.f;
	for (int i = 0; i < n; i++) mean += (a[i] + a[(i + 1) % n]) * 0.5f * d[i] / total;
	float largest = 0.01f;
	for (int i = 0; i < n; i++) largest = std::max(largest, std::fabs(a[i] - mean));
	float stretch = shape == RANDOM ? 0.9f / largest : std::min(1.f / largest, 1.f);
	for (int i = 0; i < n; i++) a[i] = clampf((a[i] - mean) * stretch, -1.f, 1.f);
}

// ---------------------------------------------------------------- band limiting

inline float blampResidual(float t) {
	float x = std::fabs(t);
	if (x < 1.f) return ((((3.f * x - 10.f) * x * x + 40.f) * x - 60.f) * x + 28.f) / 120.f;
	if (x < 2.f) {
		float y = 2.f - x;
		return y * y * y * y * y / 120.f;
	}
	return 0.f;
}

struct Corners {
	float v[4] = {};
	void step() {
		v[0] = v[1];
		v[1] = v[2];
		v[2] = v[3];
		v[3] = 0.f;
	}
	void add(float slopeChange, float ago) {
		v[0] += slopeChange * blampResidual(2.f - ago);
		v[1] += slopeChange * blampResidual(1.f - ago);
		v[2] += slopeChange * blampResidual(ago);
		v[3] += slopeChange * blampResidual(1.f + ago);
	}
	float output(float value) {
		v[2] += value;
		return v[0];
	}
};

static const int TAPS = 128;

struct DecimatorTaps {
	float taps[TAPS];
	DecimatorTaps() {
		auto bessel = [](double x) {
			double sum = 1., term = 1.;
			for (int k = 1; k < 40; k++) {
				double q = x / (2. * k);
				term *= q * q;
				sum += term;
			}
			return sum;
		};
		double beta = 8.3, t[TAPS], total = 0.;
		for (int i = 0; i < TAPS; i++) {
			double x = i - (TAPS - 1.) / 2.;
			double w = x * M_PI / OVERSAMPLING;
			double edge = 2. * i / (TAPS - 1.) - 1.;
			t[i] = std::sin(w) / w * bessel(beta * std::sqrt(std::max(1. - edge * edge, 0.)));
		}
		for (int i = 0; i < TAPS; i++) total += t[i];
		for (int i = 0; i < TAPS; i++) taps[i] = (float) (t[i] / total);
	}
	static const DecimatorTaps& get() {
		static const DecimatorTaps instance;
		return instance;
	}
};

// One channel of the plugin's Decimator: 4x down to the output rate.
struct Decimator {
	float history[2 * TAPS] = {};
	int position = 0;
	void clear() {
		std::fill(history, history + 2 * TAPS, 0.f);
	}
	float process(const float* input) {
		const float* taps = DecimatorTaps::get().taps;
		for (int k = 0; k < OVERSAMPLING; k++) {
			history[position + k] = input[k];
			history[position + TAPS + k] = input[k];
		}
		int start = position + OVERSAMPLING;
		float lanes[8] = {};
		for (int c = 0; c < TAPS; c += 8)
			for (int i = 0; i < 8; i++) lanes[i] += history[start + c + i] * taps[c + i];
		float out = -0.f;
		for (int i = 0; i < 8; i++) out += lanes[i];
		position = (position + OVERSAMPLING) % TAPS;
		return out;
	}
};

// ---------------------------------------------------------------- oscillator

struct Settings {
	Walk walk;
	float amplitude = 0.24f;
	float time = 0.18f;
	float rate = 0.35f;
	int points = 12;
	float curve = 0.55f;
	bool freeze = false;
	int distribution = UNIFORM;
	int barrier = REFLECT;
	uint32_t seed = 1;
	bool even = false;
};

struct Oscillator {
	float old[MAX_POINTS] = {};
	float amplitudes[MAX_POINTS] = {};
	float oldEdges[MAX_POINTS + 1] = {};
	float edges[MAX_POINTS + 1] = {};
	float durations[MAX_POINTS];
	float phase = 0.f;
	Rng rng;
	uint64_t baseSeed;
	uint32_t seedSetting = 1;
	Track heights;
	float freeH[MAX_POINTS] = {};
	float squeezed[MAX_POINTS] = {};
	Track tight;
	float ceiling = 1.f;
	Track lengths;
	Chaos chaos[2];
	int count = 12;
	float mean = 0.f, oldMean = 0.f;
	float displacement = 0.f;
	int segments[2] = {0, 0};
	Corners corners;
	float last = 0.f, jump = 0.f;
	bool glue = false;
	bool hasPending = false;
	int pendingShape = SINE;
	uint64_t pendingSeed = 0;

	explicit Oscillator(uint64_t seed = 1) {
		init(seed);
	}
	void init(uint64_t seed) {
		*this = Oscillator(0, 0);
		std::fill(durations, durations + MAX_POINTS, 1.f);
		rng = Rng(std::max(seed, (uint64_t) 1));
		baseSeed = std::max(seed, (uint64_t) 1);
		initialize(12, SINE, 1);
	}

	void initialize(int n, int shape, uint64_t seed) {
		count = std::min(std::max(n, 3), MAX_POINTS);
		hasPending = false;
		place(shape, seed);
		std::memcpy(old, amplitudes, sizeof(old));
		std::memcpy(oldEdges, edges, sizeof(edges));
		oldMean = mean;
	}
	void place(int shape, uint64_t seed) {
		shapePoints(shape, count, seed, amplitudes, durations);
		heights.start(amplitudes);
		tight.follow(heights);
		std::memcpy(freeH, amplitudes, sizeof(freeH));
		std::memcpy(squeezed, amplitudes, sizeof(squeezed));
		lengths.start(durations);
		normalize();
	}
	void normalize() {
		float total = -0.f;
		for (int i = 0; i < count; i++) total += durations[i];
		edges[0] = 0.f;
		for (int i = 0; i < count; i++) edges[i + 1] = edges[i] + durations[i] / total;
		edges[count] = 1.f;
		float m = -0.f;
		for (int i = 0; i < count; i++)
			m += (amplitudes[i] + amplitudes[(i + 1) % count]) * 0.5f * (edges[i + 1] - edges[i]);
		mean = m;
	}
	static int locate(const float* e, int n, float ph, int hint) {
		int i = std::min(hint, n - 1);
		while (i > 0 && ph < e[i]) i--;
		while (i + 1 < n && ph >= e[i + 1]) i++;
		return i;
	}
	static float read(const float* amp, const float* e, int n, int i, float ph, float curve) {
		float t = clampf((ph - e[i]) / (e[i + 1] - e[i]), 0.f, 1.f);
		t = t + (t * t * (3.f - 2.f * t) - t) * curve;
		return amp[i] + (amp[(i + 1) % n] - amp[i]) * t;
	}
	void resize(int n, float curve) {
		float* tables[3] = {amplitudes, freeH, squeezed};
		for (float* h : tables) {
			float resampled[MAX_POINTS] = {};
			for (int i = 0; i < n; i++) {
				float ph = (float) i / (float) n;
				int segment = locate(edges, count, ph, 0);
				resampled[i] = read(h, edges, count, segment, ph, curve);
			}
			std::memcpy(h, resampled, sizeof(resampled));
		}
		heights.resize(count, n);
		tight.resize(count, n);
		lengths.resize(count, n);
		count = n;
		std::fill(durations, durations + MAX_POINTS, 1.f);
		normalize();
	}
	// Start over from `shape` at the next cycle (Reset, or a new shape).
	void restartShape(int shape, uint64_t seed) {
		hasPending = true;
		pendingShape = shape;
		pendingSeed = seed;
	}
	float step(int distribution, int point, bool time, bool linked) {
		if (!chaotic(distribution)) return rng.step(distribution);
		if (time && linked) return chaos[0].previous(point);
		return chaos[time ? 1 : 0].step(distribution, point, rng);
	}
	float level() const {
		float power = -0.f;
		for (int i = 0; i < count; i++) {
			float a = amplitudes[i] - mean;
			float b = amplitudes[(i + 1) % count] - mean;
			power += (a * a + a * b + b * b) / 3.f * (edges[i + 1] - edges[i]);
		}
		return std::sqrt(std::max(power, 0.f));
	}
	void evolve(const Settings& s, float frequency) {
		std::memcpy(old, amplitudes, sizeof(old));
		std::memcpy(oldEdges, edges, sizeof(edges));
		oldMean = mean;
		if (hasPending) {
			hasPending = false;
			place(pendingShape, pendingSeed);
			return;
		}
		if (s.freeze) return;
		if (seedSetting != s.seed) {
			seedSetting = s.seed;
			uint64_t seed = baseSeed ^ ((uint64_t) s.seed * 0x9e3779b97f4a7c15ull);
			rng = Rng(std::max(seed, (uint64_t) 1));
			heights.forget();
			tight.forget();
			lengths.forget();
			chaos[0].restart();
			chaos[1].restart();
		}
		float amount = s.rate * s.rate * 0.65f;
		if (s.even) amount *= std::sqrt(261.6256f / std::max(frequency, 1.f));
		int distribution = s.distribution;
		bool linked = distribution == HENON;
		bool squeeze = ceiling < 1.f;
		for (int i = 0; i < count; i++) {
			float st = step(distribution, i, false, false);
			float size = s.amplitude * amount;
			freeH[i] = heights.advance(i, freeH[i], st, size, s.walk, HEIGHTS, s.barrier);
			if (squeeze) {
				const float lim[2] = {-ceiling, ceiling};
				squeezed[i] = tight.advance(i, squeezed[i], st, size, s.walk, lim, s.barrier);
			}
			st = step(distribution, i, true, linked);
			durations[i] = lengths.advance(i, durations[i], st, s.time * amount * 2.f, s.walk, DURATIONS, s.barrier);
		}
		std::memcpy(amplitudes, freeH, sizeof(amplitudes));
		normalize();
		if (squeeze) {
			float lv = level();
			std::memcpy(amplitudes, squeezed, sizeof(amplitudes));
			normalize();
			float gain = std::min(lv / std::max(level(), 1e-4f), 1.f / ceiling);
			for (float& h : amplitudes) h *= gain;
			normalize();
		}
		else {
			std::memcpy(squeezed, freeH, sizeof(squeezed));
			tight.follow(heights);
		}
	}
	void shapes(float ph, float curve, float& a, float& b) {
		int n = count;
		segments[0] = locate(oldEdges, n, ph, segments[0]);
		segments[1] = locate(edges, n, ph, segments[1]);
		a = read(old, oldEdges, n, segments[0], ph, curve);
		b = read(amplitudes, edges, n, segments[1], ph, curve);
	}
	void cross(float from, float to, float t0, float t1, float m0, float m1, float curve) {
		float duration = t1 - t0;
		if (to == from || duration <= 0.f || curve >= 0.999f) return;
		int n = count;
		float speed = (to - from) / duration;
		float scale = (1.f - curve) * std::fabs(speed);
		for (int table = 0; table < 2; table++) {
			const float* amp = table == 0 ? old : amplitudes;
			const float* e = table == 0 ? oldEdges : edges;
			auto slope = [&](int i) { return (amp[(i + 1) % n] - amp[i]) / (e[i + 1] - e[i]); };
			float turn = std::floor(from);
			int i = locate(e, n, from - turn, segments[table]);
			for (int guard = 0; guard < 4 * MAX_POINTS; guard++) {
				bool up = to > from;
				float edge = turn + (up ? e[i + 1] : e[i]);
				if (up ? edge > to : edge <= to) break;
				int next;
				if (up) {
					if (i + 1 == n) {
						turn += 1.f;
						next = 0;
					}
					else next = i + 1;
				}
				else if (i == 0) {
					turn -= 1.f;
					next = n - 1;
				}
				else next = i - 1;
				float at = (edge - from) / (to - from);
				float weight = m0 + (m1 - m0) * at;
				if (table == 0) weight = 1.f - weight;
				float change = up ? slope(next) - slope(i) : slope(i) - slope(next);
				float moment = t0 + duration * at;
				corners.add(change * scale * weight, clampf(1.f - moment, 0.f, 1.f));
				i = next;
			}
			segments[table] = i;
		}
	}
	// One oversampled step (no displacement: Interact is left out).
	float sample(float frequency, float sr, const Settings& s) {
		float curve = s.curve;
		float dt = clampf(frequency / sr, 0.f, 0.45f);
		corners.step();
		float before = phase;
		float ahead = before + dt;
		bool wraps = ahead >= 1.f;
		float ph = wraps ? ahead - 1.f : ahead;
		float from = displacement;
		float disp = 0.f;
		if (wraps) {
			float moment = (1.f - before) / dt;
			float there = from + (disp - from) * moment;
			cross(before + from, 1.f + there, 0.f, moment, before, 1.f, curve);
			float position = remEuclid(there, 1.f);
			float a, b;
			shapes(position, curve, a, b);
			int n = std::min(std::max(s.points, 3), MAX_POINTS);
			if (n != count) resize(n, curve);
			evolve(s, frequency);
			float c, d;
			shapes(position, curve, c, d);
			corners.add(((d - c) - (b - a)) * dt, clampf(1.f - moment, 0.f, 1.f));
			cross(there, ph + disp, moment, 1.f, 0.f, ph, curve);
		}
		else {
			cross(before + from, ph + disp, 0.f, 1.f, before, ph, curve);
		}
		phase = ph;
		displacement = disp;
		float a, b;
		shapes(ph, curve, a, b);
		float value = a + (b - a) * ph;
		if (glue) {
			glue = false;
			jump = last - value;
		}
		if (jump != 0.f) {
			value += jump;
			jump *= 1.f - 1.f / (0.4f * DECLICK * sr);
			if (std::fabs(jump) < 1e-6f) jump = 0.f;
		}
		last = value;
		return corners.output(value);
	}

private:
	Oscillator(int, int) {}
};

} // namespace gendy
