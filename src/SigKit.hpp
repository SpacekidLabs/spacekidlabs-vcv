#pragma once
// The signature effects kit, the code side of scripts/sigkit.py: one effect per 10HP module, the
// effect's colour as the face, black ink (NAPKIN "SIGNATURE FX RACK · mockups", 2026-12-17:
// Colour face + 10HP + the real lockup in black). Positions are sig::fx10, the same numbers as
// sigkit.py. Text: Archivo Expanded Bold (titles, labels) as in the plugins' own windows.
#include "plugin.hpp"
#include "Kit.hpp"

namespace sig {

static const NVGcolor INK = nvgRGB(0x16, 0x17, 0x19);
static const NVGcolor CREAM = nvgRGB(0xee, 0xe9, 0xdc);

struct Colour {
	NVGcolor face, deep, soft;
};
inline NVGcolor hex(unsigned v) { return nvgRGB((v >> 16) & 255, (v >> 8) & 255, v & 255); }
inline Colour colour(unsigned face, unsigned deep, unsigned soft) { return {hex(face), hex(deep), hex(soft)}; }

static const char* FONT_WIDE = "res/fonts/archivo-expanded-bold.ttf";
inline std::shared_ptr<window::Font> wide() { return APP->window->loadFont(asset::plugin(pluginInstance, FONT_WIDE)); }

// Text on its baseline (the mockup's SVG text), size and spacing in mm.
inline void text(NVGcontext* vg, std::shared_ptr<window::Font> f, float x, float y, float size, const char* s, NVGcolor c,
	int align = NVG_ALIGN_CENTER, float spacing = 0.12f) {
	nvgFontFaceId(vg, f->handle);
	nvgFontSize(vg, mm2px(size));
	nvgTextLetterSpacing(vg, mm2px(spacing));
	nvgFillColor(vg, c);
	nvgTextAlign(vg, align | NVG_ALIGN_BASELINE);
	nvgText(vg, mm2px(x), mm2px(y), s, nullptr);
}

// A size that fits `s` in `widthMm` (Archivo Expanded is about 0.86 em per capital), up to `max`.
inline float fit(const char* s, float widthMm, float max, float em = 0.86f) {
	return std::min(max, widthMm / (std::max<size_t>(1, strlen(s)) * em));
}

inline void chamPath(NVGcontext* vg, float x, float y, float w, float h, float c) {
	nvgMoveTo(vg, x + c, y);
	nvgLineTo(vg, x + w, y);
	nvgLineTo(vg, x + w, y + h - c);
	nvgLineTo(vg, x + w - c, y + h);
	nvgLineTo(vg, x, y + h);
	nvgLineTo(vg, x, y + c);
	nvgClosePath(vg);
}

namespace fx10 {
static const float W = 50.8f;
static const float TITLE_Y = 11.5f, SUB_Y = 17.1f;
static const float SCREEN_X = 4.f, SCREEN_Y = 20.5f, SCREEN_W = 42.8f, SCREEN_H = 22.5f;
static const float SEG_X = 4.f, SEG_Y = 45.5f, SEG_W = 42.8f, SEG_H = 4.6f;
static const float BIG_Y = 61.f, BIG_D = 12.4f;
static const float BIG_X[2] = {W * 0.29f, W * 0.71f};
static const float SMALL_Y = 79.5f, SMALL_D = 6.2f;
static const float COL_X[4] = {W * 0.14f, W * 0.38f, W * 0.62f, W * 0.86f};
static const float CV_Y = 97.f, IO_Y = 111.f;
} // namespace fx10

// Title (with a full stop, as in the plugins), the what-it-is line, every knob and jack label.
struct Labels : Widget {
	std::string title, what;
	Colour col;
	std::string big[2], small[4], cv[4];

