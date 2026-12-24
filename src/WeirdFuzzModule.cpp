// WEIRD FUZZ for VCV Rack: every cycle wound round one tight spot, restarted, or played there and back; then a
// light diode crunch; both once more; 1-bit. The plugin's engine (src/WeirdFuzz.hpp), and its window's look.
//
// The words are the controls: each stage does to its own word what it does to the sound. The red needle is
// the knob, the letters show channel 1 with its CV. Drag a word sideways (SPOT also up and down: tight);
// click x2 and 1-BIT on and off. Opens like the plugin (Tight Early).
//
// Late by one pass (27 ms at 48 kHz), by two with x2 on: the plugin is always two late, Rack has no way to
// make up for it. The output stops at 10 V.
#include "plugin.hpp"
#include "Kit.hpp"
#include "WeirdFuzz.hpp"
#include "WeirdFuzzWords.hpp"
#include <atomic>
#include <functional>

using weirdfuzz::Controls;

static const int MAX_POLY = 16;

static float finite(float v) { return std::isfinite(v) ? v : 0.f; }

struct WeirdFuzz : Module {
	enum ParamId { MODE_PARAM, SPOT_PARAM, TIGHT_PARAM, SPEED_PARAM, TURN_PARAM, CRUNCH_PARAM, DIODE_PARAM, TWICE_PARAM, BIT_PARAM, RATE_PARAM,
		ORDER_PARAM, MIX_PARAM, PARAMS_LEN };
	enum InputId { SPOT_INPUT, CRUNCH_INPUT, RATE_INPUT, ORDER_INPUT, IN_L_INPUT, IN_R_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	weirdfuzz::Engine* engine[MAX_POLY] = {};
	bool settled = false;
	// The knobs that glide (10 ms): crunch, rate (octaves over 1 kHz), order, mix.
	float glide[4] = {};
	// For the panel: each CV's volts on channel 1.
	std::atomic<float> volts[4];
	int tick = 0;

	WeirdFuzz() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(MODE_PARAM, 0.f, 2.f, 0.f, "What happens to each cycle", {"Spot", "Restart", "Back"});
		configParam(SPOT_PARAM, 0.f, 100.f, 5.f, "Spot (where in the cycle)", "%");
		configParam(TIGHT_PARAM, 0.f, 100.f, 97.f, "Tight (how tight it winds there)", "%");
		configParam(SPEED_PARAM, 1.f, 4.f, 1.6f, "Restart speed", "x");
		configParam(TURN_PARAM, 5.f, 95.f, 70.f, "Back (where the cycle turns round)", "%");
		configParam(CRUNCH_PARAM, 0.f, 20.f, 12.f, "Crunch", " dB");
		configSwitch(DIODE_PARAM, 0.f, 1.f, 0.f, "Diode (up side)", {"Silicon", "Germanium"});
		configSwitch(TWICE_PARAM, 0.f, 1.f, 0.f, "x2 (both stages once more, 27 ms later)", {"Off", "On"});
		configSwitch(BIT_PARAM, 0.f, 1.f, 0.f, "1-bit", {"Off", "On"});
		configParam(RATE_PARAM, 0.f, 4.f, 2.f, "1-bit rate", " kHz", 2.f);
		configParam(ORDER_PARAM, 0.f, 100.f, 0.f, "Order (what is left of fold after smear minus smear after fold)", "%");
		configParam(MIX_PARAM, 0.f, 100.f, 100.f, "Mix", "%");
		configInput(SPOT_INPUT, "Spot, Restart speed or Back CV (10% per volt; Spot goes round)");
		configInput(CRUNCH_INPUT, "Crunch CV (2 dB per volt)");
		configInput(RATE_INPUT, "1-bit rate CV (10% per volt)");
		configInput(ORDER_INPUT, "Order CV (10% per volt)");
		configInput(IN_L_INPUT, "Left (sets the number of channels)");
		configInput(IN_R_INPUT, "Right (Left when not patched)");
		configOutput(OUT_L_OUTPUT, "Left");
		configOutput(OUT_R_OUTPUT, "Right");
		configBypass(IN_L_INPUT, OUT_L_OUTPUT);
		configBypass(IN_R_INPUT, OUT_R_OUTPUT);
		for (auto& v : volts) v = 0.f;
		resetEngines(APP->engine->getSampleRate());
	}
	~WeirdFuzz() {
		for (auto* e : engine) delete e;
	}

	void resetEngines(float sr) {
		for (auto*& e : engine) {
			delete e;
			e = new weirdfuzz::Engine(sr, true);
		}
		settled = false;
	}
	void onSampleRateChange(const SampleRateChangeEvent& e) override { resetEngines(e.sampleRate); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		resetEngines(APP->engine->getSampleRate());
	}
	// The plugin's RANDOM: a tight wind, a light crunch, 1-BIT and ORDER now and then. MIX stays.
	void onRandomize(const RandomizeEvent& e) override {
		auto range = [](float a, float b) { return a + (b - a) * random::uniform(); };
		static const float modes[4] = {0.f, 0.f, 1.f, 2.f};
		params[MODE_PARAM].setValue(modes[random::u32() % 4]);
		params[SPEED_PARAM].setValue(range(1.2f, 3.f));
		params[TURN_PARAM].setValue(range(15.f, 85.f));
		params[SPOT_PARAM].setValue(range(0.f, 100.f));
		params[TIGHT_PARAM].setValue(range(65.f, 99.f));
		params[CRUNCH_PARAM].setValue(range(5.f, 18.f));
		params[DIODE_PARAM].setValue(random::uniform() < 0.5f);
		params[TWICE_PARAM].setValue(random::uniform() < 0.35f);
		params[BIT_PARAM].setValue(random::uniform() < 0.25f);
		params[RATE_PARAM].setValue(1.f + std::log2(5.f) * random::uniform());
		params[ORDER_PARAM].setValue(random::uniform() < 0.3f ? range(20.f, 100.f) : 0.f);
	}

