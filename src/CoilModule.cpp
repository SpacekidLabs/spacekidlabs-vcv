// COIL for VCV Rack: twisted harmonics as a raw poly oscillator. Harmonic n has the level n^-σ
// and its phase turned by −τ·log n; moving the twist makes the harmonics chirp apart. Panel:
// a row of faders, the family's bright look, COIL's orange.
// Sound: src/Coil.hpp, the COIL plugin's oscillator.
// GATE + ATK/REL: a built-in attack/release envelope on both outs, per channel.
// With GATE unpatched the envelope stays open, so older patches drone as before.
#include "plugin.hpp"
#include "Kit.hpp"
#include "Coil.hpp"
#include <atomic>
#include <cmath>

using namespace coil;

static const int MAX_POLY = 16;
static const float DC_CUTOFF = 12.f;
static const float TWIST_MAX = 200.f;
static const float SPIN_MAX = 10.f;
// The screen is told once every this many control steps.
static const int VIEW_STEPS = 32;

// What the screen shows: channel 1's twist, brightness and harmonics.
struct CoilView {
	std::atomic<int> version{0};
	float tau = 40.f, sigma = 1.075f, exponent = 1.f;
	int series = ALL;
	float offset[SHOWN] = {};
	float gain[SHOWN] = {};
};

// Four channels' output stage: gate, envelope and DC blockers.
struct CoilGroup {
	float_4 dcXL = 0.f, dcYL = 0.f, dcXR = 0.f, dcYR = 0.f;
	float_4 env = 1.f;
	dsp::TSchmittTrigger<float_4> gate;
};

// A bad cable (NaN or infinity) counts as 0 V.
inline float coilVolts(float v) { return std::isfinite(v) ? v : 0.f; }

// 8 V · tanh(v / 8), four at a time (within 0.2 mV).
inline float_4 coilCeiling(float_4 v) {
	float_4 x = simd::clamp(v * 0.125f, -4.97f, 4.97f), x2 = x * x;
	float_4 y = x * (135135.f + x2 * (17325.f + x2 * (378.f + x2))) / (135135.f + x2 * (62370.f + x2 * (3150.f + 28.f * x2)));
	return 8.f * simd::clamp(y, -1.f, 1.f);
}

// Spin: the fader is −1…1, the speed 10 · x · |x| Hz (fine near 0, as the plugin's skew).
inline float spinHz(float x) { return SPIN_MAX * x * std::fabs(x); }

struct CoilSpinQuantity : ParamQuantity {
	std::string getDisplayValueString() override { return string::f("%+.2f", spinHz(getValue())); }
	void setDisplayValueString(std::string s) override {
		float hz = clamp((float) std::atof(s.c_str()), -SPIN_MAX, SPIN_MAX);
		setValue((hz < 0.f ? -1.f : 1.f) * std::sqrt(std::fabs(hz) / SPIN_MAX));
	}
	std::string getUnit() override { return " Hz"; }
};

struct Coil : Module {
	enum ParamId {
		TWIST_PARAM, SPIN_PARAM, BRIGHT_PARAM, STRETCH_PARAM, RIPPLE_PARAM, SPREAD_PARAM, SERIES_PARAM,
		ATTACK_PARAM, RELEASE_PARAM,
		// in the right-click menu
		DENSITY_PARAM, SWEEP_PARAM, TUNE_PARAM, OUTPUT_PARAM,
		PARAMS_LEN
	};
	enum InputId { TWIST_INPUT, SPIN_INPUT, BRIGHT_INPUT, STRETCH_INPUT, RIPPLE_INPUT, VOCT_INPUT, GATE_INPUT, INPUTS_LEN };
	enum OutputId { OUT_L_OUTPUT, OUT_R_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	Oscillator osc[MAX_POLY];
	// A channel whose envelope has closed rests: nothing is computed until its gate opens.
	bool resting[MAX_POLY] = {};
	CoilGroup groups[MAX_POLY / 4];
	Pans pans;
	float sampleRate = 0.f, dcCoeff = 0.f;
	float ripplePhase = 0.f;
	int lastChannels = 0;
	dsp::ClockDivider viewDivider, idleDivider;
	// Worked out again only when their knob moves.
	float attackAt = -1.f, releaseAt = -1.f, outputAt = -1000.f;
	float up = 0.f, down = 0.f, outGain = 4.f;
	CoilView view;