	void draw(const DrawArgs& args) override {
		auto f = wide();
		if (!f) return;
		NVGcontext* vg = args.vg;
		using namespace fx10;
		std::string t = title + ".";
		text(vg, f, W / 2, TITLE_Y, fit(t.c_str(), W - 9.f, 4.6f), t.c_str(), INK, NVG_ALIGN_CENTER, -0.05f);
		text(vg, f, W / 2, SUB_Y, fit(what.c_str(), W - 6.f, 1.55f, 0.78f), what.c_str(), col.soft);
		for (int i = 0; i < 2; i++) text(vg, f, BIG_X[i], BIG_Y + BIG_D / 2 + 3.3f, 2.1f, big[i].c_str(), INK, NVG_ALIGN_CENTER, 0.14f);
		for (int i = 0; i < 4; i++) text(vg, f, COL_X[i], SMALL_Y + SMALL_D / 2 + 2.8f, 1.6f, small[i].c_str(), INK, NVG_ALIGN_CENTER, 0.14f);
		for (int i = 0; i < 4; i++) text(vg, f, COL_X[i], CV_Y - 4.15f, 1.55f, cv[i].c_str(), col.soft, NVG_ALIGN_CENTER, 0.08f);
		const char* io[4] = {"IN L", "IN R", "OUT L", "OUT R"};
		for (int i = 0; i < 4; i++) text(vg, f, COL_X[i], IO_Y - 4.15f, 1.55f, io[i], i < 2 ? col.soft : col.face, NVG_ALIGN_CENTER, 0.08f);
	}
};

// The knob: black disc, cream line. Its arc (track + how far it is turned) is a KnobArc below it.
struct Knob : kit::Knob {
	Knob(const char* tag) : kit::Knob(std::string("res/kit/knob-sig-") + tag + "-bg.svg", std::string("res/kit/knob-sig-") + tag + "-fg.svg") {
		shadow->opacity = 0.3f;
	}
};
struct BigKnob : Knob {
	BigKnob() : Knob("124") {}
};
struct SmallKnob : Knob {
	SmallKnob() : Knob("62") {}
};

// The arc round a knob: a thin track in the soft colour, and the turned part in ink. Bipolar
// knobs fill from the top.
struct KnobArc : Widget {
	ParamQuantity* pq = nullptr;
	float rMm = 7.4f;
	bool bipolar = false;
	NVGcolor soft;

	void draw(const DrawArgs& args) override {
		NVGcontext* vg = args.vg;
		float cx = box.size.x / 2, cy = box.size.y / 2, r = mm2px(rMm);
		float a0 = -0.75f * M_PI, a1 = 0.75f * M_PI; // -135..135 degrees from the top
		auto arc = [&](float from, float to, NVGcolor c, float w) {
			if (to - from < 1e-4f) return;
			nvgBeginPath(vg);
			nvgArc(vg, cx, cy, r, from - M_PI / 2, to - M_PI / 2, NVG_CW);
			nvgStrokeColor(vg, c);
			nvgStrokeWidth(vg, mm2px(w));
			nvgStroke(vg);
		};
		arc(a0, a1, soft, 0.6f);
		float v = pq ? pq->getScaledValue() : 0.5f;
		float a = a0 + (a1 - a0) * v;
		if (bipolar) arc(std::min(0.f, a), std::max(0.f, a), INK, 0.8f);
		else arc(a0, a, INK, 0.8f);
	}
};

// The mode buttons: a row of chamfered boxes, the picked one filled black. Click one to pick it.
struct Segments : ParamWidget {
	std::vector<std::string> names;
	Colour col;
	int defaultIndex = 0; // shown in the module browser (no module)

