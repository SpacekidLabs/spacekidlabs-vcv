// FAX for VCV Rack: sends the sound down a fax or phone line and plays back what prints.
// 12HP receipt panel in the FAX plugin's light look.
#include "plugin.hpp"
#include "Kit.hpp"
#include "Fax.hpp"
#include <atomic>

static const int FAX_POLY = 16;

// The printed paper of channel 1, left side: PAPER_ROWS lines of PAPER_DOTS dots.
struct Paper {
	static const int DOTS = 256;
	static const int ROWS = 160;
	uint8_t ink[ROWS][DOTS] = {};
	std::atomic<uint32_t> printed{0};

	void store(const fax::Line& line) {
		uint32_t k = printed.load(std::memory_order_relaxed);
		uint8_t* row = ink[k % ROWS];
		for (int x = 0; x < DOTS; x++) {
			int j = std::min(x * line.dots / DOTS, line.dots - 1);
			row[x] = line.ink[j] ? 1 : 0;
		}
		printed.store(k + 1, std::memory_order_release);
	}
};

struct FaxVoice {
	fax::Engine engine;
	float set[6] = {};
	float mix = 1.f, out = 1.f;
	bool fresh = true;
};

struct FaxModule : Module {
	enum ParamId {
		LINE_PARAM, DITHER_PARAM, RESOLUTION_PARAM, NOISE_PARAM, DROPOUTS_PARAM, SKEW_PARAM, FEED_PARAM, MIX_PARAM,
		OUTPUT_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		DITHER_INPUT, RESOLUTION_INPUT, NOISE_INPUT, DROPOUTS_INPUT, SKEW_INPUT, FEED_INPUT,
		MIX_INPUT, LINE_INPUT, IN_L_INPUT, IN_R_INPUT,
		INPUTS_LEN
	};
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	FaxVoice voices[FAX_POLY];
	float sampleRate = 0.f;
	uint64_t seenLines = 0;
	Paper paper;
	std::atomic<bool> phoneShown{false};
	dsp::SchmittTrigger lineGate[FAX_POLY];

	FaxModule() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(LINE_PARAM, 0.f, 1.f, 0.f, "Line", {"Fax", "Phone"});
		configParam(DITHER_PARAM, 0.f, 100.f, 70.f, "Dither", " %");
		configParam(RESOLUTION_PARAM, 0.f, 100.f, 100.f, "Resolution", " %");
		configParam(NOISE_PARAM, 0.f, 100.f, 8.f, "Line noise", " %");
		configParam(DROPOUTS_PARAM, 0.f, 100.f, 0.f, "Dropouts", " %");
		configParam(SKEW_PARAM, 0.f, 100.f, 0.f, "Skew", " %");
		configParam(FEED_PARAM, 0.f, 100.f, 0.f, "Paper feed", " %");
		configParam(MIX_PARAM, 0.f, 100.f, 100.f, "Mix", " %");
		configParam(OUTPUT_PARAM, -24.f, 12.f, 0.f, "Output", " dB");
		paramQuantities[OUTPUT_PARAM]->randomizeEnabled = false;

