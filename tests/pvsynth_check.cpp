// Checks src/PvSynth.hpp, the C++ port of PV Synth's phase vocoder, against what the plugin's own
// Rust tests check (engine.rs, analysis.rs). Not bit for bit: the FFT library differs (pffft here,
// realfft there). Fails on NaN or a check out of bounds. Writes pvsynth.wav: a sine, then the
// same at speed 0.25, frozen, an octave up, smeared, and an octave up with formant kept.
//   clang++ -std=c++11 -O2 -I../Rack-SDK/include -I../Rack-SDK/dep/include -Isrc tests/pvsynth_check.cpp \
//     -L../Rack-SDK -lRack -Wl,-rpath,$PWD/../Rack-SDK -o build/pvsynth_check && build/pvsynth_check build
#include "PvSynth.hpp"
#include <cstdio>
#include <fstream>

using namespace pvs;

static const float SR = 48000.f;
static int failures = 0;

static void check(bool ok, const char* what, double got) {
	std::printf("%s  %-52s %.4f\n", ok ? "ok  " : "FAIL", what, got);
	if (!ok) failures++;
}

static std::vector<float> sine(float hz, int len, float amp = 0.5f) {
	std::vector<float> s(len);
	for (int i = 0; i < len; i++) s[i] = amp * std::sin(TAU_F * hz * i / SR);
	return s;
}

static float rms(const std::vector<float>& x, size_t from = 0) {
	double e = 0;
	for (size_t i = from; i < x.size(); i++) e += (double) x[i] * x[i];
	return (float) std::sqrt(e / std::max<size_t>(1, x.size() - from));
}

// Frequency by zero crossings.
static float zcHz(const std::vector<float>& x, size_t from = 0) {
	int n = 0;
	for (size_t i = from + 1; i < x.size(); i++)
		if ((x[i - 1] < 0.f) != (x[i] < 0.f)) n++;
	return n * SR / 2.f / (x.size() - from);
}

static bool finite(const std::vector<float>& x) {
	for (float v : x)
		if (!std::isfinite(v)) return false;
	return true;
}

struct Rig {
	Engine e;
	std::unique_ptr<Analysis> a, b;
	explicit Rig(const std::vector<float>& sig, int fft = 2048) {
		a = Analysis::compute({sig}, fft, SR);
		e.setA(a.get());
	}
	~Rig() {
		e.setA(nullptr);
		e.setB(nullptr);
	}
	std::vector<float> play(const HopParams& p, const VoiceControls& vc, int len) {
		e.start(0, p, vc, 0.f);
		std::vector<float> out(len);
		for (int i = 0; i < len; i++) {
			float l, r;
			e.next(0, p, vc, l, r);
			out[i] = l;
		}
		return out;
	}
};

static void writeWav(const std::string& path, const std::vector<float>& x) {
	std::ofstream f(path, std::ios::binary);
	auto u32 = [&](uint32_t v) { f.write((const char*) &v, 4); };
	auto u16 = [&](uint16_t v) { f.write((const char*) &v, 2); };
	f.write("RIFF", 4);
	u32(36 + x.size() * 4);
	f.write("WAVEfmt ", 8);
	u32(16);
	u16(3);
	u16(1);
	u32((uint32_t) SR);
	u32((uint32_t) SR * 4);
	u16(4);
	u16(32);
	f.write("data", 4);
	u32(x.size() * 4);
	f.write((const char*) x.data(), x.size() * 4);
}

