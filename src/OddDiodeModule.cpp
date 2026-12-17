// ODD DIODE for VCV Rack: the signature fuzz, one of the ten signature effect modules (10HP,
// SigKit.hpp). The plugin's engine (src/OddDiode.hpp): a diode pair with a different diode per side
// of the wave, next to odd Chebyshev harmonics. Panel: NAPKIN "SIGNATURE FX RACK · mockups"
// (Colour face, 10HP), lavender.
//
// Controls (the mockup): diode pair SI·SI / GE·LED / GE·GE; DRIVE, BIAS; CAP (both sides),
// ODD (blend from the diodes to the harmonics), TONE, MIX. The plugin's harmonic levels,
// harmonics drive and Output stay at its defaults. Quality (4x / 8x) is in the right-click menu.
// Auto-gain as in the plugin 0.0.3 (OddDiodeAutogain.hpp): always on, from the knobs + CV, so
// DRIVE, the pair, BIAS, CAP and ODD keep about the default loudness.
//
// CPU (the plugin 0.0.2's speed-ups, in OddDiode.hpp): both sides' solvers and filters side by
// side, the up filter polyphase in one pass. Here as in the plugin the knobs are read, the tone
// filter set and the auto-gain worked out every 32 samples; patched CV still moves DRIVE, BIAS,
// ODD and MIX every sample.
#include "plugin.hpp"
#include "SigKit.hpp"
#include "OddDiode.hpp"
#include "OddDiodeAutogain.hpp"

using namespace odddiode;

static const int MAX_POLY = 16;
static const sig::Colour LAVENDER = sig::colour(0xb99be8, 0xa888dd, 0x3e2a66);

static const Kind PAIRS[3][2] = {{SILICON, SILICON}, {GERMANIUM, LED}, {GERMANIUM, GERMANIUM}};

inline float dbToGain(float db) { return std::pow(10.f, db * 0.05f); }

struct OddDiode : Module {
	enum ParamId { DRIVE_PARAM, BIAS_PARAM, CAP_PARAM, ODD_PARAM, TONE_PARAM, MIX_PARAM, PAIR_PARAM, PARAMS_LEN };
	enum InputId { DRIVE_INPUT, BIAS_INPUT, ODD_INPUT, MIX_INPUT, IN_L_INPUT, IN_R_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	odddiode::Engine engine[MAX_POLY];
	Controls ctl[MAX_POLY];
	Quality quality = LOW;
	static const int BLOCK = 32;
	int blockStep = 0;
	bool fresh = true; // the next auto-gain lands at once (no glide from the last patch)
	int lastChannels = 0; // a channel that just appeared gets its controls at once
	// What the screen draws: the first channel's controls, CV included.
	Controls view;
	int viewStep = 0;

	OddDiode() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(DRIVE_PARAM, 0.f, 36.f, 18.f, "Drive", " dB");
		configParam(BIAS_PARAM, -100.f, 100.f, 0.f, "Bias (pushes the wave toward one diode)", "%");
		// 1 .. 150 nF (1 · 150^v), default 22 nF: the RC before the diodes, darker when bigger
		configParam(CAP_PARAM, 0.f, 1.f, std::log(22.f) / std::log(150.f), "Cap (both sides)", " nF", 150.f, 1.f);
		paramQuantities[CAP_PARAM]->displayPrecision = 3;
		configParam(ODD_PARAM, 0.f, 100.f, 35.f, "Odd (blend from the diodes to the odd harmonics)", "%");
		// 800 Hz .. 20 kHz (800 · 25^v), default 8.2 kHz
		configParam(TONE_PARAM, 0.f, 1.f, std::log(8200.f / 800.f) / std::log(25.f), "Tone", " Hz", 25.f, 800.f);
		paramQuantities[TONE_PARAM]->displayPrecision = 4;
		configParam(MIX_PARAM, 0.f, 100.f, 100.f, "Mix", "%");
		configSwitch(PAIR_PARAM, 0.f, 2.f, 1.f, "Diodes (up · down)", {"Silicon · silicon", "Germanium · LED", "Germanium · germanium"});

		configInput(DRIVE_INPUT, "Drive CV (3.6 dB per volt)");
		configInput(BIAS_INPUT, "Bias CV (20% per volt)");
		configInput(ODD_INPUT, "Odd CV (10% per volt)");
		configInput(MIX_INPUT, "Mix CV (10% per volt)");
		configInput(IN_L_INPUT, "Left (sets the number of channels)");
		configInput(IN_R_INPUT, "Right (Left when not patched)");
		configOutput(OUT_L_OUTPUT, "Left");
		configOutput(OUT_R_OUTPUT, "Right");
		configBypass(IN_L_INPUT, OUT_L_OUTPUT);
		configBypass(IN_R_INPUT, OUT_R_OUTPUT);
		reset(APP->engine->getSampleRate());
	}

