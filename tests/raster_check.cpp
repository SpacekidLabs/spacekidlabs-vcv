// The RASTER plugin's engine tests (engine.rs), run on the port in src/Raster.hpp with one slot:
//   clang++ -std=c++11 -O2 -ffp-contract=off -Isrc tests/raster_check.cpp -o build/raster_check && build/raster_check
#include "Raster.hpp"
#include <cstdio>
#include <cstdlib>

using namespace raster;

static int failed = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::printf("FAIL %s: ", #cond); std::printf(__VA_ARGS__); std::printf("\n"); failed++; } } while (0)

static uint8_t STAMP[CELLS];

static std::vector<float> run(int m, const std::vector<float>& x, SlotSettings s, const uint8_t* stamp = STAMP) {
	Engine<1> e(7);
	e.configure(m, 48000.f);
	HopInput<1> in;
	in.slots[0] = s;
	in.stamps[0] = stamp;
	std::vector<float> y(x.size());
	for (size_t i = 0; i < x.size(); i++) y[i] = e.process(x[i], in, i * in.beats_per_sample);
	return y;
}
static float rms(const float* x, size_t n) {
	double s = 0;
	for (size_t i = 0; i < n; i++) s += x[i] * x[i];
	return (float) std::sqrt(s / n);
}
static float energy(const std::vector<float>& y, size_t a, size_t b) {
	double s = 0;
	for (size_t i = a; i < b && i < y.size(); i++) s += y[i] * y[i];
	return (float) s;
}
static float band(const float* y, size_t n, float f) {
	double w = TAU_F * f / 48000.0, re = 0, im = 0;
	for (size_t i = 0; i < n; i++) {
		re += y[i] * std::cos(w * i);
		im += y[i] * std::sin(w * i);
	}
	return (float) ((re * re + im * im) / ((double) n * n));
}
static std::vector<float> sine(size_t n, float f, float a) {
	std::vector<float> x(n);
	for (size_t i = 0; i < n; i++) x[i] = a * std::sin(TAU_F * f * i / 48000.f);
	return x;
}
static SlotSettings fx(int f, float a, float b, float amount = 1.f) {
	SlotSettings s;
	s.fx = f;
	s.a = a;
	s.b = b;
	s.amount = amount;
	return s;
}

int main() {
	make_pattern(SWEEP, STAMP, 0x12345678);

	// sine comes back at the same level and pitch
	for (int m : {1024, 2048}) {
		size_t n = 48000;
		auto x = sine(n, 440.f, 0.5f);
		auto y = run(m, x, fx(OFF, .5f, .5f));
		float level = rms(&y[n / 2], n / 2) / rms(&x[n / 2], n / 2);
		CHECK(std::fabs(level - 1.f) < 0.1f, "m %d level %.3f", m, level);
		int cr = 0;
		for (size_t i = n / 2 + 1; i < n; i++) cr += y[i - 1] <= 0.f && y[i] > 0.f;
		float hz = cr / ((n / 2) / 48000.f);
		CHECK(std::fabs(hz - 440.f) < 3.f, "m %d %.1f Hz", m, hz);
	}

	// latency matches the report
	for (int m : {1024, 2048}) {
		std::vector<float> x(20000, 0.f);
		for (int i = 0; i < 32; i++) x[1000 + i] = std::sin(TAU_F * i / 32.f) * 0.8f;
		auto y = run(m, x, fx(OFF, .5f, .5f));
		double e = 0, c = 0;
		for (size_t i = 0; i < y.size(); i++) {
			e += y[i] * y[i];
			c += i * (double) y[i] * y[i];
		}
		float got = (float) (c / e) - 1016.f;
		CHECK(std::fabs(got - latency_for<1>(m)) < hop_for(m), "m %d: %.0f vs %d", m, got, latency_for<1>(m));
	}

	// mask follows the bar (120 BPM, 4/4: a bar is 2 s); open for the first half only
	{
		static uint8_t half[CELLS];
		for (int y = 0; y < SH; y++)
			for (int x = 0; x < SW; x++) half[y * SW + x] = x < SW / 2 ? 255 : 0;
		size_t n = 48000 * 6;
		auto y = run(2048, sine(n, 330.f, 0.4f), fx(MASK, 0.5f, 0.f), half);
		size_t lat = latency_for<1>(2048), bar = 96000;
		float open = energy(y, bar + bar / 10 + lat, bar + bar * 4 / 10 + lat);
		float shut = energy(y, bar + bar * 6 / 10 + lat, bar + bar * 9 / 10 + lat);
		CHECK(open > shut * 1000.f, "open %g shut %g", open, shut);
		float edge = energy(y, bar + bar / 2 + 2400 + lat, bar + bar / 2 + 4800 + lat);
		float before = energy(y, bar + bar / 2 - 4800 + lat, bar + bar / 2 - 2400 + lat);
		CHECK(before > edge * 30.f, "edge %g before %g", edge, before);
	}

	// swirl at zero twist is off; twisted around 330 Hz the tone moves, 2640 Hz stays
	{
		size_t n = 24000;
		auto x = sine(n, 330.f, 0.3f);
		auto y = run(2048, x, fx(SWIRL, 0.5f, 0.3f));
		auto z = run(2048, x, fx(OFF, 0.5f, 0.5f));
		float diff = 0;
		for (size_t i = 0; i < n; i++) diff = std::max(diff, std::fabs(y[i] - z[i]));
		CHECK(diff < 1e-4f, "%g", diff);
		auto x2 = x;
		for (size_t i = 0; i < n; i++) x2[i] += 0.3f * std::sin(TAU_F * 2640.f * i / 48000.f);
		float centre = std::log2(330.f / 20.f) / std::log2(20000.f / 20.f);
		y = run(2048, x2, fx(SWIRL, 0.8f, centre));
		z = run(2048, x2, fx(OFF, 0.5f, 0.5f));
		float low = band(&y[n / 2], n / 2, 330.f) / band(&z[n / 2], n / 2, 330.f);
		float high = band(&y[n / 2], n / 2, 2640.f) / band(&z[n / 2], n / 2, 2640.f);
		CHECK(low < 0.5f && std::fabs(high - 1.f) < 0.3f, "330 kept %.2f, 2640 kept %.2f", low, high);
	}

	// feedback repeats on the beat (1/4 = 0.5 s at 120 BPM)
	{
		size_t n = 48000 * 3;
		std::vector<float> x(n, 0.f);
		for (int i = 0; i < 4800; i++) x[i] = 0.4f * std::sin(TAU_F * 500.f * i / 48000.f);
		auto y = run(2048, x, fx(FEEDBACK, 3.5f / 7.f, 0.8f));
		size_t lat = latency_for<1>(2048);
		float first = energy(y, 24000 + 1200 + lat, 24000 + 3600 + lat);
		float gap = energy(y, 12000, 20000);
		float second = energy(y, 48000 + 1200 + lat, 48000 + 3600 + lat);
		CHECK(first > gap * 30.f, "first %g gap %g", first, gap);
		CHECK(second > gap * 10.f && second < first, "second %g first %g", second, first);
	}

	// datamosh moves the steady tone with the recorded vibrato
	{
		size_t n = 48000 * 4;
		std::vector<float> x(n);
		float ph = 0.f;
		for (size_t i = 0; i < n; i++) {
			float t = i / 48000.f;
			float f = t < 2.f ? 440.f * (1.f + 0.06f * std::sin(TAU_F * 5.f * t)) : 330.f;
			ph += TAU_F * f / 48000.f;
			x[i] = 0.3f * std::sin(ph);
		}
		auto y = run(2048, x, fx(DATAMOSH, 1.f, 1.f));
		auto d = run(2048, x, fx(OFF, .5f, .5f));
		size_t from = 48000 * 2 + latency_for<1>(2048) + 4800;
		float kept = band(&y[from], n - from, 330.f) / band(&d[from], n - from, 330.f);
		CHECK(kept < 0.7f, "330 Hz kept %.2f", kept);
	}

	// every effect stays finite and under 8
	{
		size_t n = 24000;
		std::vector<float> x(n);
		for (size_t i = 0; i < n; i++) {
			float t = i / 48000.f;
			x[i] = 0.3f * std::sin(TAU_F * 220.f * t) + 0.2f * std::sin(TAU_F * 1250.f * t) * ((i / 3000) % 2);
		}
		float ab[4][2] = {{0, 0}, {.5f, .5f}, {1, 1}, {.9f, .1f}};
		for (int f = 0; f < FX_COUNT; f++)
			for (auto& p : ab) {
				auto y = run(1024, x, fx(f, p[0], p[1]));
				float peak = 0;
				bool fin = true;
				for (float v : y) {
					fin = fin && std::isfinite(v);
					peak = std::max(peak, std::fabs(v));
				}
				CHECK(fin && peak < 8.f, "%s %.1f %.1f peak %.2f", FX_NAMES[f], p[0], p[1], peak);
			}
	}

	// speed: one channel, Sharp, a heavy effect
	{
		size_t n = 48000 * 5;
		auto x = sine(n, 220.f, 0.3f);
		for (int f : {OFF, ROTATE, GROW, DATAMOSH}) {
			clock_t t0 = clock();
			auto y = run(2048, x, fx(f, .7f, .6f));
			double secs = (double) (clock() - t0) / CLOCKS_PER_SEC;
			std::printf("%-9s %.1f%% of a core per channel\n", FX_NAMES[f], secs / 5.0 * 100.0);
		}
	}

	// limiter: never over the ceiling, quiet signals pass
	{
		Limiter lim;
		lim.init(48000.f);
		int lat = Limiter::latency(48000.f);
		std::vector<float> x(144000), y(144000);
		for (int i = 0; i < 144000; i++) x[i] = 4.f * std::sin(i * 0.07f) * (i > 24000 ? 0.05f : 1.f);
		bool ok = true, quiet = true;
		for (int i = 0; i < 144000; i++) {
			float l = x[i], r = x[i];
			lim.tick(l, r);
			y[i] = l;
			ok = ok && std::fabs(l) <= Limiter::CEILING;
			if (i >= 120000) quiet = quiet && std::fabs(y[i] - x[i - lat]) < 1e-3f;
		}
		CHECK(ok && quiet, "ceiling %d quiet %d", ok, quiet);
	}

	std::printf(failed ? "%d FAILED\n" : "all pass\n", failed);
	return failed ? 1 : 0;
}