	// 1-BIT's rate, remembered so it is only worked out when it moves.
	struct Rate {
		float octaves = 0.f, hz = 1000.f;
	};
	Rate rates[MAX_POLY];

	// The settings with these volts at the four CV jacks. `crunch`, `rate`, `order`, `mix`: the knobs, gliding or not.
	Controls controls(const float v[4], float crunch, float rate, float order, float mix, Rate* known = nullptr) {
		Controls k;
		k.mode = (weirdfuzz::Mode) clamp((int) std::round(params[MODE_PARAM].getValue()), 0, 2);
		k.spot = params[SPOT_PARAM].getValue() / 100.f;
		k.speed = params[SPEED_PARAM].getValue();
		k.turn = params[TURN_PARAM].getValue() / 100.f;
		if (v[0] != 0.f) {
			if (k.mode == weirdfuzz::SPOT) k.spot = wound::rem1(k.spot + 0.1f * v[0]);
			else if (k.mode == weirdfuzz::RESTART) k.speed = clamp(k.speed + 0.3f * v[0], 1.f, 4.f);
			else k.turn = clamp(k.turn + 0.1f * v[0], 0.05f, 0.95f);
		}
		k.tight = params[TIGHT_PARAM].getValue() / 100.f;
		k.crunch = clamp(crunch + 2.f * v[1], 0.f, 20.f);
		k.ge = params[DIODE_PARAM].getValue() > 0.5f;
		k.twice = params[TWICE_PARAM].getValue() > 0.5f;
		k.bit = params[BIT_PARAM].getValue() > 0.5f;
		float octaves = clamp(rate + 0.4f * v[2], 0.f, 4.f);
		k.bitRate = known && octaves == known->octaves ? known->hz : 1000.f * std::exp2(octaves);
		if (known) {
			known->octaves = octaves;
			known->hz = k.bitRate;
		}
		k.order = clamp(order / 100.f + 0.1f * v[3], 0.f, 1.f);
		k.mix = mix / 100.f;
		return k;
	}

