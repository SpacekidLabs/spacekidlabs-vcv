// GENDY for VCV Rack: dynamic stochastic synthesis as a raw oscillator.
// GATE + ATK/REL: a built-in attack/release envelope on both outs, per channel. With GATE unpatched
// the envelope stays open, so the oscillator drones.
// Panel: 16 HP. WALK and BARRIER live in the right-click menu; the screen names them.
// Sound: src/Gendy.hpp, a port of gendy-dsp.
#include "plugin.hpp"
#include "Kit.hpp"
#include "Gendy.hpp"
#include <atomic>

using namespace gendy;

static const int MAX_POLY = 16;

// What the screen shows: channel 1's breakpoints, copied now and then.
struct GendyView {
	std::atomic<int> version{0};
	int count = 12;
	float amps[MAX_POINTS] = {};
	float edges[MAX_POINTS + 1] = {};
	float phase = 0.f;
	float curve = 0.55f;
	bool frozen = false;
};

struct GendyChannel {
	Oscillator osc;
	Decimator decimator;
	float dcX = 0.f, dcY = 0.f, low1 = 0.f, low2 = 0.f;
	float env = 1.f;
	dsp::SchmittTrigger gate;
	float place = 0.5f;
	dsp::SchmittTrigger reset;

	void clear() {
		decimator.clear();
		dcX = dcY = low1 = low2 = 0.f;
	}
};

struct Gendy : Module {
	enum ParamId {
		TIME_PARAM, AMP_PARAM, POINTS_PARAM, EVOL_PARAM,
		WALK_PARAM, BARRIER_PARAM,
		PITCH_PARAM, FM_PARAM, FREEZE_PARAM, RESET_PARAM,
		// in the right-click menu
		CURVE_PARAM, TONE_PARAM, WIDTH_PARAM, SMOOTH_PARAM, RANGE_PARAM, SHAPE_PARAM,
		SEED_PARAM, EVEN_PARAM, OUTPUT_PARAM,
		// on the panel, beside FREEZE and RESET
		ATTACK_PARAM, RELEASE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		VOCT_INPUT, FM_INPUT, TIME_INPUT, AMP_INPUT, EVOL_INPUT, POINTS_INPUT, FREEZE_INPUT, RESET_INPUT, GATE_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId {
		FREEZE_LIGHT,
		LIGHTS_LEN
	};

	GendyChannel ch[MAX_POLY];
	float sampleRate = 0.f;
	float dcCoeff = 0.f, toneCoeff = 0.f, lastTone = -1.f;
	uint64_t resets = 0;
	int lastShape = -1;
	dsp::BooleanTrigger resetButton;
	dsp::ClockDivider viewDivider;
	GendyView view;

	Gendy() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(TIME_PARAM, 0.f, 1.f, 0.18f, "Time (how far durations walk)", "%", 0.f, 100.f);
		configParam(AMP_PARAM, 0.f, 1.f, 0.24f, "Amp (how far heights walk)", "%", 0.f, 100.f);
		configParam(POINTS_PARAM, 3.f, MAX_POINTS, 12.f, "Breakpoints")->snapEnabled = true;
		configParam(EVOL_PARAM, 0.f, 1.f, 0.35f, "Evolution rate", "%", 0.f, 100.f);
		std::vector<std::string> walks;
		for (int i = 0; i < NUM_DISTRIBUTIONS; i++) walks.push_back(DISTRIBUTION_NAMES[i]);
		configSwitch(WALK_PARAM, 0.f, NUM_DISTRIBUTIONS - 1, 0.f, "Walk", walks);
		configSwitch(BARRIER_PARAM, 0.f, 2.f, 0.f, "Barriers", {"Reflect", "Wrap", "Fold"});
		configParam(PITCH_PARAM, -4.f, 4.f, 0.f, "Pitch", " Hz", 2.f, dsp::FREQ_C4);
		configParam(FM_PARAM, -1.f, 1.f, 0.f, "FM amount", "%", 0.f, 100.f);
		configSwitch(FREEZE_PARAM, 0.f, 1.f, 0.f, "Freeze", {"Off", "On"});
		configButton(RESET_PARAM, "Reset to the shape");