	Coil() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(TWIST_PARAM, 0.f, TWIST_MAX, 40.f, "Twist τ (move it: the harmonics chirp)", " rad");
		configParam<CoilSpinQuantity>(SPIN_PARAM, -1.f, 1.f, 0.f, "Spin (steady twist speed: harmonic n sits Spin · log n Hz off)");
		configParam(BRIGHT_PARAM, 0.f, 1.f, 0.75f, "Bright (up keeps the high harmonics loud)", "%", 0.f, 100.f);
		configParam(STRETCH_PARAM, -1.f, 1.f, 0.f, "Stretch (down squeezes: dull metal; up stretches: bells)", "%", 0.f, 100.f);
		configParam(RIPPLE_PARAM, 0.f, 1.f, 0.f, "Ripple (log-comb formants)", "%", 0.f, 100.f);
		configParam(SPREAD_PARAM, 0.f, 1.f, 0.6f, "Spread (harmonics across the stereo field)", "%", 0.f, 100.f);
		configSwitch(SERIES_PARAM, 0.f, 2.f, 0.f, "Series", {"All harmonics", "No thirds (every third harmonic gone)", "Möbius (square-free harmonics, signed by μ(n))"});
		configParam(DENSITY_PARAM, 2.f, 20.f, 9.f, "Ripple density");
		configParam(SWEEP_PARAM, 0.f, 5.f, 0.2f, "Ripple sweep", " Hz");
		configParam(TUNE_PARAM, -24.f, 24.f, 0.f, "Tune", " semitones");
		// 1 ms - 2 s and 5 ms - 5 s, exponential
		configParam(ATTACK_PARAM, 0.f, 1.f, std::log(2.f) / std::log(2000.f), "Attack", " ms", 2000.f, 1.f);
		configParam(RELEASE_PARAM, 0.f, 1.f, std::log(300.f / 5.f) / std::log(1000.f), "Release", " ms", 1000.f, 5.f);
		configParam(OUTPUT_PARAM, -24.f, 12.f, 0.f, "Output", " dB");
		for (int p : {DENSITY_PARAM, SWEEP_PARAM, TUNE_PARAM, OUTPUT_PARAM}) paramQuantities[p]->randomizeEnabled = false;

		configInput(TWIST_INPUT, "Twist CV (10 rad per volt: patch an envelope or LFO here to chirp)");
		configInput(SPIN_INPUT, "Spin CV (1 Hz per volt)");
		configInput(BRIGHT_INPUT, "Bright CV (10 V = the whole range)");
		configInput(STRETCH_INPUT, "Stretch CV (±5 V = the whole range)");
		configInput(RIPPLE_INPUT, "Ripple CV (10 V = full)");
		configInput(VOCT_INPUT, "1 V/oct (sets the number of channels)");
		configInput(GATE_INPUT, "Gate (polyphonic): opens the envelope. Unpatched: always open");
		configOutput(OUT_L_OUTPUT, "Left (mono when Right is not patched)");
		configOutput(OUT_R_OUTPUT, "Right");

		viewDivider.setDivision(VIEW_STEPS);
		idleDivider.setDivision(VIEW_STEPS * STEP);
	}

	void clear(int c) {
		osc[c].reset();
		resting[c] = false;
		CoilGroup& g = groups[c / 4];
		g.dcXL[c % 4] = g.dcYL[c % 4] = g.dcXR[c % 4] = g.dcYR[c % 4] = 0.f;
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		for (int c = 0; c < MAX_POLY; c++) clear(c);
	}