	void process(const ProcessArgs& args) override {
		static const int ids[4] = {CRUNCH_PARAM, RATE_PARAM, ORDER_PARAM, MIX_PARAM};
		float a = std::min(args.sampleTime / 0.01f, 1.f);
		for (int i = 0; i < 4; i++) {
			float to = params[ids[i]].getValue();
			glide[i] = !settled || std::fabs(to - glide[i]) < 1e-3f ? to : glide[i] + (to - glide[i]) * a;
		}
		auto cv = [&](int c, float v[4]) {
			for (int i = 0; i < 4; i++) v[i] = inputs[SPOT_INPUT + i].isConnected() ? clamp(finite(inputs[SPOT_INPUT + i].getPolyVoltage(c)), -100.f, 100.f) : 0.f;
		};
		float v[4];
		if (!settled) {
			settled = true;
			for (int c = 0; c < MAX_POLY; c++) {
				cv(c, v);
				engine[c]->settle(controls(v, glide[0], glide[1], glide[2], glide[3]));
			}
		}
		int channels = clamp(std::max(inputs[IN_L_INPUT].getChannels(), inputs[IN_R_INPUT].getChannels()), 1, MAX_POLY);
		bool rightIn = inputs[IN_R_INPUT].isConnected();
		int sides = rightIn || outputs[OUT_R_OUTPUT].isConnected() ? 2 : 1;
		bool anyCv = false;
		for (int i = 0; i < 4; i++) anyCv = anyCv || inputs[SPOT_INPUT + i].isConnected();
		// All voices up to their diodes, then the diodes side by side, then the rest.
		weirdfuzz::Diodes::Job jobs[4 * MAX_POLY];
		int at[MAX_POLY], n = 0;
		Controls k;
		for (int c = 0; c < channels; c++) {
			if (c == 0 || anyCv) {
				cv(c, v);
				k = controls(v, glide[0], glide[1], glide[2], glide[3], &rates[c]);
			}
			if (c == 0 && ++tick >= 256) {
				tick = 0;
				for (int i = 0; i < 4; i++) volts[i] = v[i];
			}
			float l = finite(inputs[IN_L_INPUT].getPolyVoltage(c)), r = rightIn ? finite(inputs[IN_R_INPUT].getPolyVoltage(c)) : l;
			at[c] = n;
			n += engine[c]->begin(weirdfuzz::Frame(l / 5.f, r / 5.f), sides, k, !rightIn, jobs + n);
		}
		weirdfuzz::Diodes::Batch batch;
		engine[0]->diodes.solve(jobs, n, batch);
		for (int c = 0; c < channels; c++) engine[c]->between();
		engine[0]->diodes.sound(batch);
		for (int c = 0; c < channels; c++) {
			weirdfuzz::Frame y = engine[c]->end(jobs + at[c]);
			outputs[OUT_L_OUTPUT].setVoltage(clamp(5.f * y[0], -10.f, 10.f), c);
			outputs[OUT_R_OUTPUT].setVoltage(clamp(5.f * y[1], -10.f, 10.f), c);
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}

	// What the panel shows: the knobs, or the sound of channel 1.
	Controls shown(bool withCv) {
		float v[4] = {};
		if (withCv && !isBypassed())
			for (int i = 0; i < 4; i++)
				if (inputs[SPOT_INPUT + i].isConnected()) v[i] = volts[i];
		return controls(v, params[CRUNCH_PARAM].getValue(), params[RATE_PARAM].getValue(), params[ORDER_PARAM].getValue(), params[MIX_PARAM].getValue());
	}
};

// ---------------------------------------------------------------- the panel

static const NVGcolor F_PAPER = nvgRGB(241, 239, 234), F_INK = nvgRGB(14, 14, 14), F_PALE = nvgRGB(210, 208, 201);
static const NVGcolor F_SUB = nvgRGB(108, 104, 97), F_HOT = nvgRGB(255, 59, 31), F_QUIET = nvgRGB(169, 165, 156);

// Positions (mm): scripts/make_weirdfuzz_svgs.py. The name, logo and jacks sit where WOUND's do.
static const float W = 50.8f, X0 = 4.f, X1 = 46.8f;
static const float COL_X[4] = {W * 0.14f, W * 0.38f, W * 0.62f, W * 0.86f};
static const float CV_Y = 102.4f, IO_Y = 114.9f;
static const float WAVE_Y = 21.3f, PICK_Y = 26.1f;
static const float FIRST_Y = 29.8f, FIRST_H = 12.7f, CRUNCH_Y = 49.1f, CRUNCH_H = 11.7f;
static const float ROW3_Y = 67.7f, ROW3_H = 8.9f, ROW4_Y = 83.5f, ROW4_H = 7.f;
static const float VALUE_DY = 2.9f, VALUE_SIZE = 1.85f; // a value's baseline under its word
static const float CHAR = 0.6f * VALUE_SIZE;            // JetBrains Mono

// Text on its baseline, its size the font's em in mm (NanoVG's own size is ascent + descent).
static void type(NVGcontext* vg, const char* file, float em, float x, float y, float size, const char* s, NVGcolor c, int align, float spacing) {
	auto f = APP->window->loadFont(asset::plugin(pluginInstance, file));
	if (!f) return;
	nvgFontFaceId(vg, f->handle);
	nvgFontSize(vg, mm2px(size * em));
	nvgTextLetterSpacing(vg, mm2px(spacing));
	nvgFillColor(vg, c);
	nvgTextAlign(vg, align | NVG_ALIGN_BASELINE);
	nvgText(vg, mm2px(x), mm2px(y), s, nullptr);
}
static void anton(NVGcontext* vg, float x, float y, float size, const char* s, NVGcolor c, int align = NVG_ALIGN_CENTER, float spacing = 0.05f) {
	type(vg, "res/fonts/anton-regular.ttf", 3083.f / 2048.f, x, y, size, s, c, align, spacing);
}
static void mono(NVGcontext* vg, float x, float y, const char* s, NVGcolor c) {
	type(vg, kit::FONT_MONO, 1.32f, x, y, VALUE_SIZE, s, c, NVG_ALIGN_LEFT, 0.f);
}

// The settings the module browser shows.
static Controls demo() {
	Controls c;
	c.spot = 0.24f;
	c.tight = 0.9f;
	c.bit = true;
	c.order = 0.3f;
	return c;
}
static Controls look(WeirdFuzz* m, bool withCv) { return m ? m->shown(withCv) : demo(); }

// ---- the drawings, as the plugin's window has them

static const int N = 240;
typedef std::array<float, N + 1> Curve;

// Where each moment of the cycle is read from (0..1, rising) when it is wound round one spot.
static Curve winding(float spot, float tight) {
	float r = 0.8f * clamp(tight, 0.f, 1.f), ar = r * std::cos(2.f * M_PI * spot), ai = r * std::sin(2.f * M_PI * spot);
	Curve out;
	float last = 0.f, turns = 0.f;
	for (int i = 0; i <= N; i++) {
		float zr = std::cos(2.f * M_PI * i / N), zi = std::sin(2.f * M_PI * i / N);
		float nr = zr - ar, ni = zi - ai, dr = 1.f - (ar * zr + ai * zi), di = -(ar * zi - ai * zr);
		float ph = std::atan2(ni * dr - nr * di, nr * dr + ni * di) / (2.f * M_PI);
		if (i == 0) last = ph;
		while (ph + turns - last > 0.5f) turns -= 1.f;
		while (ph + turns - last < -0.5f) turns += 1.f;
		last = out[i] = ph + turns;
	}
	float s = out[0];
	for (float& v : out) v -= s;
	return out;
}
static Curve path(const Controls& c, bool second) {
	if (c.mode == weirdfuzz::SPOT) return winding(second ? weirdfuzz::fract(c.spot + weirdfuzz::SECOND) : c.spot, c.tight);
	Curve out;
	float t = weirdfuzz::turnAt(c.turn, second);
	for (int i = 0; i <= N; i++) {
		float u = (float) i / N;
		out[i] = c.mode == weirdfuzz::RESTART ? weirdfuzz::fract(u * c.speed) : u < t ? u / t : (1.f - u) / (1.f - t);
	}
	return out;
}
static float pluck(float u) {
	float s = 0.f;
	for (int k = 1; k < 9; k++) s += std::sin(2.f * float(M_PI) * k * u + 0.35f * k) / std::pow((float) k, 1.25f);
	return s / 1.9f;
}
static float clip(float x, float db, bool ge) {
	if (db < 0.05f) return x;
	float g = std::pow(10.f, db / 20.f), up = ge ? 1.f : 1.2f, down = 0.8f;
	return (x > 0.f ? std::tanh(g * x * up) / up : std::tanh(g * x * down) / down) / std::tanh(g);
}
static void peak1(Curve& v) {
	float m = 1e-6f;
	for (float x : v) m = std::max(m, std::fabs(x));
	for (float& x : v) x /= m;
}
// One cycle of what comes out.
static Curve cycleOut(const Controls& c) {
	Curve v = path(c, false);
	for (float& x : v) x = clip(pluck(x), c.crunch, c.ge);
	peak1(v);
	if (c.twice) {
		Curve r = path(c, true), one = v;
		for (int i = 0; i <= N; i++) {
			float x = wound::rem1(r[i]) * N;
			int k = std::min((int) x, N - 1);
			v[i] = clip(one[k] + (one[k + 1] - one[k]) * (x - k), c.crunch, c.ge);
		}
		peak1(v);
	}
	if (c.bit) {
		float steps = std::max(std::round(c.bitRate / 1000.f * 2.f), 2.f);
		Curve src = v;
		for (int i = 0; i <= N; i++) v[i] = src[(int) (std::floor((float) i / N * steps) / steps * N)] >= 0.f ? 1.f : -1.f;
	}
	return v;
}

// A word's letters, every point put where `at` says (both 0..1 in the word's box), filled.
template <typename F>
static void letters(NVGcontext* vg, int word, Rect r, NVGcolor col, F at) {
	const fuzzwords::Word& w = fuzzwords::WORDS[word];
	nvgBeginPath(vg);
	int i = 0;
	for (int k = 0; k < w.contours; k++) {
		int end = std::abs(w.ends[k]);
		for (int from = i; i < end; i++) {
			Vec p = at(Vec(w.xy[2 * i] / 60000.f, w.xy[2 * i + 1] / 60000.f));
			float x = r.pos.x + r.size.x * p.x, y = r.pos.y + r.size.y * p.y;
			if (i == from) nvgMoveTo(vg, x, y);
			else nvgLineTo(vg, x, y);
		}
		nvgClosePath(vg);
		nvgPathWinding(vg, w.ends[k] < 0 ? NVG_HOLE : NVG_SOLID);
	}
	nvgFillColor(vg, col);
	nvgFill(vg);
}
static Vec asItIs(Vec p) { return p; }

// Ink up to `v`, pale from there on.
template <typename F>
static void filled(NVGcontext* vg, int word, Rect r, float v, F at) {
	for (int pale = 0; pale < 2; pale++) {
		float a = pale ? v : 0.f, b = pale ? 1.f : v;
		if (b <= a) continue;
		nvgSave(vg);
		// (a hair of room at the outer edges, for their smooth sides)
		float x = r.pos.x + a * r.size.x - (a > 0.f ? 0.f : 1.f), x1 = r.pos.x + b * r.size.x + (b < 1.f ? 0.f : 1.f);
		nvgIntersectScissor(vg, x, r.pos.y - 1.f, x1 - x, r.size.y + 2.f);
		letters(vg, word, r, pale ? F_PALE : F_INK, at);
		nvgRestore(vg);
	}
}

// The word in blocks, all ink or none: how much of each block the letters cover, line by line.
struct Blocks {
	float rows = 0.f;
	std::vector<Rect> ink; // 0..1 in the word's box
	void make(int word, float aspect, float r) {
		if (r == rows) return;
		rows = r;
		ink.clear();
		const fuzzwords::Word& w = fuzzwords::WORDS[word];
		const int LINES = 4;
		int ny = (int) std::ceil(rows - 1e-3f), nx = (int) std::ceil(rows * aspect - 1e-3f);
		std::vector<float> cover(nx);
		std::vector<float> cross;
		for (int y = 0; y < ny; y++) {
			std::fill(cover.begin(), cover.end(), 0.f);
			for (int l = 0; l < LINES; l++) {
				float at = (y + (l + 0.5f) / LINES) / rows * 60000.f + 0.25f;
				cross.clear();
				int from = 0;
				for (int k = 0; k < w.contours; k++) {
					int end = std::abs(w.ends[k]);
					for (int i = from; i < end; i++) {
						int j = i + 1 < end ? i + 1 : from;
						float ya = w.xy[2 * i + 1], yb = w.xy[2 * j + 1];
						if ((ya < at) == (yb < at)) continue;
						cross.push_back((w.xy[2 * i] + (at - ya) / (yb - ya) * ((float) w.xy[2 * j] - w.xy[2 * i])) / 60000.f * rows * aspect);
					}
					from = end;
				}
				std::sort(cross.begin(), cross.end());
				for (size_t i = 0; i + 1 < cross.size(); i += 2)
					for (int x = (int) cross[i]; x < nx && x < cross[i + 1]; x++)
						cover[x] += (std::min(cross[i + 1], x + 1.f) - std::max(cross[i], (float) x)) / LINES;
			}
			// The blocks at the right and at the bottom may be cut off: as wide as is left.
			float bottom = std::min((y + 1) / rows, 1.f);
			for (int x = 0; x < nx; x++) {
				int x0 = x;
				while (x < nx && cover[x] > 0.5f * std::min(1.f, rows * aspect - x)) x++;
				if (x > x0) ink.push_back(Rect(Vec(x0 / (rows * aspect), y / rows), Vec((std::min((float) x, rows * aspect) - x0) / (rows * aspect), bottom - y / rows)));
			}
		}
	}
	void draw(NVGcontext* vg, Rect r) const {
		nvgBeginPath(vg);
		for (const Rect& b : ink) nvgRect(vg, r.pos.x + b.pos.x * r.size.x, r.pos.y + b.pos.y * r.size.y, b.size.x * r.size.x, b.size.y * r.size.y + 0.05f);
		nvgFillColor(vg, F_INK);
		nvgShapeAntiAlias(vg, false); // or neighbours show a seam
		nvgFill(vg);
		nvgShapeAntiAlias(vg, true);
	}
};

static void pushChange(Module* m, history::ComplexAction* all, int id, float old) {
	float now = m->params[id].getValue();
	if (now == old) return;
	history::ParamChange* h = new history::ParamChange;
	h->moduleId = m->id;
	h->paramId = id;
	h->oldValue = old;
	h->newValue = now;
	all->push(h);
}
static void pushAll(history::ComplexAction* all, const std::string& name) {
	all->name = name;
	if (all->isEmpty()) delete all;
	else APP->history->push(all);
}

// ---- the parts

// A picture that is kept until something in it changes. While it changes it is drawn straight, which is
// cheaper than keeping it anew every time.
struct Picture : widget::FramebufferWidget {
	struct Paint : Widget {
		std::function<void(NVGcontext*)> paint;
		void draw(const DrawArgs& args) override {
			nvgTranslate(args.vg, -box.pos.x, -box.pos.y);
			paint(args.vg);
		}
	};
	std::function<std::vector<float>()> seen; // everything the picture depends on
	std::vector<float> was;
	int calm = 0;

