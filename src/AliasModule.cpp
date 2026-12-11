// ALIAS for VCV Rack: a saw whose harmonics fold back at a moving virtual sample rate, as a raw
// poly oscillator. Panel: layout B "Grid" (docs/mockups/alias-layouts.html), the family's bright
// look. Sound: src/Alias.hpp, the ALIAS plugin's oscillator.
// GATE + ATK/REL (2026-12-09): a built-in attack/release envelope on both outs, per channel.
// With GATE unpatched the envelope stays open, so older patches drone as before.
#include "plugin.hpp"
#include "Kit.hpp"
#include "Alias.hpp"
#include <atomic>

using namespace alias;

static const int MAX_POLY = 16;
static const float DC_CUTOFF = 18.f;
static const float OUT_GAIN = 3.f;

// Clean up to 6 V, then a soft knee into 10 V (was tanh from 0 V into 8 V, which squashed every
// voice a little).
inline float ceiling(float x) {
	float a = std::fabs(x);
	if (a <= 6.f) return x;
	return std::copysign(6.f + 4.f * std::tanh((a - 6.f) / 4.f), x);
}

// What the screen shows: channel 1's pitch and rate, now and then.
struct AliasView {
	std::atomic<int> version{0};
	float pitch = dsp::FREQ_C4;
	float rate = 1690.f;
	float tilt = 0.8f;
	float ratio = 7.68f;
	bool tracked = true;
};

struct AliasChannel {
	Oscillator osc;
	float dcX[2] = {}, dcY[2] = {};
	float rate = 0.f;
	float env = 1.f;
	dsp::SchmittTrigger gate;
	void clear() {
		osc.reset();
		dcX[0] = dcX[1] = dcY[0] = dcY[1] = 0.f;
	}
};

// Shows the Rate knob as Hz (Fixed) or as a ratio of the note (Tracked).
struct RateQuantity : ParamQuantity {
	int modeParam = 0;
	bool tracked() { return module && module->params[modeParam].getValue() < 0.5f; }
	std::string getDisplayValueString() override {
		float v = getValue();
		if (tracked()) return string::f("%.2f×", ratio(v));
		float hz = rateHz(v);
		return hz >= 1000.f ? string::f("%.2f kHz", hz / 1000.f) : string::f("%.0f Hz", hz);
	}
	void setDisplayValueString(std::string s) override {
		float x = std::atof(s.c_str());
		if (x <= 0.f) return;
		if (tracked()) setValue(std::log(x / RATIO_MIN) / std::log(RATIO_MAX / RATIO_MIN));
		else {
			if (s.find('k') != std::string::npos) x *= 1000.f;
			setValue(std::log(x / RATE_HZ_MIN) / std::log(RATE_HZ_MAX / RATE_HZ_MIN));
		}
	}
	std::string getUnit() override { return ""; }
};

struct Alias : Module {
	enum ParamId {
		RATE_PARAM, TILT_PARAM, SPREAD_PARAM, FM_PARAM, MODE_PARAM, RATE_CV_PARAM,
		// in the right-click menu
		TUNE_PARAM, OUTPUT_PARAM,
		ATTACK_PARAM, RELEASE_PARAM,
		PARAMS_LEN
	};
	enum InputId { VOCT_INPUT, FM_INPUT, RATE_INPUT, TILT_INPUT, SPREAD_INPUT, GATE_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	AliasChannel ch[MAX_POLY];
	float sampleRate = 0.f, dcCoeff = 0.f;
	dsp::ClockDivider viewDivider;
	AliasView view;

	Alias() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		// "Tracked Metal", the plugin's first preset: rate 7.68 × the note.
		RateQuantity* rq = configParam<RateQuantity>(RATE_PARAM, 0.f, 1.f, 0.547f, "Rate");
		rq->modeParam = MODE_PARAM;
		configParam(TILT_PARAM, 0.3f, 2.f, 0.8f, "Tilt (bright … dark)");
		configParam(SPREAD_PARAM, 0.f, 1.f, 0.4f, "Spread (harmonics across the stereo field)", "%", 0.f, 100.f);
		configParam(FM_PARAM, -1.f, 1.f, 0.f, "FM amount (exponential)", "%", 0.f, 100.f);
		configSwitch(MODE_PARAM, 0.f, 1.f, 0.f, "Rate mode", {"Tracked (ratio of the note: same colour on every key)", "Fixed (Hz: every note folds differently)"});
		configParam(RATE_CV_PARAM, -1.f, 1.f, 1.f, "Rate CV amount (1 V/oct at 100 %)", "%", 0.f, 100.f);
		configParam(TUNE_PARAM, -24.f, 24.f, 0.f, "Tune", " semitones");
		configParam(OUTPUT_PARAM, -24.f, 12.f, 0.f, "Output", " dB");
		// 1 ms - 2 s and 5 ms - 5 s, exponential, as on TOYBOX
		configParam(ATTACK_PARAM, 0.f, 1.f, std::log(2.f) / std::log(2000.f), "Attack", " ms", 2000.f, 1.f);
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(300.f / 5.f) / std::log(1000.f), "Release", " ms", 1000.f, 5.f);
		paramQuantities[TUNE_PARAM]->randomizeEnabled = false;
		paramQuantities[OUTPUT_PARAM]->randomizeEnabled = false;

