// RASTER and RASTER X4 for VCV Rack: image effects on a live spectrogram. The input becomes a picture (one column
// per hop, one row per FFT bin), effects edit it, and RTPGHI guesses a phase to make it sound again.
// RASTER (12HP) has one effect, RASTER X4 (34HP) the plugin's four, one after the other, with Mix all and Output.
// Stereo: each side its own picture; IN R unpatched = mono. CLOCK sets the tempo for Mask, Feedback and Datamosh
// (unpatched: the menu's tempo).
// The pictures, handles and bars are the plugin's.
// Sound: src/Raster.hpp, the RASTER plugin's engine (tests/README.md).
#include "plugin.hpp"
#include "Kit.hpp"
#include "Raster.hpp"
#include "RasterDemo.hpp"
#include "RasterHandles.hpp"
#include <atomic>
#include <functional>
#include <memory>

namespace {

using namespace raster;

const float VOLTS = 5.f;  // ±5 V = the plugin's full scale
const float PULSE_BEATS[4] = {0.25f, 0.5f, 1.f, 1.f / 24.f};
const std::vector<std::string> PULSE_NAMES = {"1/16 note", "1/8 note", "1/4 note", "24 PPQN"};
const int MOST = 4;           // slots
const int CELL_COLS = 5;      // columns of sound in one cell of the screen
const int CELL_ROWS = 88;     // the most cells up the screen

// Where things are among the module's params and jacks; a slot's own come in a row, slot 1's first. −1: not there.
struct Ids {
	int effect, a, b, mix, on, stamp, mosh, quality, output, tempo, pulse, mixAll;
	int effectIn, aIn, bIn, mixIn, moshIn, clockIn, inL, inR, mixAllIn, outputIn;
};

// What the screen shows: the left side's picture before the first slot and after each, in cells.
struct View {
	static const int KEPT = 80;  // more than any screen is wide, so nothing shown is being written
	uint8_t cells[MOST + 1][KEPT][CELL_ROWS] = {};
	std::atomic<uint32_t> count{0};  // cells written so far
	uint8_t now[MOST + 1][CELL_ROWS] = {};
	int columns = 0;
	int rows = CELL_ROWS;
	uint16_t lo[CELL_ROWS], hi[CELL_ROWS];

	// Rows of equal height from 20 Hz to 20 kHz, each the brightest of the plugin's 220 rows it covers.
	void configure(const Geo& g) {
		const float top = std::log2(20000.f / F_LOW);
		auto bin = [&](int r) { return clamp((int) std::round(g.bin_of_oct(top * r / 220.f)), 0, g.bins - 1); };
		for (int j = 0; j < rows; j++) {
			int r0 = j * 220 / rows, r1 = std::max((j + 1) * 220 / rows, r0 + 1);
			lo[j] = (uint16_t) bin(220 - r1);
			hi[j] = (uint16_t) std::max(bin(220 - r0), (int) lo[j]);
		}
	}
	void add(int stage, const float* col) {
		for (int j = 0; j < rows; j++) {
			float v = 0.f;
			for (int k = lo[j]; k <= hi[j]; k++) v = std::max(v, col[k]);
			now[stage][j] = std::max(now[stage][j], (uint8_t) (clamp01(v) * 255.f));
		}
	}
	void next(int stages) {
		if (++columns < CELL_COLS) return;
		columns = 0;
		uint32_t n = count.load(std::memory_order_relaxed);
		for (int s = 0; s < stages; s++) std::memcpy(cells[s][n % KEPT], now[s], sizeof now[s]);
		std::memset(now, 0, sizeof now);
		count.store(n + 1, std::memory_order_release);
	}
};

// Mix all and Output glide for 30 ms, as in the plugin.
struct Glide {
	float at = 0.f, to = 0.f, step = 0.f;
	int left = -1;
	float next(float target, float sr) {
		if (left < 0) at = to = target, left = 0;
		if (target != to) {
			to = target;
			left = std::max((int) (0.03f * sr), 1);
			step = (to - at) / left;
		}
		if (left > 0) at = --left ? at + step : to;
		return at;
	}
};

struct RasterModule;

// Knob A / B: named and shown in the current effect's own units, and typed in them too.
struct SlotQuantity : ParamQuantity {
	int slot = 0, which = 0;
	RasterModule* raster() const;
	int fx() const;
	std::string getLabel() override {
		int f = fx();
		std::string s = f == OFF ? (which == 0 ? "A" : "B") : string::f("%s: %s", FX_NAMES[f], which == 0 ? FX_A[f] : FX_B[f]);
		return name + s;
	}
	std::string getDisplayValueString() override { return raster::format(fx(), which, getValue()); }
	std::string getUnit() override { return ""; }
	// The value that reads most like what was typed: "7 st", "-7", "lows 20", "1/8", "2 kHz".
	void setDisplayValueString(std::string s) override {
		s = string::lowercase(string::trim(s));
		auto number = [](const std::string& t, float& v) {
			size_t i = t.find_first_of("0123456789");
			if (i == std::string::npos) return false;
			v = std::strtof(t.c_str() + i, nullptr);
			if (i > 0 && t[i - 1] == '-') v = -v;
			if (t.find("khz") != std::string::npos) v *= 1000.f;
			return true;
		};
		auto word = [](const std::string& t) { return t.empty() || !std::isalpha((unsigned char) t[0]) ? std::string() : t.substr(0, t.find(' ')); };
		float want = 0.f, now = getValue(), best = now, least = 1e30f;
		const bool typed = number(s, want);
		for (int i = 0; i <= 2000; i++) {
			float v = i / 2000.f, has = 0.f, miss = 0.f;
			std::string t = string::lowercase(raster::format(fx(), which, v));
			if (t != s) {
				if (!typed && !s.empty() && t.compare(0, s.size(), s) == 0) miss = 1.f / 1024.f;  // "time", "both"
				else if (!typed || t.find('/') != std::string::npos || !number(t, has) || (!word(s).empty() && word(s) != word(t))) continue;
				else miss = std::fabs(has - want) + 1.f / 1024.f;
			}
			miss += std::fabs(v - now) / 4096.f;
			if (miss < least) least = miss, best = v;
		}
		setValue(best);
	}
};

struct RasterModule : Module {
	const Ids ids;
	const int slots;
	View view;
	std::atomic<float> limited{1.f};  // the limiter's lowest gain since the panel last looked
	float sampleRate = 0.f;
	int m = 0;
	float colsPerBeat = 93.75f;

	RasterModule(const Ids& i, int s) : ids(i), slots(s) {}
	virtual int latency(int m, float sr) const = 0;

	float cv(int id) {
		if (id < 0) return 0.f;
		float v = inputs[id].getVoltage();
		return std::isfinite(v) ? clamp(v, -100.f, 100.f) : 0.f;
	}
	// A slot's knobs as they stand, or with their CV.
	SlotSettings settings(int i, bool heard) {
		auto knob = [&](int id, int in) { return clamp01(params[id + i].getValue() + (heard ? cv(in + i) * 0.1f : 0.f)); };
		SlotSettings s;
		s.fx = clamp((int) std::round(params[ids.effect + i].getValue() + (heard ? cv(ids.effectIn + i) * 1.6f : 0.f)), 0, FX_COUNT - 1);
		s.on = ids.on < 0 || params[ids.on + i].getValue() > 0.5f;
		s.a = knob(ids.a, ids.aIn);
		s.b = knob(ids.b, ids.bIn);
		s.amount = knob(ids.mix, ids.mixIn);
		return s;
	}
	float mixAll(bool heard) { return ids.mixAll < 0 ? 1.f : clamp01(params[ids.mixAll].getValue() + (heard ? cv(ids.mixAllIn) * 0.1f : 0.f)); }
	float output(bool heard) { return clamp(params[ids.output].getValue() + (heard ? cv(ids.outputIn) * 4.8f : 0.f), -24.f, 24.f); }