	// `owner` is as big as it will be; `paint` draws in its place, up to `over` px outside it.
	static void add(Widget* owner, float over, std::function<std::vector<float>()> seen, std::function<void(NVGcontext*)> paint) {
		Picture* p = new Picture;
		Paint* q = new Paint;
		q->box = Rect(Vec(-over, -over), owner->box.size.plus(Vec(2 * over, 2 * over)));
		q->paint = paint;
		p->box.size = owner->box.size;
		p->seen = seen;
		p->was = seen();
		p->addChild(q);
		owner->addChild(p);
	}
	void step() override {
		std::vector<float> now = seen();
		if (now != was) {
			was = now;
			calm = 0;
			bypassed = true;
		}
		else if (bypassed && ++calm > 10) {
			bypassed = false;
			setDirty();
		}
		FramebufferWidget::step();
	}
};

// Everything that is only to look at: the name, the wave that comes out, the values, the jacks' names.
struct FuzzFace : Widget {
	WeirdFuzz* module = nullptr;

	void addPictures() {
		Picture::add(this, 0.f, [] { return std::vector<float>(); }, names);
		Picture::add(this, 0.f, [this] {
			Controls c = look(module, true);
			return std::vector<float>{(float) c.mode, c.spot, c.tight, c.speed, c.turn, c.crunch, (float) c.ge, (float) c.twice, (float) c.bit, c.bitRate};
		}, [this](NVGcontext* vg) { wave(vg, cycleOut(look(module, true))); });
		Picture::add(this, 0.f, [this] {
			Controls k = look(module, false);
			return std::vector<float>{(float) k.mode, k.spot, k.speed, k.turn, k.crunch, (float) k.twice, k.order, k.mix};
		}, [this](NVGcontext* vg) { values(vg, look(module, false)); });
	}
	static void names(NVGcontext* vg) {
		anton(vg, W / 2, 11.3f, 5.f, "WEIRD FUZZ", F_PAPER, NVG_ALIGN_CENTER, 0.08f);
		anton(vg, W / 2, 14.9f, 1.9f, "CYCLE BENDER", F_QUIET, NVG_ALIGN_CENTER, 0.22f);
		static const char* cv[4] = {"SPOT", "CRUNCH", "1-BIT", "ORDER"};
		static const char* io[4] = {"IN L", "IN R", "OUT L", "OUT R"};
		for (int i = 0; i < 4; i++) {
			anton(vg, COL_X[i], CV_Y - 4.3f, 2.f, cv[i], F_INK);
			anton(vg, COL_X[i], IO_Y - 4.3f, 2.f, io[i], i < 2 ? F_INK : F_PAPER);
		}
	}
	static void wave(NVGcontext* vg, const Curve& v) {
		nvgBeginPath(vg);
		for (int i = 0; i <= 4 * N; i++) {
			float x = mm2px(W) * i / (4 * N), y = mm2px(WAVE_Y - 0.95f * v[i % N]);
			if (i) nvgLineTo(vg, x, y);
			else nvgMoveTo(vg, x, y);
		}
		nvgStrokeColor(vg, F_HOT);
		nvgStrokeWidth(vg, mm2px(0.42f));
		nvgLineJoin(vg, NVG_ROUND);
		nvgStroke(vg);
	}
	static void values(NVGcontext* vg, const Controls& k) {
		auto value = [&](float x, float bottom, const std::string& s) { mono(vg, x, bottom + VALUE_DY, s.c_str(), F_SUB); };
		value(X0, FIRST_Y + FIRST_H, k.mode == weirdfuzz::SPOT ? string::f("spot %.0f %% · ", 100.f * k.spot)
			: k.mode == weirdfuzz::RESTART ? string::f("speed %.2f×", k.speed) : string::f("turn %.0f %%", 100.f * k.turn));
		value(X0, CRUNCH_Y + CRUNCH_H, k.crunch < 0.05f ? "off" : string::f("%.1f dB", k.crunch));
		value(fuzzwords::TWICE_AT[0], ROW3_Y + ROW3_H, k.twice ? "on" : "off");
		value(fuzzwords::ORDER_AT[0], ROW4_Y + ROW4_H, string::f("%.0f %%", 100.f * k.order));
		value(fuzzwords::MIX_AT[0], ROW4_Y + ROW4_H, string::f("%.0f %%", 100.f * k.mix));
	}
};

// Names or a word to click: each picks its value; a single one goes on and off.
struct FuzzButton : ParamWidget {
	bool hot = false;
	int values = 1;
	float edges[4] = {}; // where the names part, in px