		configInput(DITHER_INPUT, "Dither CV");
		configInput(RESOLUTION_INPUT, "Resolution CV");
		configInput(NOISE_INPUT, "Line noise CV");
		configInput(DROPOUTS_INPUT, "Dropouts CV");
		configInput(SKEW_INPUT, "Skew CV");
		configInput(FEED_INPUT, "Paper feed CV");
		configInput(MIX_INPUT, "Mix CV");
		configInput(LINE_INPUT, "Line gate (high: the other line)");
		configInput(IN_L_INPUT, "Left");
		configInput(IN_R_INPUT, "Right");
		configOutput(OUT_L_OUTPUT, "Left");
		configOutput(OUT_R_OUTPUT, "Right");
		configBypass(IN_L_INPUT, OUT_L_OUTPUT);
		configBypass(IN_R_INPUT, OUT_R_OUTPUT);
	}

	void build(float sr) {
		sampleRate = sr;
		for (int c = 0; c < FAX_POLY; c++) {
			voices[c].engine.init(sr, (uint32_t) c * 0x01000193u);
			voices[c].fresh = true;
		}
		seenLines = 0;
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override { build(e.sampleRate); }

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (auto& v : voices) {
			v.engine.reset();
			v.fresh = true;
		}
	}

	void loadPreset(int i) {
		const fax::Preset& q = fax::FACTORY[i];
		params[LINE_PARAM].setValue(q.phone ? 1.f : 0.f);
		params[DITHER_PARAM].setValue(q.dither);
		params[RESOLUTION_PARAM].setValue(q.resolution);
		params[NOISE_PARAM].setValue(q.noise);
		params[DROPOUTS_PARAM].setValue(q.dropouts);
		params[SKEW_PARAM].setValue(q.skew);
		params[FEED_PARAM].setValue(q.feed);
		params[MIX_PARAM].setValue(100.f);
		params[OUTPUT_PARAM].setValue(0.f);
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sampleRate) build(args.sampleRate);

		bool stereo = inputs[IN_R_INPUT].isConnected();
		int channels = std::max(1, std::max(inputs[IN_L_INPUT].getChannels(), inputs[IN_R_INPUT].getChannels()));
		channels = std::min(channels, FAX_POLY);
		bool lineSwitch = params[LINE_PARAM].getValue() > 0.5f;
		float outTarget = std::pow(10.f, params[OUTPUT_PARAM].getValue() / 20.f);
		float slew = 1.f - std::exp(-1.f / (0.02f * sampleRate));

		for (int c = 0; c < channels; c++) {
			FaxVoice& v = voices[c];
			float target[6];
			for (int k = 0; k < 6; k++) {
				float knob = params[DITHER_PARAM + k].getValue() / 100.f;
				target[k] = clamp(knob + inputs[DITHER_INPUT + k].getPolyVoltage(c) / 10.f, 0.f, 1.f);
			}
			float mixT = clamp(params[MIX_PARAM].getValue() / 100.f + inputs[MIX_INPUT].getPolyVoltage(c) / 10.f, 0.f, 1.f);
			if (v.fresh) {
				std::copy(target, target + 6, v.set);
				v.mix = mixT;
				v.out = outTarget;
				v.fresh = false;
			}
			for (int k = 0; k < 6; k++) v.set[k] += (target[k] - v.set[k]) * slew;
			v.mix += (mixT - v.mix) * slew;
			v.out += (outTarget - v.out) * slew;

			// The gate flips the line, with a little hysteresis.
			lineGate[c].process(inputs[LINE_INPUT].getPolyVoltage(c), 0.5f, 1.5f);
			bool phone = lineSwitch != lineGate[c].isHigh();

			fax::Controls ctl;
			ctl.fax.dither = v.set[0];
			ctl.fax.resolution = v.set[1];
			ctl.fax.noise = v.set[2];
			ctl.fax.dropouts = v.set[3];
			ctl.fax.skew = v.set[4];
			ctl.fax.feed = v.set[5];
			ctl.phone = phone;
			ctl.mix = v.mix;
			ctl.output = v.out;

			float x[2], y[2];
			x[0] = inputs[IN_L_INPUT].getPolyVoltage(c) / 5.f;
			x[1] = stereo ? inputs[IN_R_INPUT].getPolyVoltage(c) / 5.f : x[0];
			v.engine.process(x, stereo ? 2 : 1, ctl, y);
			if (!stereo) y[1] = y[0];
			outputs[OUT_L_OUTPUT].setVoltage(y[0] * 5.f, c);
			outputs[OUT_R_OUTPUT].setVoltage(y[1] * 5.f, c);

			if (c == 0) {
				const fax::Machine& m = v.engine.machine(0);
				if (m.lines != seenLines) {
					seenLines = m.lines;
					paper.store(m.printed);
				}
				// The line the first channel is on: the switch, flipped by the LINE gate. The keys show this.
				phoneShown.store(phone, std::memory_order_relaxed);
			}
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}
};

// ---------------------------------------------------------------- widgets

static const NVGcolor FAX_INK = kit::BRIGHT_INK;
static const NVGcolor FAX_CREAM = nvgRGB(246, 242, 227);
static const char* FAX_FONT_TITLE = "res/fonts/space-grotesk-latin-700-normal.ttf";
static const char* FAX_FONT_MONO = "res/fonts/jetbrains-mono-latin-500-normal.ttf";

struct FaxLabels : Widget {
	FaxModule* module = nullptr;

	void text(NVGcontext* vg, std::shared_ptr<window::Font> font, float x, float y, float size, const char* s,
		NVGcolor color, int align = NVG_ALIGN_CENTER, float spacing = 0.f) {
		nvgFontFaceId(vg, font->handle);
		nvgFontSize(vg, mm2px(size));
		nvgTextLetterSpacing(vg, spacing);
		nvgFillColor(vg, color);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgText(vg, mm2px(x), mm2px(y), s, nullptr);
	}