	void configSlot(int i, const std::string& name) {
		configSwitch(ids.effect + i, 0.f, FX_COUNT - 1, i == 0 ? SHEAR : OFF, name + "Effect", std::vector<std::string>(FX_NAMES, FX_NAMES + FX_COUNT));
		for (int k = 0; k < 2; k++) {
			SlotQuantity* q = configParam<SlotQuantity>((k == 0 ? ids.a : ids.b) + i, 0.f, 1.f, 0.5f, name);
			q->slot = i;
			q->which = k;
		}
		configParam(ids.mix + i, 0.f, 1.f, 1.f, name + "Mix (of the edited picture)", " %", 0.f, 100.f);
		configSwitch(ids.stamp + i, 0.f, PATTERNS - 1, i % 4, name + "Mask stamp", std::vector<std::string>(PATTERN_NAMES, PATTERN_NAMES + PATTERNS));
		paramQuantities[ids.stamp + i]->randomizeEnabled = false;
		configInput(ids.effectIn + i, name + "Effect CV (0-10 V sweeps all 16)");
		configInput(ids.aIn + i, name + "first knob CV (10 V = the whole range)");
		configInput(ids.bIn + i, name + "second knob CV (10 V = the whole range)");
		configInput(ids.mixIn + i, name + "Mix CV (10 V = the whole range)");
	}
	void configRest() {
		configButton(ids.mosh, "Mosh now (Datamosh starts a new key)");
		configSwitch(ids.quality, 0.f, 1.f, 1.f, "Picture", {"Fast (1024 points: half the delay, coarser lows)", "Sharp (2048 points: finer pitch, more delay)"});
		configParam(ids.output, -24.f, 24.f, 0.f, "Output", " dB");
		configParam(ids.tempo, 40.f, 300.f, 120.f, "Tempo when CLOCK is not patched", " BPM");
		configSwitch(ids.pulse, 0.f, 3.f, 0.f, "One CLOCK pulse is", PULSE_NAMES);
		for (int id : {ids.quality, ids.output, ids.tempo, ids.pulse}) paramQuantities[id]->randomizeEnabled = false;
		configInput(ids.moshIn, "Mosh trigger (Datamosh starts a new key)");
		configInput(ids.clockIn, "Clock (tempo for Mask, Feedback and Datamosh; the menu says what a pulse is)");
		configInput(ids.inL, "Left / mono");
		configInput(ids.inR, "Right (unpatched: mono, both outs the same)");
		configOutput(0, "Left");
		configOutput(1, "Right");
		configBypass(ids.inL, 0);
		configBypass(ids.inR, 1);
		open();
	}
	// It opens on a slant that can be heard, not on one of nothing.
	void open() { params[ids.a].setValue(0.72f); }
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		open();
		m = 0;  // the sound starts afresh too
	}
};
RasterModule* SlotQuantity::raster() const { return static_cast<RasterModule*>(module); }
int SlotQuantity::fx() const { return raster()->settings(slot, true).fx; }

template <int S>
struct RasterSlots : RasterModule {
	std::unique_ptr<raster::Engine<S>> eng[2];
	Limiter limiter;
	HopInput<S> in;
	uint8_t stamps[S][CELLS];
	int made[S];
	std::vector<float> dry[2];
	int dryAt = 0;
	Glide mixGlide, outGlide;
	float gainDb = 0.f, gain = 1.f;
	bool stereo = false;
	dsp::SchmittTrigger moshTrig, clockTrig;
	dsp::BooleanTrigger moshButton;
	// the beat: pulses counted on CLOCK, or the menu's tempo
	double beat = 0.0, pulses = 0.0;
	double sinceClock = 0.0;
	double period = 0.0;

	explicit RasterSlots(const Ids& i) : RasterModule(i, S) {
		for (int k = 0; k < 2; k++) {
			eng[k].reset(new raster::Engine<S>(0x2545F491u ^ (uint32_t) (k * 7919)));
			dry[k].assign(latency_for<S>(MAX_M), 0.f);
		}
		for (int k = 0; k < S; k++) {
			made[k] = -1;
			in.stamps[k] = stamps[k];
		}
	}
	int latency(int m, float sr) const override { return latency_for<S>(m) + Limiter::latency(sr); }

	void setup(float sr, int size) {
		sampleRate = sr;
		m = size;
		for (int k = 0; k < 2; k++) {
			eng[k]->configure(m, sr);
			std::fill(dry[k].begin(), dry[k].end(), 0.f);
		}
		dryAt = 0;
		limiter.init(sr);
		view.configure(eng[0]->geo);
	}

	float side(int id) {
		float v = inputs[id].getVoltageSum() / VOLTS;
		return std::isfinite(v) ? clamp(v, -20.f, 20.f) : 0.f;
	}

	void process(const ProcessArgs& args) override {
		const int size = params[ids.quality].getValue() > 0.5f ? 2048 : 1024;
		if (args.sampleRate != sampleRate || size != m) setup(args.sampleRate, size);

		double beatsPerSample;
		sinceClock++;
		if (inputs[ids.clockIn].isConnected()) {
			const double pb = PULSE_BEATS[clamp((int) params[ids.pulse].getValue(), 0, 3)];
			if (clockTrig.process(inputs[ids.clockIn].getVoltage(), 0.1f, 1.f)) {
				if (sinceClock < sampleRate * 4.0) period = sinceClock;
				sinceClock = 0.0;
				pulses++;
			}
			if (period <= 0.0) period = sampleRate * 0.125;
			beatsPerSample = pb / period;
			beat = (pulses + std::min(sinceClock / period, 1.0)) * pb;
		}
		else {
			beatsPerSample = params[ids.tempo].getValue() / 60.0 / sampleRate;
			beat += beatsPerSample;
			pulses = 0.0;
		}
		bool press = moshButton.process(params[ids.mosh].getValue() > 0.f);
		if (moshTrig.process(inputs[ids.moshIn].getVoltage(), 0.1f, 1.f) || press) in.mosh++;

		const float x[2] = {side(ids.inL), side(ids.inR)};
		const bool two = inputs[ids.inR].isConnected();
		if (two && !stereo) {
			// The right side has slept: it starts from silence, its columns with the left one's.
			eng[1]->reset();
			eng[1]->since_hop = eng[0]->since_hop;
			std::fill(dry[1].begin(), dry[1].end(), 0.f);
		}
		stereo = two;

		const bool hop = eng[0]->due();
		if (hop) {
			// Knobs, CV and stamps count once a column.
			for (int i = 0; i < S; i++) {
				in.slots[i] = settings(i, true);
				int p = clamp((int) params[ids.stamp + i].getValue(), 0, PATTERNS - 1);
				if (p != made[i]) make_pattern((Pattern) (made[i] = p), stamps[i], 0x12345678u + i);
			}
			in.beats_per_sample = std::max(beatsPerSample, 1e-9);
			colsPerBeat = (float) (1.0 / (in.beats_per_sample * hop_for(m)));
		}

		const float mix = ids.mixAll < 0 ? 1.f : mixGlide.next(mixAll(true), sampleRate);
		const float db = outGlide.next(output(true), sampleRate);
		if (db != gainDb) gain = std::pow(10.f, (gainDb = db) / 20.f);
		float y[2];
		for (int k = 0; k < (two ? 2 : 1); k++) {
			float wet = eng[k]->process(x[k], in, beat);
			if (ids.mixAll >= 0) {
				float d = dry[k][dryAt];
				dry[k][dryAt] = x[k];
				wet = d + (wet - d) * mix;
			}
			y[k] = wet * gain;
		}
		if (!two) y[1] = y[0];
		if (++dryAt >= latency_for<S>(m)) dryAt = 0;
		limiter.tick(y[0], y[1]);
		outputs[0].setVoltage(y[0] * VOLTS);
		outputs[1].setVoltage(y[1] * VOLTS);

		if (hop) {
			for (int s = 0; s <= S; s++) view.add(s, eng[0]->last_column(s));
			view.next(S + 1);
			if (limiter.reduction < limited.load(std::memory_order_relaxed)) limited.store(limiter.reduction, std::memory_order_relaxed);
			limiter.reduction = 1.f;
		}
	}
};

struct Raster : RasterSlots<1> {
	// (the order patches were saved with: only add at the end)
	enum ParamId { EFFECT_PARAM, A_PARAM, B_PARAM, MIX_PARAM, MOSH_PARAM, QUALITY_PARAM, STAMP_PARAM, OUTPUT_PARAM, TEMPO_PARAM, PULSE_PARAM, PARAMS_LEN };
	enum InputId { EFFECT_INPUT, A_INPUT, B_INPUT, MIX_INPUT, MOSH_INPUT, CLOCK_INPUT, IN_L_INPUT, IN_R_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	static Ids where() {
		return Ids{EFFECT_PARAM, A_PARAM, B_PARAM, MIX_PARAM, -1, STAMP_PARAM, MOSH_PARAM, QUALITY_PARAM, OUTPUT_PARAM, TEMPO_PARAM, PULSE_PARAM, -1,
			EFFECT_INPUT, A_INPUT, B_INPUT, MIX_INPUT, MOSH_INPUT, CLOCK_INPUT, IN_L_INPUT, IN_R_INPUT, -1, -1};
	}
	Raster() : RasterSlots<1>(where()) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		view.rows = 82;
		configSlot(0, "");
		configRest();
	}
};

