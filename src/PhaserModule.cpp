// PHASER for VCV Rack: the signature phaser, one of the ten signature effect modules (10HP,
// SigKit.hpp). The plugin's engine (src/Phaser.hpp). Panel: NAPKIN "SIGNATURE FX RACK · mockups"
// (Colour face, 10HP), lime, the colour PHASER got in MULTI.
//
// Controls (the mockup): 4 / 8 / 12 / DUAL (DUAL: two chains of 8); RATE, DEPTH; CENTRE, FEEDBK,
// DRIFT, MIX; CV RATE, CENTRE (V/OCT), FEEDBK, CLOCK. Opens like the plugin (Depth 76, Centre
// 725 Hz, Feedback 60, Drift 50, Mix 50, Iron, Round and Dark Top on, Space and Orbit 50), running
// Free at 0.2 Hz. With CLOCK patched (one pulse a beat) the sweep locks to it and RATE picks how
// many beats one sweep takes (2 bars by default, as the plugin's Sync). Motion Hits, Cross, Space,
// Orbit, Iron, Round, Dark Top, Sensitivity, Glide and Level are in the right-click menu.
#include "plugin.hpp"
#include "SigKit.hpp"
#include "Phaser.hpp"

static const int MAX_POLY = 16;
static const sig::Colour LIME = sig::colour(0xcfe27a, 0xbfd45f, 0x4f5c14);

// The plugin's Sync choices, in beats.
static const int DIVS = 9;
static const float DIV_BEATS[DIVS] = {2.f / 3.f, 1.f, 4.f / 3.f, 1.5f, 2.f, 3.f, 4.f, 8.f, 16.f};
static const char* DIV_NAMES[DIVS] = {"1/4T", "1/4", "1/2T", "1/4.", "1/2", "1/2.", "1 BAR", "2 BARS", "4 BARS"};
static inline int divOf(float v) { return clamp((int) std::round(v * (DIVS - 1)), 0, DIVS - 1); }
static inline float rateHz(float v) { return 0.02f * std::pow(250.f, clamp(v, 0.f, 1.f)); } // 0.02 .. 5 Hz

struct PhaserFx;

struct RateQuantity : ParamQuantity {
	bool clocked();
	std::string getDisplayValueString() override {
		if (clocked()) return string::f("%s a sweep (clocked)", DIV_NAMES[divOf(getValue())]);
		float hz = rateHz(getValue());
		return hz < 1.f ? string::f("%.3f Hz", hz) : string::f("%.2f Hz", hz);
	}
	void setDisplayValueString(std::string s) override {
		float hz = std::atof(s.c_str());
		if (hz > 0.f) setValue(std::log(hz / 0.02f) / std::log(250.f));
	}
};

struct PhaserFx : Module {
	enum ParamId {
		RATE_PARAM, DEPTH_PARAM, CENTRE_PARAM, FEEDBACK_PARAM, DRIFT_PARAM, MIX_PARAM, STAGES_PARAM,
		MOTION_PARAM, CROSS_PARAM, SPACE_PARAM, ORBIT_PARAM, IRON_PARAM, ROUND_PARAM, DARK_PARAM,
		SENS_PARAM, GLIDE_PARAM, LEVEL_PARAM, PARAMS_LEN
	};
	enum InputId { RATE_INPUT, CENTRE_INPUT, FEEDBACK_INPUT, CLOCK_INPUT, IN_L_INPUT, IN_R_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	phaser::Engine* engine[MAX_POLY] = {};
	phaser::Controls last[MAX_POLY];
	bool fresh[MAX_POLY] = {};

	// CLOCK: one pulse a beat.
	dsp::SchmittTrigger clock;
	long pulses = 0;
	float since = 0.f, period = 0.f;

	// Knob smoothing (the plugin smooths these over 20..50 ms).
	float sDepth = 0.76f, sLogCentre = std::log(725.f), sFeedback = 0.6f, sMix = 0.5f, sDrift = 0.5f;
	bool smoothSet = false;

	// The screen: a column of the notch map every COL_EVERY seconds (channel 1, left side).
	static const int COLS = 80, ROWS = 32;
	float map[COLS][ROWS] = {};
	float baseHist[COLS] = {};
	int col = 0;
	float colT = 0.f;
	float viewHz = 0.2f;
	int viewDiv = 7, viewStages = 8;
	bool viewClocked = false, viewHits = false, viewDual = false;