		configInput(VOCT_INPUT, "1 V/oct (sets the number of channels)");
		configInput(FM_INPUT, "FM (exponential, through the FM knob)");
		configInput(RATE_INPUT, "Rate CV (octaves, through the Rate CV trimpot)");
		configInput(TILT_INPUT, "Tilt CV (10 V = the whole range)");
		configInput(SPREAD_INPUT, "Spread CV (10 V = full)");
		configInput(GATE_INPUT, "Gate (polyphonic): opens the envelope. Unpatched: always open");
		configOutput(OUT_L_OUTPUT, "Left (mono when Right is not patched)");
		configOutput(OUT_R_OUTPUT, "Right");

		viewDivider.setDivision(512);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (auto& c : ch) c.clear();
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sampleRate) {
			sampleRate = args.sampleRate;
			dcCoeff = std::exp(-2.f * PI_F * DC_CUTOFF / sampleRate);
			for (auto& c : ch) c.clear();
		}
		bool gated = inputs[GATE_INPUT].isConnected();
		int channels = clamp(std::max(inputs[VOCT_INPUT].getChannels(), inputs[GATE_INPUT].getChannels()), 1, MAX_POLY);
		// attack: a straight rise; release: falls 60 dB in the set time
		float atk = 0.001f * std::pow(2000.f, params[ATTACK_PARAM].getValue());
		float rel = 0.005f * std::pow(1000.f, params[RELEASE_PARAM].getValue());
		float up = args.sampleTime / atk, down = 1.f - std::exp(-6.9f * args.sampleTime / rel);
		bool tracked = params[MODE_PARAM].getValue() < 0.5f;
		bool stereo = outputs[OUT_R_OUTPUT].isConnected();
		// 3 (was 5): the plugin's preset tones peak at about 5 V a voice, Rack's audio level, instead
		// of 6-8 V into the ceiling (2026-12-11, like the plugin's preset levels fix).
		float outGain = OUT_GAIN * std::pow(10.f, params[OUTPUT_PARAM].getValue() / 20.f);

		for (int c = 0; c < channels; c++) {
			AliasChannel& v = ch[c];
			if (gated) {
				v.gate.process(inputs[GATE_INPUT].getPolyVoltage(c), 0.1f, 1.f);
				if (v.gate.isHigh()) v.env = std::min(1.f, v.env + up);
				else {
					v.env -= v.env * down;
					if (v.env < 1e-5f) v.env = 0.f;
				}
			}
			else v.env = 1.f;  // patching GATE later starts from open, then falls when the gate is low
			if (v.osc.due()) {
				float pitchV = params[TUNE_PARAM].getValue() / 12.f + inputs[VOCT_INPUT].getVoltage(c)
					+ inputs[FM_INPUT].getPolyVoltage(c) * params[FM_PARAM].getValue();
				float pitch = dsp::FREQ_C4 * dsp::exp2_taylor5(clamp(pitchV, -10.f, 6.f));
				float knob = params[RATE_PARAM].getValue();
				float base = tracked ? ratio(knob) * pitch : rateHz(knob);
				float oct = inputs[RATE_INPUT].getPolyVoltage(c) * params[RATE_CV_PARAM].getValue();
				float rate = clamp(base * dsp::exp2_taylor5(clamp(oct, -10.f, 10.f)), MIN_RATE, sampleRate);
				float tilt = clamp(params[TILT_PARAM].getValue() + inputs[TILT_INPUT].getPolyVoltage(c) * 0.17f, 0.3f, 2.f);
				float spread = clamp(params[SPREAD_PARAM].getValue() + inputs[SPREAD_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);
				v.osc.shape(tilt, spread);
				v.osc.retarget(pitch, rate, sampleRate);
				v.rate = rate;
				if (c == 0 && viewDivider.process()) {
					view.pitch = pitch;
					view.rate = rate;
					view.tilt = tilt;
					view.ratio = rate / pitch;
					view.tracked = tracked;
					view.version.fetch_add(1, std::memory_order_release);
				}
			}
			float s[2];
			v.osc.sample(s[0], s[1]);
			// DC blocker: folded harmonics can sit right on 0 Hz.
			for (int i = 0; i < 2; i++) {
				float y = s[i] - v.dcX[i] + dcCoeff * v.dcY[i];
				v.dcX[i] = s[i];
				v.dcY[i] = y;
				s[i] = y * outGain * v.env;
			}
			float l = stereo ? s[0] * M_SQRT2 : (s[0] + s[1]) * M_SQRT1_2;
			float r = s[1] * M_SQRT2;
			outputs[OUT_L_OUTPUT].setVoltage(ceiling(l), c);
			outputs[OUT_R_OUTPUT].setVoltage(ceiling(r), c);
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}
};