struct RasterX4 : RasterSlots<4> {
	enum ParamId {
		ENUMS(EFFECT_PARAM, 4), ENUMS(ON_PARAM, 4), ENUMS(A_PARAM, 4), ENUMS(B_PARAM, 4), ENUMS(MIX_PARAM, 4), ENUMS(STAMP_PARAM, 4),
		MOSH_PARAM, QUALITY_PARAM, MIX_ALL_PARAM, OUTPUT_PARAM, TEMPO_PARAM, PULSE_PARAM, PARAMS_LEN
	};
	enum InputId {
		ENUMS(EFFECT_INPUT, 4), ENUMS(A_INPUT, 4), ENUMS(B_INPUT, 4), ENUMS(MIX_INPUT, 4),
		CLOCK_INPUT, MOSH_INPUT, IN_L_INPUT, IN_R_INPUT, MIX_ALL_INPUT, OUTPUT_INPUT, INPUTS_LEN
	};
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	static Ids where() {
		return Ids{EFFECT_PARAM, A_PARAM, B_PARAM, MIX_PARAM, ON_PARAM, STAMP_PARAM, MOSH_PARAM, QUALITY_PARAM, OUTPUT_PARAM, TEMPO_PARAM, PULSE_PARAM, MIX_ALL_PARAM,
			EFFECT_INPUT, A_INPUT, B_INPUT, MIX_INPUT, MOSH_INPUT, CLOCK_INPUT, IN_L_INPUT, IN_R_INPUT, MIX_ALL_INPUT, OUTPUT_INPUT};
	}
	RasterX4() : RasterSlots<4>(where()) {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		for (int i = 0; i < 4; i++) {
			std::string name = string::f("Slot %d ", i + 1);
			configSlot(i, name);
			configSwitch(ON_PARAM + i, 0.f, 1.f, 1.f, string::f("Slot %d", i + 1), {"Off", "On"});
			paramQuantities[ON_PARAM + i]->randomizeEnabled = false;
		}
		configParam(MIX_ALL_PARAM, 0.f, 1.f, 1.f, "Mix all (the sound as it came in, to all the edits)", " %", 0.f, 100.f);
		paramQuantities[MIX_ALL_PARAM]->randomizeEnabled = false;
		configInput(MIX_ALL_INPUT, "Mix all CV (10 V = the whole range)");
		configInput(OUTPUT_INPUT, "Output CV (1 V = 4.8 dB)");
		configRest();
	}
};

// ---------------------------------------------------------------- the panels

const NVGcolor PAPER = nvgRGB(0xf2, 0xef, 0xe6), INK = nvgRGB(0x17, 0x16, 0x1b), PINK = nvgRGB(0xff, 0x3b, 0x6b), GONE = nvgRGB(0xcd, 0xc9, 0xc0),
	PALE = nvgRGB(0x96, 0x93, 0x8e), HOVER = nvgRGB(0xdf, 0xdb, 0xd0);

const uint8_t BAYER[64] = {0, 32, 8, 40, 2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4, 36, 14, 46, 6, 38, 60, 28, 52, 20, 62, 30, 54,
	22, 3, 35, 11, 43, 1, 33, 9, 41, 51, 19, 59, 27, 49, 17, 57, 25, 15, 47, 7, 39, 13, 45, 5, 37, 63, 31, 55, 23, 61, 29, 53, 21};
float threshold(int x, int y) { return (BAYER[(y & 7) * 8 + (x & 7)] + 0.5f) / 64.f; }

// Positions (mm): scripts/make_raster_svgs.py. The name, logo and jacks sit where the neighbouring modules' do.
const float TOP = 17.5f, CV_Y = 102.4f, IO_Y = 114.9f;
struct Look {
	float w, picture, bottom;  // how wide the panel and each picture are, where the pictures end
	int stages, across, rows;  // pictures, and the cells in each
	const uint8_t* demo;
};
const Look LOOK_1 = {60.96f, 30.48f, 58.5f, 2, 61, 82, DEMO}, LOOK_4 = {172.72f, 29.f, 61.5f, 5, 58, 88, DEMO_X4};

SlotSettings with(int fx, float a, float b, float mix) {
	SlotSettings s;
	s.fx = fx;
	s.a = a;
	s.b = b;
	s.amount = mix;
	return s;
}
// A slot's settings; in the module browser, those its picture was made with.
SlotSettings look(RasterModule* m, const Look& l, int i, bool heard) {
	if (m) return m->settings(i, heard);
	if (l.stages == 2) return with(SHEAR, 0.72f, 0.5f, 1.f);
	return i == 0 ? with(MIRROR, 0.5f, 0.35f, 0.8f) : i == 1 ? with(PIXELSORT, 0.36f, 0.6f, 1.f) : i == 2 ? with(SHEAR, 0.68f, 0.5f, 1.f) : with(MASK, 0.3f, 0.f, 1.f);
}
bool works(const SlotSettings& s) { return s.fx != OFF && s.on; }

float mm(float px) { return px / mm2px(1.f); }
void boxAt(NVGcontext* vg, float x, float y, float w, float h, NVGcolor c) {
	nvgBeginPath(vg);
	nvgRect(vg, mm2px(x), mm2px(y), mm2px(w), mm2px(h));
	nvgFillColor(vg, c);
	nvgFill(vg);
}
void frameAt(NVGcontext* vg, float x, float y, float w, float h, float thick, NVGcolor c) {
	nvgBeginPath(vg);
	nvgRect(vg, mm2px(x + thick / 2), mm2px(y + thick / 2), mm2px(w - thick), mm2px(h - thick));
	nvgStrokeColor(vg, c);
	nvgStrokeWidth(vg, mm2px(thick));
	nvgStroke(vg);
}
void lineAt(NVGcontext* vg, float x1, float y1, float x2, float y2, float thick = 0.3f, NVGcolor c = INK) {
	nvgBeginPath(vg);
	nvgMoveTo(vg, mm2px(x1), mm2px(y1));
	nvgLineTo(vg, mm2px(x2), mm2px(y2));
	nvgStrokeColor(vg, c);
	nvgStrokeWidth(vg, mm2px(thick));
	nvgStroke(vg);
}
// Space Grotesk, its middle on y, its size the font's em in mm. Minus signs are real ones.
bool grotesk(NVGcontext* vg, float size, float spacing) {
	auto f = APP->window->loadFont(asset::plugin(pluginInstance, kit::FONT_TITLE));
	if (!f) return false;
	nvgFontFaceId(vg, f->handle);
	nvgFontSize(vg, mm2px(size * 1.276f));
	nvgTextLetterSpacing(vg, mm2px(spacing));
	return true;
}
std::string tidy(std::string s) {
	for (size_t i = 0; (i = s.find('-', i)) != std::string::npos; i += 3) s.replace(i, 1, "−");
	return s;
}
void type(NVGcontext* vg, float x, float y, float size, const std::string& s, NVGcolor c = INK, int align = NVG_ALIGN_CENTER, float spacing = 0.f) {
	if (!grotesk(vg, size, spacing)) return;
	nvgFillColor(vg, c);
	nvgTextAlign(vg, align | NVG_ALIGN_BASELINE);
	nvgText(vg, mm2px(x), mm2px(y + size * 0.35f), tidy(s).c_str(), nullptr);
}
float wide(NVGcontext* vg, float size, const std::string& s) {
	if (!grotesk(vg, size, 0.f)) return 0.f;
	nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
	return mm(nvgTextBounds(vg, 0.f, 0.f, tidy(s).c_str(), nullptr, nullptr));
}
// A value on ink, on a picture: a thin paper edge, so that it stands out where the picture is dark.
const float PILL = 2.1f;
void pill(NVGcontext* vg, float x, float y, const std::string& s, float w, NVGcolor c = INK) {
	const float h = PILL * 1.44f;
	boxAt(vg, x - 0.25f, y - h / 2 - 0.25f, w + 0.5f, h + 0.5f, PAPER);
	boxAt(vg, x, y - h / 2, w, h, c);
	type(vg, x + w / 2, y, PILL, s, PAPER);
}
float pillWidth(NVGcontext* vg, const std::string& s) { return wide(vg, PILL, s) + 1.7f; }

// A picture that is kept until something in it changes. While it changes it is drawn straight, which is cheaper
// than keeping it anew every time.
struct Kept : widget::FramebufferWidget {
	struct Paint : Widget {
		std::function<void(NVGcontext*)> paint;
		void draw(const DrawArgs& args) override {
			nvgTranslate(args.vg, -box.pos.x, -box.pos.y);
			paint(args.vg);
		}
	};
	std::function<std::vector<float>()> seen;  // everything the picture depends on
	std::vector<float> was;
	int calm = 0;

