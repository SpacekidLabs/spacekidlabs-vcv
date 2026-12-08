// MARBLE for VCV Rack: two marbles. A trigger (or the button) drops one, and it bounces:
// a run of hits that gets faster and softer as it settles. Decisions: spacekidlabs-rack#35.
// Panel: scripts/make_marble_svgs.py.
// Engine: src/Marble.hpp, checked by tests/marble_check.cpp.
#include "plugin.hpp"
#include "Kit.hpp"
#include "Marble.hpp"

static const int MARBLES = 2;
// Sync menu: steps per gap between incoming triggers (0 = off).
static const int SYNC_STEPS[] = {0, 4, 8, 16, 32};
static const int NUM_SYNC = 5;
// Gaps between triggers outside this range are not taken as a tempo.
static const float MIN_PERIOD = 0.02f, MAX_PERIOD = 10.f;
static const float TRIG_LEN = 1e-3f;
static const float LED_LEN = 0.04f;

// What the screen shows, copied from the audio thread now and then.
struct MarbleView {
	marble::Run run;
	float time = 0.f;
	bool active = false, dropped = false;
};

struct BounceQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		return string::f("%.2f", marble::bounceRatio(getValue()));
	}
	std::string getUnit() override { return "× the last gap"; }
};
struct DropQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		float s = marble::dropSeconds(getValue());
		return s < 1.f ? string::f("%.0f ms", s * 1000.f) : string::f("%.2f s", s);
	}
	std::string getUnit() override { return " to the first hit"; }
};

struct Marble : Module {
	enum ParamId { BOUNCE_A_PARAM, DROP_A_PARAM, BOUNCE_B_PARAM, DROP_B_PARAM, BUTTON_A_PARAM, BUTTON_B_PARAM, PARAMS_LEN };
	enum InputId { TRIG_A_INPUT, BOUNCE_A_INPUT, DROP_A_INPUT, TRIG_B_INPUT, BOUNCE_B_INPUT, DROP_B_INPUT, INPUTS_LEN };
	enum OutputId { TRIG_A_OUTPUT, VEL_A_OUTPUT, TRIG_B_OUTPUT, VEL_B_OUTPUT, OUTPUTS_LEN };
	enum LightId { BUTTON_A_LIGHT, BUTTON_B_LIGHT, TRIG_A_LIGHT, VEL_A_LIGHT, TRIG_B_LIGHT, VEL_B_LIGHT, LIGHTS_LEN };

	marble::Marble marbles[MARBLES];
	dsp::SchmittTrigger trigIn[MARBLES], button[MARBLES];
	dsp::PulseGenerator pulse[MARBLES], ledPulse[MARBLES];
	double clock = 0.0;
	double lastTrig[MARBLES] = {-1.0, -1.0};
	float period[MARBLES] = {0.f, 0.f};
	bool dropped[MARBLES] = {false, false};
	int sync = 0;          // index into SYNC_STEPS
	bool hitOnDrop = false;
	dsp::ClockDivider viewDivider, lightDivider;
	MarbleView view[2][MARBLES];   // double buffered: the audio thread writes one, the screen reads the other
	std::atomic<int> shown{0};