	void reset(float sr) {
		for (auto& e : engine) {
			e.quality = quality;
			e.setSampleRate(sr);
		}
		blockStep = 0;
		fresh = true;
		lastChannels = 0;
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { reset(e.sampleRate); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		quality = LOW;
		reset(APP->engine->getSampleRate());
	}
	void setQuality(Quality q) {
		quality = q;
		for (auto& e : engine) e.setQuality(q);
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_object_set_new(root, "quality", json_integer(quality == HIGH ? 1 : 0));
		return root;
	}
	void dataFromJson(json_t* root) override {
		json_t* q = json_object_get(root, "quality");
		if (q) setQuality(json_integer_value(q) ? HIGH : LOW);
		blockStep = 0;
		fresh = true;
	}

	float driveDb(int c) { return clamp(params[DRIVE_PARAM].getValue() + 3.6f * inputs[DRIVE_INPUT].getPolyVoltage(c), 0.f, 36.f); }
	float biasPct(int c) { return clamp(params[BIAS_PARAM].getValue() + 20.f * inputs[BIAS_INPUT].getPolyVoltage(c), -100.f, 100.f); }
	float oddPct(int c) { return clamp(params[ODD_PARAM].getValue() + 10.f * inputs[ODD_INPUT].getPolyVoltage(c), 0.f, 100.f); }
	float mixPct(int c) { return clamp(params[MIX_PARAM].getValue() + 10.f * inputs[MIX_INPUT].getPolyVoltage(c), 0.f, 100.f); }

	// Everything, every 32 samples; also sets the engine's tone and auto-gain.
	void block(int c, bool now) {
		Controls& k = ctl[c];
		int pair = clamp((int) std::round(params[PAIR_PARAM].getValue()), 0, 2);
		float capNf = std::pow(150.f, params[CAP_PARAM].getValue());
		k.up = {PAIRS[pair][0], capNf * 1e-9f};
		k.down = {PAIRS[pair][1], capNf * 1e-9f};
		float drive = driveDb(c), bias = biasPct(c), odd = oddPct(c);
		k.drive = dbToGain(drive);
		k.bias = bias / 100.f * 0.6f;
		k.hDrive = dbToGain(12.f);
		k.blend = odd / 100.f;
		k.tone = 800.f * std::pow(25.f, params[TONE_PARAM].getValue());
		k.mix = mixPct(c) / 100.f;
		k.output = dbToGain(-3.f);
		engine[c].prepare(k);
		float g = autogain::autoGain(PAIRS[pair][0], PAIRS[pair][1], drive, odd, capNf, capNf, bias, 12.f);
		engine[c].setTrim(g, now ? 0 : BLOCK);
	}

	// Patched CV, every sample (cheap: one pow, only with DRIVE CV in).
	void cv(int c) {
		Controls& k = ctl[c];
		if (inputs[DRIVE_INPUT].isConnected()) k.drive = dbToGain(driveDb(c));
		if (inputs[BIAS_INPUT].isConnected()) k.bias = biasPct(c) / 100.f * 0.6f;
		if (inputs[ODD_INPUT].isConnected()) k.blend = oddPct(c) / 100.f;
		if (inputs[MIX_INPUT].isConnected()) k.mix = mixPct(c) / 100.f;
	}

	void process(const ProcessArgs& args) override {
		int channels = clamp(std::max(inputs[IN_L_INPUT].getChannels(), inputs[IN_R_INPUT].getChannels()), 1, MAX_POLY);
		bool rightIn = inputs[IN_R_INPUT].isConnected();
		bool newBlock = blockStep == 0;
		if (++blockStep >= BLOCK) blockStep = 0;
		for (int c = 0; c < channels; c++) {
			if (newBlock || c >= lastChannels) block(c, fresh || c >= lastChannels);
			else cv(c);
			const Controls& k = ctl[c];
			float l = inputs[IN_L_INPUT].getPolyVoltage(c);
			float x[2] = {l / 5.f, (rightIn ? inputs[IN_R_INPUT].getPolyVoltage(c) : l) / 5.f};
			float y[2];
			engine[c].process(x, 2, k, y);
			outputs[OUT_L_OUTPUT].setVoltage(5.f * y[0], c);
			outputs[OUT_R_OUTPUT].setVoltage(5.f * y[1], c);
			if (c == 0 && ++viewStep >= 512) {
				viewStep = 0;
				view = k;
			}
		}
		if (newBlock) fresh = false;
		lastChannels = channels;
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}
};

// ---------------------------------------------------------------- the screen

// The plugin's picture: a slow sine through the real circuit at ten input levels, nested. The
// top half (the up diode) in lavender, the bottom half (the down diode) in cream, so a lopsided
// pair shows two different shapes. Redrawn when a control (or its CV) moves.
struct DiodeScreen : Widget {
	OddDiode* module = nullptr;
	static const int N = 10, P = 192;
	float curve[N][P] = {};
	Controls last;
	bool have = false;