	// `owner` is as big as it will be; `paint` draws in its place, up to `over` px outside it.
	static void add(Widget* owner, float over, std::function<std::vector<float>()> seen, std::function<void(NVGcontext*)> paint) {
		Kept* p = new Kept;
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

// The pictures side by side: ink was there before a slot, pink is what it added, grey what it took away. As the
// plugin's window draws them, in one image.
struct Screen : Widget {
	RasterModule* module = nullptr;
	Look l;
	int image = -1;
	std::vector<uint32_t> pixels;
	uint32_t seen = UINT32_MAX;
	int lit = -1;
	float peak = 0.f;

	~Screen() {
		if (image >= 0 && APP->window) nvgDeleteImage(APP->window->vg, image);
	}
	void onContextDestroy(const ContextDestroyEvent& e) override {
		if (image >= 0) nvgDeleteImage(e.vg, image);
		image = -1;
		Widget::onContextDestroy(e);
	}
	static uint32_t rgba(NVGcolor c) {
		uint8_t b[4] = {(uint8_t) std::round(c.r * 255.f), (uint8_t) std::round(c.g * 255.f), (uint8_t) std::round(c.b * 255.f), 255};
		uint32_t v;
		std::memcpy(&v, b, 4);
		return v;
	}
	// Colours every cell of every picture. `inked(stage, x, y)`: is there something?
	template <typename F>
	void colour(int lit, F inked) {
		const uint32_t paper = rgba(PAPER), ink = rgba(INK), pink = rgba(PINK), gone = rgba(GONE), pale = rgba(PALE);
		pixels.resize(l.stages * l.across * l.rows);
		for (int y = 0; y < l.rows; y++)
			for (int x = 0; x < l.across; x++) {
				bool before = false;
				for (int s = 0; s < l.stages; s++) {
					bool now = inked(s, x, y), live = s > 0 && (lit >> (s - 1) & 1);
					uint32_t c = now ? (s == 0 ? ink : !live ? pale : before ? ink : pink) : live && before ? gone : paper;
					pixels[(y * l.stages + s) * l.across + x] = c;
					before = now;
				}
			}
	}
	bool refresh(float seconds) {
		if (!module) {
			if (!pixels.empty()) return false;
			colour(15, [&](int s, int x, int y) {
				int i = (s * l.rows + y) * l.across + x;
				return (l.demo[i / 8] >> (i % 8) & 1) != 0;
			});
			return true;
		}
		const View& v = module->view;
		uint32_t count = v.count.load(std::memory_order_acquire);
		int now = 0;
		for (int i = 0; i + 1 < l.stages; i++) now |= works(module->settings(i, true)) << i;
		if (count == seen && now == lit && !pixels.empty()) return false;
		seen = count;
		lit = now;
		// Auto level, the same for all: about 50 dB below the loudest part shown (falling back slowly) is blank,
		// and never below about −80 dB, so silence stays empty.
		auto at = [&](int s, int x) { return v.cells[s][(count + View::KEPT - l.across + x) % View::KEPT]; };
		int top = 0;
		for (int s = 0; s < l.stages; s++)
			for (int x = 0; x < l.across; x++)
				for (int y = 0; y < l.rows; y++) top = std::max(top, (int) at(s, x)[y]);
		peak = std::max(top / 255.f, peak - 0.27f * std::min(seconds, 0.1f));
		const float lo = std::max(peak - 0.48f, 0.18f), span = std::max(peak - 0.02f - lo, 0.15f);
		// The first brightness that is ink, for each place in the dither. Each cell keeps its place while it
		// scrolls, so nothing flickers.
		int first[64];
		for (int i = 0; i < 64; i++) first[i] = (int) std::floor((lo + span * threshold(i % 8, i / 8)) * 255.f) + 1;
		colour(lit, [&](int s, int x, int y) { return at(s, x)[y] >= first[(y & 7) * 8 + ((count + x) & 7)]; });
		return true;
	}
	void draw(const DrawArgs& args) override {
		bool fresh = refresh(APP->window->getLastFrameDuration());
		const int w = l.stages * l.across;
		if (image < 0) image = nvgCreateImageRGBA(args.vg, w, l.rows, NVG_IMAGE_NEAREST, (const unsigned char*) pixels.data());
		else if (fresh) nvgUpdateImage(args.vg, image, (const unsigned char*) pixels.data());
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0.f, 0.f, box.size.x, box.size.y);
		nvgFillPaint(args.vg, nvgImagePattern(args.vg, 0.f, 0.f, box.size.x, box.size.y, 0.f, image, 1.f));
		nvgFill(args.vg);
	}
};

// ---- what is dragged and clicked

void pushChange(Module* m, history::ComplexAction* all, int id, float old) {
	float now = m->params[id].getValue();
	if (now == old) return;
	history::ParamChange* h = new history::ParamChange;
	h->moduleId = m->id;
	h->paramId = id;
	h->oldValue = old;
	h->newValue = now;
	all->push(h);
}
void changeNow(ParamQuantity* q, float to) {
	float old = q->getValue();
	q->setValue(to);
	history::ComplexAction* all = new history::ComplexAction;
	pushChange(q->module, all, q->paramId, old);
	all->name = "change " + q->getLabel();
	if (all->isEmpty()) delete all;
	else APP->history->push(all);
}

// Dragged by as far as the mouse goes: `move` gets it in mm; Ctrl/Cmd is fine. Scrolls like a knob, double-click
// resets.
struct Drag : app::Knob {
	bool hot = false, dragging = false;
	Vec moved;
	float old = 0.f, at = 0.f;

	Drag() { smooth = false; }  // undo needs the value at once
	RasterModule* raster() const { return static_cast<RasterModule*>(module); }
	virtual void begin() {}
	virtual void move(Vec mm) {}
	// (not Knob's: those hide the mouse and turn)
	void onDragStart(const DragStartEvent& e) override {
		if (e.button != GLFW_MOUSE_BUTTON_LEFT || !module) return;
		dragging = false;
		moved = Vec();
		old = getParamQuantity()->getValue();
	}
	void onDragMove(const DragMoveEvent& e) override {
		if (e.button != GLFW_MOUSE_BUTTON_LEFT || !module) return;
		moved = moved.plus(e.mouseDelta);
		Vec by = e.mouseDelta;
		if (!dragging) {
			if (moved.norm() < 3.f) return;
			dragging = true;
			at = getParamQuantity()->getValue();
			begin();
			by = moved;
		}
		bool fine = (APP->window->getMods() & RACK_MOD_MASK) == RACK_MOD_CTRL;
		move(by.div(getAbsoluteZoom() * mm2px(1.f)).mult(fine ? 0.1f : 1.f));
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (e.button != GLFW_MOUSE_BUTTON_LEFT || !module || !dragging) return;
		dragging = false;
		float now = getParamQuantity()->getValue();
		getParamQuantity()->setValue(old);
		changeNow(getParamQuantity(), now);
	}
	void onDragLeave(const DragLeaveEvent& e) override {}
	void onEnter(const EnterEvent& e) override {
		hot = true;
		app::Knob::onEnter(e);
	}
	void onLeave(const LeaveEvent& e) override {
		hot = false;
		app::Knob::onLeave(e);
	}
};

// A value as a strip of dither, light to dark; the mark is the knob, the strip what is heard (with CV).
struct Bar : Drag {
	Look l;
	int slot = 0, which = 0;  // 0 = A, 1 = B, 2 = Mix; slot −1: Mix all (0) and Output (1), upright
	float size = 2.35f;       // of the text over it
	Rect strip;               // in mm, inside the widget