	float cv(int input, int c) { return coilVolts(inputs[input].getPolyVoltage(c)); }

	// Where the knobs and CVs of channel c stand now.
	Controls controls(int c) {
		Controls k;
		float pitchV = params[TUNE_PARAM].getValue() / 12.f + cv(VOCT_INPUT, c);
		k.hz = dsp::FREQ_C4 * dsp::exp2_taylor5(clamp(pitchV, -10.f, 6.f));
		k.tau = params[TWIST_PARAM].getValue() + 10.f * cv(TWIST_INPUT, c);
		k.spin = clamp(spinHz(params[SPIN_PARAM].getValue()) + cv(SPIN_INPUT, c), -2.f * SPIN_MAX, 2.f * SPIN_MAX);
		k.sigma = sigmaOf(params[BRIGHT_PARAM].getValue() + 0.1f * cv(BRIGHT_INPUT, c));
		k.stretch = clamp(params[STRETCH_PARAM].getValue() + 0.2f * cv(STRETCH_INPUT, c), -1.f, 1.f);
		k.ripple = clamp(params[RIPPLE_PARAM].getValue() + 0.1f * cv(RIPPLE_INPUT, c), 0.f, 1.f);
		k.rippleDensity = params[DENSITY_PARAM].getValue();
		k.ripplePhase = ripplePhase;
		k.series = (int) std::round(params[SERIES_PARAM].getValue());
		return k;
	}

	void process(const ProcessArgs& args) override {
		if (args.sampleRate != sampleRate) {
			sampleRate = args.sampleRate;
			dcCoeff = std::exp(-2.f * M_PI * DC_CUTOFF / sampleRate);
			attackAt = releaseAt = -1.f;
			for (int c = 0; c < MAX_POLY; c++) clear(c);
		}
		bool gated = inputs[GATE_INPUT].isConnected();
		int channels = clamp(std::max(inputs[VOCT_INPUT].getChannels(), inputs[GATE_INPUT].getChannels()), 1, MAX_POLY);
		// attack: a straight rise; release: falls 60 dB in the set time
		float a = params[ATTACK_PARAM].getValue(), r = params[RELEASE_PARAM].getValue(), o = params[OUTPUT_PARAM].getValue();
		if (a != attackAt) {
			attackAt = a;
			up = args.sampleTime / (0.001f * std::pow(2000.f, a));
		}
		if (r != releaseAt) {
			releaseAt = r;
			down = 1.f - std::exp(-6.9f * args.sampleTime / (0.005f * std::pow(1000.f, r)));
		}
		if (o != outputAt) {
			outputAt = o;
			outGain = 4.f * std::pow(10.f, o / 20.f);
		}
		// Channels that just came in start fresh.
		for (int c = lastChannels; c < channels; c++) clear(c);
		lastChannels = channels;
		bool stereo = outputs[OUT_R_OUTPUT].isConnected();
		float sweep = params[SWEEP_PARAM].getValue();
		// The ripple sweeps at its own rate; at 0 it rests at its start (a fixed vowel).
		ripplePhase = sweep > 0.f ? ripplePhase + sweep * args.sampleTime : 0.f;
		ripplePhase -= std::floor(ripplePhase);

		for (int first = 0; first < channels; first += 4) {
			CoilGroup& g = groups[first / 4];
			int open = 15;
			if (gated) {
				g.gate.process(inputs[GATE_INPUT].getPolyVoltageSimd<float_4>(first), 0.1f, 1.f);
				float_4 fall = g.env - g.env * down;
				g.env = simd::ifelse(g.gate.isHigh(), simd::fmin(1.f, g.env + up), simd::ifelse(fall < 1e-5f, 0.f, fall));
				open = simd::movemask(g.env > 0.f);
			}
			else g.env = 1.f;  // patching GATE later starts from open, then falls when the gate is low

			float_4 l = 0.f, r = 0.f;
			for (int c = first; c < std::min(first + 4, channels); c++) {
				Oscillator& v = osc[c];
				if (v.due()) {
					if (!(open >> (c - first) & 1)) {
						// Silent until the gate opens; channel 1 still turns on the screen.
						resting[c] = true;
						if (c == 0 && idleDivider.process()) {
							Controls k = controls(c);
							v.jump(k.tau);
							v.control(k, sampleRate);
							publish(v, k.series);
							v.coast(VIEW_STEPS * STEP);
						}
						continue;
					}
					Controls k = controls(c);
					if (resting[c]) v.jump(k.tau);
					resting[c] = false;
					v.control(k, sampleRate);
					if (c == 0 && viewDivider.process()) publish(v, k.series);
					pans.set(params[SPREAD_PARAM].getValue());
					v.render(pans);
				}
				v.sample(l[c - first], r[c - first]);
			}
			// DC blocker: a strong negative Spin can pull low harmonics to 0 Hz.
			float_4 yl = l - g.dcXL + dcCoeff * g.dcYL, yr = r - g.dcXR + dcCoeff * g.dcYR;
			g.dcXL = l;
			g.dcXR = r;
			g.dcYL = yl;
			g.dcYR = yr;
			yl *= outGain * g.env;
			yr *= outGain * g.env;
			if (!stereo) yl = (yl + yr) * (float) M_SQRT1_2;
			// A soft ceiling at 8 V.
			outputs[OUT_L_OUTPUT].setVoltageSimd(coilCeiling(yl), first);
			outputs[OUT_R_OUTPUT].setVoltageSimd(coilCeiling(yr), first);
		}
		outputs[OUT_L_OUTPUT].setChannels(channels);
		outputs[OUT_R_OUTPUT].setChannels(channels);
	}