	static bool same(const Controls& a, const Controls& b) {
		return a.up.kind == b.up.kind && a.down.kind == b.down.kind && a.up.cap == b.up.cap && a.drive == b.drive && a.bias == b.bias &&
			a.blend == b.blend;
	}
	void compute(const Controls& k) {
		float norm = 1.f / (knee(k.up.kind) + knee(k.down.kind));
		float dt = 1.f / 19200.f;
		for (int j = 0; j < N; j++) {
			Clipper cl;
			float a = float(j + 1) / N;
			for (int i = 0; i < 2 * P; i++) {
				float s = a * std::sin(2.f * float(M_PI) * i / P);
				float d = cl.process(s * k.drive * 0.5f + k.bias, k.up, k.down, dt) * norm;
				float h = 0.5f * harmonics(s * k.hDrive, k.levels);
				if (i >= P) curve[j][i - P] = d * (1.f - k.blend) + h * k.blend;
			}
			// take the bias offset out, as the module's DC block does
			float mean = 0.f;
			for (int i = 0; i < P; i++) mean += curve[j][i];
			mean /= P;
			for (int i = 0; i < P; i++) curve[j][i] -= mean;
		}
		last = k;
		have = true;
	}
	void step() override {
		Controls k = module ? module->view : Controls();
		if (!module) {
			k.drive = dbToGain(18.f);
			k.hDrive = dbToGain(12.f);
		}
		if (!have || !same(k, last)) compute(k);
		Widget::step();
	}
	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		float w = box.size.x, h = box.size.y, mid = h / 2, A = h / 2 - mm2px(1.4f);
		nvgSave(vg);
		nvgScissor(vg, 0, 0, w, h);
		float peak = 0.05f;
		for (int i = 0; i < P; i++) peak = std::max(peak, std::fabs(curve[N - 1][i]));
		for (int side = 0; side < 2; side++) {
			float sg = side == 0 ? 1.f : -1.f;
			NVGcolor col = side == 0 ? LAVENDER.face : sig::CREAM;
			for (int j = 0; j < N; j++) {
				nvgBeginPath(vg);
				int pts = 3 * P;
				for (int i = 0; i <= pts; i++) {
					float v = std::max(0.f, sg * curve[j][i % P] / peak);
					float x = w * i / pts, y = mid - sg * v * A;
					if (i == 0) nvgMoveTo(vg, x, y);
					else nvgLineTo(vg, x, y);
				}
				NVGcolor c = col;
				c.a = j == N - 1 ? 1.f : 0.25f + 0.5f * (j + 1) / N;
				nvgStrokeColor(vg, c);
				nvgStrokeWidth(vg, mm2px(j == N - 1 ? 0.4f : 0.13f));
				nvgStroke(vg);
			}
		}
		nvgBeginPath(vg);
		nvgMoveTo(vg, 0, mid);
		nvgLineTo(vg, w, mid);
		nvgStrokeColor(vg, nvgRGBAf(1, 1, 1, 0.4f));
		nvgStrokeWidth(vg, mm2px(0.2f));
		nvgStroke(vg);
		nvgRestore(vg);
	}
};

struct OddDiodeWidget : ModuleWidget {
	OddDiodeWidget(OddDiode* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/ODD-DIODE.svg")));

		sig::Labels* labels = createWidget<sig::Labels>(Vec(0, 0));
		labels->title = "ODD DIODE";
		labels->what = "ASYMMETRIC DIODE FUZZ";
		labels->col = LAVENDER;
		labels->big[0] = "DRIVE";
		labels->big[1] = "BIAS";
		const char* small[4] = {"CAP", "ODD", "TONE", "MIX"};
		const char* cv[4] = {"DRIVE", "BIAS", "ODD", "MIX"};
		for (int i = 0; i < 4; i++) {
			labels->small[i] = small[i];
			labels->cv[i] = cv[i];
		}
		sig::addFx10(this, module, labels, OddDiode::DRIVE_PARAM, OddDiode::CAP_PARAM, OddDiode::DRIVE_INPUT, OddDiode::IN_L_INPUT,
			OddDiode::OUT_L_OUTPUT, {OddDiode::BIAS_PARAM});

		DiodeScreen* screen = createWidget<DiodeScreen>(mm2px(Vec(sig::fx10::SCREEN_X, sig::fx10::SCREEN_Y)));
		screen->box.size = mm2px(Vec(sig::fx10::SCREEN_W, sig::fx10::SCREEN_H));
		screen->module = module;
		addChild(screen);

		sig::addSegments(this, module, OddDiode::PAIR_PARAM, {"SI·SI", "GE·LED", "GE·GE"}, LAVENDER, 1);
	}

	void appendContextMenu(Menu* menu) override {
		OddDiode* m = getModule<OddDiode>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Quality", {"Low (4x, lighter)", "High (8x, less aliasing)"},
			[=]() { return m->quality == HIGH ? 1 : 0; }, [=](int i) { m->setQuality(i ? HIGH : LOW); }));
	}
};

Model* modelOddDiode = createModel<OddDiode, OddDiodeWidget>("ODD-DIODE");