	bool upright() const { return slot < 0; }
	float value(bool heard) const {
		RasterModule* m = raster();
		if (upright()) return which == 0 ? (m ? m->mixAll(heard) : 1.f) : ((m ? m->output(heard) : 2.2f) + 24.f) / 48.f;
		SlotSettings s = look(m, l, slot, heard);
		return which == 0 ? s.a : which == 1 ? s.b : s.amount;
	}
	void move(Vec mm) override {
		at = clamp01(at + (upright() ? -mm.y / strip.size.y : mm.x / strip.size.x));
		ParamQuantity* q = getParamQuantity();
		q->setValue(q->getMinValue() + at * q->getRange());
	}
	void begin() override { at = getParamQuantity()->getScaledValue(); }
	// The whole strip, not only a circle in it like a knob.
	void onHover(const HoverEvent& e) override { ParamWidget::onHover(e); }
	void onButton(const ButtonEvent& e) override { ParamWidget::onButton(e); }
	void addPicture() {
		Kept::add(this, mm2px(0.8f), [this] {
			SlotSettings s = upright() ? with(BLUR, 0.f, 0.f, 0.f) : look(raster(), l, slot, true);
			return std::vector<float>{value(true), value(false), (float) s.fx, (float) s.on, (float) (hot || dragging)};
		}, [this](NVGcontext* vg) { paint(vg); });
	}
	void paint(NVGcontext* vg) {
		SlotSettings s = upright() ? with(BLUR, 0.f, 0.f, 0.f) : look(raster(), l, slot, true);
		const bool live = s.fx != OFF;
		const NVGcolor c = works(s) ? INK : PALE;
		const float v = live ? value(true) : 0.f, x0 = strip.pos.x, y0 = strip.pos.y, w = strip.size.x, h = strip.size.y;
		if (!upright()) {
			type(vg, x0, y0 - size * 0.893f, size, which == 0 ? FX_A[s.fx] : which == 1 ? FX_B[s.fx] : "Mix", c, NVG_ALIGN_LEFT);
			if (live) type(vg, x0 + w, y0 - size * 0.893f, size, which == 2 ? percent(v) : format(s.fx, which, v), c, NVG_ALIGN_RIGHT);
		}
		const int nx = (int) std::round(w / 0.4f), ny = (int) std::round(h / 0.4f);
		const float cw = mm2px(w / nx), ch = mm2px(h / ny);
		nvgBeginPath(vg);
		for (int y = 0; y < ny; y++)
			for (int x = 0; x < nx; x++) {
				float p = upright() ? 1.f - (float) y / ny : (float) x / nx, from = upright() ? 0.12f : 0.18f;
				bool ink = p < v || (upright() && p <= v && v > 0.f) ? from + (1.f - from) * p / std::max(v, 0.01f) > threshold(x, y)
					: upright() ? x % (nx - 1) == 0 && y % 3 == 0 : y == ny - 1 && x % 3 == 0;
				if (ink) nvgRect(vg, mm2px(x0) + x * cw, mm2px(y0) + y * ch, cw, ch);
			}
		nvgFillColor(vg, c);
		nvgShapeAntiAlias(vg, false);  // or neighbours show a seam
		nvgFill(vg);
		nvgShapeAntiAlias(vg, true);
		const float k = live ? value(false) : 0.f, more = hot || dragging ? 0.25f : 0.f;
		if (upright()) boxAt(vg, x0 - 0.7f - more, y0 + h * (1.f - k) - 0.5f - more / 2, w + 1.4f + 2 * more, 1.f + more, c);
		else boxAt(vg, x0 + (w - 0.9f) * k - more / 2, y0 - 0.55f - more, 0.9f + more, h + 1.1f + 2 * more, c);
	}
};

handles::Time timeOf(RasterModule* m, const Look& l) {
	handles::Time t;
	if (m) t.cells_per_beat = m->colsPerBeat / handles::COLS_PER_CELL;
	// A cell of the plugin's is 3 columns of sound, one here is 5.
	t.wide = handles::W * handles::COLS_PER_CELL / (l.across * CELL_COLS);
	return t;
}

// A handle on a slot's picture: only the place to grab, `Handles` draws it.
struct Grip : Drag {
	Look l;
	int slot = 0, which = 0;
	handles::P to;

	Vec cell() const { return Vec(l.picture / handles::W, (l.bottom - TOP) / handles::H); }
	void begin() override {
		SlotSettings s = raster()->settings(slot, false);
		handles::grip(raster()->settings(slot, true).fx, which, s.a, s.b, timeOf(raster(), l), to);
	}
	void move(Vec mm) override {
		SlotSettings s = raster()->settings(slot, false);
		const handles::P by = {mm.x / cell().x, mm.y / cell().y};
		to.x += by.x;
		to.y += by.y;
		at = handles::pull(raster()->settings(slot, true).fx, which, which == 0 ? at : s.a, which == 1 ? at : s.b, timeOf(raster(), l), to, by);
		getParamQuantity()->setValue(at);
	}
	void step() override {
		SlotSettings s = look(raster(), l, slot, true);
		handles::P p;
		bool there = works(s) && handles::grip(s.fx, which, s.a, s.b, timeOf(raster(), l), p);
		if (there && !dragging) box.pos = mm2px(Vec((slot + 1) * l.picture + p.x * cell().x, TOP + p.y * cell().y)).minus(box.size.div(2.f));
		setVisible(there || dragging);
		Drag::step();
	}
};

// The effect's lines, handles and their values, on its picture.
struct Handles : Widget {
	RasterModule* module = nullptr;
	Look l;
	int slot = 0;
	Grip* grips[2] = {};

	void addPicture() {
		Kept::add(this, 0.f, [this] {
			SlotSettings s = look(module, l, slot, true);
			handles::Time t = timeOf(module, l);
			bool loops = s.fx == MASK || s.fx == DATAMOSH || s.fx == FEEDBACK;
			return std::vector<float>{(float) s.fx, (float) s.on, s.a, s.b, loops ? t.cells_per_beat : 0.f, (float) held(0), (float) held(1)};
		}, [this](NVGcontext* vg) { paint(vg, look(module, l, slot, true)); });
	}
	bool held(int k) const { return grips[k] && (grips[k]->hot || grips[k]->dragging); }

