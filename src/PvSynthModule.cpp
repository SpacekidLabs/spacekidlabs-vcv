// PV SYNTH for VCV Rack: PV Synth's phase vocoder as a polyphonic sample voice.
// Panel: NAPKIN sketch "PV SYNTH" v1 (20 HP, picked 2026-12-11), look 1 Bright · cream from
// docs/mockups/pvsynth-looks.html. Knob caps and the screen follow the plugin's Device look.
// Every Rack channel is one voice with its own playhead. GATE restarts it at POSITION and opens
// the attack/release envelope (family recipe); unpatched, the voice runs all the time.
// POSITION moves the playheads live, so at SPEED 0 it scrubs. Drop a WAV on the module to load it.
// Sound: src/PvSynth.hpp, a port of ~/Documents/PVSYNTH's engine.
#include "plugin.hpp"
#include "Kit.hpp"
#include "PvSynth.hpp"
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>
#include <osdialog.h>

using namespace pvs;

static const int PEAKS = 400;

// A decoded file at its own rate, kept so it can be analysed again (new rate or FFT size).
struct Decoded {
	std::vector<std::vector<float>> ch;
	float sampleRate = 48000.f;
	std::string path, name;
	bool truncated = false;
};
using DecodedPtr = std::shared_ptr<const Decoded>;

// What the screen draws of a sample.
struct SampleView {
	std::string name;
	float seconds = 0.f;
	float peakMax[PEAKS] = {}, peakMin[PEAKS] = {};
	bool analysing = true;
};
using ViewPtr = std::shared_ptr<const SampleView>;

static uint32_t le32(const std::vector<uint8_t>& b, size_t i) {
	return b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | ((uint32_t) b[i + 3] << 24);
}

// 16/24/32-bit PCM or 32-bit float WAV, at most two channels and MAX_SECONDS.
static DecodedPtr readWav(const std::string& path, std::string& error) {
	std::ifstream f(path, std::ios::binary);
	std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	std::string file = system::getFilename(path);
	if (b.size() < 44 || memcmp(b.data(), "RIFF", 4) || memcmp(b.data() + 8, "WAVE", 4)) {
		error = "Can't read " + file + " (WAV files only)";
		return nullptr;
	}
	int format = 1, channels = 1, bits = 16;
	double rate = 44100.0;
	size_t i = 12;
	while (i + 8 <= b.size()) {
		size_t len = le32(b, i + 4);
		size_t body = i + 8;
		size_t end = std::min(body + len, b.size());
		if (!memcmp(&b[i], "fmt ", 4) && len >= 16) {
			format = b[body] | (b[body + 1] << 8);
			channels = b[body + 2] | (b[body + 3] << 8);
			rate = le32(b, body + 4);
			bits = b[body + 14] | (b[body + 15] << 8);
			if (format == 0xFFFE && len >= 26) format = b[body + 24] | (b[body + 25] << 8);
		}
		else if (!memcmp(&b[i], "data", 4)) {
			int bytes = bits / 8;
			if (channels < 1 || bytes < 1 || !(rate > 0) || !((format == 1 && (bits == 16 || bits == 24 || bits == 32)) || (format == 3 && bits == 32))) {
				error = file + ": only 16/24/32-bit PCM or 32-bit float WAVs";
				return nullptr;
			}
			size_t frames = (end - body) / (size_t) (bytes * channels);
			if (frames < 64) {
				error = file + " is too short";
				return nullptr;
			}
			auto d = std::make_shared<Decoded>();
			size_t most = (size_t) (MAX_SECONDS * rate);
			d->truncated = frames > most;
			frames = std::min(frames, most);
			int ch = std::min(channels, 2);
			d->ch.assign(ch, std::vector<float>(frames));
			d->sampleRate = (float) rate;
			for (size_t n = 0; n < frames; n++)
				for (int c = 0; c < ch; c++) {
					size_t p = body + (n * channels + c) * bytes;
					float v = 0.f;
					if (format == 3) {
						uint32_t u = le32(b, p);
						memcpy(&v, &u, 4);
					}
					else if (bits == 16) v = (int16_t) (b[p] | (b[p + 1] << 8)) / 32768.f;
					else if (bits == 24) v = ((int32_t) ((b[p] << 8) | (b[p + 1] << 16) | ((uint32_t) b[p + 2] << 24)) >> 8) / 8388608.f;
					else v = (int32_t) le32(b, p) / 2147483648.f;
					d->ch[c][n] = std::isfinite(v) ? v : 0.f;
				}
			d->path = path;
			d->name = system::getStem(path);
			return d;
		}
		i += 8 + len + (len & 1);
	}
	error = "Can't read " + file;
	return nullptr;
}

static ViewPtr makeView(const Decoded& d, bool analysing) {
	auto v = std::make_shared<SampleView>();
	v->name = d.name;
	size_t n = d.ch[0].size();
	v->seconds = n / d.sampleRate;
	v->analysing = analysing;
	for (int i = 0; i < PEAKS; i++) {
		size_t a = i * n / PEAKS, b = std::max(a + 1, (i + 1) * n / PEAKS);
		float hi = 0.f, lo = 0.f;
		for (size_t j = a; j < b && j < n; j++) {
			float x = 0.f;
			for (auto& c : d.ch) x += c[j];
			x /= d.ch.size();
			hi = std::max(hi, x);
			lo = std::min(lo, x);
		}
		v->peakMax[i] = hi;
		v->peakMin[i] = lo;
	}
	return v;
}

static std::string noteName(int note) {
	static const char* NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	return std::string(NAMES[((note % 12) + 12) % 12]) + std::to_string(note / 12 - 1);
}