		configParam(CURVE_PARAM, 0.f, 1.f, 0.55f, "Curve", "%", 0.f, 100.f);
		configParam(TONE_PARAM, std::log2(150.f), std::log2(18000.f), std::log2(6500.f), "Tone", " Hz", 2.f, 1.f);
		configParam(WIDTH_PARAM, 0.f, 1.f, 0.7f, "Width", "%", 0.f, 100.f);
		configParam(SMOOTH_PARAM, 0.f, 1.f, 0.f, "Smooth", "%", 0.f, 100.f);
		configParam(RANGE_PARAM, 0.f, 1.f, 1.f, "Range", "%", 0.f, 100.f);
		std::vector<std::string> shapes;
		for (int i = 0; i < NUM_SHAPES; i++) shapes.push_back(SHAPE_NAMES[i]);
		configSwitch(SHAPE_PARAM, 0.f, NUM_SHAPES - 1, 0.f, "Shape", shapes);
		configParam(SEED_PARAM, 1.f, 65535.f, 1.f, "Seed")->snapEnabled = true;
		configSwitch(EVEN_PARAM, 0.f, 1.f, 0.f, "Even evolution across pitch", {"Off", "On"});
		configParam(OUTPUT_PARAM, -24.f, 12.f, 0.f, "Output", " dB");
		for (int p = CURVE_PARAM; p <= OUTPUT_PARAM; p++) paramQuantities[p]->randomizeEnabled = false;
		paramQuantities[FREEZE_PARAM]->randomizeEnabled = false;

		configInput(VOCT_INPUT, "1 V/oct (sets the number of channels)");
		configInput(FM_INPUT, "FM (exponential, through the FM trimpot)");
		configInput(TIME_INPUT, "Time CV (10 V = full)");
		configInput(AMP_INPUT, "Amp CV (10 V = full)");
		configInput(EVOL_INPUT, "Evolution CV (10 V = full)");
		configInput(POINTS_INPUT, "Breakpoints CV (10 V = +21)");
		configInput(FREEZE_INPUT, "Freeze gate (frozen while high)");
		configInput(RESET_INPUT, "Reset trigger");
		configInput(GATE_INPUT, "Gate (polyphonic): opens the envelope. Unpatched: always open");
		// 1 ms - 2 s and 5 ms - 5 s, exponential
		configParam(ATTACK_PARAM, 0.f, 1.f, std::log(2.f) / std::log(2000.f), "Attack", " ms", 2000.f, 1.f);
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(300.f / 5.f) / std::log(1000.f), "Release", " ms", 1000.f, 5.f);
		configOutput(OUT_L_OUTPUT, "Left (mono when Right is not patched)");
		configOutput(OUT_R_OUTPUT, "Right");