	// Channel 1 for the screen: each harmonic's turn against a plain (stretched) harmonic,
	// q_n − n^e · q_1, and its level against the loudest shown.
	void publish(const Oscillator& o, int series) {
		const Tables& t = tables();
		int shown = std::min(SHOWN, std::max(o.count, 1));
		float top = 1e-9f;
		for (int k = 0; k < shown; k++) top = std::max(top, std::fabs(o.gain[k] + o.dgain[k] * STEP));
		for (int k = 0; k < SHOWN; k++) {
			if (k >= shown) {
				view.gain[k] = 0.f;
				continue;
			}
			float place = std::exp(o.exponent * t.ln[k]);
			float off = o.q[k] - place * o.q[0];
			view.offset[k] = off - std::floor(off);
			view.gain[k] = clamp((o.gain[k] + o.dgain[k] * STEP) / top, -1.f, 1.f);
		}
		view.tau = o.tau;
		view.sigma = o.sigma;
		view.exponent = o.exponent;
		view.series = series;
		view.version.fetch_add(1, std::memory_order_release);
	}

};

// ---------------------------------------------------------------- widgets

static const NVGcolor INK = kit::BRIGHT_INK;
static const NVGcolor SUB = kit::BRIGHT_SUB;
static const NVGcolor ORANGE = nvgRGB(255, 90, 31);
static const NVGcolor PAPER = nvgRGB(239, 235, 227);

// Positions: scripts/make_coil_svgs.py.
static const float W = 71.12f;
static const float FADER_X[5] = {9.0f, 22.3f, 35.6f, 48.9f, 62.2f};
static const float FADER_Y = 59.5f, TRAVEL = 12.8f;
// Row 2: V/OCT GATE ATK REL SPREAD on the fader columns; row 3: SERIES, logo, OUT L, OUT R.
static const float CV_Y = 87.0f, ROW2_Y = 100.5f, ROW3_Y = 114.0f;
static const Vec SPREAD(FADER_X[4], ROW2_Y), SWITCH(7.0f, ROW3_Y);
static const float SCREEN_X = 4.0f, SCREEN_Y = 20.5f, SCREEN_W = 63.12f, SCREEN_H = 22.0f;