	void draw(const DrawArgs& args) override {
		auto title = APP->window->loadFont(asset::plugin(pluginInstance, FAX_FONT_TITLE));
		auto mono = APP->window->loadFont(asset::plugin(pluginInstance, FAX_FONT_MONO));
		if (!title || !mono) return;
		NVGcontext* vg = args.vg;
		kit::header(vg, title, kit::BRIGHT, 60.96f, "FAX", "SOUND > PAPER > SOUND");

		// the line switch's words (the switch's frames only colour the halves)
		// the line playing (switch flipped by the LINE gate), not just the switch
		bool phone = module && module->phoneShown.load(std::memory_order_relaxed);
		text(vg, title, 23.6f, 50.6f, 2.6f, "FAX", phone ? FAX_INK : nvgRGB(255, 255, 255), NVG_ALIGN_CENTER, 0.4f);
		text(vg, title, 38.6f, 50.6f, 2.6f, "PHONE", phone ? nvgRGB(255, 255, 255) : FAX_INK, NVG_ALIGN_CENTER, 0.4f);

		text(vg, title, 12.0f, 68.6f, 2.6f, "DITHER", FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 30.48f, 68.6f, 2.6f, "RESOLUTION", FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 49.0f, 68.6f, 2.6f, "MIX", FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 9.6f, 82.2f, 2.4f, "NOISE", FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 23.4f, 82.2f, 2.4f, "DROPOUTS", FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 37.4f, 82.2f, 2.4f, "SKEW", FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 51.3f, 82.2f, 2.4f, "FEED", FAX_INK, NVG_ALIGN_CENTER, 0.f);

		const char* rowA[6] = {"DITH", "RES", "NOISE", "DROP", "SKEW", "FEED"};
		const char* rowB[4] = {"MIX", "LINE", "IN L", "IN R"};
		for (int i = 0; i < 6; i++) text(vg, title, 6.5f + i * 9.59f, 95.2f, 2.3f, rowA[i], FAX_INK, NVG_ALIGN_CENTER, 0.f);
		for (int i = 0; i < 4; i++) text(vg, title, 6.5f + i * 9.59f, 107.4f, 2.3f, rowB[i], FAX_INK, NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 44.6f, 119.4f, 2.3f, "OUT L", kit::boxInk(kit::BRIGHT), NVG_ALIGN_CENTER, 0.f);
		text(vg, title, 55.0f, 119.4f, 2.3f, "OUT R", kit::boxInk(kit::BRIGHT), NVG_ALIGN_CENTER, 0.f);
	}
};

// The thermal paper: newest line at the print head (bottom), older ones pushed up.
struct PaperDisplay : Widget {
	FaxModule* module = nullptr;
	int image = -1;
	std::vector<uint8_t> rgba;
	uint32_t drawn = (uint32_t) -1;

	~PaperDisplay() {
		if (image >= 0 && APP && APP->window && APP->window->vg) nvgDeleteImage(APP->window->vg, image);
	}

	void onContextDestroy(const ContextDestroyEvent& e) override {
		image = -1;
		Widget::onContextDestroy(e);
	}

	void fill(uint32_t printed) {
		const int W = Paper::DOTS, R = Paper::ROWS;
		rgba.resize(W * R * 4);
		for (int r = 0; r < R; r++) {
			// row r of the image: r = R-1 is the newest line
			long k = (long) printed - R + r;
			for (int x = 0; x < W; x++) {
				bool ink;
				if (module) ink = k >= 0 && module->paper.ink[k % R][x];
				else {
					// preview: a made-up printout
					float t = r * 0.21f, u = x * 0.05f;
					ink = std::sin(u * 3.1f + std::sin(t) * 4.f) + 0.6f * std::sin(t * 1.7f + u) > 0.35f;
				}
				uint8_t* px = &rgba[(r * W + x) * 4];
				if (ink) { px[0] = 27; px[1] = 30; px[2] = 43; }
				else { px[0] = 251; px[1] = 249; px[2] = 241; }
				px[3] = 255;
			}
		}
	}

	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		uint32_t printed = module ? module->paper.printed.load(std::memory_order_acquire) : 0;
		if (image < 0) {
			fill(printed);
			image = nvgCreateImageRGBA(vg, Paper::DOTS, Paper::ROWS, NVG_IMAGE_NEAREST, rgba.data());
			drawn = printed;
		}
		else if (printed != drawn) {
			fill(printed);
			nvgUpdateImage(vg, image, rgba.data());
			drawn = printed;
		}
		// the paper at its own scale (51.9 x 42.5 mm), newest lines at the bottom of the window
		float ph = box.size.x * 42.5f / 51.9f, py = box.size.y - ph;
		nvgBeginPath(vg);
		nvgRect(vg, 0, 0, box.size.x, box.size.y);
		nvgFillPaint(vg, nvgImagePattern(vg, 0, py, box.size.x, ph, 0.f, image, 1.f));
		nvgFill(vg);
	}
};