	int count() const { return std::max<int>(1, names.size()); }
	int picked() {
		ParamQuantity* pq = getParamQuantity();
		return pq ? clamp((int) std::round(pq->getValue()), 0, count() - 1) : defaultIndex;
	}
	void draw(const DrawArgs& args) override {
		auto f = wide();
		if (!f) return;
		NVGcontext* vg = args.vg;
		float g = 0.7f, wmm = box.size.x / mm2px(1.f), hmm = box.size.y / mm2px(1.f);
		float bw = (wmm - g * (count() - 1)) / count();
		int sel = picked();
		for (int i = 0; i < count(); i++) {
			float x = i * (bw + g);
			bool on = i == sel;
			nvgBeginPath(vg);
			chamPath(vg, mm2px(x), 0, mm2px(bw), box.size.y, mm2px(0.9f));
			if (on) {
				nvgFillColor(vg, INK);
				nvgFill(vg);
			}
			nvgStrokeColor(vg, on ? INK : col.soft);
			nvgStrokeWidth(vg, mm2px(0.3f));
			nvgStroke(vg);
			const char* s = names[i].c_str();
			float sz = std::min(1.7f, bw / (strlen(s) * 0.78f));
			text(vg, f, x + bw / 2, hmm / 2 + sz * 0.36f, sz, s, on ? col.face : col.soft, NVG_ALIGN_CENTER, 0.05f);
		}
	}
	void onButton(const ButtonEvent& e) override {
		if (e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
			ParamQuantity* pq = getParamQuantity();
			if (pq) {
				int i = clamp((int) (e.pos.x / box.size.x * count()), 0, count() - 1);
				float old = pq->getValue();
				pq->setValue(i);
				history::ParamChange* h = new history::ParamChange;
				h->name = "change " + pq->getLabel();
				h->moduleId = module->id;
				h->paramId = paramId;
				h->oldValue = old;
				h->newValue = i;
				APP->history->push(h);
			}
			e.consume(this);
		}
		ParamWidget::onButton(e);
	}
};

// Adds a module's standard parts: screws, labels, knobs with their arcs, jacks. The params and
// inputs/outputs must be laid out as: big 0..1, small 0..3 (consecutive ids from bigId / smallId),
// cv 0..3 from cvId, then IN L, IN R from inId and OUT L, OUT R from outId.
inline void addFx10(ModuleWidget* mw, Module* m, Labels* labels, int bigId, int smallId, int cvId, int inId, int outId,
	std::initializer_list<int> bipolar = {}) {
	using namespace fx10;
	mw->addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
	mw->addChild(createWidget<ScrewSilver>(Vec(mw->box.size.x - 2 * RACK_GRID_WIDTH, 0)));
	mw->addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
	mw->addChild(createWidget<ScrewSilver>(Vec(mw->box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
	labels->box.size = mw->box.size;
	mw->addChild(labels);
	auto isBi = [&](int id) {
		for (int b : bipolar)
			if (b == id) return true;
		return false;
	};
	auto arc = [&](float x, float y, float r, int id) {
		KnobArc* a = new KnobArc;
		a->box.size = mm2px(Vec(2 * r + 2, 2 * r + 2));
		a->box.pos = mm2px(Vec(x, y)).minus(a->box.size.div(2));
		a->rMm = r;
		a->soft = labels->col.soft;
		a->pq = m ? m->paramQuantities[id] : nullptr;
		a->bipolar = isBi(id);
		mw->addChild(a);
	};
	for (int i = 0; i < 2; i++) {
		arc(BIG_X[i], BIG_Y, BIG_D / 2 + 1.2f, bigId + i);
		mw->addParam(createParamCentered<BigKnob>(mm2px(Vec(BIG_X[i], BIG_Y)), m, bigId + i));
	}
	for (int i = 0; i < 4; i++) {
		arc(COL_X[i], SMALL_Y, SMALL_D / 2 + 1.2f, smallId + i);
		mw->addParam(createParamCentered<SmallKnob>(mm2px(Vec(COL_X[i], SMALL_Y)), m, smallId + i));
	}
	for (int i = 0; i < 4; i++) mw->addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[i], CV_Y)), m, cvId + i));
	for (int i = 0; i < 2; i++) mw->addInput(createInputCentered<kit::Jack>(mm2px(Vec(COL_X[i], IO_Y)), m, inId + i));
	for (int i = 0; i < 2; i++) mw->addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(COL_X[i + 2], IO_Y)), m, outId + i));
}

inline Segments* addSegments(ModuleWidget* mw, Module* m, int id, std::vector<std::string> names, Colour col, int defaultIndex = 0) {
	using namespace fx10;
	Segments* s = createParam<Segments>(mm2px(Vec(SEG_X, SEG_Y)), m, id);
	s->box.size = mm2px(Vec(SEG_W, SEG_H));
	s->names = names;
	s->col = col;
	s->defaultIndex = defaultIndex;
	mw->addParam(s);
	return s;
}

} // namespace sig