	void paint(NVGcontext* vg, const SlotSettings& s) {
		if (!works(s)) return;
		const float w = l.picture, h = l.bottom - TOP;
		const handles::Time t = timeOf(module, l);
		auto X = [&](float x) { return x * w / handles::W; };
		auto Y = [&](float y) { return y * h / handles::H; };
		nvgSave(vg);
		nvgIntersectScissor(vg, mm2px(0.15f), mm2px(0.15f), mm2px(w - 0.3f), mm2px(h - 0.3f));
		if (s.fx == POSTERIZE) {
			// The steps, dark to light, blank below the gate.
			const Mapped m(s.a, s.b);
			const float x0 = X(handles::SCALE_X), y0 = Y(handles::SCALE_TOP), sw = X(handles::SCALE_W), sh = Y(handles::SCALE_BOTTOM) - y0;
			const int nx = (int) (sw / 0.4f), ny = (int) (sh / 0.4f);
			boxAt(vg, x0 - 0.7f, y0 - 0.7f, sw + 1.4f, sh + 1.4f, PAPER);
			nvgBeginPath(vg);
			for (int y = 0; y < ny; y++)
				for (int x = 0; x < nx; x++) {
					float v = 1.f - (y + 0.5f) / ny, steps = (float) (m.levels - 1);
					if (v >= m.gate && std::round(v * steps) / steps > threshold(x, y)) nvgRect(vg, mm2px(x0 + sw * x / nx), mm2px(y0 + sh * y / ny), mm2px(sw / nx), mm2px(sh / ny));
				}
			nvgFillColor(vg, INK);
			nvgShapeAntiAlias(vg, false);
			nvgFill(vg);
			nvgShapeAntiAlias(vg, true);
			frameAt(vg, x0 - 0.35f, y0 - 0.35f, sw + 0.7f, sh + 0.7f, 0.35f, INK);
		}
		const std::vector<handles::Line> lines = handles::lines(s.fx, s.a, s.b, t);
		nvgLineJoin(vg, NVG_ROUND);
		for (int pass = 0; pass < 2; pass++) {
			for (const handles::Line& line : lines) {
				nvgBeginPath(vg);
				for (size_t i = 0; i < line.size(); i++) {
					if (i == 0) nvgMoveTo(vg, mm2px(X(line[i].x)), mm2px(Y(line[i].y)));
					else nvgLineTo(vg, mm2px(X(line[i].x)), mm2px(Y(line[i].y)));
				}
				nvgStrokeColor(vg, pass ? INK : PAPER);
				nvgStrokeWidth(vg, mm2px(pass ? 0.42f : 1.12f));
				nvgStroke(vg);
			}
		}
		for (int k = 0; k < 2; k++) {
			handles::P p;
			if (!handles::grip(s.fx, k, s.a, s.b, t, p)) continue;
			const float x = X(p.x), y = Y(p.y);
			for (int pass = 0; pass < 2; pass++) {
				nvgBeginPath(vg);
				nvgCircle(vg, mm2px(x), mm2px(y), mm2px(pass ? (held(k) ? 1.6f : 1.35f) : 1.85f));
				nvgFillColor(vg, PAPER);
				nvgFill(vg);
				if (pass) {
					nvgStrokeColor(vg, INK);
					nvgStrokeWidth(vg, mm2px(0.5f));
					nvgStroke(vg);
				}
			}
			// Its value beside it. Shear's curve and the line both handles share say enough with one.
			if (s.fx == SHEAR && k == 1 && !held(1)) continue;
			std::string v = format(s.fx, k, k == 0 ? s.a : s.b);
			if (s.fx == SHEAR && k == 0) v = v.substr(v.find(' ') + 1);
			const float pw = pillWidth(vg, v);
			float left = x + 2.2f, mid = y;
			switch (s.fx) {
				case MIRROR:
					left = 1.2f;
					mid = y < 5.f ? y + 3.f : y - 3.f;
					break;
				case MASK:
				case DATAMOSH:
					left = X(10.f) + 1.2f;
					mid = y + 3.4f;
					break;
				case SHIFT: mid = y - Y(handles::ROWS_PER_OCT) * Mapped(s.a, s.b).shift_st / 24.f; break;
				case SWIRL: mid = k == 0 ? y - 0.9f : y + 0.9f;  // (its handles are close)
				// fall through
				default:
					if (left + pw > w - 0.8f) left = x - 2.2f - pw;
			}
			pill(vg, left, clamp(mid, 1.95f, h - 3.3f), v, pw);
		}
		nvgRestore(vg);
	}
};

// Bottom right on a picture: Datamosh's Mosh button, or a Mask's stamp (its menu).
struct Corner : app::ParamWidget {
	Look l;
	int slot = 0;
	bool mosh = false, down = false;
	RasterModule* raster() const { return static_cast<RasterModule*>(module); }
	void step() override {
		setVisible(module && works(raster()->settings(slot, true)) && raster()->settings(slot, true).fx == (mosh ? DATAMOSH : MASK));
		ParamWidget::step();
	}
	void draw(const DrawArgs& args) override {
		if (!module) return;
		pill(args.vg, 0.25f, mm(box.size.y) / 2, mosh ? "Mosh" : PATTERN_NAMES[clamp((int) getParamQuantity()->getValue(), 0, PATTERNS - 1)], mm(box.size.x) - 0.5f,
			mosh && getParamQuantity()->getValue() > 0.f ? PINK : INK);
	}
	void onButton(const ButtonEvent& e) override {
		ParamWidget::onButton(e);
		if (e.action != GLFW_PRESS || e.button != GLFW_MOUSE_BUTTON_LEFT || (e.mods & RACK_MOD_MASK) || !module) return;
		e.consume(this);
		if (!mosh) stampMenu(createMenu(), raster(), slot);
	}
	static void stampMenu(Menu* menu, RasterModule* m, int slot) {
		ParamQuantity* q = m->paramQuantities[m->ids.stamp + slot];
		for (int i = 0; i < PATTERNS; i++)
			menu->addChild(createCheckMenuItem(PATTERN_NAMES[i], "", [=]() { return (int) q->getValue() == i; }, [=]() { changeNow(q, (float) i); }));
	}
	void onDragStart(const DragStartEvent& e) override {
		if (mosh && module && e.button == GLFW_MOUSE_BUTTON_LEFT) getParamQuantity()->setValue(1.f);
	}
	void onDragEnd(const DragEndEvent& e) override {
		if (mosh && module && e.button == GLFW_MOUSE_BUTTON_LEFT) getParamQuantity()->setValue(0.f);
	}
	void onDoubleClick(const DoubleClickEvent& e) override {}
};

// Things to click.
struct Click : app::ParamWidget {
	Look l;
	int slot = 0;
	bool hot = false;
	RasterModule* raster() const { return static_cast<RasterModule*>(module); }
	virtual void click(Vec mm) = 0;
	void onButton(const ButtonEvent& e) override {
		ParamWidget::onButton(e);
		if (e.action != GLFW_PRESS || e.button != GLFW_MOUSE_BUTTON_LEFT || (e.mods & RACK_MOD_MASK) || !module) return;
		e.consume(this);
		click(e.pos.div(mm2px(1.f)));
	}
	void onDoubleClick(const DoubleClickEvent& e) override {}  // two clicks, not a reset
	void onEnter(const EnterEvent& e) override {
		hot = true;
		ParamWidget::onEnter(e);
	}
	void onLeave(const LeaveEvent& e) override {
		hot = false;
		ParamWidget::onLeave(e);
	}
};

// An effect's name: click it for the list. With `arrows`, up and down at its right go through them.
struct EffectName : Click {
	float size = 5.f, arrows = 0.f;
	bool empty = false;  // the whole picture of an empty slot opens the list too; it draws nothing
	void click(Vec mm) override {
		ParamQuantity* q = getParamQuantity();
		if (arrows > 0.f && mm.x > arrows) {
			int by = mm.y < box.size.y / mm2px(1.f) / 2 ? FX_COUNT - 1 : 1;
			changeNow(q, (float) (((int) std::round(q->getValue()) + by) % FX_COUNT));
			return;
		}
		Menu* menu = createMenu();
		for (int i = 0; i < FX_COUNT; i++)
			menu->addChild(createCheckMenuItem(i == OFF ? "Empty" : FX_NAMES[i], "", [=]() { return (int) std::round(q->getValue()) == i; }, [=]() { changeNow(q, (float) i); }));
	}
	void step() override {
		if (empty) setVisible(module && raster()->settings(slot, true).fx == OFF);
		Click::step();
	}
	void addPicture() {
		Kept::add(this, mm2px(0.2f), [this] {
			SlotSettings s = look(raster(), l, slot, true);
			return std::vector<float>{(float) s.fx, (float) s.on, (float) hot};
		}, [this](NVGcontext* vg) {
			SlotSettings s = look(raster(), l, slot, true);
			const float h = mm(box.size.y);
			if (hot) boxAt(vg, 0.f, 0.f, mm(box.size.x), h, HOVER);
			type(vg, 1.f, h / 2, size, s.fx == OFF ? "Empty" : FX_NAMES[s.fx], works(s) ? INK : PALE, NVG_ALIGN_LEFT, size * -0.02f);
			if (arrows <= 0.f) return;
			const float x = mm(box.size.x) - 1.6f;
			nvgStrokeColor(vg, INK);
			nvgStrokeWidth(vg, mm2px(0.5f));
			for (float d : {-1.f, 1.f}) {
				nvgBeginPath(vg);
				nvgMoveTo(vg, mm2px(x - 1.5f), mm2px(h / 2 + d * 1.1f));
				nvgLineTo(vg, mm2px(x), mm2px(h / 2 + d * 2.8f));
				nvgLineTo(vg, mm2px(x + 1.5f), mm2px(h / 2 + d * 1.1f));
				nvgStroke(vg);
			}
		});
	}
};

// A slot's on square.
struct OnSquare : Click {
	void click(Vec mm) override { changeNow(getParamQuantity(), getParamQuantity()->getValue() > 0.5f ? 0.f : 1.f); }
	void draw(const DrawArgs& args) override {
		SlotSettings s = look(raster(), l, slot, true);
		const float at = (mm(box.size.x) - 2.6f) / 2;
		if (works(s)) boxAt(args.vg, at, at, 2.6f, 2.6f, INK);
		else frameAt(args.vg, at, at, 2.6f, 2.6f, 0.36f, s.fx != OFF ? INK : PALE);
	}
};

// Fast | Sharp: side by side on RASTER; on RASTER X4 one over the other, each with its delay.
struct Quality : Click {
	bool stacked = false;
	void click(Vec mm) override {
		bool second = stacked ? mm.y > this->box.size.y / mm2px(1.f) / 2 : mm.x > this->box.size.x / mm2px(1.f) / 2;
		changeNow(getParamQuantity(), second ? 1.f : 0.f);
	}
	void addPicture() {
		Kept::add(this, 0.f, [this] { return std::vector<float>{sharp(), rate(), (float) hot}; }, [this](NVGcontext* vg) { paint(vg); });
	}
	float sharp() { return module ? (float) (getParamQuantity()->getValue() > 0.5f) : 1.f; }
	float rate() { return module && raster()->sampleRate > 0.f ? raster()->sampleRate : 48000.f; }
	void paint(NVGcontext* vg) {
		const float w = mm(box.size.x), h = mm(box.size.y);
		for (int k = 0; k < 2; k++) {
			const bool on = (sharp() > 0.5f) == (k == 1);
			const NVGcolor c = on ? PAPER : INK;
			const char* name = k == 0 ? "Fast" : "Sharp";
			if (stacked) {
				const float y = k * (h - 9.f);
				if (on || hot) boxAt(vg, 0.f, y, w, 9.f, on ? INK : HOVER);
				frameAt(vg, 0.f, y, w, 9.f, 0.35f, INK);
				type(vg, 2.1f, y + 3.1f, 2.6f, name, c, NVG_ALIGN_LEFT);
				const int points = k == 0 ? 1024 : 2048;
				const float late = module ? raster()->latency(points, rate()) / rate() : k == 0 ? 0.047f : 0.092f;
				type(vg, 2.1f, y + 6.3f, 2.f, string::f("%.0f ms late", late * 1000.f), c, NVG_ALIGN_LEFT);
			}
			else {
				if (on || hot) boxAt(vg, k * w / 2, 0.f, w / 2, h, on ? INK : HOVER);
				type(vg, (k + 0.5f) * w / 2, h / 2, 2.35f, name, c);
			}
		}
		if (!stacked) frameAt(vg, 0.f, 0.f, w, h, 0.35f, INK);
	}
};

// ---- only to look at

void heading(NVGcontext* vg, const Look& l, const char* name) {
	type(vg, l.w / 2, 9.6f, 5.6f, name, INK, NVG_ALIGN_CENTER, -0.12f);
	type(vg, l.w / 2, 14.2f, 1.9f, "IMAGE EFFECTS", INK, NVG_ALIGN_CENTER, 0.12f);
}
// Where one picture becomes the next.
void seam(NVGcontext* vg, float x, float y) {
	boxAt(vg, x - 0.95f, y - 1.25f, 1.9f, 2.5f, INK);
	nvgBeginPath(vg);
	nvgMoveTo(vg, mm2px(x - 0.42f), mm2px(y - 0.7f));
	nvgLineTo(vg, mm2px(x + 0.48f), mm2px(y));
	nvgLineTo(vg, mm2px(x - 0.42f), mm2px(y + 0.7f));
	nvgClosePath(vg);
	nvgFillColor(vg, PAPER);
	nvgFill(vg);
}
void jackName(NVGcontext* vg, float x, float y, const char* s, NVGcolor c = INK) { type(vg, x, y - 5.3f, 2.05f, s, c); }

const float COL_1[4] = {8.5f, 23.1f, 37.8f, 52.4f};            // RASTER's jack columns
const float J1 = 7.4f, J2 = 21.6f, OUT_X = 145.f;              // RASTER X4's, in each column, and the last column
const float OUT_1 = OUT_X + 7.2f, OUT_2 = OUT_X + 20.5f;

struct Face1 : Widget {
	void addPicture(const Look& l) {
		Kept::add(this, 0.f, [] { return std::vector<float>(); }, [l](NVGcontext* vg) {
			heading(vg, l, "RASTER");
			lineAt(vg, 0.f, TOP, l.w, TOP);
			lineAt(vg, 0.f, l.bottom, l.w, l.bottom);
			lineAt(vg, l.w / 2, TOP, l.w / 2, l.bottom);
			seam(vg, l.w / 2, l.bottom);
			pill(vg, 1.2f, TOP + 3.f, "In", pillWidth(vg, "In"));
			jackName(vg, COL_1[0], CV_Y, "Clock");
			jackName(vg, COL_1[1], CV_Y, "Mosh");
			jackName(vg, COL_1[0], IO_Y, "In L");
			jackName(vg, COL_1[1], IO_Y, "In R");
			jackName(vg, COL_1[2], IO_Y, "Out L", PAPER);
			jackName(vg, COL_1[3], IO_Y, "Out R", PAPER);
		});
	}
};

struct Face4 : Widget {
	RasterModule* module = nullptr;
	float held = 1.f, since = 0.f;  // the limiter's lowest gain lately

