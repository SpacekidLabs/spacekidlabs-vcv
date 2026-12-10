// Writes the same runs as the Rust reference (see tests/README.md) as raw f32, to compare.
// Build: clang++ -std=c++17 -O2 -ffp-contract=off -Isrc tests/gendy_match.cpp -o build/gendy_match
#include "Gendy.hpp"
#include <cstdio>
#include <cstdlib>
using namespace gendy;

int main(int argc, char** argv) {
	int v = atoi(argv[1]);
	Settings s;
	float f = 220.f;
	switch (v) {
		case 1: s.distribution = GAUSSIAN; break;
		case 2: s.distribution = CAUCHY; break;
		case 3: s.distribution = LOGISTIC; break;
		case 4: s.distribution = HENON; break;
		case 5: s.barrier = WRAP; s.amplitude = 0.9f; s.time = 0.9f; s.rate = 0.9f; break;
		case 6: s.barrier = FOLD; s.amplitude = 0.9f; s.time = 0.9f; s.rate = 0.9f; break;
		case 7: s.points = 3; s.curve = 0.f; break;
		case 8: s.points = 4; s.curve = 1.f; break;
		case 9: s.points = 24; f = 1500.f; break;
		case 10: s.walk.smoothness = 0.7f; s.walk.range = 0.3f; s.rate = 0.8f; break;
		case 11: s.even = true; f = 40.f; break;
		case 12: s.seed = 7; s.distribution = HENON; s.rate = 1.f; s.amplitude = 1.f; s.time = 1.f; break;
		case 13: s.freeze = true; f = 3000.f; break;
		default: break;
	}
	Oscillator o(0x123456789abcull);
	for (int i = 0; i < 400000; i++) {
		if (i == 200000) s.points = std::min(s.points + 5, 24);
		float x = o.sample(f, 192000.f, s);
		fwrite(&x, 4, 1, stdout);
	}
}