	PhaserFx() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<RateQuantity>(RATE_PARAM, 0.f, 1.f, std::log(10.f) / std::log(250.f), "Rate");
		configParam(DEPTH_PARAM, 0.f, 100.f, 76.f, "Depth (how far the sweep goes)", "%");
		// 100 Hz .. 5 kHz (100 · 50^v), default 725 Hz
		configParam(CENTRE_PARAM, 0.f, 1.f, std::log(7.25f) / std::log(50.f), "Centre (the middle of the sweep)", " Hz", 50.f, 100.f);
		paramQuantities[CENTRE_PARAM]->displayPrecision = 4;
		configParam(FEEDBACK_PARAM, 0.f, phaser::MAX_FEEDBACK * 100.f, 60.f, "Feedback", "%");
		configParam(DRIFT_PARAM, 0.f, 100.f, 50.f, "Drift (each stage wanders on its own)", "%");
		configParam(MIX_PARAM, 0.f, 100.f, 50.f, "Mix (50%: dry and phased equally, the classic phaser)", "%");
		configSwitch(STAGES_PARAM, 0.f, 3.f, 1.f, "Stages", {"4", "8", "12", "Dual (two chains of 8, the second 2.3x higher)"});
		configSwitch(MOTION_PARAM, 0.f, 1.f, 0.f, "Motion", {"Sweep (free, or locked to CLOCK)", "Hits (the notches glide up on the hits)"});
		configParam(CROSS_PARAM, 0.f, 100.f, 100.f, "Cross (the right side's sweep, from the same as the left to opposite)", "%");
		configParam(SPACE_PARAM, 0.f, 100.f, 50.f, "Space (close reflections on the phased sound)", "%");
		configParam(ORBIT_PARAM, 0.f, 100.f, 50.f, "Orbit (the phased sound leans side to side)", "%");
		configSwitch(IRON_PARAM, 0.f, 1.f, 1.f, "Iron (input transformer, the lows thicken)", {"Off", "On"});
		configSwitch(ROUND_PARAM, 0.f, 1.f, 1.f, "Round (darker saturating loop, rounder peaks)", {"Off", "On"});
		configSwitch(DARK_PARAM, 0.f, 1.f, 1.f, "Dark Top (the notches stop at 6 kHz)", {"Off", "On"});
		configParam(SENS_PARAM, -48.f, 0.f, -12.f, "Hits sensitivity", " dB");
		configParam(GLIDE_PARAM, 30.f, 2000.f, 400.f, "Hits glide (how slowly the notches come back down)", " ms");
		configParam(LEVEL_PARAM, -24.f, 12.f, 0.f, "Level", " dB");

		configInput(RATE_INPUT, "Rate CV (10% of the knob per volt)");
		configInput(CENTRE_INPUT, "Centre V/OCT");
		configInput(FEEDBACK_INPUT, "Feedback CV (9% per volt)");
		configInput(CLOCK_INPUT, "Clock (one pulse a beat; locks the sweep)");
		configInput(IN_L_INPUT, "Left (sets the number of channels)");
		configInput(IN_R_INPUT, "Right (Left when not patched)");
		configOutput(OUT_L_OUTPUT, "Left");
		configOutput(OUT_R_OUTPUT, "Right");
		configBypass(IN_L_INPUT, OUT_L_OUTPUT);
		configBypass(IN_R_INPUT, OUT_R_OUTPUT);
		resetEngines(APP->engine->getSampleRate());
	}
	~PhaserFx() {
		for (auto* e : engine) delete e;
	}