struct RootQuantity : ParamQuantity {
	std::string getDisplayValueString() override { return noteName((int) std::round(getValue())); }
};

struct PvChannel {
	float env = 1.f;
	dsp::SchmittTrigger gate;
	bool started = false;
};

struct PvSynth : Module {
	enum ParamId {
		POSITION_PARAM, SPEED_PARAM, SMEAR_PARAM, FORMANT_PARAM, MORPH_PARAM,
		TRANSIENT_PARAM, NOISE_PARAM, SPREAD_PARAM, ATTACK_PARAM, RELEASE_PARAM,
		FREEZE_PARAM, PING_PARAM,
		// in the right-click menu (and the screen's loop markers)
		LOOP_START_PARAM, LOOP_END_PARAM, ONE_SHOT_PARAM, RESTART_PARAM, FFT_PARAM,
		ROOT_PARAM, FINE_PARAM, UNISON_PARAM, DETUNE_PARAM, WIDTH_PARAM,
		MORPH_MODE_PARAM, B_SHIFT_PARAM, OUTPUT_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		POSITION_INPUT, SPEED_INPUT, SMEAR_INPUT, FORMANT_INPUT, MORPH_INPUT,
		VOCT_INPUT, GATE_INPUT, FREEZE_INPUT, RESET_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	pvs::Engine engine;
	PvChannel ch[MAX_VOICES];
	dsp::SchmittTrigger resetIn;
	float sampleRate = 0.f;
	int lastChannels = 0;

	// ---- loading (UI and worker threads)
	std::mutex fileMutex;       // decoded*, view*, error
	DecodedPtr decodedA, decodedB;
	ViewPtr viewA, viewB;
	std::string error;
	std::atomic<int> viewVersion{0};

	std::mutex jobMutex;
	std::condition_variable jobCv;
	bool quit = false;
	struct Job {
		DecodedPtr d;
		int fft = 2048;
		float sr = 48000.f;
		int gen = 0;
	};
	std::shared_ptr<Job> jobA, jobB;  // the latest wish for each; the worker takes them
	std::atomic<int> genA{0}, genB{0};
	std::thread worker;

	// handed to the audio thread / back from it
	std::atomic<Analysis*> incomingA{nullptr}, incomingB{nullptr};
	std::atomic<bool> dropB{false};
	std::atomic<const Analysis*> trash[4];
	std::atomic<float> analysisRate{0.f};

	// for the screen
	std::atomic<float> shownPos[MAX_VOICES];
	std::atomic<bool> shownFrozen{false};
	std::atomic<bool> hasA{false}, hasB{false};
	dsp::ClockDivider shownDivider;

	PvSynth() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(POSITION_PARAM, 0.f, 1.f, 0.f, "Position (where the playheads start, and moves them live)", "%", 0.f, 100.f);
		configParam(SPEED_PARAM, -4.f, 4.f, 1.f, "Speed (1 = the sample's own tempo, 0 = stopped, below 0 = backwards)", "x");
		configParam(SMEAR_PARAM, 0.f, 1.f, 0.f, "Smear (random phase: 0 = clear, 1 = a wash)", "%", 0.f, 100.f);
		configParam(FORMANT_PARAM, -24.f, 24.f, 0.f, "Formant (moves the sample's colour; 0 keeps it at any pitch)", " st");
		configParam(MORPH_PARAM, 0.f, 1.f, 0.f, "Morph (towards sample B)", "%", 0.f, 100.f);
		configParam(TRANSIENT_PARAM, 0.f, 1.f, 0.5f, "Transients (keeps attacks sharp)", "%", 0.f, 100.f);
		configParam(NOISE_PARAM, 0.f, 1.f, 0.f, "Noise (quiet bins get random phase)", "%", 0.f, 100.f);
		configParam(SPREAD_PARAM, 0.f, 1.f, 0.f, "Spread (each channel starts elsewhere and runs at its own speed)", "%", 0.f, 100.f);
		configParam(ATTACK_PARAM, 0.f, 1.f, std::log(2.f) / std::log(2000.f), "Attack", " ms", 2000.f, 1.f);
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(300.f / 5.f) / std::log(1000.f), "Release", " ms", 1000.f, 5.f);
		configSwitch(FREEZE_PARAM, 0.f, 1.f, 0.f, "Freeze", {"Off", "On"});
		configSwitch(PING_PARAM, 0.f, 1.f, 0.f, "Ping-pong", {"Off", "On"});

		configParam(LOOP_START_PARAM, 0.f, 1.f, 0.f, "Loop start", "%", 0.f, 100.f);
		configParam(LOOP_END_PARAM, 0.f, 1.f, 1.f, "Loop end", "%", 0.f, 100.f);
		configSwitch(ONE_SHOT_PARAM, 0.f, 1.f, 0.f, "One shot", {"Off", "On"});
		configSwitch(RESTART_PARAM, 0.f, 1.f, 1.f, "Gate restarts the playhead", {"Off", "On"});
		configSwitch(FFT_PARAM, 0.f, 1.f, 0.f, "FFT size", {"2048", "4096"});
		configParam<RootQuantity>(ROOT_PARAM, 0.f, 127.f, 60.f, "Root note (plays at 0 V)")->snapEnabled = true;
		configParam(FINE_PARAM, -100.f, 100.f, 0.f, "Fine tune", " ct");
		configParam(UNISON_PARAM, 1.f, MAX_UNISON, 1.f, "Unison copies")->snapEnabled = true;
		configParam(DETUNE_PARAM, 0.f, 50.f, 12.f, "Unison detune", " ct");
		configParam(WIDTH_PARAM, 0.f, 1.f, 0.5f, "Unison width", "%", 0.f, 100.f);
		configSwitch(MORPH_MODE_PARAM, 0.f, 1.f, 0.f, "Morph mode", {"Blend", "Colour"});
		configParam(B_SHIFT_PARAM, -24.f, 24.f, 0.f, "Sample B pitch", " st")->snapEnabled = true;
		configParam(OUTPUT_PARAM, -24.f, 12.f, 0.f, "Output", " dB");