// ---------------------------------------------------------------- widgets

static const NVGcolor INK = kit::BRIGHT_INK;
static const NVGcolor SUB = kit::BRIGHT_SUB;
static const NVGcolor RISO_RED = nvgRGB(255, 74, 61);
static const NVGcolor RISO_BLUE = nvgRGB(31, 58, 168);
static const NVGcolor DOT = nvgRGB(125, 150, 255);

// Positions: scripts/make_alias_svgs.py.
static const float W = 60.96f;
static const Vec KNOB_RATE(14.5f, 58.f), KNOB_TILT(46.46f, 58.f), KNOB_SPREAD(14.5f, 78.5f), KNOB_FM(46.46f, 78.5f);
static const Vec TRIM(30.48f, 78.5f), SWITCH(30.48f, 58.f);
static const float JACK_X[5] = {8.48f, 19.48f, 30.48f, 41.48f, 52.48f};
static const float ROW1_Y = 96.5f, ROW2_Y = 110.5f;  // row 2: GATE ATK REL OUT L OUT R

struct AliasLabels : Widget {
	Alias* module = nullptr;
	void draw(const DrawArgs& args) override {
		auto title = kit::titleFont();
		if (!title) return;
		NVGcontext* vg = args.vg;
		kit::header(vg, title, kit::BRIGHT, W, "ALIAS", "FOLDED HARMONICS");
		const float ky = 8.9f;
		kit::text(vg, title, KNOB_RATE.x, KNOB_RATE.y + ky, 2.7f, "RATE", INK);
		kit::text(vg, title, KNOB_TILT.x, KNOB_TILT.y + ky, 2.7f, "TILT", INK);
		kit::text(vg, title, KNOB_SPREAD.x, KNOB_SPREAD.y + ky, 2.7f, "SPREAD", INK);
		kit::text(vg, title, KNOB_FM.x, KNOB_FM.y + ky, 2.7f, "FM", INK);

		bool tracked = !module || module->params[Alias::MODE_PARAM].getValue() < 0.5f;
		kit::text(vg, title, SWITCH.x, SWITCH.y - 6.4f, 2.1f, "TRACK", tracked ? INK : SUB);
		kit::text(vg, title, SWITCH.x, SWITCH.y + 6.6f, 2.1f, "FIXED", tracked ? SUB : INK);
		kit::text(vg, title, TRIM.x, TRIM.y + 6.4f, 2.0f, "RATE CV", INK);

		const char* row1[5] = {"V/OCT", "FM", "RATE", "TILT", "SPREAD"};
		for (int i = 0; i < 5; i++) kit::text(vg, title, JACK_X[i], ROW1_Y + 5.8f, 2.3f, row1[i], INK);
		kit::text(vg, title, JACK_X[0], ROW2_Y + 5.8f, 2.3f, "GATE", INK);
		kit::text(vg, title, JACK_X[1], ROW2_Y + 6.6f, 2.3f, "ATK", INK);
		kit::text(vg, title, JACK_X[2], ROW2_Y + 6.6f, 2.3f, "REL", INK);
		kit::text(vg, title, JACK_X[3], ROW2_Y + 6.0f, 2.3f, "OUT L", kit::boxInk(kit::BRIGHT));
		kit::text(vg, title, JACK_X[4], ROW2_Y + 6.0f, 2.3f, "OUT R", kit::boxInk(kit::BRIGHT));
	}
};

