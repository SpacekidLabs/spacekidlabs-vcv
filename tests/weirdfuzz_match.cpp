// Renders src/WeirdFuzz.hpp for the same settings as tests/weird-fuzz-ref (see tests/README.md).
#include "WeirdFuzz.hpp"
#include <cstdio>
#include <cstdlib>
using namespace weirdfuzz;

int main(int argc, char** argv) {
	int v = atoi(argv[1]);
	float sr = v == 9 ? 44100.f : v == 10 ? 96000.f : 48000.f;
	Controls c;
	switch (v) {
		case 1: c.spot = 0.15f; c.tight = 0.95f; c.crunch = 11.f; c.twice = true; break;
		case 2: c.tight = 0.f; c.order = 1.f; c.crunch = 14.f; break;
		case 3: c.spot = 0.5f; c.tight = 0.75f; c.crunch = 0.f; c.bit = true; c.bitRate = 3000.f; break;
		case 4: c.mode = RESTART; c.twice = true; c.ge = true; break;
		case 5: c.mode = BACK; c.turn = 0.3f; c.order = 0.5f; c.mix = 0.6f; break;
		case 6: c.tight = 0.f; c.crunch = 0.f; break;
		case 8: c.twice = true; c.bit = true; c.ge = true; break;
		default: break;
	}
	Engine e(sr);
	if (v != 7) e.settle(c);
	int n = (int) (sr * 3.f);
	for (int i = 0; i < n; i++) {
		float tt = (float) i / sr;
		if (v == 7 || v == 9 || v == 10) {
			c.mode = (Mode) ((int) (tt * 2.f) % 3);
			c.spot = fract(tt * 0.7f);
			c.speed = 1.f + tt;
			c.turn = 0.05f + 0.3f * tt;
			c.crunch = 10.f - 10.f * std::cos(wound::TAU_F32 * tt / 1.5f);
			c.order = tt > 0.8f && tt < 1.2f ? 0.f : 0.7f;
			c.twice = (int) (tt * 3.f) % 2 == 1;
			c.bit = (int) (tt * 5.f) % 3 == 1;
			c.bitRate = 1000.f + 4000.f * tt;
			c.ge = tt > 1.4f;
			c.mix = tt > 2.f ? 0.5f : 1.f;
		}
		float on = tt < 1.f || tt > 1.7f ? 1.f : 0.f;
		float l = on * (0.5f * (fract(55.f * tt) * 2.f - 1.f) + 0.2f * std::sin(wound::TAU_F32 * 330.f * tt));
		float r = on * 0.8f * std::exp(-2.f * tt) * (fract(82.5f * tt) * 2.f - 1.f);
		Frame y = e.process(Frame(l, r), v == 8 ? 1 : 2, c);
		float all[4] = {y[0], v == 8 ? y[0] : y[1], e.dryNow[0], e.dryNow[1]};
		fwrite(all, sizeof(float), 4, stdout);
	}
}