struct CoilLabels : Widget {
	Coil* module = nullptr;
	void draw(const DrawArgs& args) override {
		auto title = kit::titleFont();
		if (!title) return;
		NVGcontext* vg = args.vg;
		kit::header(vg, title, kit::BRIGHT, W, "COIL", "TWISTED HARMONICS");
		const char* names[5] = {"TWIST", "SPIN", "BRIGHT", "STRETCH", "RIPPLE"};
		for (int i = 0; i < 5; i++) {
			kit::text(vg, title, FADER_X[i], FADER_Y + TRAVEL + 5.2f, 2.3f, names[i], INK);
			kit::text(vg, title, FADER_X[i], CV_Y + 5.8f, 2.0f, "CV", SUB);
		}
		kit::text(vg, title, FADER_X[0], ROW2_Y + 5.8f, 2.3f, "V/OCT", INK);
		kit::text(vg, title, FADER_X[1], ROW2_Y + 5.8f, 2.3f, "GATE", INK);
		kit::text(vg, title, FADER_X[2], ROW2_Y + 6.2f, 2.0f, "ATK", INK);
		kit::text(vg, title, FADER_X[3], ROW2_Y + 6.2f, 2.0f, "REL", INK);
		kit::text(vg, title, SPREAD.x, SPREAD.y + 6.2f, 2.0f, "SPREAD", INK);
		int series = module ? (int) std::round(module->params[Coil::SERIES_PARAM].getValue()) : 0;
		const char* sn[3] = {"ALL", "NO 3RDS", "MÖBIUS"};
		for (int i = 0; i < 3; i++)
			kit::text(vg, title, SWITCH.x + 3.0f, SWITCH.y - 3.4f + 3.4f * i, 1.9f, sn[i], i == series ? INK : SUB, NVG_ALIGN_LEFT);
		kit::text(vg, title, FADER_X[3], ROW3_Y + 6.0f, 2.3f, "OUT L", kit::boxInk(kit::BRIGHT));
		kit::text(vg, title, FADER_X[4], ROW3_Y + 6.0f, 2.3f, "OUT R", kit::boxInk(kit::BRIGHT));
	}
};

