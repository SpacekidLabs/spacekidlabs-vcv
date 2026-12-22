// ALIAS FILTER for VCV Rack: a digital ceiling you move. Highs above it are not cut, they fold
// back down below it; FLOOR does the same to the lows. The plugin's engine (src/AliasFilter.hpp).
// Panel: the family's bright look, a pair with ALIAS. The red and blue knobs are the red and blue walls on the screen.
//
// Opens like the plugin: ceiling 2.4 kHz, no floor, Reso 0, Wide 0, Mix 100. FLOOR all the way left
// is off; from there up it is how close the floor sits under the ceiling (6 to 1 octaves), so the
// two move together. V/OCT moves the ceiling by notes; FM (new in Rack) shakes it with any signal.
#include "plugin.hpp"
#include "FftAlign.hpp"
#include "Kit.hpp"
#include "AliasFilter.hpp"

namespace af = aliasfilter;

static const int MAX_POLY = 16;
static const int FFT_N = 4096;
static const float FLOOR_OFF = 0.04f; // the FLOOR knob's off zone

inline float finite(float v) { return std::isfinite(v) ? v : 0.f; }
inline float floorOctaves(float knob) { return 6.f - 5.f * clamp((knob - FLOOR_OFF) / (1.f - FLOOR_OFF), 0.f, 1.f); }
inline std::string hzText(float v) {
	return v >= 9995.f ? string::f("%.1f kHz", v / 1000.f) : v >= 999.5f ? string::f("%.2f kHz", v / 1000.f) : string::f("%.0f Hz", v);
}

// Shows FLOOR as octaves under the ceiling, or OFF.
struct FloorQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return getValue() < FLOOR_OFF ? "off" : string::f("%.2f", floorOctaves(getValue()));
	}
	std::string getUnit() override { return getValue() < FLOOR_OFF ? "" : " octaves under the ceiling"; }
	void setDisplayValueString(std::string s) override {
		float x = std::atof(s.c_str());
		setValue(x <= 0.f ? 0.f : FLOOR_OFF + (1.f - FLOOR_OFF) * (6.f - clamp(x, 1.f, 6.f)) / 5.f);
	}
};

struct AliasFilterFx : Module {
	enum ParamId { FLOOR_PARAM, CEILING_PARAM, FM_PARAM, RESO_PARAM, WIDE_PARAM, MIX_PARAM, PARAMS_LEN };
	enum InputId { FLOOR_INPUT, VOCT_INPUT, FM_INPUT, RESO_INPUT, IN_L_INPUT, IN_R_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	af::Engine* engine[MAX_POLY] = {};
	// The screen: channel 1's input (both sides together) and the controls it ran.
	float ring[FFT_N] = {};
	int ringPos = 0;
	af::Controls view;

	AliasFilterFx() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam<FloorQuantity>(FLOOR_PARAM, 0.f, 1.f, 0.f, "Floor");
		// 100 Hz .. 20 kHz (100 · 200^v), default 2.4 kHz
		configParam(CEILING_PARAM, 0.f, 1.f, std::log(24.f) / std::log(200.f), "Ceiling", " Hz", 200.f, 100.f);
		paramQuantities[CEILING_PARAM]->displayPrecision = 4;
		configParam(FM_PARAM, -1.f, 1.f, 0.f, "FM amount (1 octave per volt at 100%)", "%", 0.f, 100.f);
		configParam(RESO_PARAM, 0.f, 100.f, 0.f, "Reso (what touches the ceiling rings)", "%");
		configParam(WIDE_PARAM, 0.f, 100.f, 0.f, "Wide (left ceiling down, right up)", "%");
		configParam(MIX_PARAM, 0.f, 100.f, 100.f, "Mix", "%");

		configInput(FLOOR_INPUT, "Floor CV (10% of the knob per volt)");
		configInput(VOCT_INPUT, "Ceiling V/OCT");
		configInput(FM_INPUT, "Ceiling FM (exponential, through the FM knob)");
		configInput(RESO_INPUT, "Reso CV (10% per volt)");
		configInput(IN_L_INPUT, "Left (sets the number of channels)");
		configInput(IN_R_INPUT, "Right (Left when not patched)");
		configOutput(OUT_L_OUTPUT, "Left");
		configOutput(OUT_R_OUTPUT, "Right");
		configBypass(IN_L_INPUT, OUT_L_OUTPUT);
		configBypass(IN_R_INPUT, OUT_R_OUTPUT);
		resetEngines(APP->engine->getSampleRate());
	}
	~AliasFilterFx() {
		for (auto* e : engine) delete e;
	}