	void resetEngines(float sr) {
		for (int c = 0; c < MAX_POLY; c++) {
			delete engine[c];
			engine[c] = new phaser::Engine(sr);
			engine[c]->limit = 2.f; // 10 V: Rack keeps its headroom, runaway levels still stop
			fresh[c] = true;
		}
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { resetEngines(e.sampleRate); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (int c = 0; c < MAX_POLY; c++) {
			engine[c]->reset();
			fresh[c] = true;
		}
		smoothSet = false;
	}

	bool clocked() { return inputs[CLOCK_INPUT].isConnected(); }

	void process(const ProcessArgs& args) override {
		bool clk = clocked();
		if (clk) {
			since += 1.f;
			if (clock.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f)) {
				if (pulses > 0) period = since;
				since = 0.f;
				pulses++;
			}
		}
		else {
			pulses = 0;
			period = 0.f;
			since = 0.f;
		}
		phaser::Transport t;
		if (clk && period > 0.f) {
			t.playing = true;
			t.beat = (double) pulses - 1.0 + (double) std::min(since / period, 1.f);
			t.tempo = 60.f * args.sampleRate / period;
		}

		// smoothing toward the knobs, about 30 ms
		float depth = params[DEPTH_PARAM].getValue() / 100.f, logC = std::log(100.f) + std::log(50.f) * params[CENTRE_PARAM].getValue();
		float fb = params[FEEDBACK_PARAM].getValue() / 100.f, mix = params[MIX_PARAM].getValue() / 100.f, drift = params[DRIFT_PARAM].getValue() / 100.f;
		if (!smoothSet) {
			sDepth = depth; sLogCentre = logC; sFeedback = fb; sMix = mix; sDrift = drift;
			smoothSet = true;
		}
		float k = 1.f - std::exp(-args.sampleTime / 0.03f);
		sDepth += (depth - sDepth) * k;
		sLogCentre += (logC - sLogCentre) * k;
		sFeedback += (fb - sFeedback) * k;
		sMix += (mix - sMix) * k;
		sDrift += (drift - sDrift) * k;

		phaser::Controls base;
		bool hits = params[MOTION_PARAM].getValue() > 0.5f;
		base.motion = hits ? phaser::HITS : clk ? phaser::SYNC : phaser::FREE;
		int st = clamp((int) std::round(params[STAGES_PARAM].getValue()), 0, 3);
		base.stages = st == 0 ? 4 : st == 2 ? 12 : 8;
		base.dual = st == 3;
		base.depth = sDepth;
		base.drift = sDrift;
		base.mix = sMix;
		base.cross = params[CROSS_PARAM].getValue() / 100.f;
		base.space = params[SPACE_PARAM].getValue() / 100.f;
		base.orbit = params[ORBIT_PARAM].getValue() / 100.f;
		base.iron = params[IRON_PARAM].getValue() > 0.5f;
		base.round = params[ROUND_PARAM].getValue() > 0.5f;
		base.dark = params[DARK_PARAM].getValue() > 0.5f;
		base.sens = std::pow(10.f, params[SENS_PARAM].getValue() * 0.05f);
		base.glide = params[GLIDE_PARAM].getValue() / 1000.f;
		base.output = std::pow(10.f, params[LEVEL_PARAM].getValue() * 0.05f);

		int channels = clamp(std::max(inputs[IN_L_INPUT].getChannels(), inputs[IN_R_INPUT].getChannels()), 1, MAX_POLY);
		bool rightIn = inputs[IN_R_INPUT].isConnected();
		for (int c = 0; c < channels; c++) {
			phaser::Controls kc = base;
			float rv = params[RATE_PARAM].getValue() + 0.1f * inputs[RATE_INPUT].getPolyVoltage(c);
			kc.rate = rateHz(rv);
			kc.beats = DIV_BEATS[divOf(clamp(rv, 0.f, 1.f))];
			kc.centre = clamp(std::exp(sLogCentre) * dsp::exp2_taylor5(clamp(inputs[CENTRE_INPUT].getPolyVoltage(c), -10.f, 10.f)), 20.f, 20000.f);
			kc.feedback = clamp(sFeedback + 0.09f * inputs[FEEDBACK_INPUT].getPolyVoltage(c), 0.f, phaser::MAX_FEEDBACK);
			if (fresh[c]) {
				engine[c]->settle(kc);
				fresh[c] = false;
			}
			float l = inputs[IN_L_INPUT].getPolyVoltage(c);
			float x[2] = {l / 5.f, (rightIn ? inputs[IN_R_INPUT].getPolyVoltage(c) : l) / 5.f};
			float y[2];
			engine[c]->process(x, 2, kc, t, y);
			outputs[OUT_L_OUTPUT].setVoltage(5.f * y[0], c);
			outputs[OUT_R_OUTPUT].setVoltage(5.f * y[1], c);
			if (c == 0) {
				last[0] = kc;
				colT += args.sampleTime;
				if (colT >= 1.f / 32.f) {
					colT = 0.f;
					pushColumn(kc, args.sampleRate);
				}
			}
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}

	static float rowHz(float u) { return 30.f * std::pow(16000.f / 30.f, u); }

	void pushColumn(const phaser::Controls& kc, float sr) {
		const phaser::Now& now = engine[0]->now;
		int n = kc.stages;
		float a = std::min(2.f * (1.f - kc.mix), 1.f), b = std::min(2.f * kc.mix, 1.f);
		for (int r = 0; r < ROWS; r++) {
			float f = rowHz((r + 0.5f) / ROWS);
			map[col][r] = phaser::response(f, now.fc[0], n, kc.dual, kc.feedback, a, b, sr, kc.dark);
		}
		baseHist[col] = now.base[0];
		col = (col + 1) % COLS;
		viewHz = kc.rate;
		viewDiv = divOf(clamp(params[RATE_PARAM].getValue() + 0.1f * inputs[RATE_INPUT].getVoltage(), 0.f, 1.f));
		viewStages = n;
		viewDual = kc.dual;
		viewClocked = kc.motion == phaser::SYNC;
		viewHits = kc.motion == phaser::HITS;
	}
};

bool RateQuantity::clocked() {
	PhaserFx* m = dynamic_cast<PhaserFx*>(module);
	return m && m->clocked();
}

// ---------------------------------------------------------------- the screen

// The picked mockup's notch map, live: time runs left to right (the last 2.5 s), frequency up
// (30 Hz .. 16 kHz, log), lit where the phaser passes and dark in its notches, as channel 1's left
// side runs it. A cream line follows the sweep's middle.
struct PhaserScreen : Widget {
	PhaserFx* module = nullptr;

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		const int COLS = PhaserFx::COLS, ROWS = PhaserFx::ROWS;
		float w = box.size.x, h = box.size.y, x0 = mm2px(0.6f), x1 = w - mm2px(0.6f), top = mm2px(0.6f), bot = h - mm2px(0.6f);
		static float demo[COLS][ROWS];
		static float demoBase[COLS];
		const float(*map)[ROWS] = demo;
		const float* baseH = demoBase;
		int start = 0;
		std::string label = "8 · 0.20 HZ";
		if (module) {
			map = module->map;
			baseH = module->baseHist;
			start = module->col;
			if (module->viewHits) label = "HITS";
			else if (module->viewClocked) label = DIV_NAMES[module->viewDiv];
			else label = module->viewHz < 1.f ? string::f("%.2f HZ", module->viewHz) : string::f("%.1f HZ", module->viewHz);
			label = (module->viewDual ? std::string("DUAL") : std::to_string(module->viewStages)) + " · " + label;
		}
		else {
			// the module browser: the opening sweep, made up from the engine's own maths
			float fc[2 * phaser::MAX_STAGES];
			for (int i = 0; i < COLS; i++) {
				float ph = 0.6f + 2.f * float(M_PI) * i / COLS * 1.2f;
				float u = 0.5f - 0.5f * std::cos(ph);
				float base = phaser::sweepHz(u, 0.76f, 725.f);
				for (int k = 0; k < 8; k++) fc[k] = base * phaser::SPREAD[k] * (1.f + 0.06f * std::sin(i * 0.21f + k));
				for (int r = 0; r < ROWS; r++)
					demo[i][r] = phaser::response(PhaserFx::rowHz((r + 0.5f) / ROWS), fc, 8, false, 0.6f, 1.f, 1.f, 48000.f, true);
				demoBase[i] = base;
			}
		}
		nvgSave(vg);
		nvgScissor(vg, mm2px(0.3f), mm2px(0.3f), w - mm2px(0.6f), h - mm2px(0.6f));
		float cw = (x1 - x0) / COLS, rh = (bot - top) / ROWS;
		for (int i = 0; i < COLS; i++) {
			int c = (start + i) % COLS;
			for (int r = 0; r < ROWS; r++) {
				float db = 20.f * std::log10(map[c][r] + 1e-6f);
				float g = clamp((db + 30.f) / 36.f, 0.f, 1.f);
				float o = 0.04f + 0.6f * g * g * g;
				nvgBeginPath(vg);
				nvgRect(vg, x0 + i * cw, bot - (r + 1) * rh, cw + 0.3f, rh + 0.3f);
				// solid (the screen's ink under the lime), so overlapping cells draw no seams
				nvgFillColor(vg, nvgLerpRGBA(sig::INK, LIME.face, o));
				nvgFill(vg);
			}
		}
		// the sweep's middle
		nvgBeginPath(vg);
		for (int i = 0; i < COLS; i++) {
			int c = (start + i) % COLS;
			float hz = baseH[c] > 1.f ? baseH[c] : 725.f;
			float u = std::log(hz / 30.f) / std::log(16000.f / 30.f);
			float x = x0 + (i + 0.5f) * cw, y = bot - clamp(u, 0.f, 1.f) * (bot - top);
			if (i == 0) nvgMoveTo(vg, x, y);
			else nvgLineTo(vg, x, y);
		}
		nvgStrokeColor(vg, nvgRGBAf(sig::CREAM.r, sig::CREAM.g, sig::CREAM.b, 0.55f));
		nvgStrokeWidth(vg, mm2px(0.25f));
		nvgStroke(vg);
		auto f = sig::wide();
		if (f) sig::text(vg, f, w / mm2px(1.f) - 1.6f, 3.2f, 1.4f, label.c_str(), LIME.face, NVG_ALIGN_RIGHT, 0.05f);
		nvgRestore(vg);
	}
};

