// Runs the PV SYNTH module itself (src/PvSynthModule.cpp) without Rack's window: loads a WAV through
// its worker thread, waits for the analysis to reach the audio thread, then plays it the way a
// patch would and writes what comes out. Checks the glue the engine check (pvsynth_check) can't:
// loading, the hand-off, gates, the envelope, polyphony, RESET, sample B, and swapping A while it plays.
//   0-3 s   ungated, POSITION 0.2, SPEED 1 (one voice drones)
//   3-6 s   gated chord of 3 channels (0, 7, 12 semitones), gate off at 5 s: must fall silent
//   6-9 s   ungated, frozen, SMEAR 0.5, FORMANT +5
//   9-12 s  ungated, MORPH 1 into B, then A swapped for B while playing
//   clang++ -std=c++11 -O2 -I../Rack-SDK/include -I../Rack-SDK/dep/include -Isrc tests/pvsynth_module_check.cpp \
//     -L../Rack-SDK -lRack -o build/pvsynth_module_check
//   DYLD_LIBRARY_PATH=../Rack-SDK build/pvsynth_module_check a.wav b.wav out.wav
#include "../src/PvSynthModule.cpp"
#include <chrono>
#include <cstdio>

Plugin* pluginInstance = nullptr;

static int failures = 0;
static void check(bool ok, const char* what, double got) {
	std::printf("%s  %-56s %.4f\n", ok ? "ok  " : "FAIL", what, got);
	if (!ok) failures++;
}