	void step() override {
		if (module) {
			float g = module->limited.exchange(1.f, std::memory_order_relaxed);
			since += APP->window->getLastFrameDuration();
			if (g <= held || since > 1.2f) {
				held = g;
				since = 0.f;
			}
		}
		Widget::step();
	}
	float limit() const { return module ? std::min(std::round(200.f * std::log10(std::max(held, 1e-3f))) / 10.f, 0.f) : -0.4f; }
	void addPictures(const Look& l) {
		Kept::add(this, 0.f, [] { return std::vector<float>(); }, [l](NVGcontext* vg) {
			heading(vg, l, "RASTER X4");
			lineAt(vg, 0.f, TOP, l.w, TOP);
			lineAt(vg, 0.f, l.bottom, l.w, l.bottom);
			for (int s = 1; s <= 5; s++) {
				lineAt(vg, s * l.picture, TOP, s * l.picture, 120.6f);
				seam(vg, s * l.picture, l.bottom);
			}
			type(vg, 2.5f, 67.f, 4.f, "In", INK, NVG_ALIGN_LEFT, -0.08f);
			type(vg, OUT_X + 2.8f, 67.f, 4.f, "Out", INK, NVG_ALIGN_LEFT, -0.08f);
			jackName(vg, J1, CV_Y, "Clock");
			jackName(vg, J2, CV_Y, "Mosh");
			jackName(vg, J1, IO_Y, "In L");
			jackName(vg, J2, IO_Y, "In R");
			type(vg, OUT_1, 58.5f, 2.15f, "Mix all");
			type(vg, OUT_2, 58.5f, 2.15f, "Output");
			jackName(vg, OUT_1, CV_Y, "Mix all");
			jackName(vg, OUT_2, CV_Y, "Output");
			jackName(vg, OUT_1, IO_Y, "Out L", PAPER);
			jackName(vg, OUT_2, IO_Y, "Out R", PAPER);
			for (int i = 1; i <= 4; i++) {
				jackName(vg, i * l.picture + J1, CV_Y, "Effect");
				jackName(vg, i * l.picture + J2, IO_Y, "Mix");
			}
		});
		// The jacks' names that follow the effects.
		Kept::add(this, 0.f, [this, l] {
			std::vector<float> v;
			for (int i = 0; i < 4; i++) v.push_back((float) look(module, l, i, true).fx);
			return v;
		}, [this, l](NVGcontext* vg) {
			for (int i = 0; i < 4; i++) {
				const int fx = look(module, l, i, true).fx;
				jackName(vg, (i + 1) * l.picture + J2, CV_Y, FX_A[fx]);
				jackName(vg, (i + 1) * l.picture + J1, IO_Y, FX_B[fx]);
			}
		});
		Kept::add(this, 0.f, [this] { return std::vector<float>{module ? module->mixAll(true) : 1.f, module ? module->output(true) : 2.2f, limit()}; }, [this, l](NVGcontext* vg) {
			auto db = [](float v) { return std::fabs(v) < 0.05f ? std::string("0.0 dB") : string::f("%+.1f dB", v); };
			type(vg, OUT_1, 75.2f, 2.5f, percent(module ? module->mixAll(true) : 1.f));
			type(vg, OUT_2, 75.2f, 2.5f, db(module ? module->output(true) : 2.2f));
			// What the limiter takes off: 6 dB is the whole strip.
			const float x0 = OUT_X + 2.8f, w = l.w - OUT_X - 5.6f, y0 = 90.7f, v = clamp01(-limit() / 6.f);
			type(vg, x0, 88.6f, 2.15f, "Limiter", INK, NVG_ALIGN_LEFT);
			type(vg, x0 + w, 88.6f, 2.15f, db(limit()), INK, NVG_ALIGN_RIGHT);
			const int nx = (int) std::round(w / 0.4f);
			nvgBeginPath(vg);
			for (int y = 0; y < 5; y++)
				for (int x = 0; x < nx; x++) {
					float p = (float) x / nx;
					if (p < v ? 0.18f + 0.82f * p / std::max(v, 0.01f) > threshold(x, y) : y == 4 && x % 3 == 0) nvgRect(vg, mm2px(x0 + w * x / nx), mm2px(y0 + 0.4f * y), mm2px(w / nx), mm2px(0.4f));
				}
			nvgFillColor(vg, INK);
			nvgShapeAntiAlias(vg, false);
			nvgFill(vg);
			nvgShapeAntiAlias(vg, true);
			boxAt(vg, x0 + (w - 0.9f) * v, y0 - 0.55f, 0.9f, 3.1f, INK);
		});
	}
};

struct MenuSlider : ui::Slider {
	explicit MenuSlider(Quantity* q) {
		quantity = q;
		box.size.x = 200.f;
	}
};

struct RasterPanel : ModuleWidget {
	const Look l;
	RasterModule* raster = nullptr;

	RasterPanel(RasterModule* m, const char* svg, const Look& look) : l(look), raster(m) {
		setModule(m);
		setPanel(createPanel(asset::plugin(pluginInstance, svg)));
		for (float x : {(float) RACK_GRID_WIDTH, box.size.x - 2 * RACK_GRID_WIDTH})
			for (float y : {0.f, (float) (RACK_GRID_HEIGHT - RACK_GRID_WIDTH)}) addChild(createWidget<ScrewSilver>(Vec(x, y)));
		Screen* screen = createWidget<Screen>(mm2px(Vec(0.f, TOP)));
		screen->box.size = mm2px(Vec(l.stages * l.picture, l.bottom - TOP));
		screen->module = m;
		screen->l = l;
		addChild(screen);
	}