		viewDivider.setDivision(256);
		for (int c = 0; c < MAX_POLY; c++) ch[c].osc.init(0x123456789abcull + (uint64_t) c * 7777);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (int c = 0; c < MAX_POLY; c++) {
			ch[c].osc.init(0x123456789abcull + (uint64_t) c * 7777);
			ch[c].clear();
			ch[c].place = 0.5f;
		}
		lastShape = -1;
	}

	void restartShapes(int shape) {
		resets++;
		uint64_t seed = resets * 0x9e3779b97f4a7c15ull;
		for (auto& c : ch) c.osc.restartShape(shape, seed);
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sampleRate) {
			sampleRate = args.sampleRate;
			dcCoeff = std::exp(-TAU_F * DC_CUTOFF / sampleRate);
			lastTone = -1.f;
		}
		float tone = std::pow(2.f, params[TONE_PARAM].getValue());
		if (std::fabs(lastTone - tone) > 0.1f) {
			lastTone = tone;
			toneCoeff = 1.f - std::exp(-TAU_F * clampf(tone, 80.f, sampleRate * 0.45f) / sampleRate);
		}

		int shape = (int) params[SHAPE_PARAM].getValue();
		bool reset = resetButton.process(params[RESET_PARAM].getValue() > 0.f);
		if (shape != lastShape) {
			// A new shape starts every channel over from it, as in the plugin.
			if (lastShape >= 0) reset = true;
			lastShape = shape;
		}
		if (reset) restartShapes(shape);

		Settings s;
		s.curve = params[CURVE_PARAM].getValue();
		s.walk.smoothness = params[SMOOTH_PARAM].getValue();
		s.walk.range = params[RANGE_PARAM].getValue();
		s.distribution = (int) params[WALK_PARAM].getValue();
		// The switch: Reflect at the top (0), Wrap, Fold at the bottom.
		s.barrier = clamp((int) params[BARRIER_PARAM].getValue(), 0, 2);
		s.seed = (uint32_t) params[SEED_PARAM].getValue();
		s.even = params[EVEN_PARAM].getValue() > 0.5f;
		bool freezeButton = params[FREEZE_PARAM].getValue() > 0.5f;


		int channels = clamp(std::max(inputs[VOCT_INPUT].getChannels(), inputs[GATE_INPUT].getChannels()), 1, MAX_POLY);
		bool gated = inputs[GATE_INPUT].isConnected();
		// attack: a straight rise; release: falls 60 dB in the set time
		float atk = 0.001f * std::pow(2000.f, params[ATTACK_PARAM].getValue());
		float rel = 0.005f * std::pow(1000.f, params[RELEASE_PARAM].getValue());
		float up = args.sampleTime / atk, down = 1.f - std::exp(-6.9f * args.sampleTime / rel);
		float width = params[WIDTH_PARAM].getValue();
		float outGain = std::pow(10.f, params[OUTPUT_PARAM].getValue() / 20.f);
		bool stereo = outputs[OUT_R_OUTPUT].isConnected();
		float slide = 1.f / (DECLICK * sampleRate);
		float osr = sampleRate * OVERSAMPLING;

		for (int c = 0; c < channels; c++) {
			GendyChannel& v = ch[c];
			if (gated) {
				v.gate.process(inputs[GATE_INPUT].getPolyVoltage(c), 0.1f, 1.f);
				if (v.gate.isHigh()) v.env = std::min(1.f, v.env + up);
				else {
					v.env -= v.env * down;
					if (v.env < 1e-5f) v.env = 0.f;
				}
			}
			else v.env = 1.f;  // patching GATE later starts from open, then falls when the gate is low
			if (v.reset.process(inputs[RESET_INPUT].getPolyVoltage(c), 0.1f, 1.f))
				v.osc.restartShape(shape, (resets + 1 + c) * 0x9e3779b97f4a7c15ull);

			Settings cs = s;
			cs.time = clampf(params[TIME_PARAM].getValue() + inputs[TIME_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);
			cs.amplitude = clampf(params[AMP_PARAM].getValue() + inputs[AMP_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);
			cs.rate = clampf(params[EVOL_PARAM].getValue() + inputs[EVOL_INPUT].getPolyVoltage(c) * 0.1f, 0.f, 1.f);
			cs.points = clamp((int) std::round(params[POINTS_PARAM].getValue()
				+ inputs[POINTS_INPUT].getPolyVoltage(c) * (MAX_POINTS - 3) / 10.f), 3, MAX_POINTS);
			cs.freeze = freezeButton || inputs[FREEZE_INPUT].getPolyVoltage(c) >= 1.f;

			float pitch = params[PITCH_PARAM].getValue() + inputs[VOCT_INPUT].getVoltage(c)
				+ inputs[FM_INPUT].getPolyVoltage(c) * params[FM_PARAM].getValue();
			float hz = dsp::FREQ_C4 * dsp::exp2_taylor5(clampf(pitch, -10.f, 6.f));

			float x4[OVERSAMPLING];
			for (int k = 0; k < OVERSAMPLING; k++) x4[k] = v.osc.sample(hz, osr, cs);
			float x = v.decimator.process(x4);
			float dc = x - v.dcX + dcCoeff * v.dcY;
			v.dcX = x;
			v.dcY = dc;
			v.low1 += toneCoeff * (dc - v.low1);
			v.low2 += toneCoeff * (v.low1 - v.low2);
			float y = v.low2 * outGain * v.env;

			// Channels spread across the stereo field; one channel sits in the middle.
			float target = channels == 1 ? 0.5f : 0.15f + 0.7f * c / (channels - 1);
			v.place += (target - v.place) * slide;
			float pan = (0.5f + (v.place - 0.5f) * width) * FRAC_PI_2_F;
			float l = stereo ? y * std::cos(pan) * M_SQRT2 : y;
			float r = y * std::sin(pan) * M_SQRT2;
			// 5 V per unit, with a soft ceiling at 6 V.
			outputs[OUT_L_OUTPUT].setVoltage(6.f * std::tanh(l * 5.f / 6.f), c);
			outputs[OUT_R_OUTPUT].setVoltage(6.f * std::tanh(r * 5.f / 6.f), c);

			if (c == 0) {
				lights[FREEZE_LIGHT].setBrightnessSmooth(cs.freeze ? 1.f : 0.f, args.sampleTime);
				if (viewDivider.process()) {
					const Oscillator& o = v.osc;
					view.count = o.count;
					std::copy(o.amplitudes, o.amplitudes + MAX_POINTS, view.amps);
					std::copy(o.edges, o.edges + MAX_POINTS + 1, view.edges);
					view.phase = o.phase;
					view.curve = cs.curve;
					view.frozen = cs.freeze;
					view.version.fetch_add(1, std::memory_order_release);
				}
			}
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}
};

// ---------------------------------------------------------------- widgets

// The family's bright look with the GENDY plugin's colours as knob caps.
static const NVGcolor INK = kit::BRIGHT_INK;
static const NVGcolor WHITE = nvgRGB(255, 255, 255);
static const NVGcolor MINTC = nvgRGB(166, 244, 183);
static const NVGcolor CORAL = nvgRGB(255, 165, 132);

static const char* FONT_TITLE = "res/fonts/space-grotesk-latin-700-normal.ttf";
static const char* FONT_MONO = "res/fonts/jetbrains-mono-latin-500-normal.ttf";

static void label(NVGcontext* vg, std::shared_ptr<window::Font> font, float xmm, float ymm, float sizeMm,
	const char* text, NVGcolor color, int align = NVG_ALIGN_CENTER, float spacing = 0.f) {
	nvgFontFaceId(vg, font->handle);
	nvgFontSize(vg, mm2px(sizeMm));
	nvgTextLetterSpacing(vg, spacing);
	nvgFillColor(vg, color);
	nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
	nvgText(vg, mm2px(xmm), mm2px(ymm), text, nullptr);
}

// Positions must match scripts/make_gendy_svgs.py.
static const float W_MM = 81.28f;
static const float KNOB_X[4] = {29.5f, 43.0f, 56.5f, 70.0f};  // TIME AMP POINTS EVOL, CV jacks under them
static const float KNOB_Y = 79.0f, CV_Y = 94.0f;
static const float PITCH_X = 12.0f, PITCH_Y = 81.0f;
static const float BUTTON_Y = 64.0f, FREEZE_X = 15.0f, RESET_X = 29.0f, ATK_X = 52.0f, REL_X = 66.0f;
static const float FM_X = 12.0f, FM_Y = 96.4f;
static const float JACK_Y = 114.0f;
static const float JACK_X[5] = {7.4f, 17.2f, 27.0f, 36.8f, 46.6f};  // V/OCT FM GATE FREEZE RESET
static const float OUT_X[2] = {63.6f, 74.0f};

struct GendyLabels : Widget {
	void draw(const DrawArgs& args) override {
		auto title = APP->window->loadFont(asset::plugin(pluginInstance, FONT_TITLE));
		if (!title) return;
		NVGcontext* vg = args.vg;
		const int C = NVG_ALIGN_CENTER;
		kit::header(vg, title, kit::BRIGHT, W_MM, "GENDY", "DYNAMIC STOCHASTIC OSC");

		const char* knobs[4] = {"TIME", "AMP", "POINTS", "EVOL"};
		for (int i = 0; i < 4; i++) label(vg, title, KNOB_X[i], KNOB_Y + 8.4f, 2.6f, knobs[i], INK, C);
		label(vg, title, PITCH_X, PITCH_Y + 9.6f, 2.6f, "PITCH", INK, C);
		label(vg, title, FM_X, FM_Y + 5.4f, 2.2f, "FM", INK, C);

		label(vg, title, FREEZE_X, BUTTON_Y + 5.6f, 2.3f, "FREEZE", INK, C);
		label(vg, title, RESET_X, BUTTON_Y + 5.6f, 2.3f, "RESET", INK, C);
		label(vg, title, ATK_X, BUTTON_Y + 5.6f, 2.2f, "ATK", INK, C);
		label(vg, title, REL_X, BUTTON_Y + 5.6f, 2.2f, "REL", INK, C);

		const char* jacks[5] = {"V/OCT", "FM", "GATE", "FREEZE", "RESET"};
		for (int i = 0; i < 5; i++) label(vg, title, JACK_X[i], JACK_Y - 5.6f, 2.2f, jacks[i], INK, C);
		label(vg, title, OUT_X[0], JACK_Y + 6.0f, 2.3f, "OUT L", kit::boxInk(kit::BRIGHT), C);
		label(vg, title, OUT_X[1], JACK_Y + 6.0f, 2.3f, "OUT R", kit::boxInk(kit::BRIGHT), C);
	}
};

// The screen: channel 1's breakpoints on black, the coral one under the read position.
struct GendyScreen : Widget {
	Gendy* module = nullptr;

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		float w = box.size.x, h = box.size.y;

		int n = 12;
		float amps[MAX_POINTS], edges[MAX_POINTS + 1], phase = 0.3f, curve = 0.55f;
		bool frozen = false;
		if (module) {
			const GendyView& v = module->view;
			n = clamp(v.count, 3, MAX_POINTS);
			std::copy(v.amps, v.amps + MAX_POINTS, amps);
			std::copy(v.edges, v.edges + MAX_POINTS + 1, edges);
			edges[n] = 1.f;
			phase = v.phase;
			curve = v.curve;
			frozen = v.frozen;
		}
		else {
			// Preview in the module browser.
			for (int i = 0; i < n; i++) {
				amps[i] = 0.7f * std::sin(i * 1.9f) * std::cos(i * 0.7f);
				edges[i] = (float) i / n;
			}
			edges[n] = 1.f;
		}

		float padX = mm2px(2.5f), top = mm2px(6.0f), bottom = h - mm2px(5.0f);
		float mid = 0.5f * (top + bottom), amp = 0.5f * (bottom - top);
		auto px = [&](float ph) { return padX + (w - 2 * padX) * ph; };
		auto py = [&](float y) { return mid - clampf(y, -1.f, 1.f) * amp; };

		nvgScissor(vg, 0, 0, w, h);
		// the wave, with the curve between points as the oscillator reads it
		nvgBeginPath(vg);
		for (int i = 0; i < n; i++) {
			for (int k = 0; k <= 8; k++) {
				float ph = edges[i] + (edges[i + 1] - edges[i]) * k / 8.f;
				float y = Oscillator::read(amps, edges, n, i, ph, curve);
				if (i == 0 && k == 0) nvgMoveTo(vg, px(ph), py(y));
				else nvgLineTo(vg, px(ph), py(y));
			}
		}
		nvgLineJoin(vg, NVG_ROUND);
		nvgStrokeColor(vg, nvgRGBA(75, 209, 135, 120));
		nvgStrokeWidth(vg, 4.5f);
		nvgStroke(vg);
		nvgStrokeColor(vg, MINTC);
		nvgStrokeWidth(vg, 1.3f);
		nvgStroke(vg);

		int under = Oscillator::locate(edges, n, clampf(phase, 0.f, 0.9999f), 0);
		for (int i = 0; i <= n; i++) {
			nvgBeginPath(vg);
			nvgCircle(vg, px(edges[i]), py(amps[i % n]), i == under ? 2.7f : 2.1f);
			nvgFillColor(vg, i == under ? CORAL : nvgRGB(234, 247, 238));
			nvgFill(vg);
		}

		auto mono = APP->window->loadFont(asset::plugin(pluginInstance, FONT_MONO));
		if (mono) {
			std::string text = std::to_string(n) + " POINTS · " + (frozen ? "FROZEN" : "EVOLVING");
			nvgFontFaceId(vg, mono->handle);
			nvgFontSize(vg, mm2px(2.3f));
			nvgTextLetterSpacing(vg, 0.f);
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BOTTOM);
			nvgFillColor(vg, frozen ? CORAL : nvgRGB(153, 255, 187));
			nvgText(vg, w - padX, h - mm2px(1.0f), text.c_str(), nullptr);

			// The walk and barrier picked in the right-click menu, top left.
			int walk = 1, barrier = 0;
			if (module) {
				walk = clamp((int) std::round(module->params[Gendy::WALK_PARAM].getValue()), 0, NUM_DISTRIBUTIONS - 1);
				barrier = clamp((int) std::round(module->params[Gendy::BARRIER_PARAM].getValue()), 0, 2);
			}
			static const char* BARRIERS[3] = {"REFLECT", "WRAP", "FOLD"};
			static const char* WALKS[NUM_DISTRIBUTIONS] = {"UNIFORM", "GAUSSIAN", "CAUCHY", "LOGISTIC", "HÉNON"};
			std::string name = WALKS[walk];
			nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
			nvgFillColor(vg, nvgRGB(153, 255, 187));
			float x = nvgText(vg, padX, mm2px(1.2f), name.c_str(), nullptr);
			std::string rest = std::string(" · ") + BARRIERS[barrier];
			nvgFillColor(vg, nvgRGB(111, 191, 140));
			nvgText(vg, x, mm2px(1.2f), rest.c_str(), nullptr);
		}
		nvgResetScissor(vg);
	}
};