	int at(float x) const {
		int i = 0;
		while (i + 1 < values && x >= edges[i + 1]) i++;
		return i;
	}
	void onButton(const ButtonEvent& e) override {
		ParamWidget::onButton(e);
		ParamQuantity* pq = getParamQuantity();
		if (!pq || e.action != GLFW_PRESS || e.button != GLFW_MOUSE_BUTTON_LEFT || (e.mods & RACK_MOD_MASK)) return;
		float old = pq->getValue();
		pq->setValue(values == 1 ? 1.f - std::round(old) : (float) at(e.pos.x));
		history::ComplexAction* all = new history::ComplexAction;
		pushChange(module, all, paramId, old);
		pushAll(all, "change " + pq->getLabel());
		e.consume(this);
	}
	void onDoubleClick(const DoubleClickEvent& e) override {} // two clicks, not a reset
	void onEnter(const EnterEvent& e) override {
		hot = true;
		ParamWidget::onEnter(e);
	}
	void onLeave(const LeaveEvent& e) override {
		hot = false;
		ParamWidget::onLeave(e);
	}
};
struct FuzzNames : FuzzButton {
	const char* names[3] = {};
	float xs[3] = {};
	int on() {
		ParamQuantity* pq = getParamQuantity();
		return pq ? (int) std::round(pq->getValue()) : 0;
	}
	void addPicture() {
		Picture::add(this, 2.f, [this] { return std::vector<float>{(float) on(), (float) hot}; }, [this](NVGcontext* vg) { paint(vg, on()); });
	}
	void paint(NVGcontext* vg, int on) {
		float left = box.pos.x / mm2px(1.f), top = box.pos.y / mm2px(1.f);
		for (int i = 0; i < values; i++)
			anton(vg, xs[i] - left, base - top, 2.7f, names[i], i == on ? F_HOT : hot ? F_INK : F_SUB, NVG_ALIGN_LEFT, 0.06f);
	}
	float base = 0.f;
};
// x2: printed twice.
struct FuzzTwice : FuzzButton {
	Rect word;
	bool on() { return look(static_cast<WeirdFuzz*>(module), false).twice; }
	void addPicture() {
		Picture::add(this, 2.f, [this] { return std::vector<float>{(float) on(), (float) hot}; }, [this](NVGcontext* vg) { paint(vg, on()); });
	}
	void paint(NVGcontext* vg, bool on) {
		if (on) {
			Rect r = word;
			r.pos = r.pos.plus(mm2px(Vec(0.35f, 0.35f)));
			letters(vg, fuzzwords::W_TWICE, r, F_HOT, asItIs);
		}
		letters(vg, fuzzwords::W_TWICE, word, on ? F_INK : hot ? F_QUIET : F_PALE, asItIs);
	}
};
// The value under 1-BIT: click it (or the word) on and off.
struct FuzzBitValue : FuzzButton {
	Controls now() { return look(static_cast<WeirdFuzz*>(module), false); }
	void addPicture() {
		Picture::add(this, 2.f, [this] { return std::vector<float>{(float) now().bit, now().bitRate, (float) hot}; }, [this](NVGcontext* vg) { paint(vg, now()); });
	}
	void paint(NVGcontext* vg, const Controls& k) {
		mono(vg, 0.f, VALUE_DY - 0.8f, k.bit ? string::f("%.1f kHz", k.bitRate / 1000.f).c_str() : "off", hot ? F_INK : F_SUB);
	}
};

// Dragged by as far as the mouse goes: `move` gets it in mm; Ctrl/Cmd is fine. Scrolls like a knob.
struct FuzzDrag : app::Knob {
	bool hot = false, dragging = false;
	Vec moved;
	std::vector<int> ids; // everything a drag can change
	std::vector<float> olds;

