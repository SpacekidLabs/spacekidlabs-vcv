// MARBLE's engine: one dropped marble. No Rack code here, so tests/marble_check.cpp can run it.
//
// A drop plans its whole run at once (the knobs are read at the drop, so a run always settles
// the way it started): the first hit comes one Drop gap after the drop, and every gap after
// that is Bounce times the one before, like the GRAVITY ear test the module was picked from.
// Each hit is softer by sqrt(Bounce): a bouncier marble keeps its energy longer. The run ends when the gaps get
// shorter than MIN_GAP or the hits quieter than MIN_LEVEL.
//
// Sync: with a grid (seconds per step), every hit is moved to the nearest step, and hits that
// land on a step already taken are dropped, so a synced marble settles in ratchets of the tempo.
#pragma once
#include <cmath>

namespace marble {

static const int MAX_HITS = 64;
static const float MIN_GAP = 0.006f;    // seconds: closer than this the marble is resting
static const float MIN_LEVEL = 0.03f;   // about -30 dB
// Drop knob 0..1 -> first gap, exponential from 15 ms to 2 s.
static const float DROP_MIN = 0.015f, DROP_MAX = 2.f;
// Bounce knob 0..1 -> gap ratio.
static const float BOUNCE_MIN = 0.45f, BOUNCE_MAX = 0.95f;

inline float dropSeconds(float knob) {
	knob = knob < 0.f ? 0.f : (knob > 1.f ? 1.f : knob);
	return DROP_MIN * std::pow(DROP_MAX / DROP_MIN, knob);
}
inline float bounceRatio(float knob) {
	knob = knob < 0.f ? 0.f : (knob > 1.f ? 1.f : knob);
	return BOUNCE_MIN + (BOUNCE_MAX - BOUNCE_MIN) * knob;
}

struct Run {
	float times[MAX_HITS];   // seconds after the drop
	float levels[MAX_HITS];  // 0..1
	int count = 0;
	float firstGap = 0.f, ratio = 0.f;
};

// Plans one run. grid <= 0 means free (no sync). hitOnDrop adds a full hit at the drop itself.
inline void plan(Run& run, float firstGap, float ratio, float grid, bool hitOnDrop) {
	run.count = 0;
	run.firstGap = firstGap;
	run.ratio = ratio;
	float level = 1.f;
	float levelStep = std::sqrt(ratio);
	if (hitOnDrop) {
		run.times[0] = 0.f;
		run.levels[0] = 1.f;
		run.count = 1;
		level = levelStep;
	}
	float t = 0.f, gap = firstGap;
	float lastStep = hitOnDrop ? 0.f : -1.f;
	while (run.count < MAX_HITS && gap >= MIN_GAP && level >= MIN_LEVEL) {
		t += gap;
		float at = t;
		bool keep = true;
		if (grid > 0.f) {
			float step = std::round(t / grid);
			if (step <= lastStep) keep = false;
			else {
				lastStep = step;
				at = step * grid;
			}
		}
		if (keep) {
			run.times[run.count] = at;
			run.levels[run.count] = level;
			run.count++;
		}
		// Once the gaps are shorter than half a step nothing more can land on a new step.
		if (grid > 0.f && gap * ratio < grid * 0.5f) break;
		gap *= ratio;
		level *= levelStep;
	}
}

struct Marble {
	Run run;
	double time = 0.0;   // seconds since the drop
	int next = 0;        // next hit in run
	bool active = false;
	float level = 0.f;   // the last hit's level, held

	void drop(float firstGap, float ratio, float grid, bool hitOnDrop) {
		plan(run, firstGap, ratio, grid, hitOnDrop);
		time = 0.0;
		next = 0;
		active = run.count > 0;
	}

	// Moves time on by dt; returns true if a hit lands in this step (its level is in `level`).
	bool step(float dt) {
		if (!active) return false;
		bool hit = false;
		// Only one hit per step: at audio rate the gaps are far longer than a sample.
		if (next < run.count && time >= run.times[next]) {
			level = run.levels[next];
			next++;
			hit = true;
		}
		time += dt;
		if (next >= run.count) active = false;
		return hit;
	}

	// Seconds the whole run lasts (to the last hit).
	float length() const { return run.count ? run.times[run.count - 1] : 0.f; }
};

} // namespace marble