// A slider for a param that has no knob on the panel (right-click menu).
struct PhaserSlider : ui::Slider {
	PhaserSlider(ParamQuantity* q) {
		quantity = q;
		box.size.x = 220.f;
	}
};

struct PhaserWidget : ModuleWidget {
	PhaserWidget(PhaserFx* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/PHASER.svg")));

		sig::Labels* labels = createWidget<sig::Labels>(Vec(0, 0));
		labels->title = "PHASER";
		labels->what = "DRIFTING ALLPASS";
		labels->col = LIME;
		labels->big[0] = "RATE";
		labels->big[1] = "DEPTH";
		const char* small[4] = {"CENTRE", "FEEDBK", "DRIFT", "MIX"};
		const char* cv[4] = {"RATE", "CENTRE", "FEEDBK", "CLOCK"};
		for (int i = 0; i < 4; i++) {
			labels->small[i] = small[i];
			labels->cv[i] = cv[i];
		}
		sig::addFx10(this, module, labels, PhaserFx::RATE_PARAM, PhaserFx::CENTRE_PARAM, PhaserFx::RATE_INPUT, PhaserFx::IN_L_INPUT,
			PhaserFx::OUT_L_OUTPUT, {});

		PhaserScreen* screen = createWidget<PhaserScreen>(mm2px(Vec(sig::fx10::SCREEN_X, sig::fx10::SCREEN_Y)));
		screen->box.size = mm2px(Vec(sig::fx10::SCREEN_W, sig::fx10::SCREEN_H));
		screen->module = module;
		addChild(screen);

		sig::addSegments(this, module, PhaserFx::STAGES_PARAM, {"4", "8", "12", "DUAL"}, LIME, 1);
	}

