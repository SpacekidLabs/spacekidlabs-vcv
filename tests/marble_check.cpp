// MARBLE engine checks (no Rack needed):
//   c++ -std=c++11 -O2 -I src tests/marble_check.cpp -o /tmp/marble_check && /tmp/marble_check
// 1. A free run matches the GRAVITY ear test's maths (render2.py gravity(): first gap 0.33 beat
//    at 124 BPM, each gap x Bounce).
// 2. Levels fall by sqrt(Bounce) per hit; the run stops at MIN_GAP / MIN_LEVEL.
// 3. A synced run lands on the grid, never twice on one step, and stays in time order.
// 4. Stepping sample by sample fires every planned hit once, at the right sample.
#include "Marble.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
	using namespace marble;
	const float BEAT = 60.f / 124.f;
	Run r;
	plan(r, BEAT * 0.33f, 0.7f, 0.f, false);
	float t = 0.f, gap = BEAT * 0.33f;
	for (int i = 0; i < r.count; i++) {
		t += gap;
		CHECK(std::fabs(r.times[i] - t) < 1e-5f, "free hit %d at %f, want %f", i, r.times[i], t);
		CHECK(std::fabs(r.levels[i] - std::pow(std::sqrt(0.7f), (float) i)) < 1e-5f, "level %d", i);
		gap *= 0.7f;
	}
	CHECK(r.count >= 8 && r.count < MAX_HITS, "free run has %d hits", r.count);
	std::printf("free run, Bounce 0.70, first gap %.0f ms: %d hits over %.0f ms\n", BEAT * 330.f, r.count,
		r.times[r.count - 1] * 1000.f);

	// a long bouncy run hits the level floor before the gap floor
	plan(r, 2.f, 0.95f, 0.f, false);
	CHECK(r.levels[r.count - 1] >= MIN_LEVEL && r.count <= MAX_HITS, "bouncy run ends quietly");
	std::printf("bouncy run, Bounce 0.95, first gap 2 s: %d hits over %.1f s\n", r.count, r.times[r.count - 1]);

	// hit on drop
	plan(r, 0.2f, 0.7f, 0.f, true);
	CHECK(r.times[0] == 0.f && r.levels[0] == 1.f && std::fabs(r.times[1] - 0.2f) < 1e-6f, "hit on drop");

	// synced: grid = a 16th at 124 BPM
	float grid = BEAT / 4.f;
	plan(r, BEAT, 0.7f, grid, false);
	for (int i = 0; i < r.count; i++) {
		float steps = r.times[i] / grid;
		CHECK(std::fabs(steps - std::round(steps)) < 1e-4f, "synced hit %d off grid", i);
		if (i) CHECK(r.times[i] > r.times[i - 1] + grid * 0.5f, "synced hits %d and %d share a step", i - 1, i);
	}
	std::printf("synced run, 16ths, first gap 1 beat: steps");
	for (int i = 0; i < r.count; i++) std::printf(" %.0f", r.times[i] / grid);
	std::printf("\n");

	// stepping at 48 kHz
	const float SR = 48000.f;
	Marble m;
	m.drop(0.1f, 0.6f, 0.f, false);
	Run want = m.run;
	int fired = 0;
	for (int s = 0; s < (int) (SR * 2) && (m.active || fired == 0); s++) {
		if (m.step(1.f / SR)) {
			float at = s / SR;
			CHECK(std::fabs(at - want.times[fired]) <= 1.f / SR + 1e-6f, "hit %d at %f, planned %f", fired, at, want.times[fired]);
			CHECK(m.level == want.levels[fired], "hit %d level", fired);
			fired++;
		}
	}
	CHECK(fired == want.count, "fired %d of %d hits", fired, want.count);
	CHECK(!m.active, "marble rests after its run");

	// restart mid-run
	m.drop(0.1f, 0.6f, 0.f, false);
	for (int s = 0; s < 6000; s++) m.step(1.f / SR);
	m.drop(0.1f, 0.6f, 0.f, false);
	CHECK(m.next == 0 && m.time == 0.0 && m.active, "restart picks the marble up");

	std::printf(failures ? "%d FAILED\n" : "all MARBLE checks pass\n", failures);
	return failures ? 1 : 0;
}