	Marble() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		const char* names[MARBLES] = {"A", "B"};
		for (int i = 0; i < MARBLES; i++) {
			std::string n = std::string("Marble ") + names[i];
			configParam<BounceQuantity>(BOUNCE_A_PARAM + 2 * i, 0.f, 1.f, 0.5f, n + " bounce");
			configParam<DropQuantity>(DROP_A_PARAM + 2 * i, 0.f, 1.f, 0.5f, n + " drop height");
			configButton(BUTTON_A_PARAM + i, "Drop marble " + std::string(names[i]));
			configInput(TRIG_A_INPUT + 3 * i, n + " trigger (drops it; picks it up again while it bounces)");
			configInput(BOUNCE_A_INPUT + 3 * i, n + " bounce CV (10 V = full turn)");
			configInput(DROP_A_INPUT + 3 * i, n + " drop height CV (10 V = full turn)");
			configOutput(TRIG_A_OUTPUT + 2 * i, n + " hit trigger");
			configOutput(VEL_A_OUTPUT + 2 * i, n + " velocity (0–10 V, the last hit's, held)");
			configLight(BUTTON_A_LIGHT + i, n + " bouncing");
		}
		viewDivider.setDivision(256);
		lightDivider.setDivision(32);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (int i = 0; i < MARBLES; i++) {
			marbles[i] = marble::Marble();
			lastTrig[i] = -1.0;
			period[i] = 0.f;
			dropped[i] = false;
		}
		sync = 0;
		hitOnDrop = false;
	}

	float knob(int param, int input) {
		return params[param].getValue() + inputs[input].getVoltage() * 0.1f;
	}

	void drop(int i) {
		float ratio = marble::bounceRatio(knob(BOUNCE_A_PARAM + 2 * i, BOUNCE_A_INPUT + 3 * i));
		float gap = marble::dropSeconds(knob(DROP_A_PARAM + 2 * i, DROP_A_INPUT + 3 * i));
		float grid = (SYNC_STEPS[sync] > 0 && period[i] > 0.f) ? period[i] / SYNC_STEPS[sync] : 0.f;
		marbles[i].drop(gap, ratio, grid, hitOnDrop);
		dropped[i] = true;
	}

	void process(const ProcessArgs& args) override {
		// Once per sample, not per marble: ticked inside the loop it only ever fired on marble B's turn.
		bool lightsDue = lightDivider.process();
		for (int i = 0; i < MARBLES; i++) {
			if (trigIn[i].process(inputs[TRIG_A_INPUT + 3 * i].getVoltage(), 0.1f, 1.f)) {
				if (lastTrig[i] >= 0.0) {
					float gap = (float) (clock - lastTrig[i]);
					if (gap >= MIN_PERIOD && gap <= MAX_PERIOD) period[i] = gap;
				}
				lastTrig[i] = clock;
				drop(i);
			}
			if (button[i].process(params[BUTTON_A_PARAM + i].getValue())) drop(i);
			if (marbles[i].step(args.sampleTime)) {
				pulse[i].trigger(TRIG_LEN);
				ledPulse[i].trigger(LED_LEN);
			}
			bool high = pulse[i].process(args.sampleTime);
			bool led = ledPulse[i].process(args.sampleTime);
			outputs[TRIG_A_OUTPUT + 2 * i].setVoltage(high ? 10.f : 0.f);
			outputs[VEL_A_OUTPUT + 2 * i].setVoltage(marbles[i].level * 10.f);
			if (lightsDue) {
				float dt = args.sampleTime * lightDivider.getDivision();
				lights[BUTTON_A_LIGHT + i].setBrightnessSmooth(marbles[i].active ? 1.f : 0.f, dt, 30.f);
				lights[TRIG_A_LIGHT + 2 * i].setBrightnessSmooth(led ? 1.f : 0.f, dt, 30.f);
				lights[VEL_A_LIGHT + 2 * i].setBrightnessSmooth(marbles[i].level, dt, 30.f);
			}
		}
		clock += args.sampleTime;
		if (viewDivider.process()) {
			// Write into the buffer the screen is not reading, then hand it over.
			int w = 1 - shown.load(std::memory_order_relaxed);
			for (int i = 0; i < MARBLES; i++) {
				MarbleView& v = view[w][i];
				v.dropped = dropped[i];
				v.active = marbles[i].active;
				if (marbles[i].active) {
					v.run = marbles[i].run;
					v.time = (float) marbles[i].time;
				}
				else {
					// Resting: what a drop would do with the knobs, CV and sync as they are now.
					float ratio = marble::bounceRatio(knob(BOUNCE_A_PARAM + 2 * i, BOUNCE_A_INPUT + 3 * i));
					float gap = marble::dropSeconds(knob(DROP_A_PARAM + 2 * i, DROP_A_INPUT + 3 * i));
					float grid = (SYNC_STEPS[sync] > 0 && period[i] > 0.f) ? period[i] / SYNC_STEPS[sync] : 0.f;
					marble::plan(v.run, gap, ratio, grid, hitOnDrop);
					v.time = 0.f;
				}
			}
			shown.store(w, std::memory_order_release);
		}
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_object_set_new(root, "sync", json_integer(SYNC_STEPS[sync]));
		json_object_set_new(root, "hitOnDrop", json_boolean(hitOnDrop));
		return root;
	}
	void dataFromJson(json_t* root) override {
		json_t* s = json_object_get(root, "sync");
		if (s) {
			int steps = (int) json_integer_value(s);
			for (int k = 0; k < NUM_SYNC; k++) if (SYNC_STEPS[k] == steps) sync = k;
		}
		json_t* h = json_object_get(root, "hitOnDrop");
		if (h) hitOnDrop = json_boolean_value(h);
	}
};