		configInput(POSITION_INPUT, "Position CV (10 V = the whole sample)");
		configInput(SPEED_INPUT, "Speed CV (1 V = 0.4x)");
		configInput(SMEAR_INPUT, "Smear CV (10 V = full)");
		configInput(FORMANT_INPUT, "Formant CV (1 V/oct)");
		configInput(MORPH_INPUT, "Morph CV (10 V = full)");
		configInput(VOCT_INPUT, "1 V/oct (sets the number of channels)");
		configInput(GATE_INPUT, "Gate (polyphonic): restarts the playhead and opens the envelope. Unpatched: always open");
		configInput(FREEZE_INPUT, "Freeze gate (frozen while high)");
		configInput(RESET_INPUT, "Reset trigger: every playhead back to Position");
		configOutput(OUT_L_OUTPUT, "Left (mono when Right is not patched)");
		configOutput(OUT_R_OUTPUT, "Right");

		for (auto& t : trash) t.store(nullptr);
		for (auto& p : shownPos) p.store(-1.f);
		shownDivider.setDivision(256);
		worker = std::thread([this] { work(); });
	}

	~PvSynth() override {
		{
			std::lock_guard<std::mutex> lock(jobMutex);
			quit = true;
		}
		jobCv.notify_all();
		if (worker.joinable()) worker.join();
		delete incomingA.exchange(nullptr);
		delete incomingB.exchange(nullptr);
		emptyTrash();
		delete engine.setA(nullptr);
		delete engine.setB(nullptr);
	}

	// ---- worker: resample + analyse, then hand over
	void work() {
		for (;;) {
			std::shared_ptr<Job> job;
			bool isA = true;
			{
				std::unique_lock<std::mutex> lock(jobMutex);
				jobCv.wait(lock, [&] { return quit || jobA || jobB; });
				if (quit) return;
				if (jobA) std::swap(job, jobA);
				else {
					std::swap(job, jobB);
					isA = false;
				}
			}
			std::vector<std::vector<float>> chans;
			for (auto& c : job->d->ch) chans.push_back(resample(c, job->d->sampleRate, job->sr));
			if ((int) chans[0].size() < job->fft) {
				for (auto& c : chans) c.resize(job->fft, 0.f);
			}
			std::unique_ptr<Analysis> a = Analysis::compute(chans, job->fft, job->sr);
			std::atomic<int>& gen = isA ? genA : genB;
			if (job->gen != gen.load()) continue;  // a newer one is on its way
			Analysis* raw = a.release();
			std::atomic<Analysis*>& slot = isA ? incomingA : incomingB;
			delete slot.exchange(raw);
			{
				std::lock_guard<std::mutex> lock(fileMutex);
				ViewPtr& v = isA ? viewA : viewB;
				if (v && v->analysing) {
					auto done = std::make_shared<SampleView>(*v);
					done->analysing = false;
					v = done;
				}
			}
			viewVersion++;
		}
	}

	int fftSize() { return params[FFT_PARAM].getValue() > 0.5f ? 4096 : 2048; }

	void queue(bool isA) {
		DecodedPtr d;
		{
			std::lock_guard<std::mutex> lock(fileMutex);
			d = isA ? decodedA : decodedB;
		}
		if (!d) return;
		float sr = sampleRate > 0.f ? sampleRate : APP->engine->getSampleRate();
		auto job = std::make_shared<Job>();
		job->d = d;
		job->fft = fftSize();
		job->sr = sr;
		job->gen = ++(isA ? genA : genB);
		{
			std::lock_guard<std::mutex> lock(jobMutex);
			(isA ? jobA : jobB) = job;
		}
		jobCv.notify_all();
	}

	void requeueAll() {
		queue(true);
		queue(false);
	}

	bool loadFile(bool isA, const std::string& path) {
		std::string err;
		DecodedPtr d = readWav(path, err);
		{
			std::lock_guard<std::mutex> lock(fileMutex);
			error = d ? (d->truncated ? d->name + ": only the first 3 minutes" : "") : err;
			if (d) {
				(isA ? decodedA : decodedB) = d;
				(isA ? viewA : viewB) = makeView(*d, true);
			}
		}
		viewVersion++;
		if (d) queue(isA);
		return (bool) d;
	}

	void removeB() {
		{
			std::lock_guard<std::mutex> lock(fileMutex);
			decodedB = nullptr;
			viewB = nullptr;
		}
		genB++;
		{
			std::lock_guard<std::mutex> lock(jobMutex);
			jobB = nullptr;
		}
		delete incomingB.exchange(nullptr);
		dropB = true;
		viewVersion++;
	}

	// Frees what the audio thread let go of. UI thread.
	void emptyTrash() {
		for (auto& t : trash) delete t.exchange(nullptr);
	}

	bool toTrash(const Analysis* a) {
		if (!a) return true;
		for (auto& t : trash) {
			const Analysis* none = nullptr;
			if (t.compare_exchange_strong(none, a)) return true;
		}
		return false;
	}

	bool trashHasRoom() {
		for (auto& t : trash)
			if (!t.load()) return true;
		return false;
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		sampleRate = e.sampleRate;
		requeueAll();
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		{
			std::lock_guard<std::mutex> lock(fileMutex);
			decodedA = decodedB = nullptr;
			viewA = viewB = nullptr;
			error.clear();
		}
		genA++;
		genB++;
		{
			std::lock_guard<std::mutex> lock(jobMutex);
			jobA = jobB = nullptr;
		}
		delete incomingA.exchange(nullptr);
		delete incomingB.exchange(nullptr);
		clearA = true;
		dropB = true;
		viewVersion++;
	}
	std::atomic<bool> clearA{false};

	json_t* dataToJson() override {
		json_t* root = json_object();
		std::lock_guard<std::mutex> lock(fileMutex);
		if (decodedA) json_object_set_new(root, "sampleA", json_string(decodedA->path.c_str()));
		if (decodedB) json_object_set_new(root, "sampleB", json_string(decodedB->path.c_str()));
		return root;
	}

	void dataFromJson(json_t* root) override {
		if (sampleRate <= 0.f) sampleRate = APP->engine->getSampleRate();
		json_t* a = json_object_get(root, "sampleA");
		json_t* b = json_object_get(root, "sampleB");
		if (a) loadFile(true, json_string_value(a));
		if (b) loadFile(false, json_string_value(b));
	}

	// ---- audio
	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sampleRate) {
			sampleRate = args.sampleRate;
			requeueAll();
		}
		// New samples in, old ones out to the UI thread for freeing.
		if (clearA.load() && trashHasRoom()) {
			clearA = false;
			toTrash(engine.setA(nullptr));
			for (auto& c : ch) c.started = false;
		}
		if (incomingA.load() && trashHasRoom()) {
			Analysis* a = incomingA.exchange(nullptr);
			if (a) {
				toTrash(engine.setA(a));
				for (auto& c : ch) c.started = false;
			}
		}
		if (dropB.load() && trashHasRoom()) {
			dropB = false;
			toTrash(engine.setB(nullptr));
		}
		if (incomingB.load() && trashHasRoom()) {
			Analysis* b = incomingB.exchange(nullptr);
			if (b) toTrash(engine.setB(b));
		}
		hasA = engine.a != nullptr;
		hasB = engine.b != nullptr;

		HopParams p;
		p.freeze = params[FREEZE_PARAM].getValue() > 0.5f || inputs[FREEZE_INPUT].getVoltage() >= 1.f;
		p.transient = params[TRANSIENT_PARAM].getValue();
		p.noise = 0.2f * std::pow(params[NOISE_PARAM].getValue(), 2.83f);
		p.smear = 0.f;
		p.loopStart = params[LOOP_START_PARAM].getValue();
		p.loopEnd = params[LOOP_END_PARAM].getValue();
		p.loopMode = params[ONE_SHOT_PARAM].getValue() > 0.5f ? ONE_SHOT : params[PING_PARAM].getValue() > 0.5f ? PING_PONG : LOOP;
		p.unison = (int) params[UNISON_PARAM].getValue();
		p.detune = params[DETUNE_PARAM].getValue();
		p.width = params[WIDTH_PARAM].getValue();
		p.morphColour = params[MORPH_MODE_PARAM].getValue() > 0.5f;
		p.morphShift = params[B_SHIFT_PARAM].getValue();
		p.spread = params[SPREAD_PARAM].getValue();

		int channels = clamp(std::max(inputs[VOCT_INPUT].getChannels(), inputs[GATE_INPUT].getChannels()), 1, MAX_VOICES);
		bool gated = inputs[GATE_INPUT].isConnected();
		bool restartOnGate = params[RESTART_PARAM].getValue() > 0.5f;
		bool reset = resetIn.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f);
		float atk = 0.001f * std::pow(2000.f, params[ATTACK_PARAM].getValue());
		float rel = 0.005f * std::pow(1000.f, params[RELEASE_PARAM].getValue());
		float up = args.sampleTime / atk, down = 1.f - std::exp(-6.9f * args.sampleTime / rel);
		float outGain = std::pow(10.f, params[OUTPUT_PARAM].getValue() / 20.f);
		bool stereo = outputs[OUT_R_OUTPUT].isConnected();
		float rootShift = (params[ROOT_PARAM].getValue() - 60.f) / 12.f;
		float fine = params[FINE_PARAM].getValue() / 1200.f;

		for (int c = channels; c < lastChannels; c++) {
			engine.stop(c);
			ch[c].started = false;
		}
		lastChannels = channels;
		bool show = shownDivider.process();

		for (int c = 0; c < channels; c++) {
			PvChannel& v = ch[c];
			VoiceControls vc;
			vc.ratio = dsp::exp2_taylor5(clamp(inputs[VOCT_INPUT].getVoltage(c) - rootShift + fine, -8.f, 8.f));
			vc.speed = clamp(params[SPEED_PARAM].getValue() + inputs[SPEED_INPUT].getPolyVoltage(c) * 0.4f, -8.f, 8.f);
			vc.position = clamp(params[POSITION_PARAM].getValue() + inputs[POSITION_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);
			vc.smear = clamp(params[SMEAR_PARAM].getValue() + inputs[SMEAR_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);
			vc.formant = clamp(params[FORMANT_PARAM].getValue() + inputs[FORMANT_INPUT].getPolyVoltage(c) * 12.f, -36.f, 36.f);
			vc.morph = clamp(params[MORPH_PARAM].getValue() + inputs[MORPH_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);

			bool active = engine.voices[c].active;
			if (gated) {
				v.started = false;  // unpatching GATE starts the voice again
				bool rose = v.gate.process(inputs[GATE_INPUT].getPolyVoltage(c), 0.1f, 1.f);
				if (rose && (restartOnGate || !active)) engine.start(c, p, vc, v.env);
				else if (reset && v.env > 0.f) engine.start(c, p, vc, v.env);
				if (v.gate.isHigh()) v.env = std::min(1.f, v.env + up);
				else {
					v.env -= v.env * down;
					if (v.env < 1e-5f) {
						v.env = 0.f;
						if (engine.voices[c].active) engine.stop(c);
					}
				}
			}
			else {
				v.env = 1.f;  // patching GATE later starts from open
				// One shot stays silent after its end until RESET; the loops always run.
				bool idle = !active && p.loopMode != ONE_SHOT;
				if (engine.a && (!v.started || reset || idle)) {
					engine.start(c, p, vc, 1.f);
					v.started = true;
				}
			}

			float l, r;
			engine.next(c, p, vc, l, r);
			float g = outGain * v.env;
			l *= g;
			r *= g;
			if (!stereo) l = 0.5f * (l + r);
			outputs[OUT_L_OUTPUT].setVoltage(6.f * std::tanh(l * 5.f / 6.f), c);
			outputs[OUT_R_OUTPUT].setVoltage(6.f * std::tanh(r * 5.f / 6.f), c);
			if (show) shownPos[c].store(v.env > 0.f ? engine.position(c) : -1.f);
		}
		if (show) {
			for (int c = channels; c < MAX_VOICES; c++) shownPos[c].store(-1.f);
			shownFrozen = p.freeze;
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}
};

// ---------------------------------------------------------------- widgets

// PV Synth's Device-look colours (src/editor.rs).
static const NVGcolor INK = kit::BRIGHT_INK;
static const NVGcolor AMBER = nvgRGB(255, 178, 63);
static const NVGcolor LILAC = nvgRGB(180, 140, 255);
static const NVGcolor CORAL = nvgRGB(242, 96, 58);
static const NVGcolor BLUE = nvgRGB(111, 178, 255);
static const NVGcolor SCREEN_TEXT = nvgRGB(232, 232, 232);
static const NVGcolor SCREEN_DIM = nvgRGB(138, 147, 163);

// Positions must match scripts/make_pvsynth_svgs.py.
static const float W_MM = 101.6f;
static const float SCREEN_X = 4.f, SCREEN_Y = 19.5f, SCREEN_W = W_MM - 8.f, SCREEN_H = 29.f;
static const float BUTTON_Y = 58.f, FREEZE_X = 41.5f, PING_X = 60.f;
static const float POS_X = 13.f, POS_Y = 72.f, POS_CV_Y = 89.f;
static const float KNOB_Y = 70.f, CV_Y = 86.5f;
static const float KNOB_X[4] = {34.f, 52.f, 70.f, 88.f};  // SPEED SMEAR FORMANT MORPH
static const float TRIM_Y = 96.f;
static const float TRIM_X[5] = {30.5f, 44.5f, 58.5f, 76.5f, 90.5f};  // TRANS NOISE SPREAD ATK REL
static const float JACK_Y = 115.f;
static const float JACK_X[4] = {7.6f, 17.4f, 27.2f, 37.f};  // V/OCT GATE FREEZE RESET
static const float OUT_X[2] = {82.f, 92.6f};

struct PvLabels : Widget {
	void draw(const DrawArgs& args) override {
		auto title = kit::titleFont();
		if (!title) return;
		NVGcontext* vg = args.vg;
		const int C = NVG_ALIGN_CENTER;
		kit::header(vg, title, kit::BRIGHT, W_MM, "PV SYNTH", "PHASE VOCODER SAMPLE VOICE");
		kit::text(vg, title, FREEZE_X, BUTTON_Y - 5.4f, 2.2f, "FREEZE", INK, C);
		kit::text(vg, title, PING_X, BUTTON_Y - 5.4f, 2.2f, "PING-PONG", INK, C);
		kit::text(vg, title, POS_X, POS_Y + 7.5f + 3.4f, 2.6f, "POSITION", INK, C);
		const char* knobs[4] = {"SPEED", "SMEAR", "FORMANT", "MORPH"};
		for (int i = 0; i < 4; i++) kit::text(vg, title, KNOB_X[i], KNOB_Y + 5.f + 3.4f, 2.6f, knobs[i], INK, C);
		const char* trims[5] = {"TRANS", "NOISE", "SPREAD", "ATK", "REL"};
		for (int i = 0; i < 5; i++) kit::text(vg, title, TRIM_X[i], TRIM_Y + 5.6f, 2.2f, trims[i], INK, C);
		const char* jacks[4] = {"V/OCT", "GATE", "FREEZE", "RESET"};
		for (int i = 0; i < 4; i++) kit::text(vg, title, JACK_X[i], JACK_Y - 5.6f, 2.2f, jacks[i], INK, C);
		kit::text(vg, title, OUT_X[0], JACK_Y + 6.0f, 2.3f, "OUT L", kit::boxInk(kit::BRIGHT), C);
		kit::text(vg, title, OUT_X[1], JACK_Y + 6.0f, 2.3f, "OUT R", kit::boxInk(kit::BRIGHT), C);
	}
};

// The sample (blue), the loop (amber markers, drag them), the playheads (coral).
struct PvScreen : OpaqueWidget {
	PvSynth* module = nullptr;
	ViewPtr a, b;
	std::string error;
	int version = -1;
	int dragging = -1;  // 0 = loop start, 1 = loop end
	float dragX = 0.f;

	float padX() const { return mm2px(2.5f); }
	float waveTop() const { return mm2px(6.0f); }
	float waveBottom() const { return box.size.y - mm2px(3.0f); }
	float xOf(float t) const { return padX() + (box.size.x - 2 * padX()) * t; }
	float tOf(float x) const { return clamp((x - padX()) / (box.size.x - 2 * padX()), 0.f, 1.f); }

	void step() override {
		OpaqueWidget::step();
		if (!module) return;
		module->emptyTrash();
		int v = module->viewVersion.load();
		if (v != version) {
			std::lock_guard<std::mutex> lock(module->fileMutex);
			version = v;
			a = module->viewA;
			b = module->viewB;
			error = module->error;
		}
	}

	void onButton(const ButtonEvent& e) override {
		OpaqueWidget::onButton(e);
		if (!module || e.button != GLFW_MOUSE_BUTTON_LEFT || e.action != GLFW_PRESS || !a) return;
		float s = xOf(module->params[PvSynth::LOOP_START_PARAM].getValue());
		float en = xOf(module->params[PvSynth::LOOP_END_PARAM].getValue());
		float ds = std::fabs(e.pos.x - s), de = std::fabs(e.pos.x - en);
		dragging = std::min(ds, de) < mm2px(4.f) ? (ds <= de ? 0 : 1) : -1;
		dragX = e.pos.x;
		e.consume(this);
	}

	void onDragMove(const DragMoveEvent& e) override {
		if (!module || dragging < 0) return;
		dragX += e.mouseDelta.x / getAbsoluteZoom();
		int id = dragging == 0 ? PvSynth::LOOP_START_PARAM : PvSynth::LOOP_END_PARAM;
		module->params[id].setValue(tOf(dragX));
	}

	void onDragEnd(const DragEndEvent& e) override { dragging = -1; }

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		const float w = box.size.x, h = box.size.y;
		auto mono = kit::monoFont();
		nvgScissor(vg, 0, 0, w, h);

		std::shared_ptr<SampleView> preview;
		ViewPtr view = a;
		if (!module) {
			// Preview in the module browser.
			preview = std::make_shared<SampleView>();
			preview->name = "BREATH PAD";
			preview->seconds = 4.2f;
			preview->analysing = false;
			for (int i = 0; i < PEAKS; i++) {
				float u = (float) i / PEAKS;
				float env = (0.25f + 0.75f * std::sin(M_PI * std::min(1.f, u * 1.15f))) * (0.75f + 0.25f * std::sin(u * 31.f) * std::sin(u * 7.3f));
				float v = std::max(0.06f, env * (0.6f + 0.4f * std::fabs(std::sin(u * 97.f))));
				preview->peakMax[i] = v;
				preview->peakMin[i] = -v;
			}
			view = preview;
		}
		float ls = module ? module->params[PvSynth::LOOP_START_PARAM].getValue() : 0.22f;
		float le = module ? module->params[PvSynth::LOOP_END_PARAM].getValue() : 0.78f;
		float lo = std::min(ls, le), hi = std::max(ls, le);
		const float top = waveTop(), bottom = waveBottom(), mid = 0.5f * (top + bottom), amp = 0.5f * (bottom - top) * 0.92f;

		if (!view) {
			if (mono) {
				nvgFontFaceId(vg, mono->handle);
				nvgTextLetterSpacing(vg, 0.f);
				nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
				nvgFontSize(vg, mm2px(2.8f));
				nvgFillColor(vg, SCREEN_TEXT);
				nvgText(vg, w / 2, h / 2 - mm2px(2.f), "DROP A WAV HERE", nullptr);
				nvgFontSize(vg, mm2px(2.1f));
				nvgFillColor(vg, error.empty() ? SCREEN_DIM : CORAL);
				nvgText(vg, w / 2, h / 2 + mm2px(2.6f), error.empty() ? "or right-click: Load sample..." : error.c_str(), nullptr);
			}
			nvgResetScissor(vg);
			return;
		}

		// loop region
		nvgBeginPath(vg);
		nvgRect(vg, xOf(lo), top - 1.f, xOf(hi) - xOf(lo), bottom - top + 1.f);
		nvgFillColor(vg, nvgRGBA(111, 178, 255, 20));
		nvgFill(vg);

		// the waveform
		nvgBeginPath(vg);
		for (int i = 0; i < PEAKS; i++) {
			float x = xOf((i + 0.5f) / PEAKS), y = mid - clamp(view->peakMax[i], 0.f, 1.f) * amp;
			if (i == 0) nvgMoveTo(vg, x, y);
			else nvgLineTo(vg, x, y);
		}
		for (int i = PEAKS - 1; i >= 0; i--) nvgLineTo(vg, xOf((i + 0.5f) / PEAKS), mid - clamp(view->peakMin[i], -1.f, 0.f) * amp);
		nvgClosePath(vg);
		nvgFillColor(vg, nvgRGBA(111, 178, 255, 140));
		nvgFill(vg);
		nvgStrokeColor(vg, BLUE);
		nvgStrokeWidth(vg, 0.6f);
		nvgStroke(vg);

		// loop markers
		for (int m = 0; m < 2; m++) {
			float x = xOf(m == 0 ? lo : hi), d = m == 0 ? 1.f : -1.f;
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, top - 1.f);
			nvgLineTo(vg, x, bottom);
			nvgStrokeColor(vg, AMBER);
			nvgStrokeWidth(vg, 1.3f);
			nvgStroke(vg);
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, top - 1.f);
			nvgLineTo(vg, x + d * mm2px(1.6f), top - 1.f);
			nvgLineTo(vg, x, top - 1.f + mm2px(1.6f));
			nvgClosePath(vg);
			nvgFillColor(vg, AMBER);
			nvgFill(vg);
		}

		// playheads: channel 1 bright, the others fainter
		for (int c = MAX_VOICES - 1; c >= 0; c--) {
			float pos = module ? module->shownPos[c].load() : (c == 0 ? 0.41f : -1.f);
			if (pos < 0.f) continue;
			float x = xOf(clamp(pos, 0.f, 1.f));
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, top - 1.f);
			nvgLineTo(vg, x, bottom);
			nvgStrokeColor(vg, c == 0 ? CORAL : nvgRGBA(242, 96, 58, 110));
			nvgStrokeWidth(vg, c == 0 ? 1.4f : 1.f);
			nvgStroke(vg);
		}

		if (mono) {
			nvgFontFaceId(vg, mono->handle);
			nvgTextLetterSpacing(vg, 0.f);
			nvgFontSize(vg, mm2px(2.1f));
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
			const float ty = mm2px(3.2f);
			std::string name = string::uppercase(view->name);
			if (name.size() > 22) name = name.substr(0, 21) + "~";
			nvgFillColor(vg, SCREEN_TEXT);
			float x = nvgText(vg, padX(), ty, name.c_str(), nullptr);
			int root = module ? (int) std::round(module->params[PvSynth::ROOT_PARAM].getValue()) : 48;
			char rest[48];
			snprintf(rest, sizeof(rest), " \xC2\xB7 %s \xC2\xB7 %.1f s", noteName(root).c_str(), view->seconds);
			nvgFillColor(vg, SCREEN_DIM);
			nvgText(vg, x, ty, rest, nullptr);

			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
			bool frozen = module && module->shownFrozen.load();
			std::string right = view->analysing ? "ANALYSING..." : frozen ? "FROZEN" : (module && module->fftSize() == 4096 ? "FFT 4096" : "FFT 2048");
			nvgFillColor(vg, frozen ? CORAL : AMBER);
			nvgText(vg, w - padX(), ty, right.c_str(), nullptr);

			if (b || !error.empty()) {
				nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM);
				std::string line = !error.empty() ? error : "B: " + string::uppercase(b->name) + (b->analysing ? " ..." : "");
				nvgFillColor(vg, !error.empty() ? CORAL : LILAC);
				nvgText(vg, padX(), h - mm2px(0.6f), line.c_str(), nullptr);
			}
		}
		nvgResetScissor(vg);
	}
};