	void appendContextMenu(Menu* menu) override {
		PhaserFx* m = getModule<PhaserFx>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Motion", {"Sweep (free, or locked to CLOCK)", "Hits (the notches glide up on the hits)"},
			[=]() { return (int) m->params[PhaserFx::MOTION_PARAM].getValue(); },
			[=](int i) { m->params[PhaserFx::MOTION_PARAM].setValue(i); }));
		for (int id : {PhaserFx::IRON_PARAM, PhaserFx::ROUND_PARAM, PhaserFx::DARK_PARAM}) {
			std::string name = id == PhaserFx::IRON_PARAM ? "Iron" : id == PhaserFx::ROUND_PARAM ? "Round" : "Dark Top";
			menu->addChild(createBoolMenuItem(name, "",
				[=]() { return m->params[id].getValue() > 0.5f; },
				[=](bool on) { m->params[id].setValue(on ? 1.f : 0.f); }));
		}
		menu->addChild(createMenuLabel("Character"));
		for (int id : {PhaserFx::CROSS_PARAM, PhaserFx::SPACE_PARAM, PhaserFx::ORBIT_PARAM, PhaserFx::LEVEL_PARAM})
			menu->addChild(new PhaserSlider(m->paramQuantities[id]));
		menu->addChild(createMenuLabel("Hits"));
		for (int id : {PhaserFx::SENS_PARAM, PhaserFx::GLIDE_PARAM})
			menu->addChild(new PhaserSlider(m->paramQuantities[id]));
	}
};

Model* modelPhaser = createModel<PhaserFx, PhaserWidget>("PHASER");