	template <typename T>
	T* put(int id, float x, float y, float w, float h, int slot = 0) {
		T* p = createParam<T>(mm2px(Vec(x, y)), module, id);
		p->box.size = mm2px(Vec(w, h));
		p->l = l;
		p->slot = slot;
		return p;
	}
	// What lies on a slot's picture. (First of all params, so that nothing else is under it.)
	void onPicture(const Ids& ids, int slot) {
		Handles* h = createWidget<Handles>(mm2px(Vec((slot + 1) * l.picture, TOP)));
		h->box.size = mm2px(Vec(l.picture, l.bottom - TOP));
		h->module = raster;
		h->l = l;
		h->slot = slot;
		EffectName* list = put<EffectName>(ids.effect + slot, (slot + 1) * l.picture, TOP, l.picture, l.bottom - TOP, slot);
		list->empty = true;
		addParam(list);
		for (int k = 0; k < 2; k++) {
			Grip* g = put<Grip>((k == 0 ? ids.a : ids.b) + slot, 0.f, 0.f, 4.2f, 4.2f, slot);
			g->which = k;
			h->grips[k] = g;
		}
		h->addPicture();
		addChild(h);
		for (int k : {1, 0}) addParam(h->grips[k]);
		for (int k = 0; k < 2; k++) {
			const float w = 9.6f, hh = 3.52f;
			Corner* c = put<Corner>(k == 0 ? ids.stamp + slot : ids.mosh, (slot + 2) * l.picture - w - 1.2f, l.bottom - hh - 1.4f, w, hh, slot);
			c->mosh = k == 1;
			addParam(c);
		}
	}
	void bar(int id, float x, float y, float w, int slot, int which, float size, float h) {
		const float side = 0.5f, above = size * 0.6f;
		Bar* b = put<Bar>(id, x - side, y - above, w + 2 * side, above + size * 0.893f + h + 0.8f, slot);
		b->which = which;
		b->size = size;
		b->strip = Rect(Vec(side, above + size * 0.893f), Vec(w, h));
		b->addPicture();
		addParam(b);
	}
	void jackIn(int id, float x, float y) { addInput(createInputCentered<kit::Jack>(mm2px(Vec(x, y)), module, id)); }
	void jackOut(int id, float x, float y) { addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(x, y)), module, id)); }

	void appendContextMenu(Menu* menu) override {
		RasterModule* m = raster;
		const Ids& ids = m->ids;
		menu->addChild(new MenuSeparator);
		menu->addChild(createIndexSubmenuItem("Picture", {"Fast (1024)", "Sharp (2048)"},
			[=]() { return (size_t) (m->params[ids.quality].getValue() > 0.5f); }, [=](size_t i) { changeNow(m->paramQuantities[ids.quality], (float) i); }));
		for (int i = 0; i < m->slots; i++)
			menu->addChild(createSubmenuItem(m->slots == 1 ? "Mask stamp" : string::f("Mask stamp, slot %d", i + 1), PATTERN_NAMES[(int) m->params[ids.stamp + i].getValue()],
				[=](Menu* sub) { Corner::stampMenu(sub, m, i); }));
		menu->addChild(createIndexSubmenuItem("One CLOCK pulse is", PULSE_NAMES,
			[=]() { return (size_t) m->params[ids.pulse].getValue(); }, [=](size_t i) { changeNow(m->paramQuantities[ids.pulse], (float) i); }));
		menu->addChild(createMenuLabel("Tempo (when CLOCK is not patched)"));
		menu->addChild(new MenuSlider(m->paramQuantities[ids.tempo]));
		if (ids.mixAll >= 0) return;  // the panel has Output
		menu->addChild(createMenuLabel("Output"));
		menu->addChild(new MenuSlider(m->paramQuantities[ids.output]));
	}
};

struct RasterWidget : RasterPanel {
	explicit RasterWidget(Raster* module) : RasterPanel(module, "res/RASTER.svg", LOOK_1) {
		const Ids ids = Raster::where();
		onPicture(ids, 0);
		Face1* face = createWidget<Face1>(Vec(0, 0));
		face->box.size = box.size;
		face->addPicture(l);
		addChild(face);

		const float X = 4.5f, WIDE = 40.5f, JX = 54.f;
		EffectName* name = put<EffectName>(ids.effect, X - 1.f, 59.6f, 39.2f, 6.8f);
		name->arrows = 34.5f;
		name->addPicture();
		addParam(name);
		bar(ids.a, X, 70.1f, WIDE, 0, 0, 2.35f, 2.4f);
		bar(ids.b, X, 78.8f, WIDE, 0, 1, 2.35f, 2.4f);
		bar(ids.mix, X, 87.5f, WIDE, 0, 2, 2.35f, 2.4f);
		Quality* q = put<Quality>(ids.quality, 31.2f, CV_Y - 3.6f, 25.8f, 7.2f);
		q->addPicture();
		addParam(q);
		jackIn(ids.effectIn, JX, 63.f);
		jackIn(ids.aIn, JX, 71.7f);
		jackIn(ids.bIn, JX, 80.4f);
		jackIn(ids.mixIn, JX, 89.1f);
		jackIn(ids.clockIn, COL_1[0], CV_Y);
		jackIn(ids.moshIn, COL_1[1], CV_Y);
		jackIn(ids.inL, COL_1[0], IO_Y);
		jackIn(ids.inR, COL_1[1], IO_Y);
		jackOut(0, COL_1[2], IO_Y);
		jackOut(1, COL_1[3], IO_Y);
	}
};

struct RasterX4Widget : RasterPanel {
	explicit RasterX4Widget(RasterX4* module) : RasterPanel(module, "res/RASTER-X4.svg", LOOK_4) {
		const Ids ids = RasterX4::where();
		for (int i = 0; i < 4; i++) onPicture(ids, i);
		Face4* face = createWidget<Face4>(Vec(0, 0));
		face->box.size = box.size;
		face->module = module;
		face->addPictures(l);
		addChild(face);

		for (int i = 0; i < 4; i++) {
			const float x = (i + 1) * l.picture;
			EffectName* name = put<EffectName>(ids.effect + i, x + 1.5f, 64.2f, 21.6f, 5.6f, i);
			name->size = 4.f;
			name->addPicture();
			addParam(name);
			addParam(put<OnSquare>(ids.on + i, x + l.picture - 6.1f, 64.7f, 4.6f, 4.6f, i));
			bar(ids.a + i, x + 2.5f, 74.2f, l.picture - 5.f, i, 0, 2.15f, 2.f);
			bar(ids.b + i, x + 2.5f, 81.4f, l.picture - 5.f, i, 1, 2.15f, 2.f);
			bar(ids.mix + i, x + 2.5f, 88.6f, l.picture - 5.f, i, 2, 2.15f, 2.f);
			jackIn(ids.effectIn + i, x + J1, CV_Y);
			jackIn(ids.aIn + i, x + J2, CV_Y);
			jackIn(ids.bIn + i, x + J1, IO_Y);
			jackIn(ids.mixIn + i, x + J2, IO_Y);
		}
		Quality* q = put<Quality>(ids.quality, 2.5f, 72.4f, 24.f, 19.6f);
		q->stacked = true;
		q->addPicture();
		addParam(q);
		for (int k = 0; k < 2; k++) {
			const float x = OUT_X + (k == 0 ? 4.2f : 17.5f), side = 1.f, over = 1.f, h = 33.6f;
			Bar* b = put<Bar>(k == 0 ? ids.mixAll : ids.output, x - side, TOP + 4.f - over, 6.f + 2 * side, h + 2 * over, -1);
			b->which = k;
			b->strip = Rect(Vec(side, over), Vec(6.f, h));
			b->addPicture();
			addParam(b);
		}
		jackIn(ids.clockIn, J1, CV_Y);
		jackIn(ids.moshIn, J2, CV_Y);
		jackIn(ids.inL, J1, IO_Y);
		jackIn(ids.inR, J2, IO_Y);
		jackIn(ids.mixAllIn, OUT_1, CV_Y);
		jackIn(ids.outputIn, OUT_2, CV_Y);
		jackOut(0, OUT_1, IO_Y);
		jackOut(1, OUT_2, IO_Y);
	}
};

}  // namespace

Model* modelRaster = createModel<Raster, RasterWidget>("RASTER");
Model* modelRasterX4 = createModel<RasterX4, RasterX4Widget>("RASTER-X4");