	void resetEngines(float sr) {
		for (auto*& e : engine) {
			delete e;
			e = new af::Engine(sr);
			e->limit = 2.f; // 10 V (the plugin stops at 0 dBFS, which is 5 V here), as PHASER
		}
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { resetEngines(e.sampleRate); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (auto* en : engine) en->reset();
	}

	af::Controls controls(int c) {
		af::Controls k;
		float oct = finite(inputs[VOCT_INPUT].getPolyVoltage(c)) + params[FM_PARAM].getValue() * finite(inputs[FM_INPUT].getPolyVoltage(c));
		k.ceiling = clamp(100.f * std::pow(200.f, params[CEILING_PARAM].getValue()) * dsp::exp2_taylor5(clamp(oct, -10.f, 10.f)), 50.f, af::MAX_CEILING);
		float fl = params[FLOOR_PARAM].getValue() + 0.1f * finite(inputs[FLOOR_INPUT].getPolyVoltage(c));
		k.floor = fl >= FLOOR_OFF;
		k.floorOct = floorOctaves(fl);
		k.reso = clamp(params[RESO_PARAM].getValue() * 0.01f + 0.1f * finite(inputs[RESO_INPUT].getPolyVoltage(c)), 0.f, 1.f);
		k.wide = params[WIDE_PARAM].getValue() * 0.01f;
		k.mix = params[MIX_PARAM].getValue() * 0.01f;
		return k;
	}

	void process(const ProcessArgs& args) override {
		int channels = clamp(std::max(inputs[IN_L_INPUT].getChannels(), inputs[IN_R_INPUT].getChannels()), 1, MAX_POLY);
		bool rightIn = inputs[IN_R_INPUT].isConnected();
		for (int c = 0; c < channels; c++) {
			af::Controls k = controls(c);
			float l = inputs[IN_L_INPUT].getPolyVoltage(c);
			float x[2] = {l / 5.f, (rightIn ? inputs[IN_R_INPUT].getPolyVoltage(c) : l) / 5.f};
			float y[2];
			engine[c]->process(x, 2, k, y, !rightIn);
			outputs[OUT_L_OUTPUT].setVoltage(5.f * y[0], c);
			outputs[OUT_R_OUTPUT].setVoltage(5.f * y[1], c);
			if (c == 0) {
				ring[ringPos] = finite(0.5f * (x[0] + x[1]));
				ringPos = (ringPos + 1) % FFT_N;
				view = k;
			}
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}
};

// ---------------------------------------------------------------- the panel

static const NVGcolor INK = kit::BRIGHT_INK;
static const NVGcolor WALL_RED = nvgRGB(255, 74, 61);
static const NVGcolor WALL_BLUE = nvgRGB(125, 149, 255); // the blue ink, light enough for a black screen

// Positions: scripts/make_aliasfilter_svgs.py.
static const float W = 50.8f;
static const Vec KNOB_FLOOR(13.72f, 58.5f), KNOB_CEILING(37.08f, 58.5f);
static const float COL_X[4] = {7.11f, 19.3f, 31.5f, 43.69f};
static const float SMALL_Y = 78.4f, ROW1_Y = 96.3f, ROW2_Y = 110.3f;

struct AliasFilterLabels : Widget {
	void draw(const DrawArgs& args) override {
		auto f = kit::titleFont();
		if (!f) return;
		NVGcontext* vg = args.vg;
		kit::text(vg, f, W / 2, 11.6f, 5.8f, "ALIAS FILTER", INK);
		kit::text(vg, f, W / 2, 16.6f, 2.3f, "MOVING DIGITAL CEILING", kit::BRIGHT_SUB);
		kit::text(vg, f, KNOB_FLOOR.x, KNOB_FLOOR.y + 8.9f, 2.7f, "FLOOR", INK);
		kit::text(vg, f, KNOB_CEILING.x, KNOB_CEILING.y + 8.9f, 2.7f, "CEILING", INK);
		const char* small[4] = {"FM", "RESO", "WIDE", "MIX"};
		const char* row1[4] = {"FLOOR", "V/OCT", "FM", "RESO"};
		const char* row2[4] = {"IN L", "IN R", "OUT L", "OUT R"};
		for (int i = 0; i < 4; i++) {
			kit::text(vg, f, COL_X[i], SMALL_Y + 6.2f, 2.4f, small[i], INK);
			kit::text(vg, f, COL_X[i], ROW1_Y + 5.8f, 2.3f, row1[i], INK);
			kit::text(vg, f, COL_X[i], ROW2_Y + (i < 2 ? 5.8f : 6.f), 2.3f, row2[i], i < 2 ? INK : kit::boxInk(kit::BRIGHT));
		}
	}
};

// The incoming sound's spectrum, folded the way the engine folds it (the plugin's window): red
// stayed where it was, blue bounced, grey shows where the bounced part came from. The red line is
// the floor, the blue one the ceiling (two when Wide pulls the sides apart).
struct AliasFilterScreen : Widget {
	AliasFilterFx* module = nullptr;
	static const int BANDS = 48;
	static constexpr float LO = 50.f, HI = 20000.f, RANGE = 66.f;
	enum { STRAIGHT, BOUNCED, FROM };
	dsp::RealFFT fft{FFT_N};
	// pffft needs 16-byte aligned buffers on Intel (spacekidlabs-vcv#2).
	alignas(16) float buf[FFT_N];
	alignas(16) float spec[2 * FFT_N];
	float win[FFT_N];
	float bars[BANDS][3] = {};
	float shownCeiling = 2400.f; // Hz, eased so audio-rate FM doesn't flicker

	AliasFilterScreen() {
		for (int i = 0; i < FFT_N; i++) win[i] = 0.5f - 0.5f * std::cos(2.f * float(M_PI) * i / FFT_N);
	}
	static float along(float f) { return std::log(std::max(f, LO * 0.5f) / LO) / std::log(HI / LO); }

	static void put(float bands[BANDS][3], int kind, float f, float power) {
		float x = along(f) * (BANDS - 1);
		if (x <= -1.f || x >= BANDS) return;
		float k = std::floor(x), t = x - k;
		int i = (int) k;
		if (i >= 0) bands[i][kind] += power * (1.f - t);
		if (i + 1 < BANDS) bands[i + 1][kind] += power * t;
	}
	static void add(float bands[BANDS][3], const af::Controls& c, float sr, float f, float power) {
		bool any = false;
		for (int side = 0; side < 2; side++) {
			float ceiling = c.ceilingOf(side, true, sr);
			int n;
			float to = af::fold(f, ceiling, c.floor ? ceiling * std::exp2(-c.floorOct) : 0.f, &n);
			// Reso's peak just under the ceiling
			float e = ceiling * 0.94f, q = (to / e - e / to) * (4.f + 8.3f * c.reso);
			float peak = 1.f + 4.f * c.reso / (1.f + q * q);
			put(bands, n > 0 ? BOUNCED : STRAIGHT, to, power * peak * peak * 0.5f);
			any = any || n > 0;
		}
		if (any) put(bands, FROM, f, power);
	}

	void analyse(const af::Controls& c, float sr) {
		float bands[BANDS][3] = {};
		if (module) {
			int pos = module->ringPos;
			for (int i = 0; i < FFT_N; i++) buf[i] = module->ring[(pos + i) % FFT_N] * win[i];
			SKL_RFFT(fft, buf, spec);
			float bin = sr / FFT_N;
			for (int k = 1; k < FFT_N / 2; k++) {
				// A sine of level 1 comes out as 1 (Hann: half, times N/2; spread over 1.5 bins).
				float power = (spec[2 * k] * spec[2 * k] + spec[2 * k + 1] * spec[2 * k + 1]) * (4.f / FFT_N) * (4.f / FFT_N) / 1.5f;
				if (power < 1e-10f) continue;
				int parts = k < 60 ? 6 : 1; // low bins are wider than a band: spread them out
				for (int j = 0; j < parts; j++) add(bands, c, sr, (k - 0.5f + (j + 0.5f) / parts) * bin, power / parts);
			}
		}
		else {
			// the module browser: a saw at 98 Hz
			for (int k = 1; k < 160; k++) add(bands, c, sr, 98.f * k, 0.3f / (k * std::sqrt((float) k)));
		}
		for (int b = 0; b < BANDS; b++) {
			for (int s = 0; s < 3; s++) {
				float h = clamp((10.f * std::log10(bands[b][s] + 1e-12f) + RANGE) / RANGE, 0.f, 1.f);
				float& v = bars[b][s];
				v = !module ? h : h > v ? v + (h - v) * 0.6f : std::max(v * 0.86f, h);
				if (v < 0.01f) v = 0.f;
			}
		}
	}

	static void rect(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c) {
		nvgBeginPath(vg);
		nvgRect(vg, x, y, w, h);
		nvgFillColor(vg, c);
		nvgFill(vg);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		float w = box.size.x, h = box.size.y;
		float x0 = mm2px(2.f), span = w - mm2px(4.f), top = mm2px(5.4f), bot = h - mm2px(2.2f);
		af::Controls c;
		float sr = 48000.f;
		if (module) {
			c = module->view;
			sr = APP->engine->getSampleRate();
			shownCeiling *= std::pow(c.ceiling / shownCeiling, 0.35f);
			c.ceiling = shownCeiling;
		}
		analyse(c, sr);
		auto X = [&](float f) { return x0 + clamp(along(f), 0.f, 1.f) * span; };
		float line = mm2px(0.4f), left = c.ceilingOf(0, true, sr), right = c.ceilingOf(1, true, sr);
		float fx = X(c.floorHz());

		nvgSave(vg);
		nvgScissor(vg, 0, 0, w, h);
		// the room under the ceiling (and over the floor)
		float roomL = c.floor ? fx : x0;
		rect(vg, roomL, top, std::max(X(c.ceiling) - roomL, 0.f), bot - top, nvgRGBAf(1.f, 0.29f, 0.24f, 0.17f));

		float bw = mm2px(0.55f), tall = (bot - top) * 0.95f;
		for (int b = 0; b < BANDS; b++) {
			float x = x0 + span * b / (BANDS - 1) - bw / 2;
			auto bar = [&](int kind, NVGcolor col) {
				float t = bars[b][kind] * tall;
				if (t > 0.f) rect(vg, x, bot - t, bw, t, col);
			};
			bar(FROM, nvgRGBAf(1.f, 1.f, 1.f, 0.22f));
			// the taller one behind, so both show
			bool blueBehind = bars[b][BOUNCED] >= bars[b][STRAIGHT];
			bar(blueBehind ? BOUNCED : STRAIGHT, blueBehind ? WALL_BLUE : WALL_RED);
			bar(blueBehind ? STRAIGHT : BOUNCED, blueBehind ? WALL_RED : WALL_BLUE);
		}
		rect(vg, x0, bot, span, mm2px(0.25f), WALL_BLUE);
		if (c.floor) rect(vg, fx - line / 2, top, line, bot - top, WALL_RED);
		rect(vg, X(left) - line / 2, top, line, bot - top, WALL_BLUE);
		if (c.wide > 0.f) rect(vg, X(right) - line / 2, top, line, bot - top, WALL_BLUE);

		auto mono = kit::monoFont();
		if (mono) {
			std::string lo = c.floor ? hzText(c.floorHz()) : std::string("NO FLOOR");
			kit::text(vg, mono, 2.f, 3.f, 2.2f, lo.c_str(), c.floor ? WALL_RED : nvgRGB(130, 130, 136), NVG_ALIGN_LEFT);
			kit::text(vg, mono, w / mm2px(1.f) - 2.f, 3.f, 2.2f, hzText(c.ceiling).c_str(), WALL_BLUE, NVG_ALIGN_RIGHT);
		}
		nvgRestore(vg);
	}
};

struct AliasFilterKnob : kit::Knob {
	AliasFilterKnob(const char* tag, const char* cap, bool light = false) : kit::Knob(kit::brightBg(tag, cap), kit::brightFg(tag, light)) {}
};
struct AliasFilterFloorKnob : AliasFilterKnob {
	AliasFilterFloorKnob() : AliasFilterKnob("110", "red") {}
};
struct AliasFilterCeilingKnob : AliasFilterKnob {
	AliasFilterCeilingKnob() : AliasFilterKnob("110", "blue", true) {}
};
struct AliasFilterSmallKnob : AliasFilterKnob {
	AliasFilterSmallKnob() : AliasFilterKnob("64", "light") {}
};

struct AliasFilterWidget : ModuleWidget {
	AliasFilterWidget(AliasFilterFx* module) {
		typedef AliasFilterFx M;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/ALIAS-FILTER.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		AliasFilterLabels* labels = createWidget<AliasFilterLabels>(Vec(0, 0));
		labels->box.size = box.size;
		addChild(labels);

		AliasFilterScreen* screen = createWidget<AliasFilterScreen>(mm2px(Vec(4.f, 21.4f)));
		screen->box.size = mm2px(Vec(W - 8.f, 25.f));
		screen->module = module;
		addChild(screen);

		addParam(createParamCentered<AliasFilterFloorKnob>(mm2px(KNOB_FLOOR), module, M::FLOOR_PARAM));
		addParam(createParamCentered<AliasFilterCeilingKnob>(mm2px(KNOB_CEILING), module, M::CEILING_PARAM));
		const int small[4] = {M::FM_PARAM, M::RESO_PARAM, M::WIDE_PARAM, M::MIX_PARAM};
		const int row1[4] = {M::FLOOR_INPUT, M::VOCT_INPUT, M::FM_INPUT, M::RESO_INPUT};
		for (int i = 0; i < 4; i++) {
			addParam(createParamCentered<AliasFilterSmallKnob>(mm2px(Vec(COL_X[i], SMALL_Y)), module, small[i]));
			addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[i], ROW1_Y)), module, row1[i]));
		}
		addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[0], ROW2_Y)), module, M::IN_L_INPUT));
		addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[1], ROW2_Y)), module, M::IN_R_INPUT));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(COL_X[2], ROW2_Y)), module, M::OUT_L_OUTPUT));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(COL_X[3], ROW2_Y)), module, M::OUT_R_OUTPUT));
	}
};

Model* modelAliasFilter = createModel<AliasFilterFx, AliasFilterWidget>("ALIAS-FILTER");