// The family's bright knobs with FAX's salmon and light caps (src/Kit.hpp).
struct FaxKnob : kit::Knob {
	FaxKnob() : kit::Knob(kit::brightBg("90", "salmon"), kit::brightFg("90")) {}
};
using FaxJack = kit::Jack;
struct FaxKnobSmall : kit::Knob {
	FaxKnobSmall() : kit::Knob(kit::brightBg("74", "light"), kit::brightFg("74")) {}
};

struct LineSwitch : SvgSwitch {
	int shown = -1;

	LineSwitch() {
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/fax-switch-0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/fax-switch-1.svg")));
	}

	// Light the key of the line that is playing: a LINE gate flips it without moving the switch.
	void step() override {
		SvgSwitch::step();
		FaxModule* m = dynamic_cast<FaxModule*>(module);
		if (!m) return;
		int f = m->phoneShown.load(std::memory_order_relaxed) ? 1 : 0;
		if (f != shown) {
			shown = f;
			sw->setSvg(frames[f]);
			fb->setDirty();
		}
	}
};

struct FaxOutputSlider : ui::Slider {
	explicit FaxOutputSlider(Quantity* q) {
		quantity = q;
		box.size.x = 200.f;
	}
};

struct FaxWidget : ModuleWidget {
	FaxWidget(FaxModule* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/FAX.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		PaperDisplay* paper = createWidget<PaperDisplay>(mm2px(Vec(4.55f, 20.35f)));
		paper->box.size = mm2px(Vec(51.9f, 23.75f));
		paper->module = module;
		addChild(paper);

		addParam(createParamCentered<LineSwitch>(mm2px(Vec(30.48f, 50.5f)), module, FaxModule::LINE_PARAM));

		FaxLabels* labels = createWidget<FaxLabels>(Vec(0, 0));
		labels->box.size = box.size;
		labels->module = module;

		addParam(createParamCentered<FaxKnob>(mm2px(Vec(12.0f, 61.0f)), module, FaxModule::DITHER_PARAM));
		addParam(createParamCentered<FaxKnob>(mm2px(Vec(30.48f, 61.0f)), module, FaxModule::RESOLUTION_PARAM));
		addParam(createParamCentered<FaxKnob>(mm2px(Vec(49.0f, 61.0f)), module, FaxModule::MIX_PARAM));
		addParam(createParamCentered<FaxKnobSmall>(mm2px(Vec(9.6f, 75.4f)), module, FaxModule::NOISE_PARAM));
		addParam(createParamCentered<FaxKnobSmall>(mm2px(Vec(23.4f, 75.4f)), module, FaxModule::DROPOUTS_PARAM));
		addParam(createParamCentered<FaxKnobSmall>(mm2px(Vec(37.4f, 75.4f)), module, FaxModule::SKEW_PARAM));
		addParam(createParamCentered<FaxKnobSmall>(mm2px(Vec(51.3f, 75.4f)), module, FaxModule::FEED_PARAM));

		for (int i = 0; i < 6; i++)
			addInput(createInputCentered<FaxJack>(mm2px(Vec(6.5f + i * 9.59f, 89.4f)), module,
				FaxModule::DITHER_INPUT + i));
		const int rowB[4] = {FaxModule::MIX_INPUT, FaxModule::LINE_INPUT, FaxModule::IN_L_INPUT, FaxModule::IN_R_INPUT};
		for (int i = 0; i < 4; i++)
			addInput(createInputCentered<FaxJack>(mm2px(Vec(6.5f + i * 9.59f, 101.6f)), module, rowB[i]));
		addOutput(createOutputCentered<FaxJack>(mm2px(Vec(44.6f, 113.4f)), module, FaxModule::OUT_L_OUTPUT));
		addOutput(createOutputCentered<FaxJack>(mm2px(Vec(55.0f, 113.4f)), module, FaxModule::OUT_R_OUTPUT));

		// labels go on top of the switch, under nothing else that is clicked
		addChild(labels);
	}

	void appendContextMenu(Menu* menu) override {
		FaxModule* m = getModule<FaxModule>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createSubmenuItem("Preset", "", [=](Menu* sub) {
			for (int i = 0; i < fax::FACTORY_COUNT; i++)
				sub->addChild(createMenuItem(fax::FACTORY[i].name, fax::FACTORY[i].phone ? "phone" : "",
					[=]() { m->loadPreset(i); }));
		}));
		menu->addChild(createMenuLabel("Output"));
		menu->addChild(new FaxOutputSlider(m->paramQuantities[FaxModule::OUTPUT_PARAM]));
	}
};

Model* modelFax = createModel<FaxModule, FaxWidget>("FAX");