// ---------------------------------------------------------------- widgets
// The family's dark look (src/Kit.hpp), with red dome buttons.

static const NVGcolor INK = nvgRGB(226, 224, 218);
static const NVGcolor SUB = nvgRGB(190, 188, 182);
static const NVGcolor RED = nvgRGB(190, 58, 46);
static const NVGcolor DARK = nvgRGB(28, 28, 28);
static const char* FONT_MONO = "res/fonts/jetbrains-mono-latin-500-normal.ttf";

// Must match scripts/make_marble_svgs.py.
static const float COL_X[2] = {13.2f, 37.6f};
static const float KNOB_Y[2] = {47.4f, 68.2f};
static const float JACK_X[4] = {7.1f, 19.3f, 31.5f, 43.7f};
static const float CV_Y = 87.6f, TRIG_Y = 100.4f, OUT_Y[2] = {100.4f, 113.4f};   // outputs: A, then B, on the right
static const float DROP_X = 25.4f;   // the DROP buttons sit between the knobs

struct MarbleLabels : Widget {
	void draw(const DrawArgs& args) override {
		auto title = kit::titleFont();
		if (!title) return;
		NVGcontext* vg = args.vg;
		const kit::Look L = kit::DARK;
		kit::header(vg, title, L, 50.8f, "MARBLE", "BOUNCING TRIGGERS");
		kit::text(vg, title, COL_X[0], KNOB_Y[0] + 10.5f, 2.9f, "BOUNCE A", INK, NVG_ALIGN_CENTER, 0.3f);
		kit::text(vg, title, COL_X[1], KNOB_Y[0] + 10.5f, 2.9f, "BOUNCE B", INK, NVG_ALIGN_CENTER, 0.3f);
		kit::text(vg, title, COL_X[0], KNOB_Y[1] + 10.5f, 2.9f, "DROP A", INK, NVG_ALIGN_CENTER, 0.3f);
		kit::text(vg, title, COL_X[1], KNOB_Y[1] + 10.5f, 2.9f, "DROP B", INK, NVG_ALIGN_CENTER, 0.3f);
		kit::text(vg, title, DROP_X, KNOB_Y[0] + 5.6f, 2.3f, "A", INK);
		kit::text(vg, title, DROP_X, KNOB_Y[1] + 5.6f, 2.3f, "B", INK);
		const char* cv[4] = {"BOUNCE A", "DROP A", "BOUNCE B", "DROP B"};
		for (int i = 0; i < 4; i++) kit::text(vg, title, JACK_X[i], CV_Y + 5.8f, i % 2 ? 2.4f : 2.1f, cv[i], INK);
		kit::text(vg, title, JACK_X[0], TRIG_Y + 5.8f, 2.4f, "TRIG A", INK);
		kit::text(vg, title, JACK_X[1], TRIG_Y + 5.8f, 2.4f, "TRIG B", INK);
		const char* out[4] = {"TRIG A", "VEL A", "TRIG B", "VEL B"};
		for (int i = 0; i < 4; i++) kit::text(vg, title, JACK_X[2 + i % 2], OUT_Y[i / 2] + 6.0f, 2.3f, out[i], kit::boxInk(L));
	}
};