struct PvKnob : kit::Knob {
	PvKnob(const char* tag, const char* cap, bool lightLine = false) : kit::Knob(kit::brightBg(tag, cap), kit::brightFg(tag, lightLine)) {}
};
struct PositionKnob : PvKnob {
	PositionKnob() : PvKnob("150", "coral") {}
};
struct CoralKnob : PvKnob {
	CoralKnob() : PvKnob("100", "coral") {}
};
struct AmberKnob : PvKnob {
	AmberKnob() : PvKnob("100", "amber") {}
};
struct WhiteKnob : PvKnob {
	WhiteKnob() : PvKnob("100", "white") {}
};
struct LilacKnob : PvKnob {
	LilacKnob() : PvKnob("100", "lilac") {}
};
struct PvTrimpot : PvKnob {
	PvTrimpot() : PvKnob("56", "light") {}
};
struct PvButton : SvgSwitch {
	PvButton(const char* name) {
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, std::string("res/pvsynth/") + name + "-0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, std::string("res/pvsynth/") + name + "-1.svg")));
	}
};
struct FreezeSwitch : PvButton {
	FreezeSwitch() : PvButton("freeze") {}
};
struct PingSwitch : PvButton {
	PingSwitch() : PvButton("ping") {}
};

struct PvMenuSlider : ui::Slider {
	explicit PvMenuSlider(Quantity* q) {
		quantity = q;
		box.size.x = 200.f;
	}
};