// The folded spectrum (as in the plugin since 2026-12-11, round 2 V2): 0 Hz on the left wall,
// rate/2 on the right, one bar per harmonic where k·f folds to, as tall as it is loud. Red bars
// landed straight, blue ones bounced back off a wall an odd number of times.
struct AliasScreen : Widget {
	Alias* module = nullptr;
	static const int ROWS = 24;

	static float gridStep(float span, float n) {
		float raw = span / n;
		float mag = std::pow(10.f, std::floor(std::log10(std::max(raw, 1e-3f))));
		for (float m : {1.f, 2.f, 5.f, 10.f})
			if (m * mag >= raw) return m * mag;
		return 10.f * mag;
	}
	static std::string hz(float v) {
		return v >= 1000.f ? string::f("%.2f kHz", v / 1000.f) : string::f("%.0f Hz", v);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		float w = box.size.x, h = box.size.y;
		float pitch = 220.f, rate = 1690.f, tilt = 0.8f, ratioShown = 7.68f;
		bool tracked = true;
		if (module) {
			const AliasView& v = module->view;
			pitch = v.pitch;
			rate = v.rate;
			tilt = v.tilt;
			ratioShown = v.ratio;
			tracked = v.tracked;
		}
		float half = rate * 0.5f;
		float left = mm2px(3.4f), right = w - mm2px(3.4f);
		float top = mm2px(6.6f), bot = h - mm2px(2.6f);
		auto px = [&](float hz) { return left + (right - left) * clamp(hz / half, 0.f, 1.f); };

		nvgScissor(vg, 0, 0, w, h);
		// frequency grid: dotted blue lines on round numbers
		float step = gridStep(half, 6.f);
		for (float g = step; g < half * 0.999f; g += step) {
			float gx = px(g);
			for (float y = top; y < bot; y += mm2px(1.3f)) {
				nvgBeginPath(vg);
				nvgMoveTo(vg, gx, y);
				nvgLineTo(vg, gx, std::min(y + mm2px(0.4f), bot));
				nvgStrokeColor(vg, nvgRGBA(70, 100, 230, 130));
				nvgStrokeWidth(vg, 0.8f);
				nvgStroke(vg);
			}
		}
		// the walls and the floor
		for (float wx : {left - mm2px(0.9f), right}) {
			nvgBeginPath(vg);
			nvgRoundedRect(vg, wx, top - mm2px(1.0f), mm2px(0.9f), bot - top + mm2px(1.0f), mm2px(0.3f));
			nvgFillColor(vg, RISO_RED);
			nvgFill(vg);
		}
		nvgBeginPath(vg);
		nvgMoveTo(vg, left, bot);
		nvgLineTo(vg, right, bot);
		nvgStrokeColor(vg, DOT);
		nvgStrokeWidth(vg, 1.f);
		nvgStroke(vg);

		// bars, the quiet high ones first so the loud low ones sit on top
		float t = clamp(tilt, 0.3f, 2.f);
		float barW = mm2px(0.9f);
		float labelX[4] = {}, labelY[4] = {};
		for (int k = ROWS; k >= 1; k--) {
			float f = k * pitch;
			float bx = px(fold(f, rate));
			float bh = std::max((bot - top) * std::pow((float) k, -t * 0.5f), mm2px(0.6f));
			bool bounced = half > 0.f && ((int) std::floor(f / half)) % 2 == 1;
			nvgBeginPath(vg);
			nvgRoundedRect(vg, bx - barW * 0.5f, bot - bh, barW, bh, barW * 0.5f);
			nvgFillColor(vg, bounced ? DOT : RISO_RED);
			nvgFill(vg);
			if (k <= 4) {
				labelX[k - 1] = bx;
				labelY[k - 1] = bot - bh;
			}
		}

		auto mono = kit::monoFont();
		if (mono) {
			// numbers on the first four, skipping any that would sit on a lower one
			float placed[4];
			int n = 0;
			for (int k = 0; k < 4; k++) {
				bool clear = true;
				for (int i = 0; i < n; i++)
					if (std::fabs(placed[i] - labelX[k]) < mm2px(2.2f)) clear = false;
				if (!clear) continue;
				placed[n++] = labelX[k];
				kit::text(vg, mono, px2mm(labelX[k]), px2mm(labelY[k]) - 1.2f, 1.9f, string::f("%d", k + 1).c_str(),
					nvgRGB(220, 220, 226));
			}
			std::string mode = tracked ? string::f("TRACKED %.2f×", ratioShown) : std::string("FIXED");
			kit::text(vg, mono, 2.4f, 2.6f, 1.9f, mode.c_str(), nvgRGB(150, 150, 156), NVG_ALIGN_LEFT);
			kit::text(vg, mono, px2mm(w) - 2.4f, 2.6f, 1.9f, (hz(half) + " = RATE/2").c_str(), RISO_RED, NVG_ALIGN_RIGHT);
		}
		nvgResetScissor(vg);
	}
	static float px2mm(float px) { return px / mm2px(1.f); }
};