static bool waitFor(std::function<bool()> done) {
	for (int i = 0; i < 600; i++) {
		if (done()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	return false;
}

int main(int argc, char** argv) {
	if (argc < 4) {
		std::printf("usage: pvsynth_module_check a.wav b.wav out.wav\n");
		return 2;
	}
	const float SR = 48000.f;
	auto m = std::unique_ptr<PvSynth>(new PvSynth);
	Module::SampleRateChangeEvent sre;
	sre.sampleRate = SR;
	sre.sampleTime = 1.f / SR;
	m->sampleRate = SR;
	check(m->loadFile(true, argv[1]), "loads A", 1);
	check(m->loadFile(false, argv[2]), "loads B", 1);

	Module::ProcessArgs args;
	args.sampleRate = SR;
	args.sampleTime = 1.f / SR;
	args.frame = 0;
	std::vector<float> L, R;
	auto run = [&](int frames) {
		for (int i = 0; i < frames; i++) {
			m->process(args);
			args.frame++;
			// what a 3-channel mix-down would hear
			float l = 0, r = 0;
			for (int c = 0; c < m->outputs[PvSynth::OUT_L_OUTPUT].getChannels(); c++) {
				l += m->outputs[PvSynth::OUT_L_OUTPUT].getVoltage(c);
				r += m->outputs[PvSynth::OUT_R_OUTPUT].getVoltage(c);
			}
			L.push_back(l / 5.f);
			R.push_back(r / 5.f);
		}
	};
	auto rmsOf = [&](size_t from, size_t to) {
		double e = 0;
		bool finite = true;
		for (size_t i = from; i < to; i++) {
			e += (double) L[i] * L[i];
			finite = finite && std::isfinite(L[i]) && std::isfinite(R[i]);
		}
		return finite ? (float) std::sqrt(e / (to - from)) : -1.f;
	};

	// R patched (stereo), the engine thread waits for the analysis
	// what a cable does (setChannels leaves an unpatched port at 0)
	m->outputs[PvSynth::OUT_L_OUTPUT].channels = 1;
	m->outputs[PvSynth::OUT_R_OUTPUT].channels = 1;
	bool arrived = waitFor([&] {
		m->process(args);
		m->emptyTrash();
		return m->hasA.load() && m->hasB.load();
	});
	check(arrived, "analysis of A and B reached the audio thread", arrived);

	m->params[PvSynth::POSITION_PARAM].setValue(0.2f);
	run((int) SR * 3);
	float drone = rmsOf(SR * 0.5, SR * 3);
	check(drone > 0.01f, "0-3 s ungated drone sounds", drone);

	// gated chord
	m->inputs[PvSynth::GATE_INPUT].channels = 3;
	m->inputs[PvSynth::VOCT_INPUT].channels = 3;
	const float notes[3] = {0.f, 7.f / 12.f, 1.f};
	for (int c = 0; c < 3; c++) {
		m->inputs[PvSynth::VOCT_INPUT].setVoltage(notes[c], c);
		m->inputs[PvSynth::GATE_INPUT].setVoltage(10.f, c);
	}
	run((int) SR * 2);
	check(m->outputs[PvSynth::OUT_L_OUTPUT].getChannels() == 3, "chord: 3 output channels", m->outputs[PvSynth::OUT_L_OUTPUT].getChannels());
	float chord = rmsOf(SR * 3.2, SR * 5);
	check(chord > drone, "chord louder than one voice", chord);
	for (int c = 0; c < 3; c++) m->inputs[PvSynth::GATE_INPUT].setVoltage(0.f, c);
	run((int) SR * 1);
	float after = rmsOf(SR * 5.6, SR * 6);
	check(after >= 0.f && after < 1e-4f, "gate off: silent after the release", after);
	check(!m->engine.voices[0].active, "gate off: voices stopped", 0);

	// ungated again, frozen, smeared, formant moved
	m->inputs[PvSynth::GATE_INPUT].channels = 0;
	m->inputs[PvSynth::VOCT_INPUT].channels = 0;
	m->params[PvSynth::FREEZE_PARAM].setValue(1.f);
	m->params[PvSynth::SMEAR_PARAM].setValue(0.5f);
	m->params[PvSynth::FORMANT_PARAM].setValue(5.f);
	run((int) SR * 3);
	float frozen = rmsOf(SR * 6.5, SR * 9);
	check(frozen > 0.01f, "6-9 s frozen + smear + formant sounds", frozen);

	// morph into B, RESET, then swap A for B while it plays
	m->params[PvSynth::FREEZE_PARAM].setValue(0.f);
	m->params[PvSynth::SMEAR_PARAM].setValue(0.f);
	m->params[PvSynth::FORMANT_PARAM].setValue(0.f);
	m->params[PvSynth::MORPH_PARAM].setValue(1.f);
	m->inputs[PvSynth::RESET_INPUT].channels = 1;
	m->inputs[PvSynth::RESET_INPUT].setVoltage(10.f);
	run((int) SR * 1);
	m->inputs[PvSynth::RESET_INPUT].setVoltage(0.f);
	run((int) SR * 1);
	m->loadFile(true, argv[2]);
	bool swapped = waitFor([&] {
		run(4800);
		m->emptyTrash();
		std::lock_guard<std::mutex> lock(m->fileMutex);
		return m->viewA && !m->viewA->analysing && !m->incomingA.load();
	});
	run((int) SR * 1);
	check(swapped, "A swapped while playing", swapped);
	float morphed = rmsOf(SR * 9.2, L.size());
	check(morphed > 0.01f, "morph + swap: sounds, no NaN", morphed);

	float peak = 0.f;
	for (size_t i = 0; i < L.size(); i++) peak = std::max(peak, std::max(std::fabs(L[i]), std::fabs(R[i])));
	check(peak < 1.3f * 3, "never over the 6 V ceiling", peak);

	// CPU: 16 gated voices for 2 s (unison 1, then 4)
	for (int unison : {1, 2, 4, 1}) {
		m->params[PvSynth::UNISON_PARAM].setValue((float) unison);
		m->inputs[PvSynth::GATE_INPUT].channels = 16;
		m->inputs[PvSynth::VOCT_INPUT].channels = 16;
		for (int c = 0; c < 16; c++) {
			m->inputs[PvSynth::VOCT_INPUT].setVoltage(c / 12.f, c);
			m->inputs[PvSynth::GATE_INPUT].setVoltage(10.f, c);
		}
		size_t keep = L.size();
		auto t0 = std::chrono::steady_clock::now();
		run((int) SR * 2);
		double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		std::printf("info  16 voices, unison %d: %.1f %% of one core\n", unison, secs / 2.0 * 100.0);
		L.resize(keep);
		R.resize(keep);
		for (int c = 0; c < 16; c++) m->inputs[PvSynth::GATE_INPUT].setVoltage(0.f, c);
		run((int) SR);
		L.resize(keep);
		R.resize(keep);
	}

	// stereo float WAV
	std::ofstream f(argv[3], std::ios::binary);
	auto u32 = [&](uint32_t v) { f.write((const char*) &v, 4); };
	auto u16 = [&](uint16_t v) { f.write((const char*) &v, 2); };
	uint32_t n = L.size();
	f.write("RIFF", 4);
	u32(36 + n * 8);
	f.write("WAVEfmt ", 8);
	u32(16);
	u16(3);
	u16(2);
	u32((uint32_t) SR);
	u32((uint32_t) SR * 8);
	u16(8);
	u16(32);
	f.write("data", 4);
	u32(n * 8);
	for (uint32_t i = 0; i < n; i++) {
		float l = L[i] * 0.5f, r = R[i] * 0.5f;
		f.write((const char*) &l, 4);
		f.write((const char*) &r, 4);
	}
	m.reset();
	std::printf("%s\n", failures ? "FAILED" : "all ok");
	return failures ? 1 : 0;
}