// The screen, drawn like a scope: each marble in its own half, the whole run as a
// dim path, the part already bounced bright, the marble where it is now, and a red tick
// under the floor for every hit (longer for louder hits).
struct MarbleScreen : Widget {
	Marble* module = nullptr;

	// Height 0..1 of the marble at time t of a run.
	static float height(const marble::Run& run, float t) {
		int n = run.count;
		if (n == 0) return 1.f;
		// the fall from the drop to the first (non-zero) hit
		int first = (run.times[0] <= 0.f && n > 1) ? 1 : 0;
		float t1 = run.times[first];
		if (t < t1) return t1 > 0.f ? 1.f - (t / t1) * (t / t1) : 0.f;
		if (first + 1 >= n) return 0.f;
		float ref = run.times[first + 1] - run.times[first];
		for (int k = first; k + 1 < n; k++) {
			float a = run.times[k], b = run.times[k + 1];
			if (t < b) {
				float g = b - a, u = (t - a) / g;
				float peak = 0.72f * (g / ref) * (g / ref);
				return peak * 4.f * u * (1.f - u);
			}
		}
		return 0.f;
	}

	void drawHalf(NVGcontext* vg, float x0, float x1, float top, float floor, float bottom, const MarbleView& v) {
		const marble::Run& run = v.run;
		float len = run.count ? run.times[run.count - 1] : run.firstGap;
		float span = std::max(len * 1.06f, run.firstGap * 1.3f);
		if (span <= 0.f) span = 1.f;
		auto px = [&](float t) { return x0 + (x1 - x0) * t / span; };
		auto py = [&](float hgt) { return floor - hgt * (floor - top); };
		float now = v.active ? std::min(v.time, len) : 0.f;

		auto path = [&](float tEnd, NVGcolor color, float width) {
			const int N = 240;
			nvgBeginPath(vg);
			for (int i = 0; i <= N; i++) {
				float t = std::min(tEnd, span * i / N);
				if (i == 0) nvgMoveTo(vg, px(t), py(height(run, t)));
				else nvgLineTo(vg, px(t), py(height(run, t)));
				if (t >= tEnd) break;
			}
			nvgStrokeColor(vg, color);
			nvgStrokeWidth(vg, width);
			nvgLineJoin(vg, NVG_ROUND);
			nvgLineCap(vg, NVG_ROUND);
			nvgStroke(vg);
		};
		path(len, nvgRGBA(226, 224, 218, 60), 0.8f);

		// hits
		for (int k = 0; k < run.count; k++) {
			float x = px(run.times[k]);
			bool past = v.active && v.time >= run.times[k];
			nvgBeginPath(vg);
			nvgMoveTo(vg, x, floor + mm2px(0.5f));
			nvgLineTo(vg, x, floor + mm2px(0.5f) + (bottom - floor - mm2px(0.5f)) * (0.3f + 0.7f * run.levels[k]));
			nvgStrokeColor(vg, past ? nvgRGBA(190, 58, 46, 230) : nvgRGBA(190, 58, 46, 90));
			nvgStrokeWidth(vg, 0.9f);
			nvgStroke(vg);
		}

		// what has bounced so far, bright with a glow
		if (now > 0.f) {
			path(now, nvgRGBA(226, 224, 218, 28), 4.f);
			path(now, nvgRGBA(226, 224, 218, 60), 2.2f);
			path(now, INK, 1.0f);
		}

		// the marble
		float bx = px(now), by = py(height(run, now)) - mm2px(0.8f);
		nvgBeginPath(vg);
		nvgCircle(vg, bx, by, mm2px(1.5f));
		nvgFillColor(vg, nvgRGBA(226, 224, 218, v.active ? 45 : 20));
		nvgFill(vg);
		nvgBeginPath(vg);
		nvgCircle(vg, bx, by, mm2px(0.8f));
		nvgFillColor(vg, INK);
		nvgFill(vg);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		float w = box.size.x, h = box.size.y;
		MarbleView views[2];
		if (module) {
			int b = module->shown.load(std::memory_order_acquire);
			views[0] = module->view[b][0];
			views[1] = module->view[b][1];
		}
		else {
			// Preview in the module browser: two runs in flight.
			marble::plan(views[0].run, 0.25f, 0.62f, 0.f, false);
			marble::plan(views[1].run, 0.35f, 0.74f, 0.f, false);
			views[0].dropped = views[1].dropped = true;
			views[0].active = views[1].active = true;
			views[0].time = 0.42f;
			views[1].time = 0.9f;
		}

		float padX = mm2px(1.2f), top = mm2px(5.0f), bottom = h - mm2px(0.9f), floor = h - mm2px(3.0f);
		nvgScissor(vg, 0, 0, w, h);
		// floor line and the line between the halves
		nvgBeginPath(vg);
		nvgMoveTo(vg, padX, floor);
		nvgLineTo(vg, w - padX, floor);
		nvgMoveTo(vg, w / 2, mm2px(1.0f));
		nvgLineTo(vg, w / 2, h - mm2px(1.0f));
		nvgStrokeColor(vg, nvgRGBA(226, 224, 218, 30));
		nvgStrokeWidth(vg, 0.6f);
		nvgStroke(vg);

		drawHalf(vg, padX + mm2px(0.6f), w / 2 - padX, top, floor, bottom, views[0]);
		drawHalf(vg, w / 2 + padX, w - padX - mm2px(0.6f), top, floor, bottom, views[1]);

		auto mono = APP->window->loadFont(asset::plugin(pluginInstance, FONT_MONO));
		if (mono) {
			nvgFontFaceId(vg, mono->handle);
			nvgFontSize(vg, mm2px(2.4f));
			nvgTextLetterSpacing(vg, 0.f);
			std::string sync = (module && module->sync > 0) ? string::f(" /%d", SYNC_STEPS[module->sync]) : "";
			for (int i = 0; i < 2; i++) {
				float l = i ? w / 2 + padX : padX, r = i ? w - padX : w / 2 - padX;
				nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
				nvgFillColor(vg, INK);
				std::string name = std::string(i ? "B" : "A") + sync;
				nvgText(vg, l, mm2px(0.9f), name.c_str(), nullptr);
				nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
				nvgFillColor(vg, RED);
				std::string ratio = string::f("x%.2f", views[i].run.ratio);
				nvgText(vg, r, mm2px(0.9f), ratio.c_str(), nullptr);
			}
		}
		// glass: a soft sheen across the top
		nvgBeginPath(vg);
		nvgRect(vg, 0, 0, w, h * 0.45f);
		nvgFillPaint(vg, nvgLinearGradient(vg, 0, 0, 0, h * 0.45f, nvgRGBA(255, 255, 255, 14), nvgRGBA(255, 255, 255, 0)));
		nvgFill(vg);
		nvgResetScissor(vg);
	}
};