struct AliasKnob : kit::Knob {
	AliasKnob(const char* tag, const char* cap, bool light = false) : kit::Knob(kit::brightBg(tag, cap), kit::brightFg(tag, light)) {}
};
struct RedKnob : AliasKnob {
	RedKnob() : AliasKnob("110", "red") {}
};
struct BlueKnob : AliasKnob {
	BlueKnob() : AliasKnob("110", "blue", true) {}
};
struct AliasLightKnob : AliasKnob {
	AliasLightKnob() : AliasKnob("110", "light") {}
};
struct AliasTrim : AliasKnob {
	AliasTrim() : AliasKnob("56", "light") {}
};
struct AliasEnvKnob : AliasKnob {
	AliasEnvKnob() : AliasKnob("76", "light") {}
};
struct ModeSwitch : SvgSwitch {
	ModeSwitch() {
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/alias/switch-0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/alias/switch-1.svg")));
	}
};

struct AliasMenuSlider : ui::Slider {
	explicit AliasMenuSlider(Quantity* q) {
		quantity = q;
		box.size.x = 200.f;
	}
};

struct AliasWidget : ModuleWidget {
	AliasWidget(Alias* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/ALIAS.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		AliasLabels* labels = createWidget<AliasLabels>(Vec(0, 0));
		labels->box.size = box.size;
		labels->module = module;
		addChild(labels);

		AliasScreen* screen = createWidget<AliasScreen>(mm2px(Vec(4.0f, 21.4f)));
		screen->box.size = mm2px(Vec(52.96f, 25.0f));
		screen->module = module;
		addChild(screen);

		addParam(createParamCentered<RedKnob>(mm2px(KNOB_RATE), module, Alias::RATE_PARAM));
		addParam(createParamCentered<BlueKnob>(mm2px(KNOB_TILT), module, Alias::TILT_PARAM));
		addParam(createParamCentered<AliasLightKnob>(mm2px(KNOB_SPREAD), module, Alias::SPREAD_PARAM));
		addParam(createParamCentered<AliasLightKnob>(mm2px(KNOB_FM), module, Alias::FM_PARAM));
		addParam(createParamCentered<ModeSwitch>(mm2px(SWITCH), module, Alias::MODE_PARAM));
		addParam(createParamCentered<AliasTrim>(mm2px(TRIM), module, Alias::RATE_CV_PARAM));

		const int row1[5] = {Alias::VOCT_INPUT, Alias::FM_INPUT, Alias::RATE_INPUT, Alias::TILT_INPUT, Alias::SPREAD_INPUT};
		for (int i = 0; i < 5; i++) addInput(createInputCentered<kit::Jack>(mm2px(Vec(JACK_X[i], ROW1_Y)), module, row1[i]));
		addInput(createInputCentered<kit::Jack>(mm2px(Vec(JACK_X[0], ROW2_Y)), module, Alias::GATE_INPUT));
		addParam(createParamCentered<AliasEnvKnob>(mm2px(Vec(JACK_X[1], ROW2_Y)), module, Alias::ATTACK_PARAM));
		addParam(createParamCentered<AliasEnvKnob>(mm2px(Vec(JACK_X[2], ROW2_Y)), module, Alias::RELEASE_PARAM));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(JACK_X[3], ROW2_Y)), module, Alias::OUT_L_OUTPUT));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(JACK_X[4], ROW2_Y)), module, Alias::OUT_R_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Alias* m = getModule<Alias>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Tune"));
		menu->addChild(new AliasMenuSlider(m->paramQuantities[Alias::TUNE_PARAM]));
		menu->addChild(createMenuLabel("Output"));
		menu->addChild(new AliasMenuSlider(m->paramQuantities[Alias::OUTPUT_PARAM]));
	}
};

Model* modelAlias = createModel<Alias, AliasWidget>("ALIAS");