	FuzzDrag() { smooth = false; } // the module glides itself, and undo needs the value at once
	WeirdFuzz* fuzz() const { return static_cast<WeirdFuzz*>(module); }
	virtual void begin() {}
	virtual void move(Vec mm) {}
	virtual void click() {}
	void remember() {
		olds.clear();
		for (int id : ids) olds.push_back(module->params[id].getValue());
	}
	void push() {
		history::ComplexAction* all = new history::ComplexAction;
		for (size_t i = 0; i < ids.size() && i < olds.size(); i++) pushChange(module, all, ids[i], olds[i]);
		pushAll(all, "change " + getParamQuantity()->getLabel());
	}
	// (not Knob's: those hide the mouse and turn)
	void onDragStart(const DragStartEvent& e) override {
		if (e.button != GLFW_MOUSE_BUTTON_LEFT || !module) return;
		dragging = false;
		moved = Vec();
		remember();
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (e.button != GLFW_MOUSE_BUTTON_LEFT || !module) return;
		moved = moved.plus(e.mouseDelta);
		Vec by = e.mouseDelta;
		if (!dragging) {
			if (moved.norm() < 3.f) return;
			dragging = true;
			begin();
			by = moved;
		}
		bool fine = (APP->window->getMods() & RACK_MOD_MASK) == RACK_MOD_CTRL;
		move(by.div(getAbsoluteZoom() * mm2px(1.f)).mult(fine ? 0.1f : 1.f));
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (e.button != GLFW_MOUSE_BUTTON_LEFT || !module || olds.empty()) return;
		if (!dragging) click();
		push();
		dragging = false;
		olds.clear();
	}
	void onDragLeave(const DragLeaveEvent& e) override {}
	void onDoubleClick(const DoubleClickEvent& e) override {
		if (!module) return;
		remember();
		for (int id : ids) module->paramQuantities[id]->reset();
		push();
		olds.clear();
	}
	void onEnter(const EnterEvent& e) override {
		hot = true;
		app::Knob::onEnter(e);
	}
	void onLeave(const LeaveEvent& e) override {
		hot = false;
		app::Knob::onLeave(e);
	}
};

// "tight 90 %", behind SPOT's value: dragged by itself too, so it can be typed in and mapped.
struct FuzzTight : FuzzDrag {
	float at = 0.f;
	void begin() override { at = getParamQuantity()->getValue(); }
	void move(Vec mm) override {
		at = clamp(at + 5.f * (mm.x - mm.y), 0.f, 100.f);
		getParamQuantity()->setValue(at);
	}
	void addPicture() {
		Picture::add(this, 2.f, [this] {
			Controls k = look(fuzz(), false);
			return std::vector<float>{k.spot, k.tight, (float) (hot || dragging)};
		}, [this](NVGcontext* vg) { paint(vg, look(fuzz(), false)); });
	}
	void paint(NVGcontext* vg, const Controls& k) {
		float after = string::f("%.0f", 100.f * k.spot).size() + 10; // "spot  % · "
		mono(vg, X0 + after * CHAR - box.pos.x / mm2px(1.f), VALUE_DY - 0.8f, string::f("tight %.0f %%", 100.f * k.tight).c_str(), hot || dragging ? F_INK : F_SUB);
	}
};

// A word and its needle.
struct FuzzWord : FuzzDrag {
	int word = 0;
	Rect r; // the letters, inside the widget
	bool big = false;
	float x = 0.f, y = 0.f;
	Blocks blocks;