static void openSample(PvSynth* m, bool isA) {
	osdialog_filters* filters = osdialog_filters_parse("WAV:wav,WAV");
	char* path = osdialog_file(OSDIALOG_OPEN, nullptr, nullptr, filters);
	osdialog_filters_free(filters);
	if (path) {
		m->loadFile(isA, path);
		std::free(path);
	}
}

struct PvSynthWidget : ModuleWidget {
	PvSynthWidget(PvSynth* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/PVSYNTH.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		PvLabels* labels = createWidget<PvLabels>(Vec(0, 0));
		labels->box.size = box.size;
		addChild(labels);

		PvScreen* screen = createWidget<PvScreen>(mm2px(Vec(SCREEN_X, SCREEN_Y)));
		screen->box.size = mm2px(Vec(SCREEN_W, SCREEN_H));
		screen->module = module;
		addChild(screen);

		addParam(createParamCentered<FreezeSwitch>(mm2px(Vec(FREEZE_X, BUTTON_Y)), module, PvSynth::FREEZE_PARAM));
		addParam(createParamCentered<PingSwitch>(mm2px(Vec(PING_X, BUTTON_Y)), module, PvSynth::PING_PARAM));

		addParam(createParamCentered<PositionKnob>(mm2px(Vec(POS_X, POS_Y)), module, PvSynth::POSITION_PARAM));
		addInput(createInputCentered<kit::Jack>(mm2px(Vec(POS_X, POS_CV_Y)), module, PvSynth::POSITION_INPUT));
		addParam(createParamCentered<CoralKnob>(mm2px(Vec(KNOB_X[0], KNOB_Y)), module, PvSynth::SPEED_PARAM));
		addParam(createParamCentered<AmberKnob>(mm2px(Vec(KNOB_X[1], KNOB_Y)), module, PvSynth::SMEAR_PARAM));
		addParam(createParamCentered<WhiteKnob>(mm2px(Vec(KNOB_X[2], KNOB_Y)), module, PvSynth::FORMANT_PARAM));
		addParam(createParamCentered<LilacKnob>(mm2px(Vec(KNOB_X[3], KNOB_Y)), module, PvSynth::MORPH_PARAM));
		const int cv[4] = {PvSynth::SPEED_INPUT, PvSynth::SMEAR_INPUT, PvSynth::FORMANT_INPUT, PvSynth::MORPH_INPUT};
		for (int i = 0; i < 4; i++) addInput(createInputCentered<kit::Jack>(mm2px(Vec(KNOB_X[i], CV_Y)), module, cv[i]));

		const int trims[5] = {PvSynth::TRANSIENT_PARAM, PvSynth::NOISE_PARAM, PvSynth::SPREAD_PARAM, PvSynth::ATTACK_PARAM, PvSynth::RELEASE_PARAM};
		for (int i = 0; i < 5; i++) addParam(createParamCentered<PvTrimpot>(mm2px(Vec(TRIM_X[i], TRIM_Y)), module, trims[i]));

		const int row[4] = {PvSynth::VOCT_INPUT, PvSynth::GATE_INPUT, PvSynth::FREEZE_INPUT, PvSynth::RESET_INPUT};
		for (int i = 0; i < 4; i++) addInput(createInputCentered<kit::Jack>(mm2px(Vec(JACK_X[i], JACK_Y)), module, row[i]));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(OUT_X[0], JACK_Y)), module, PvSynth::OUT_L_OUTPUT));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(OUT_X[1], JACK_Y)), module, PvSynth::OUT_R_OUTPUT));
	}

	void onPathDrop(const PathDropEvent& e) override {
		PvSynth* m = getModule<PvSynth>();
		if (m && !e.paths.empty()) {
			m->loadFile(true, e.paths[0]);
			if (e.paths.size() > 1) m->loadFile(false, e.paths[1]);
			e.consume(this);
			return;
		}
		ModuleWidget::onPathDrop(e);
	}

	void appendContextMenu(Menu* menu) override {
		PvSynth* m = getModule<PvSynth>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Load sample...", "", [=]() { openSample(m, true); }));
		menu->addChild(createMenuItem("Load sample B (Morph target)...", "", [=]() { openSample(m, false); }));
		bool withB;
		{
			std::lock_guard<std::mutex> lock(m->fileMutex);
			withB = m->viewB != nullptr;
		}
		if (withB) menu->addChild(createMenuItem("Remove sample B", "", [=]() { m->removeB(); }));

		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Loop mode", {"Loop", "Ping-pong", "One shot"},
			[=]() -> size_t {
				if (m->params[PvSynth::ONE_SHOT_PARAM].getValue() > 0.5f) return 2;
				return m->params[PvSynth::PING_PARAM].getValue() > 0.5f ? 1 : 0;
			},
			[=](size_t i) {
				m->params[PvSynth::ONE_SHOT_PARAM].setValue(i == 2 ? 1.f : 0.f);
				m->params[PvSynth::PING_PARAM].setValue(i == 1 ? 1.f : 0.f);
			}));
		menu->addChild(createBoolMenuItem("Gate restarts the playhead", "",
			[=]() { return m->params[PvSynth::RESTART_PARAM].getValue() > 0.5f; },
			[=](bool on) { m->params[PvSynth::RESTART_PARAM].setValue(on ? 1.f : 0.f); }));
		menu->addChild(createIndexSubmenuItem("FFT size", {"2048 (sharper in time)", "4096 (smoother, lower notes)"},
			[=]() { return (size_t) (m->params[PvSynth::FFT_PARAM].getValue() > 0.5f); },
			[=](size_t i) {
				if ((size_t) (m->params[PvSynth::FFT_PARAM].getValue() > 0.5f) == i) return;
				m->params[PvSynth::FFT_PARAM].setValue((float) i);
				m->requeueAll();
			}));
		menu->addChild(createIndexSubmenuItem("Morph mode", {"Blend (both sounds)", "Colour (A in B's formants)"},
			[=]() { return (size_t) (m->params[PvSynth::MORPH_MODE_PARAM].getValue() > 0.5f); },
			[=](size_t i) { m->params[PvSynth::MORPH_MODE_PARAM].setValue((float) i); }));
		const std::pair<const char*, int> sliders[] = {
			{"Root note", PvSynth::ROOT_PARAM}, {"Fine tune", PvSynth::FINE_PARAM},
			{"Sample B pitch", PvSynth::B_SHIFT_PARAM},
			{"Unison copies", PvSynth::UNISON_PARAM}, {"Unison detune", PvSynth::DETUNE_PARAM}, {"Unison width", PvSynth::WIDTH_PARAM},
			{"Loop start", PvSynth::LOOP_START_PARAM}, {"Loop end", PvSynth::LOOP_END_PARAM},
			{"Output", PvSynth::OUTPUT_PARAM},
		};
		for (auto& s : sliders) {
			menu->addChild(createMenuLabel(s.first));
			menu->addChild(new PvMenuSlider(m->paramQuantities[s.second]));
		}
	}
};

Model* modelPvSynth = createModel<PvSynth, PvSynthWidget>("PVSYNTH");