// The family's bright knob with GENDY's colour caps (src/Kit.hpp).
struct GendyKnob : kit::Knob {
	GendyKnob(const char* tag = "96", const char* cap = "pink") : kit::Knob(kit::brightBg(tag, cap), kit::brightFg(tag)) {}
};
struct PinkKnob : GendyKnob {};
struct MintKnob : GendyKnob {
	MintKnob() : GendyKnob("96", "mint") {}
};
struct PointsKnob : MintKnob {
	PointsKnob() { snap = true; }
};
struct PitchKnob : GendyKnob {
	PitchKnob() : GendyKnob("116", "blue") {}
};
struct FmTrimpot : GendyKnob {
	FmTrimpot() : GendyKnob("56", "light") {}
};
struct FreezeButton : SvgSwitch {
	FreezeButton() {
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/gendy/freeze-0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/gendy/freeze-1.svg")));
	}
};
struct ResetButton : SvgSwitch {
	ResetButton() {
		momentary = true;
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/gendy/reset-0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/gendy/reset-1.svg")));
	}
};
struct FreezeGlow : ModuleLightWidget {
	FreezeGlow() {
		bgColor = nvgRGBA(0, 0, 0, 0);
		borderColor = nvgRGBA(0, 0, 0, 0);
		addBaseColor(nvgRGB(255, 124, 196));
		box.size = mm2px(Vec(4.0f, 4.0f));
	}
};
using GendyJack = kit::Jack;