	// Where the needle stands for these settings, 0..1 along the word.
	float place(const Controls& c) const {
		switch (word) {
			case fuzzwords::W_SPOT: return c.spot;
			case fuzzwords::W_RESTART: return 1.f / c.speed; // where in the cycle it starts again
			case fuzzwords::W_BACK: return c.turn;
			case fuzzwords::W_CRUNCH: return c.crunch / 20.f;
			case fuzzwords::W_BIT: return std::log2(c.bitRate / 1000.f) / 4.f;
			case fuzzwords::W_ORDER: return c.order;
			default: return c.mix;
		}
	}
	void set(float v) {
		ParamQuantity* pq = getParamQuantity();
		switch (word) {
			case fuzzwords::W_RESTART: pq->setValue(1.f / std::max(v, 0.01f)); break;
			case fuzzwords::W_CRUNCH: pq->setValue(20.f * v); break;
			case fuzzwords::W_BIT: pq->setValue(4.f * v); break;
			default: pq->setValue(100.f * v); break;
		}
	}
	void begin() override {
		x = place(look(fuzz(), false));
		y = module->params[WeirdFuzz::TIGHT_PARAM].getValue();
		if (word == fuzzwords::W_BIT) module->params[WeirdFuzz::BIT_PARAM].setValue(1.f);
	}
	void move(Vec mm) override {
		float lo = word == fuzzwords::W_RESTART ? 0.25f : word == fuzzwords::W_BACK ? 0.05f : 0.f, hi = word == fuzzwords::W_BACK ? 0.95f : 1.f;
		x = clamp(x + mm.x / (r.size.x / mm2px(1.f)), lo, hi);
		set(x);
		if (word == fuzzwords::W_SPOT) {
			y = clamp(y - 5.f * mm.y, 0.f, 100.f);
			module->params[WeirdFuzz::TIGHT_PARAM].setValue(y);
		}
	}
	void click() override {
		if (word == fuzzwords::W_BIT) module->params[WeirdFuzz::BIT_PARAM].setValue(module->params[WeirdFuzz::BIT_PARAM].getValue() > 0.5f ? 0.f : 1.f);
	}

	void addPicture() {
		Picture::add(this, mm2px(0.6f), [this] {
			Controls now = look(fuzz(), true);
			return std::vector<float>{place(now), place(look(fuzz(), false)), word == fuzzwords::W_SPOT ? now.tight : 0.f, (float) now.bit, (float) (hot || dragging)};
		}, [this](NVGcontext* vg) { paint(vg, look(fuzz(), true)); });
	}
	void paint(NVGcontext* vg, const Controls& now) {
		bool needle = true;
		nvgSave(vg);
		if (word == fuzzwords::W_SPOT) {
			// Half as far as the sound goes, so the word can still be read. A letter's point is seen where the
			// winding gets to it.
			Curve w = winding(now.spot, now.tight);
			for (int i = 0; i <= N; i++) w[i] = 0.5f * (w[i] + (float) i / N);
			w[N] = 1.f;
			letters(vg, word, r, F_INK, [&](Vec p) {
				int i = clamp((int) (std::upper_bound(w.begin(), w.end(), p.x) - w.begin()) - 1, 0, N - 1);
				float f = (p.x - w[i]) / std::max(w[i + 1] - w[i], 1e-6f);
				return Vec((i + clamp(f, 0.f, 1.f)) / N, p.y);
			});
		}
		else if (word == fuzzwords::W_RESTART) {
			nvgIntersectScissor(vg, r.pos.x - 1.f, r.pos.y - 1.f, r.size.x + 1.f, r.size.y + 2.f);
			for (int k = 0; k < now.speed; k++) letters(vg, word, r, F_INK, [&](Vec p) { return Vec((p.x + k) / now.speed, p.y); });
		}
		else if (word == fuzzwords::W_BACK) {
			letters(vg, word, r, F_INK, [&](Vec p) { return Vec(p.x * now.turn, p.y); });
			letters(vg, word, r, F_INK, [&](Vec p) { return Vec(1.f - p.x * (1.f - now.turn), p.y); });
		}
		else if (word == fuzzwords::W_CRUNCH) {
			// Driven into the top and the bottom.
			float v = place(now), d = 0.15f + 1.95f * v, top = std::tanh(d);
			filled(vg, word, r, v, [&](Vec p) { return Vec(p.x, 0.5f + 0.5f * std::tanh(d * (2.f * p.y - 1.f)) / top); });
		}
		else if (word == fuzzwords::W_BIT) {
			needle = now.bit;
			if (now.bit) {
				blocks.make(word, r.size.x / r.size.y, 6.f + 2.f * now.bitRate / 1000.f);
				blocks.draw(vg, r);
			}
			else letters(vg, word, r, hot ? F_QUIET : F_PALE, asItIs);
		}
		else filled(vg, word, r, place(now), asItIs);
		nvgRestore(vg);

		if (!needle) return;
		float px = r.pos.x + r.size.x * place(look(fuzz(), false));
		nvgBeginPath(vg);
		nvgMoveTo(vg, px, r.pos.y - mm2px(1.2f));
		nvgLineTo(vg, px, r.pos.y + r.size.y + mm2px(0.8f));
		nvgStrokeColor(vg, F_HOT);
		nvgStrokeWidth(vg, mm2px(big ? 0.5f : 0.42f));
		nvgStroke(vg);
		nvgBeginPath(vg);
		nvgCircle(vg, px, r.pos.y - mm2px(1.5f), mm2px((big ? 1.f : 0.85f) * (hot || dragging ? 1.25f : 1.f)));
		nvgFillColor(vg, F_HOT);
		nvgFill(vg);
	}
};

struct WeirdFuzzWidget : ModuleWidget {
	FuzzWord* first[3] = {};
	FuzzTight* tight = nullptr;

