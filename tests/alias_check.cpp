// Checks src/Alias.hpp: folds stay in 0…rate/2, a note sounds at a sane level, silence when the
// rate sweeps hard there are no clicks (sample-to-sample jumps stay small), and CPU per channel.
#include "Alias.hpp"
#include <cstdio>
#include <chrono>
#include <cmath>
using namespace alias;
int main() {
	int bad = 0;
	for (int i = 0; i < 20000; i++) { float x = fold(i * 7.3f, 1490.f); if (x < 0 || x > 745.f) bad++; }
	printf("fold out of range: %d\n", bad);
	const float sr = 48000.f;
	Oscillator o; o.shape(0.8f, 0.4f);
	float peak = 0, jump = 0, pl = 0; double sum = 0; int n = sr * 2;
	auto t0 = std::chrono::steady_clock::now();
	for (int i = 0; i < n; i++) {
		if (o.due()) {
			float t = i / sr;
			float rate = 7.68f * 220.f * std::exp2(2.f * std::sin(t * 3.f)); // hard sweep, ±2 oct
			o.retarget(220.f, std::fmin(std::fmax(rate, MIN_RATE), sr), sr);
		}
		float l, r; o.sample(l, r);
		if (!std::isfinite(l) || !std::isfinite(r)) { printf("NaN at %d\n", i); return 1; }
		peak = std::fmax(peak, std::fabs(l)); if (i) jump = std::fmax(jump, std::fabs(l - pl)); pl = l; sum += l * l;
	}
	double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	printf("peak %.3f  rms %.3f  biggest step %.3f\n", peak, std::sqrt(sum / n), jump);
	printf("one channel: %.2f %% of a core\n", 100.0 * secs / 2.0);
	return bad ? 1 : 0;
}