int main(int argc, char** argv) {
	const int LEN = (int) SR * 2;
	std::vector<float> sig = sine(440.f, LEN);
	std::vector<float> wav = sig;
	const float level = rms(sig);

	{
		Rig r(sig);
		HopParams p;
		VoiceControls vc;
		auto out = r.play(p, vc, LEN);
		check(finite(out), "speed 1: no NaN", 0);
		check(std::fabs(zcHz(out, 4096) - 440.f) < 3.f, "speed 1: pitch 440 Hz", zcHz(out, 4096));
		check(std::fabs(rms(out, 4096) / level - 1.f) < 0.05f, "speed 1: level (ratio to the sample)", rms(out, 4096) / level);
	}
	{
		Rig r(sig);
		HopParams p;
		VoiceControls vc;
		vc.speed = 0.25f;
		auto out = r.play(p, vc, LEN);
		check(std::fabs(zcHz(out, 4096) - 440.f) < 3.f, "speed 0.25: pitch stays", zcHz(out, 4096));
		check(std::fabs(rms(out, 4096) / level - 1.f) < 0.06f, "speed 0.25: level", rms(out, 4096) / level);
		wav.insert(wav.end(), out.begin(), out.end());
	}
	{
		Rig r(sig);
		HopParams p;
		p.freeze = true;
		VoiceControls vc;
		vc.position = 0.5f;
		auto out = r.play(p, vc, LEN);
		check(std::fabs(zcHz(out, 4096) - 440.f) < 3.f, "freeze: pitch holds", zcHz(out, 4096));
		check(std::fabs(rms(out, 4096) / level - 1.f) < 0.06f, "freeze: level holds", rms(out, 4096) / level);
		wav.insert(wav.end(), out.begin(), out.end());
	}
	{
		Rig r(sig);
		HopParams p;
		VoiceControls vc;
		vc.ratio = 2.f;
		auto out = r.play(p, vc, LEN);
		// The plugin's engine gives 873.78 Hz and 0.6512 here (same sine, note at 0, transients 0.5):
		// a sine shifted while it moves loses some level to its frame-to-frame phase steps.
		check(std::fabs(zcHz(out, 4096) - 873.78f) < 1.f, "ratio 2: same pitch as the plugin (873.78)", zcHz(out, 4096));
		check(std::fabs(rms(out, 4096) / level - 0.6512f) < 0.01f, "ratio 2: same level as the plugin (0.6512)", rms(out, 4096) / level);
		wav.insert(wav.end(), out.begin(), out.end());
	}
	{
		// The plugin's own transposition test: 4096, frozen at the middle, a fifth up.
		Rig r(sine(440.f, (int) SR), 4096);
		HopParams p;
		p.freeze = true;
		VoiceControls vc;
		vc.position = 0.5f;
		vc.ratio = std::pow(2.f, 7.f / 12.f);
		auto out = r.play(p, vc, 50000);
		check(std::fabs(zcHz(out, 2048) - 440.f * vc.ratio) < 4.f, "fifth up, frozen, 4096: pitch", zcHz(out, 2048));
		check(rms(out, 2048) > 0.25f, "fifth up, frozen, 4096: rms over 0.25", rms(out, 2048));
	}
	{
		Rig r(sig);
		HopParams p;
		VoiceControls vc;
		vc.smear = 1.f;
		auto out = r.play(p, vc, LEN);
		float ratio = rms(out, 4096) / level;
		check(finite(out) && ratio > 0.5f && ratio < 1.5f, "full smear keeps energy", ratio);
		wav.insert(wav.end(), out.begin(), out.end());
	}
	{
		// A vowel-ish tone two octaves up keeps its level with formants kept.
		std::vector<float> v(LEN, 0.f);
		for (int h = 1; h <= 30; h++) {
			float hz = 110.f * h;
			float g = 0.2f / h * (1.f + 3.f * std::exp(-std::pow((hz - 700.f) / 200.f, 2.f)));
			for (int i = 0; i < LEN; i++) v[i] += g * std::sin(TAU_F * hz * i / SR);
		}
		Rig r(v);
		HopParams p;
		VoiceControls vc;
		vc.ratio = 2.f;
		auto out = r.play(p, vc, LEN);
		float ratio = rms(out, 4096) / rms(v);
		check(finite(out) && ratio > 0.6f && ratio < 1.5f, "harmonic tone up an octave, formant kept: level", ratio);
		vc.formant = 12.f;
		auto moved = r.play(p, vc, LEN);
		check(finite(moved) && rms(moved, 4096) > 0.05f, "formant +12: still sounds", rms(moved, 4096));
		wav.insert(wav.end(), out.begin(), out.end());
	}
	{
		// Morph 0 is just A; morph 1 towards a B an octave up.
		Rig r(sig);
		std::vector<float> s2 = sine(880.f, LEN);
		r.b = Analysis::compute({s2}, 2048, SR);
		r.e.setB(r.b.get());
		HopParams p;
		VoiceControls vc;
		auto a0 = r.play(p, vc, LEN);
		check(std::fabs(zcHz(a0, 4096) - 440.f) < 3.f, "morph 0: just A", zcHz(a0, 4096));
		vc.morph = 1.f;
		auto b1 = r.play(p, vc, LEN);
		check(std::fabs(zcHz(b1, 4096) - 880.f) < 6.f, "morph 1: B", zcHz(b1, 4096));
		vc.morph = 0.5f;
		auto half = r.play(p, vc, LEN);
		float ratio = rms(half, 4096) / level;
		check(finite(half) && ratio > 0.7f && ratio < 1.3f, "morph 0.5: no dip", ratio);
	}
	{
		// One shot: ends and goes silent.
		Rig r(sig);
		HopParams p;
		p.loopMode = ONE_SHOT;
		VoiceControls vc;
		vc.speed = 4.f;
		auto out = r.play(p, vc, LEN);
		check(rms(std::vector<float>(out.end() - 4800, out.end())) < 1e-6f, "one shot at speed 4: silent at the end", rms(std::vector<float>(out.end() - 4800, out.end())));
		check(!r.e.voices[0].active, "one shot: voice done", 0);
	}
	{
		// Ping-pong and a loop region keep the playhead inside it.
		Rig r(sig);
		HopParams p;
		p.loopMode = PING_PONG;
		p.loopStart = 0.3f;
		p.loopEnd = 0.6f;
		VoiceControls vc;
		vc.position = 0.4f;
		vc.speed = 3.f;
		r.e.start(0, p, vc, 0.f);
		float lo = 1, hi = 0;
		for (int i = 0; i < LEN; i++) {
			float l, rr;
			r.e.next(0, p, vc, l, rr);
			float pos = r.e.position(0);
			lo = std::min(lo, pos);
			hi = std::max(hi, pos);
		}
		check(lo >= 0.299f && hi <= 0.601f && hi - lo > 0.25f, "ping-pong stays in the loop and covers it", hi - lo);
	}
	{
		// Restarting a sounding voice doesn't click.
		Rig r(sig);
		HopParams p;
		VoiceControls vc;
		auto out = r.play(p, vc, 24000);
		vc.position = 0.7f;
		r.e.start(0, p, vc, 1.f);
		float maxJump = 0.f, prev = out.back();
		for (int i = 0; i < 4800; i++) {
			float l, rr;
			r.e.next(0, p, vc, l, rr);
			maxJump = std::max(maxJump, std::fabs(l - prev));
			prev = l;
		}
		float sineStep = 0.5f * TAU_F * 440.f / SR;
		check(maxJump < 2.f * sineStep + 0.02f, "restart: no click (largest step)", maxJump);
	}

	std::string dir = argc > 1 ? argv[1] : ".";
	writeWav(dir + "/pvsynth.wav", wav);
	std::printf("%s\n", failures ? "FAILED" : "all ok");
	return failures ? 1 : 0;
}