struct GendyMenuSlider : ui::Slider {
	explicit GendyMenuSlider(Quantity* q) {
		quantity = q;
		box.size.x = 200.f;
	}
};

struct GendyWidget : ModuleWidget {
	GendyWidget(Gendy* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/GENDY.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		GendyLabels* labels = createWidget<GendyLabels>(Vec(0, 0));
		labels->box.size = box.size;
		addChild(labels);

		GendyScreen* screen = createWidget<GendyScreen>(mm2px(Vec(4.0f, 19.5f)));
		screen->box.size = mm2px(Vec(W_MM - 8.0f, 37.5f));
		screen->module = module;
		addChild(screen);

		addParam(createParamCentered<FreezeButton>(mm2px(Vec(FREEZE_X, BUTTON_Y)), module, Gendy::FREEZE_PARAM));
		addChild(createLightCentered<FreezeGlow>(mm2px(Vec(FREEZE_X, BUTTON_Y)), module, Gendy::FREEZE_LIGHT));
		addParam(createParamCentered<ResetButton>(mm2px(Vec(RESET_X, BUTTON_Y)), module, Gendy::RESET_PARAM));
		addParam(createParamCentered<FmTrimpot>(mm2px(Vec(ATK_X, BUTTON_Y)), module, Gendy::ATTACK_PARAM));
		addParam(createParamCentered<FmTrimpot>(mm2px(Vec(REL_X, BUTTON_Y)), module, Gendy::RELEASE_PARAM));

		addParam(createParamCentered<PitchKnob>(mm2px(Vec(PITCH_X, PITCH_Y)), module, Gendy::PITCH_PARAM));
		addParam(createParamCentered<FmTrimpot>(mm2px(Vec(FM_X, FM_Y)), module, Gendy::FM_PARAM));
		addParam(createParamCentered<PinkKnob>(mm2px(Vec(KNOB_X[0], KNOB_Y)), module, Gendy::TIME_PARAM));
		addParam(createParamCentered<PinkKnob>(mm2px(Vec(KNOB_X[1], KNOB_Y)), module, Gendy::AMP_PARAM));
		addParam(createParamCentered<PointsKnob>(mm2px(Vec(KNOB_X[2], KNOB_Y)), module, Gendy::POINTS_PARAM));
		addParam(createParamCentered<MintKnob>(mm2px(Vec(KNOB_X[3], KNOB_Y)), module, Gendy::EVOL_PARAM));
		const int cv[4] = {Gendy::TIME_INPUT, Gendy::AMP_INPUT, Gendy::POINTS_INPUT, Gendy::EVOL_INPUT};
		for (int i = 0; i < 4; i++) addInput(createInputCentered<GendyJack>(mm2px(Vec(KNOB_X[i], CV_Y)), module, cv[i]));

		const int row[5] = {Gendy::VOCT_INPUT, Gendy::FM_INPUT, Gendy::GATE_INPUT, Gendy::FREEZE_INPUT, Gendy::RESET_INPUT};
		for (int i = 0; i < 5; i++) addInput(createInputCentered<GendyJack>(mm2px(Vec(JACK_X[i], JACK_Y)), module, row[i]));
		addOutput(createOutputCentered<GendyJack>(mm2px(Vec(OUT_X[0], JACK_Y)), module, Gendy::OUT_L_OUTPUT));
		addOutput(createOutputCentered<GendyJack>(mm2px(Vec(OUT_X[1], JACK_Y)), module, Gendy::OUT_R_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Gendy* m = getModule<Gendy>();
		menu->addChild(new MenuSeparator);
		std::vector<std::string> walks(DISTRIBUTION_NAMES, DISTRIBUTION_NAMES + NUM_DISTRIBUTIONS);
		menu->addChild(createIndexSubmenuItem("Walk", walks,
			[=]() { return (size_t) m->params[Gendy::WALK_PARAM].getValue(); },
			[=](size_t i) { m->params[Gendy::WALK_PARAM].setValue((float) i); }));
		menu->addChild(createIndexSubmenuItem("Barrier", {"Reflect", "Wrap", "Fold"},
			[=]() { return (size_t) m->params[Gendy::BARRIER_PARAM].getValue(); },
			[=](size_t i) { m->params[Gendy::BARRIER_PARAM].setValue((float) i); }));
		std::vector<std::string> shapes;
		for (int i = 0; i < NUM_SHAPES; i++) shapes.push_back(SHAPE_NAMES[i]);
		menu->addChild(createIndexSubmenuItem("Shape (Reset starts from it)", shapes,
			[=]() { return (size_t) m->params[Gendy::SHAPE_PARAM].getValue(); },
			[=](size_t i) { m->params[Gendy::SHAPE_PARAM].setValue((float) i); }));
		menu->addChild(createBoolMenuItem("Even evolution across pitch", "",
			[=]() { return m->params[Gendy::EVEN_PARAM].getValue() > 0.5f; },
			[=](bool on) { m->params[Gendy::EVEN_PARAM].setValue(on ? 1.f : 0.f); }));
		const std::pair<const char*, int> sliders[] = {
			{"Curve", Gendy::CURVE_PARAM}, {"Smooth (walk inertia)", Gendy::SMOOTH_PARAM},
			{"Range (how far points stray)", Gendy::RANGE_PARAM}, {"Tone", Gendy::TONE_PARAM},
			{"Width", Gendy::WIDTH_PARAM}, {"Seed", Gendy::SEED_PARAM}, {"Output", Gendy::OUTPUT_PARAM},
		};
		for (auto& s : sliders) {
			menu->addChild(createMenuLabel(s.first));
			menu->addChild(new GendyMenuSlider(m->paramQuantities[s.second]));
		}
	}
};

Model* modelGendy = createModel<Gendy, GendyWidget>("GENDY");
