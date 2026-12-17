#pragma once
// ODD DIODE's auto-gain, ported from the plugin (SpacekidLabs/odd-diode src/autogain.rs, as MULTI's
// DIODE strip): a fixed gain from the knobs (never from the signal), so turning Drive, the diodes,
// Bias, the caps or Odd keeps about the loudness of the default sound. It scales the fuzzed sound
// only, before Mix. Tables measured on the plugin's drum + chord clip; re-measure there
// (cargo test --release --lib autogain_table -- --ignored --nocapture) and paste them in here.
#include <algorithm>
#include <cmath>

namespace odddiode {
namespace autogain {

static const float DRIVE_STEP = 6.f;
static const float CAPS[5] = {1.f, 5.f, 22.f, 68.f, 150.f};
static const float REF = -16.95f;
static const float DIODE[3][3][7] = {
    {{-25.05f, -19.20f, -14.32f, -10.90f, -8.78f, -7.49f, -6.63f} , {-23.35f, -18.09f, -13.71f, -10.60f, -8.64f, -7.39f, -6.51f} , {-30.86f, -24.94f, -19.50f, -14.62f, -10.82f, -8.36f, -7.07f} },
    {{-23.43f, -18.17f, -13.78f, -10.64f, -8.66f, -7.41f, -6.51f} , {-19.83f, -15.86f, -12.82f, -10.55f, -8.82f, -7.45f, -6.32f} , {-31.05f, -25.70f, -20.43f, -15.15f, -10.95f, -8.32f, -7.00f} },
    {{-30.86f, -24.92f, -19.44f, -14.56f, -10.76f, -8.34f, -7.05f} , {-30.96f, -25.58f, -20.28f, -15.04f, -10.87f, -8.29f, -6.97f} , {-34.30f, -28.30f, -22.30f, -16.42f, -11.83f, -8.92f, -7.38f} },
};
static const float BIAS[3][3][7][4] = {
    {{{-4.97f, -0.64f, -0.59f, -4.84f}, {-7.54f, -1.45f, -1.48f, -7.52f}, {-5.66f, -1.36f, -1.40f, -5.79f}, {-2.96f, -0.79f, -0.83f, -3.05f}, {-1.14f, -0.30f, -0.32f, -1.16f}, {-0.32f, -0.07f, -0.09f, -0.34f}, {-0.07f, -0.02f, -0.02f, -0.08f}}, {{-13.00f, -11.45f, 1.12f, -3.15f}, {-16.36f, -9.04f, 0.72f, -5.17f}, {-11.06f, -4.72f, 0.46f, -3.30f}, {-5.09f, -2.06f, 0.23f, -1.42f}, {-1.89f, -0.71f, 0.09f, -0.44f}, {-0.55f, -0.19f, 0.03f, -0.09f}, {-0.14f, -0.05f, 0.01f, -0.01f}}, {{1.52f, 0.41f, -0.59f, -4.84f}, {0.50f, 0.18f, -1.55f, -7.58f}, {0.72f, 0.55f, -1.93f, -6.42f}, {0.94f, 0.76f, -1.62f, -4.20f}, {0.70f, 0.55f, -0.94f, -2.17f}, {0.30f, 0.23f, -0.36f, -0.84f}, {0.08f, 0.06f, -0.11f, -0.26f}}},
    {{{-3.21f, 1.15f, -11.31f, -12.79f}, {-5.11f, 0.80f, -9.24f, -16.21f}, {-3.19f, 0.54f, -4.80f, -11.45f}, {-1.35f, 0.27f, -2.11f, -5.23f}, {-0.40f, 0.12f, -0.72f, -1.88f}, {-0.07f, 0.04f, -0.20f, -0.57f}, {-0.01f, 0.01f, -0.05f, -0.14f}}, {{-10.96f, -9.32f, -9.27f, -10.83f}, {-12.99f, -6.31f, -6.38f, -12.93f}, {-8.10f, -2.92f, -3.00f, -8.12f}, {-3.47f, -1.02f, -1.04f, -3.58f}, {-1.13f, -0.28f, -0.30f, -1.15f}, {-0.29f, -0.07f, -0.08f, -0.31f}, {-0.07f, -0.02f, -0.02f, -0.07f}}, {{3.25f, 2.15f, -11.32f, -12.79f}, {2.81f, 2.39f, -9.33f, -16.30f}, {3.09f, 2.40f, -5.41f, -12.39f}, {2.46f, 1.72f, -2.77f, -6.24f}, {1.39f, 0.93f, -1.29f, -2.80f}, {0.52f, 0.33f, -0.46f, -1.03f}, {0.14f, 0.09f, -0.14f, -0.32f}}},
    {{{-4.98f, -0.65f, 0.52f, 1.69f}, {-7.63f, -1.54f, 0.21f, 0.58f}, {-6.33f, -1.89f, 0.55f, 0.70f}, {-4.08f, -1.57f, 0.74f, 0.89f}, {-2.12f, -0.91f, 0.52f, 0.65f}, {-0.85f, -0.36f, 0.22f, 0.27f}, {-0.25f, -0.10f, 0.06f, 0.07f}}, {{-13.00f, -11.45f, 2.17f, 3.33f}, {-16.49f, -9.16f, 2.35f, 2.80f}, {-11.96f, -5.27f, 2.34f, 3.01f}, {-5.98f, -2.69f, 1.69f, 2.40f}, {-2.74f, -1.27f, 0.89f, 1.33f}, {-1.05f, -0.47f, 0.33f, 0.50f}, {-0.31f, -0.13f, 0.09f, 0.13f}}, {{1.52f, 0.40f, 0.51f, 1.68f}, {0.41f, 0.09f, 0.15f, 0.52f}, {0.08f, 0.02f, 0.04f, 0.12f}, {-0.32f, -0.07f, -0.09f, -0.35f}, {-0.39f, -0.09f, -0.12f, -0.44f}, {-0.24f, -0.06f, -0.06f, -0.25f}, {-0.08f, -0.02f, -0.03f, -0.10f}}},
};
static const float CAP_UP[5] = {0.00f, 0.01f, 0.00f, -0.05f, -0.20f};
static const float CAP_DOWN[5] = {0.00f, 0.01f, 0.00f, -0.05f, -0.21f};
static const float HARM[13] = {-32.78f, -32.53f, -32.42f, -30.13f, -24.52f, -19.95f, -17.21f, -15.16f, -12.88f, -11.30f, -10.08f, -9.18f, -8.42f};
static const float ALIKE[3][3][7] = {
    {{0.54f, 0.53f, 0.42f, 0.29f, 0.22f, 0.19f, 0.17f}, {0.51f, 0.47f, 0.38f, 0.28f, 0.22f, 0.19f, 0.18f}, {0.54f, 0.54f, 0.48f, 0.43f, 0.32f, 0.21f, 0.18f}},
    {{0.50f, 0.47f, 0.38f, 0.27f, 0.22f, 0.19f, 0.18f}, {0.45f, 0.37f, 0.30f, 0.26f, 0.23f, 0.21f, 0.19f}, {0.50f, 0.47f, 0.46f, 0.45f, 0.33f, 0.22f, 0.18f}},
    {{0.54f, 0.54f, 0.49f, 0.44f, 0.32f, 0.22f, 0.18f}, {0.51f, 0.48f, 0.47f, 0.46f, 0.34f, 0.22f, 0.18f}, {0.54f, 0.54f, 0.54f, 0.54f, 0.37f, 0.23f, 0.18f}},
};
static const float ALIKE_H[13] = {-1.14f, -1.11f, -1.08f, -0.88f, -0.49f, -0.16f, 0.00f, 0.14f, 0.29f, 0.38f, 0.45f, 0.48f, 0.50f};

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

inline float capDb(const float table[5], float nf) {
	float c = std::max(CAPS[0], std::min(nf, CAPS[4]));
	int i = 0;
	for (int k = 3; k >= 0; k--)
		if (c >= CAPS[k]) {
			i = k;
			break;
		}
	float t = std::log(c / CAPS[i]) / std::log(CAPS[i + 1] / CAPS[i]);
	return lerp(table[i], table[i + 1], t);
}

inline float biasDb(const float table[7][4], float d, float biasPct) {
	int di = std::min((int) std::floor(d), 5);
	auto at = [&](int i, int j) { return j < 2 ? table[i][j] : j == 2 ? 0.f : table[i][j - 1]; };
	float p = std::max(0.f, std::min((biasPct + 100.f) / 50.f, 4.f));
	int pi = std::min((int) std::floor(p), 3);
	auto row = [&](int i) { return lerp(at(i, pi), at(i, pi + 1), p - (float) pi); };
	return lerp(row(di), row(di + 1), d - (float) di);
}

// The auto-gain in dB for the knobs as they show (up/down: 0 silicon, 1 germanium, 2 LED; caps in nF).
inline float autoDb(int up, int down, float driveDb, float blendPct, float upCap, float downCap, float biasPct, float hDriveDb) {
	up = std::min(std::max(up, 0), 2);
	down = std::min(std::max(down, 0), 2);
	float d = std::max(0.f, std::min(driveDb / DRIVE_STEP, 6.f));
	int di = std::min((int) std::floor(d), 5);
	auto byDrive = [&](const float t[7]) { return lerp(t[di], t[di + 1], d - (float) di); };
	float diode = byDrive(DIODE[up][down]) + biasDb(BIAS[up][down], d, biasPct) + capDb(CAP_UP, upCap) + capDb(CAP_DOWN, downCap);
	float h = std::max(0.f, std::min(hDriveDb / 2.f, 12.f));
	int hi = std::min((int) std::floor(h), 11);
	float harm = lerp(HARM[hi], HARM[hi + 1], h - (float) hi);
	float alike = byDrive(ALIKE[up][down]) + lerp(ALIKE_H[hi], ALIKE_H[hi + 1], h - (float) hi);
	alike = std::max(-1.f, std::min(alike, 1.f));
	float blend = std::max(0.f, std::min(blendPct / 100.f, 1.f));
	float a = (1.f - blend) * std::pow(10.f, diode / 20.f);
	float c = blend * std::pow(10.f, harm / 20.f);
	float pw = std::max(a * a + c * c + 2.f * alike * a * c, 1e-12f);
	return std::max(-24.f, std::min(REF - 10.f * std::log10(pw), 24.f));
}

inline float autoGain(int up, int down, float driveDb, float blendPct, float upCap, float downCap, float biasPct, float hDriveDb) {
	return std::pow(10.f, autoDb(up, down, driveDb, blendPct, upCap, downCap, biasPct, hDriveDb) / 20.f);
}

} // namespace autogain
} // namespace odddiode