	WeirdFuzzWidget(WeirdFuzz* module) {
		typedef WeirdFuzz M;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/WEIRD-FUZZ.svg")));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		FuzzFace* face = createWidget<FuzzFace>(Vec(0, 0));
		face->box.size = box.size;
		face->module = module;
		face->addPictures();
		addChild(face);

		using namespace fuzzwords;
		names(M::MODE_PARAM, PICK_Y, {"SPOT", "RESTART", "BACK"}, MODES_AT);
		names(M::DIODE_PARAM, FIRST_Y + FIRST_H + 3.1f, {"Si", "Ge"}, DIODES_AT);
		for (int i = 0; i < 3; i++) first[i] = word(i == 0 ? M::SPOT_PARAM : i == 1 ? M::SPEED_PARAM : M::TURN_PARAM, W_SPOT + i, X0, FIRST_Y, X1 - X0, FIRST_H);
		first[0]->ids.push_back(M::TIGHT_PARAM);
		word(M::CRUNCH_PARAM, W_CRUNCH, X0, CRUNCH_Y, X1 - X0, CRUNCH_H);
		word(M::RATE_PARAM, W_BIT, BIT_AT[0], ROW3_Y, BIT_AT[1], ROW3_H)->ids.push_back(M::BIT_PARAM);
		word(M::ORDER_PARAM, W_ORDER, ORDER_AT[0], ROW4_Y, ORDER_AT[1], ROW4_H);
		word(M::MIX_PARAM, W_MIX, MIX_AT[0], ROW4_Y, MIX_AT[1], ROW4_H);

		FuzzTwice* two = createParam<FuzzTwice>(mm2px(Vec(TWICE_AT[0] - 0.8f, ROW3_Y - 1.f)), module, M::TWICE_PARAM);
		two->box.size = mm2px(Vec(TWICE_AT[1] + 1.6f, ROW3_H + 5.f));
		two->word = Rect(mm2px(Vec(0.8f, 1.f)), mm2px(Vec(TWICE_AT[1], ROW3_H)));
		two->addPicture();
		addParam(two);

		tight = createParam<FuzzTight>(mm2px(Vec(X0 + 11 * CHAR, FIRST_Y + FIRST_H + 0.8f)), module, M::TIGHT_PARAM);
		tight->box.size = mm2px(Vec(14 * CHAR, 2.8f));
		tight->ids = {M::TIGHT_PARAM};
		tight->addPicture();
		addParam(tight);
		FuzzBitValue* rate = createParam<FuzzBitValue>(mm2px(Vec(BIT_AT[0], ROW3_Y + ROW3_H + 0.8f)), module, M::BIT_PARAM);
		rate->box.size = mm2px(Vec(9 * CHAR, 2.8f));
		rate->addPicture();
		addParam(rate);

		for (int i = 0; i < 4; i++) addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[i], CV_Y)), module, M::SPOT_INPUT + i));
		for (int i = 0; i < 2; i++) {
			addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[i], IO_Y)), module, M::IN_L_INPUT + i));
			addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(COL_X[i + 2], IO_Y)), module, M::OUT_L_OUTPUT + i));
		}
		showMode();
	}

	FuzzWord* word(int id, int which, float x, float y, float w, float h) {
		const float side = 0.9f, over = 2.4f, under = 0.8f;
		FuzzWord* f = createParam<FuzzWord>(mm2px(Vec(x - side, y - over)), module, id);
		f->box.size = mm2px(Vec(w + 2 * side, h + over + under));
		f->r = Rect(mm2px(Vec(side, over)), mm2px(Vec(w, h)));
		f->word = which;
		f->big = y < ROW3_Y;
		f->ids = {id};
		f->addPicture();
		addParam(f);
		return f;
	}
	template <size_t K>
	void names(int id, float base, std::vector<const char*> list, const float (&at)[K][2]) {
		const float side = 0.9f;
		FuzzNames* n = createParam<FuzzNames>(mm2px(Vec(at[0][0] - side, base - 2.7f)), module, id);
		n->box.size = mm2px(Vec(at[K - 1][0] + at[K - 1][1] - at[0][0] + 2 * side, 3.2f));
		n->values = K;
		n->base = base;
		for (size_t i = 0; i < K; i++) {
			n->names[i] = list[i];
			n->xs[i] = at[i][0];
			n->edges[i] = mm2px(at[i][0] - at[0][0]);
		}
		n->addPicture();
		addParam(n);
	}

	// The first word is the mode's.
	void showMode() {
		int mode = look(getModule<WeirdFuzz>(), false).mode;
		for (int i = 0; i < 3; i++) first[i]->setVisible(i == mode);
		tight->setVisible(mode == 0);
	}
	void step() override {
		showMode();
		ModuleWidget::step();
	}
};

Model* modelWeirdFuzz = createModel<WeirdFuzz, WeirdFuzzWidget>("WEIRD-FUZZ");