// The strands (as in the plugin): harmonic n a wave across the width with 2·n^e waves, turned
// by its twist, as tall and thick as it is loud, flipped when Möbius makes it negative; the
// harmonics a series leaves out are dotted rest lines. n = 1 is orange.
struct CoilScreen : Widget {
	Coil* module = nullptr;

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1) return;
		NVGcontext* vg = args.vg;
		float w = box.size.x, h = box.size.y;
		float tau = 40.f, sigma = sigmaOf(0.75f), e = 1.f;
		int series = ALL;
		float gain[SHOWN], offset[SHOWN];
		if (module) {
			const CoilView& v = module->view;
			tau = v.tau;
			sigma = v.sigma;
			e = v.exponent;
			series = v.series;
			for (int k = 0; k < SHOWN; k++) {
				gain[k] = v.gain[k];
				offset[k] = v.offset[k];
			}
		}
		else {
			// The module browser: COIL at rest.
			for (int k = 0; k < SHOWN; k++) {
				gain[k] = std::pow(k + 1.f, -sigma);
				float o = -tau * std::log(k + 1.f) / TAU_F;
				offset[k] = o - std::floor(o);
			}
		}
		float peak = 1e-9f;
		for (int k = 0; k < SHOWN; k++) peak = std::max(peak, std::fabs(gain[k]));

		float left = mm2px(4.2f), right = w - mm2px(1.8f);
		float top = mm2px(1.6f), bot = h - mm2px(1.6f);
		float lane = (bot - top) / SHOWN;
		auto mono = kit::monoFont();
		nvgScissor(vg, 0, 0, w, h);
		const int POINTS = 200;
		for (int k = 0; k < SHOWN; k++) {
			float n = k + 1.f;
			float y0 = top + (k + 0.5f) * lane;
			bool there = seriesSign(series, k + 1) != 0.f;
			if (mono) kit::text(vg, mono, 2.4f, (y0) / mm2px(1.f), 1.4f, string::f("%d", k + 1).c_str(),
				k == 0 ? ORANGE : nvgRGB(110, 110, 116));
			if (!there) {
				for (float x = left; x < right; x += mm2px(1.4f)) {
					nvgBeginPath(vg);
					nvgMoveTo(vg, x, y0);
					nvgLineTo(vg, std::min(x + mm2px(0.5f), right), y0);
					nvgStrokeColor(vg, nvgRGBA(239, 235, 227, 60));
					nvgStrokeWidth(vg, 0.7f);
					nvgStroke(vg);
				}
				continue;
			}
			float hh = std::sqrt(std::fabs(gain[k]) / peak);
			float sign = gain[k] < 0.f ? -1.f : 1.f;
			float amp = lane * 0.46f * std::max(hh, 0.06f) * sign;
			float waves = 2.f * std::pow(n, e);
			nvgBeginPath(vg);
			for (int i = 0; i <= POINTS; i++) {
				float u = (float) i / POINTS;
				float x = left + u * (right - left);
				float y = y0 - amp * std::sin(TAU_F * (waves * u + offset[k]));
				if (i == 0) nvgMoveTo(vg, x, y);
				else nvgLineTo(vg, x, y);
			}
			NVGcolor c = k == 0 ? ORANGE : PAPER;
			if (k) c.a = 0.45f + 0.55f * hh;
			nvgStrokeColor(vg, c);
			nvgStrokeWidth(vg, 0.6f + 2.4f * hh);
			nvgLineJoin(vg, NVG_ROUND);
			nvgStroke(vg);
		}
		if (mono) {
			const char* sn[3] = {"", " · NO 3RDS", " · MÖBIUS"};
			std::string status = string::f("τ %.0f · σ %.2f%s", tau, sigma, sn[series < 0 || series > 2 ? 0 : series]);
			// A dark plate under the status so the strands don't run through it.
			nvgFontFaceId(vg, mono->handle);
			nvgFontSize(vg, mm2px(1.7f));
			float bounds[4];
			nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
			nvgTextBounds(vg, w - mm2px(1.6f), mm2px(2.2f), status.c_str(), nullptr, bounds);
			nvgBeginPath(vg);
			nvgRoundedRect(vg, bounds[0] - 3.f, bounds[1] - 1.f, bounds[2] - bounds[0] + 5.f, bounds[3] - bounds[1] + 2.f, 2.f);
			nvgFillColor(vg, nvgRGBA(11, 13, 14, 220));
			nvgFill(vg);
			kit::text(vg, mono, SCREEN_W - 1.6f, 2.2f, 1.7f, status.c_str(), nvgRGB(150, 150, 156), NVG_ALIGN_RIGHT);
		}
		nvgResetScissor(vg);
	}
};

struct CoilFader : app::SvgSlider {
	CoilFader(const char* handleFile) {
		setBackgroundSvg(Svg::load(asset::plugin(pluginInstance, "res/coil/fader.svg")));
		setHandleSvg(Svg::load(asset::plugin(pluginInstance, std::string("res/coil/") + handleFile)));
		Vec size = background->box.size;
		float travel = mm2px(TRAVEL);
		setHandlePosCentered(Vec(size.x / 2, size.y / 2 + travel), Vec(size.x / 2, size.y / 2 - travel));
		// The module browser has no module to place it: show it in the middle.
		handle->box.pos = minHandlePos.crossfade(maxHandlePos, 0.5f);
	}
};
struct OrangeFader : CoilFader {
	OrangeFader() : CoilFader("handle-orange.svg") {}
};
struct LightFader : CoilFader {
	LightFader() : CoilFader("handle-light.svg") {}
};
struct SpreadKnob : kit::Knob {
	SpreadKnob() : kit::Knob(kit::brightBg("70", "light"), kit::brightFg("70")) {}
};
struct SeriesSwitch : SvgSwitch {
	SeriesSwitch() {
		shadow->opacity = 0.f;
		for (int i = 0; i < 3; i++) addFrame(Svg::load(asset::plugin(pluginInstance, string::f("res/coil/series-%d.svg", i))));
	}
};

