// Checks src/Coil.hpp: a still twist plays the plain harmonic series at a sane level; a moving
// twist chirps without clicks; Spin and Stretch move the harmonics where the plugin puts them;
// every series stays finite; CPU per channel at middle C.
#include "Coil.hpp"
#include <cstdio>
#include <chrono>
#include <cmath>
#include <vector>
using namespace coil;

static double bin(const std::vector<float>& x, double hz, double sr) {
	double re = 0, im = 0;
	for (size_t n = x.size() / 10; n < x.size(); n++) {
		double ph = 6.283185307179586 * hz * n / sr;
		re += x[n] * std::cos(ph);
		im += x[n] * std::sin(ph);
	}
	return std::hypot(re, im) / x.size();
}

static std::vector<float> run(Controls c, float sr, int n, float tauSweep = 0.f, float* peak = nullptr, float* jump = nullptr) {
	Oscillator o;
	Pans p;
	p.set(0.f);
	std::vector<float> out(n);
	float pk = 0, jp = 0, prev = 0;
	float tau0 = c.tau;
	for (int i = 0; i < n; i++) {
		if (o.due()) {
			c.tau = tau0 + tauSweep * std::sin(i / sr * 2.f);
			o.control(c, sr);
			o.render(p);
		}
		float l, r;
		o.sample(l, r);
		float m = (l + r) * 0.5f;
		if (!std::isfinite(m)) { printf("NaN at %d\n", i); std::exit(1); }
		out[i] = m;
		pk = std::fmax(pk, std::fabs(m));
		if (i) jp = std::fmax(jp, std::fabs(m - prev));
		prev = m;
	}
	if (peak) *peak = pk;
	if (jump) *jump = jp;
	return out;
}

int main() {
	const float sr = 48000.f;
	int fails = 0;
	Controls c;
	c.hz = 220.f;
	c.sigma = sigmaOf(0.75f);
	float peak, jump;
	auto x = run(c, sr, 48000, 0.f, &peak, &jump);
	double h1 = bin(x, 220, sr), h2 = bin(x, 440, sr), h3 = bin(x, 660, sr), off = bin(x, 330, sr);
	printf("still: peak %.3f, biggest step %.3f, h2/h1 %.3f (want %.3f), off-harmonic %.5f\n", peak, jump, h2 / h1, std::pow(2.0, -c.sigma), off / h1);
	if (std::fabs(h2 / h1 - std::pow(2.0, -c.sigma)) > 0.02 || off / h1 > 0.01) fails++;

	float stillJump = jump;
	x = run(c, sr, 48000, 120.f, &peak, &jump);
	printf("twist sweep ±120: peak %.3f, biggest step %.3f (a still note's saw edge: %.3f)\n", peak, jump, stillJump);
	if (jump > 1.5f * stillJump) fails++;

	Controls s = c;
	s.spin = 5.f;
	x = run(s, sr, 48000);
	double want = 660 + 5 * std::log(3.0);
	printf("spin 5: harmonic 3 at %.2f Hz: %.4f vs at 660: %.4f\n", want, bin(x, want, sr), bin(x, 660, sr));
	if (bin(x, want, sr) < 4 * bin(x, 660, sr)) fails++;

	Controls st = c;
	st.stretch = 1.f;
	x = run(st, sr, 48000);
	want = 220 * std::pow(3.0, 1.08);
	printf("stretch +1: harmonic 3 at %.1f Hz: %.4f vs at 660: %.4f\n", want, bin(x, want, sr), bin(x, 660, sr));
	if (bin(x, want, sr) < 4 * bin(x, 660, sr)) fails++;

	for (int se = 0; se < 3; se++) {
		Controls k = c;
		k.series = se;
		k.ripple = 0.8f;
		k.ripplePhase = 0.3f;
		x = run(k, sr, 24000, 60.f, &peak, &jump);
		printf("series %d + ripple: peak %.3f, h3 %.4f\n", se, peak, bin(x, 660, sr));
	}
	{
		Controls k = c;
		k.series = NO_THIRDS;
		x = run(k, sr, 48000);
		if (bin(x, 660, sr) > 0.001) { printf("no thirds still has harmonic 3\n"); fails++; }
	}

	Controls m = c;
	m.hz = 261.63f;
	Oscillator o;
	Pans p;
	p.set(0.6f);
	int n = (int) sr * 2;
	auto t0 = std::chrono::steady_clock::now();
	float acc = 0;
	for (int i = 0; i < n; i++) {
		if (o.due()) { o.control(m, sr); o.render(p); }
		float l, r;
		o.sample(l, r);
		acc += l;
	}
	double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	printf("one channel at C4: %.2f %% of a core (%g)\n", 100.0 * secs / 2.0, acc * 0);
	printf(fails ? "FAILED %d\n" : "all good\n", fails);
	return fails ? 1 : 0;
}