struct MarbleKnob : kit::Knob {
	MarbleKnob() : kit::Knob(kit::darkBg("106"), kit::darkFg("106")) {}
};

// The red dome button, with a glow over it while the marble bounces.
struct DropButton : SvgSwitch {
	DropButton() {
		momentary = true;
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/rand-0.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/rand-1.svg")));
	}
};
struct DropGlow : ModuleLightWidget {
	DropGlow() {
		bgColor = nvgRGBA(0, 0, 0, 0);
		borderColor = nvgRGBA(0, 0, 0, 0);
		addBaseColor(nvgRGB(255, 90, 60));
		box.size = mm2px(Vec(5.6f, 5.6f));
	}
};
// A small red LED in the corner of each output box.
struct HitLed : ModuleLightWidget {
	HitLed() {
		addBaseColor(nvgRGB(255, 70, 45));
		bgColor = nvgRGB(120, 60, 52);
		borderColor = nvgRGBA(0, 0, 0, 80);
		box.size = mm2px(Vec(1.5f, 1.5f));
	}
};

struct MarbleWidget : ModuleWidget {
	MarbleWidget(Marble* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/MARBLE.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		MarbleLabels* labels = createWidget<MarbleLabels>(Vec(0, 0));
		labels->box.size = box.size;
		addChild(labels);

		MarbleScreen* screen = createWidget<MarbleScreen>(mm2px(Vec(7.9f, 20.1f)));
		screen->box.size = mm2px(Vec(35.0f, 16.8f));
		screen->module = module;
		addChild(screen);

		for (int i = 0; i < 2; i++) {
			float x = COL_X[i];
			addParam(createParamCentered<MarbleKnob>(mm2px(Vec(x, KNOB_Y[0])), module, Marble::BOUNCE_A_PARAM + 2 * i));
			addParam(createParamCentered<MarbleKnob>(mm2px(Vec(x, KNOB_Y[1])), module, Marble::DROP_A_PARAM + 2 * i));
			addInput(createInputCentered<kit::Jack>(mm2px(Vec(JACK_X[2 * i], CV_Y)), module, Marble::BOUNCE_A_INPUT + 3 * i));
			addInput(createInputCentered<kit::Jack>(mm2px(Vec(JACK_X[2 * i + 1], CV_Y)), module, Marble::DROP_A_INPUT + 3 * i));
			addInput(createInputCentered<kit::Jack>(mm2px(Vec(JACK_X[i], TRIG_Y)), module, Marble::TRIG_A_INPUT + 3 * i));
			// DROP buttons between the knobs: A level with the Bounce knobs, B with the Drop knobs
			addParam(createParamCentered<DropButton>(mm2px(Vec(DROP_X, KNOB_Y[i])), module, Marble::BUTTON_A_PARAM + i));
			addChild(createLightCentered<DropGlow>(mm2px(Vec(DROP_X, KNOB_Y[i])), module, Marble::BUTTON_A_LIGHT + i));
			float jl = JACK_X[2], jr = JACK_X[3], y = OUT_Y[i];
			addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(jl, y)), module, Marble::TRIG_A_OUTPUT + 2 * i));
			addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(jr, y)), module, Marble::VEL_A_OUTPUT + 2 * i));
			addChild(createLightCentered<HitLed>(mm2px(Vec(jl + 3.65f, y - 3.65f)), module, Marble::TRIG_A_LIGHT + 2 * i));
			addChild(createLightCentered<HitLed>(mm2px(Vec(jr + 3.65f, y - 3.65f)), module, Marble::VEL_A_LIGHT + 2 * i));
		}
	}

	void appendContextMenu(Menu* menu) override {
		Marble* m = getModule<Marble>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Sync to the triggers",
			{"Off (free fall)", "4 steps per trigger gap", "8 steps per trigger gap", "16 steps per trigger gap", "32 steps per trigger gap"},
			[=]() { return (size_t) m->sync; },
			[=](size_t i) { m->sync = (int) i; }));
		menu->addChild(createBoolPtrMenuItem("Hit on the drop too", "", &m->hitOnDrop));
		for (int i = 0; i < MARBLES; i++) {
			std::string tempo = m->period[i] > 0.f
				? string::f("%.0f BPM if a beat (%.0f ms)", 60.f / m->period[i], m->period[i] * 1000.f)
				: std::string("none yet");
			menu->addChild(createMenuLabel(std::string("Trigger gap ") + (i ? "B" : "A") + ": " + tempo));
		}
	}
};

Model* modelMarble = createModel<Marble, MarbleWidget>("MARBLE");