struct CoilMenuSlider : ui::Slider {
	explicit CoilMenuSlider(Quantity* q) {
		quantity = q;
		box.size.x = 200.f;
	}
};

struct CoilWidget : ModuleWidget {
	CoilWidget(Coil* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/COIL.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		CoilLabels* labels = createWidget<CoilLabels>(Vec(0, 0));
		labels->box.size = box.size;
		labels->module = module;
		addChild(labels);

		CoilScreen* screen = createWidget<CoilScreen>(mm2px(Vec(SCREEN_X, SCREEN_Y)));
		screen->box.size = mm2px(Vec(SCREEN_W, SCREEN_H));
		screen->module = module;
		addChild(screen);

		const int faders[5] = {Coil::TWIST_PARAM, Coil::SPIN_PARAM, Coil::BRIGHT_PARAM, Coil::STRETCH_PARAM, Coil::RIPPLE_PARAM};
		const int cvs[5] = {Coil::TWIST_INPUT, Coil::SPIN_INPUT, Coil::BRIGHT_INPUT, Coil::STRETCH_INPUT, Coil::RIPPLE_INPUT};
		for (int i = 0; i < 5; i++) {
			Vec at = mm2px(Vec(FADER_X[i], FADER_Y));
			if (i < 2) addParam(createParamCentered<OrangeFader>(at, module, faders[i]));
			else addParam(createParamCentered<LightFader>(at, module, faders[i]));
			addInput(createInputCentered<kit::Jack>(mm2px(Vec(FADER_X[i], CV_Y)), module, cvs[i]));
		}
		addInput(createInputCentered<kit::Jack>(mm2px(Vec(FADER_X[0], ROW2_Y)), module, Coil::VOCT_INPUT));
		addInput(createInputCentered<kit::Jack>(mm2px(Vec(FADER_X[1], ROW2_Y)), module, Coil::GATE_INPUT));
		addParam(createParamCentered<SpreadKnob>(mm2px(Vec(FADER_X[2], ROW2_Y)), module, Coil::ATTACK_PARAM));
		addParam(createParamCentered<SpreadKnob>(mm2px(Vec(FADER_X[3], ROW2_Y)), module, Coil::RELEASE_PARAM));
		addParam(createParamCentered<SpreadKnob>(mm2px(SPREAD), module, Coil::SPREAD_PARAM));
		addParam(createParamCentered<SeriesSwitch>(mm2px(SWITCH), module, Coil::SERIES_PARAM));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(FADER_X[3], ROW3_Y)), module, Coil::OUT_L_OUTPUT));
		addOutput(createOutputCentered<kit::Jack>(mm2px(Vec(FADER_X[4], ROW3_Y)), module, Coil::OUT_R_OUTPUT));
	}

	void appendContextMenu(Menu* menu) override {
		Coil* m = getModule<Coil>();
		menu->addChild(new MenuSeparator);
		for (int p : {Coil::DENSITY_PARAM, Coil::SWEEP_PARAM, Coil::TUNE_PARAM, Coil::OUTPUT_PARAM}) {
			menu->addChild(createMenuLabel(m->paramQuantities[p]->name));
			menu->addChild(new CoilMenuSlider(m->paramQuantities[p]));
		}
	}
};

Model* modelCoil = createModel<Coil, CoilWidget>("COIL");
