// Runs the RASTER and RASTER X4 modules themselves (src/RasterModule.cpp) without Rack's window: the plugin's
// engine inside them, delay, mono and stereo, knobs, CV, clock, silence, bad CV, the 10 V limit, sample rates, save and
// load, an old patch, the panel's handles, bars, typing and undo, CPU. Build and run lines: tests/README.md.
#include <context.hpp>
#include <engine/Engine.hpp>
#include <history.hpp>
#undef PRIVATE
#include "../src/RasterModule.cpp"
#include <chrono>
#include <cstdio>

Plugin* pluginInstance = nullptr;

static int failures = 0;
static void check(bool ok, const std::string& what, double got) {
	std::printf("%s  %-84s %.4f\n", ok ? "ok  " : "FAIL", what.c_str(), got);
	if (!ok) failures++;
}
static double db(double a, double b) { return 10. * std::log10(std::max(a, 1e-30) / std::max(b, 1e-30)); }

template <class M>
struct Rig {
	std::unique_ptr<M> m;
	const Ids ids = M::where();
	Module::ProcessArgs args;
	explicit Rig(float sr = 48000.f) {
		m.reset(new M);
		args.sampleRate = sr;
		args.sampleTime = 1.f / sr;
		args.frame = 0;
		m->outputs[0].channels = m->outputs[1].channels = 1;  // as if patched
		m->inputs[ids.inL].channels = 1;
	}
	void set(int id, float v) { m->params[id].setValue(v); }
	float get(int id) { return m->params[id].getValue(); }
	void cv(int id, float v) {
		m->inputs[id].channels = 1;
		m->inputs[id].setVoltage(v);
	}
	float step(float in) {
		m->inputs[ids.inL].setVoltage(in);
		m->process(args);
		return m->outputs[0].getVoltage();
	}
	float right() { return m->outputs[1].getVoltage(); }
	void slot(int i, int fx, float a, float b, float mix = 1.f) {
		set(ids.effect + i, fx);
		set(ids.a + i, a);
		set(ids.b + i, b);
		set(ids.mix + i, mix);
	}
};
static float pluck(int i, float sr = 48000.f, float f = 110.f) {
	double t = i / (double) sr, d = std::fmod(t, 0.25), x = 0;
	for (int h = 1; h < 12; h++) x += std::sin(2 * M_PI * f * (1 + (int) (t * 4) % 3 * 0.5) * h * d) / h * std::exp(-d * (3 + h));
	return (float) (2.0 * x);
}

template <class M>
static void both(const std::string& name, float cpuOne, float cpuStereo) {
	const Ids ids = M::where();
	const int S = M().slots;
	{  // as it opens
		M m;
		check(m.params[ids.effect].getValue() == SHEAR && std::fabs(m.params[ids.a].getValue() - .72f) < 1e-6, name + " opens on Shear, a slant that can be heard", m.params[ids.a].getValue());
		m.params[ids.a].setValue(.1f);
		m.onReset(Module::ResetEvent());
		check(std::fabs(m.params[ids.a].getValue() - .72f) < 1e-6, "...Initialize brings that back", m.params[ids.a].getValue());
	}
	{  // nothing patched
		Rig<M> r;
		r.m->inputs[ids.inL].channels = 0;
		float top = 0;
		for (int i = 0; i < 48000; i++) {
			r.m->process(r.args);
			top = std::max(top, std::fabs(r.m->outputs[0].getVoltage()));
		}
		check(top == 0.f, name + ", nothing patched: silent (V)", top);
	}
	for (int q = 0; q < 2; q++) {  // every slot empty: the sound comes back, late by what the panel says
		Rig<M> r;
		r.set(ids.quality, q);
		for (int i = 0; i < S; i++) r.slot(i, OFF, .5f, .5f);
		const int late = r.m->latency(q ? 2048 : 1024, 48000.f);
		std::vector<float> x, y;
		for (int i = 0; i < 96000; i++) x.push_back(2.f * std::sin(2 * M_PI * 440 * i / 48000.) * (i / 12000 % 2)), y.push_back(r.step(x.back()));
		double best = -1e9;
		int at = 0;
		for (int d = late - 300; d <= late + 300; d += 4) {
			double c = 0;
			for (int i = 48000; i < 96000; i += 3) c += std::fabs(y[i]) * std::fabs(x[i - d]);
			if (c > best) best = c, at = d;
		}
		double e = 0, f = 0;
		for (int i = 48000; i < 96000; i++) e += y[i] * y[i], f += x[i - late] * x[i - late];
		check(std::abs(at - late) < 60, name + (q ? ", Sharp" : ", Fast") + ": as late as it says (samples off)", at - late);
		check(true, "...which is (ms)", late / 48.);
		check(std::fabs(db(e, f)) < 1.0, "...and as loud (dB)", db(e, f));
	}
	{  // one cable = both outs the same; the right side joins later, alone
		Rig<M> r;
		double diff = 0, right = 0;
		for (int i = 0; i < 48000; i++) {
			r.step(pluck(i));
			diff = std::max(diff, (double) std::fabs(r.m->outputs[0].getVoltage() - r.right()));
		}
		check(diff == 0, name + ", one cable in: both outs the same (V)", diff);
		diff = 0;
		Rig<M> alone;  // the left side doesn't hear the right one, but for the limiter, which stays idle here
		for (int i = 0; i < 48000; i++) alone.step(pluck(i));
		r.m->inputs[ids.inR].channels = 1;
		for (int i = 48000; i < 144000; i++) {
			r.m->inputs[ids.inR].setVoltage(0.5f * std::sin(i * 0.05f));
			float a = alone.step(pluck(i)), b = r.step(pluck(i));
			diff = std::max(diff, (double) std::fabs(a - b));
			if (i > 96000) right += r.right() * r.right() / 48000;
		}
		check(diff < 1e-5, "...IN R patched while it plays: the left side doesn't notice (V)", diff);
		check(std::fabs(std::sqrt(right) - .354) < .12, "...and the right side plays its own sound (V rms)", std::sqrt(right));
	}
	{  // CV is the knob: slot by slot, 1 V = a tenth; the effect 1 V = 1.6 steps
		Rig<M> r;
		bool ok = true;
		for (int i = 0; i < S; i++) {
			r.slot(i, 3, .2f, .3f, .4f);
			r.cv(ids.effectIn + i, 2.5f);
			r.cv(ids.aIn + i, 1.f);
			r.cv(ids.bIn + i, -1.f);
			r.cv(ids.mixIn + i, 3.f);
		}
		for (int i = 0; i < S; i++) {
			SlotSettings s = r.m->settings(i, true), k = r.m->settings(i, false);
			ok = ok && s.fx == 7 && std::fabs(s.a - .3f) < 1e-6 && std::fabs(s.b - .2f) < 1e-6 && std::fabs(s.amount - .7f) < 1e-6 && k.fx == 3 && k.a == .2f;
			r.cv(ids.effectIn + i, 10.f);
			r.set(ids.effect + i, 0);
			ok = ok && r.m->settings(i, true).fx == 15;
			r.cv(ids.effectIn + i, 1e30f);
			ok = ok && r.m->settings(i, true).fx == 15;
			r.cv(ids.effectIn + i, NAN);
			ok = ok && r.m->settings(i, true).fx == 0;
		}
		check(ok, name + ", CV on Effect, both knobs and Mix, of every slot", ok);
	}
	{  // the clock: 1/16 pulses at 150 BPM
		Rig<M> r;
		r.m->inputs[ids.clockIn].channels = 1;
		for (int i = 0; i < 96000; i++) {
			r.m->inputs[ids.clockIn].setVoltage(i % 4800 < 100 ? 10.f : 0.f);
			r.step(0);
		}
		check(std::fabs(r.m->colsPerBeat - 48000 * 60 / 150. / 256) < .1, name + ", CLOCK sets the tempo (columns a beat at 150 BPM)", r.m->colsPerBeat);
		r.m->inputs[ids.clockIn].channels = 0;
		r.set(ids.tempo, 60);
		for (int i = 0; i < 4800; i++) r.step(0);
		check(std::fabs(r.m->colsPerBeat - 48000 / 256.) < .1, "...unpatched: the menu's 60 BPM", r.m->colsPerBeat);
	}
	{  // the jack and the button both make Datamosh start a new key
		Rig<M> r;
		uint32_t a = r.m->in.mosh;
		r.cv(ids.moshIn, 0.f), r.step(0);
		r.cv(ids.moshIn, 10.f), r.step(0), r.step(0);
		r.set(ids.mosh, 1.f), r.step(0), r.step(0);
		check(r.m->in.mosh - a == 2, name + ", Mosh jack and button: one key each", r.m->in.mosh - a);
	}
	{  // silence in, silence out, for every effect after sound (Feedback and Blur short enough to be over by then)
		double worst = 0;
		int which = 0;
		for (int fx = 1; fx < FX_COUNT; fx++) {
			Rig<M> r;
			for (int i = 0; i < S; i++) r.slot(i, i == 0 ? fx : OFF, fx == BLUR ? .3f : fx == FEEDBACK ? .2f : .7f, fx == FEEDBACK ? .3f : .6f);
			for (int i = 0; i < 24000; i++) r.step(pluck(i));
			double top = 0;
			for (int i = 0; i < 48000 * 8; i++) {
				float y = r.step(0);
				if (i > 48000 * 7) top = std::max(top, (double) std::fabs(y));
			}
			if (top > worst) worst = top, which = fx;
		}
		check(worst < 5e-4, name + ", every effect: silence after sound, 7 s on (V, worst: " + FX_NAMES[which] + ")", worst);
	}
	for (float sr : {8000.f, 44100.f, 96000.f, 192000.f, 768000.f}) {
		Rig<M> r(sr);
		bool ok = true;
		double e = 0;
		const int n = (int) std::min(sr * 4.f, 600000.f);
		for (int i = 0; i < n; i++) {
			float y = r.step(pluck(i, sr));
			ok = ok && std::isfinite(y);
			e += y * y / n;
		}
		check(ok && e > .01, name + string::f(", %.1f kHz: plays (V rms)", sr / 1000), std::sqrt(e));
	}
	{  // everything wild, with NaN and infinity on every jack
		Rig<M> r;
		bool ok = true;
		float top = 0;
		const int ins = r.m->inputs.size(), pars = r.m->params.size();
		for (int i = 0; i < ins; i++) r.m->inputs[i].channels = 1;
		for (int i = 0; i < 480000; i++) {
			for (int k = 0; k < ins; k++) r.m->inputs[k].setVoltage(i % 5000 == k ? NAN : i % 7000 == k ? INFINITY : 40.f * (random::uniform() - 0.5f));
			if (i % 3000 == 0)
				for (int k = 0; k < pars; k++) {
					ParamQuantity* q = r.m->paramQuantities[k];
					float u = random::uniform();
					if (k != ids.quality || i % 60000 == 0) q->setImmediateValue(q->getMinValue() + (u < .2f ? 0.f : u > .8f ? 1.f : random::uniform()) * q->getRange());
				}
			r.m->process(r.args);
			for (int o = 0; o < 2; o++) {
				float v = r.m->outputs[o].getVoltage();
				ok = ok && std::isfinite(v);
				top = std::max(top, std::fabs(v));
			}
		}
		check(ok, name + ", noise, NaN and infinity on every jack, all knobs: stays finite", ok);
		check(top <= 10.f, "...and never over 10 V", top);
		for (int i = 0; i < ins; i++) r.m->inputs[i].setVoltage(0.f), r.m->inputs[i].channels = 0;  // (as Rack unplugs)
		r.m->inputs[ids.inL].channels = 1;
		for (int i = 0; i < S; i++) r.slot(i, OFF, .5f, .5f);
		r.set(ids.output, 0);
		if (ids.mixAll >= 0) r.set(ids.mixAll, 1);
		double e = 0;
		for (int i = 0; i < 96000; i++) {
			float y = r.step(pluck(i));
			if (i > 48000) e += y * y / 48000;
		}
		check(e > .1, "...and it still sounds after (V rms)", std::sqrt(e));
	}
	{  // save and load, through the patch's JSON
		Rig<M> r, s;
		r.m->id = 5, s.m->id = 6;
		for (int k = 0; k < (int) r.m->params.size(); k++) {
			ParamQuantity* q = r.m->paramQuantities[k];
			q->setValue(q->getMinValue() + .63f * q->getRange());
		}
		json_t* j = r.m->paramsToJson();
		s.m->paramsFromJson(j);
		bool ok = true;
		for (int k = 0; k < (int) r.m->params.size(); k++) ok = ok && (k == ids.mosh || std::fabs(r.get(k) - s.get(k)) < 1e-5);
		check(ok, name + ", every knob saved and loaded", ok);
		json_decref(j);
	}
	{  // a handle, a bar, a click, undo
		Rig<M> r;
		r.m->id = 7;
		APP->engine->addModule(r.m.get());
		APP->history = new history::State;
		const Look& l = S == 1 ? LOOK_1 : LOOK_4;
		Bar b;
		b.module = r.m.get(), b.paramId = ids.b, b.l = l, b.which = 1, b.strip = Rect(Vec(), Vec(40, 2));
		b.begin(), b.move(Vec(10, 0));
		check(std::fabs(r.get(ids.b) - .75f) < 1e-5, name + ", a bar goes as far as the mouse", r.get(ids.b));
		r.set(ids.b, .5f);
		double worst = 0;
		for (int fx = 1; fx < FX_COUNT; fx++)
			for (int k = 0; k < 2; k++) {
				// Taken to where it stands at another value, the handle gives (nearly) that value.
				r.slot(0, fx, .3f, .45f);
				Grip g;
				g.module = r.m.get(), g.paramId = (k == 0 ? ids.a : ids.b), g.l = l, g.which = k;
				handles::P p, to;
				const float goal = .6f;
				if (!handles::grip(fx, k, .3f, .45f, timeOf(r.m.get(), l), p)) continue;
				handles::grip(fx, k, k == 0 ? goal : .3f, k == 1 ? goal : .45f, timeOf(r.m.get(), l), to);
				g.at = k == 0 ? .3f : .45f;
				g.begin();
				for (int i = 0; i < 20; i++) g.move(Vec((to.x - p.x) * g.cell().x / 20, (to.y - p.y) * g.cell().y / 20));
				handles::P is;
				handles::grip(fx, k, r.get(ids.a), r.get(ids.b), timeOf(r.m.get(), l), is);
				const bool byFeel = (fx == SHEAR) || (fx == SWIRL && k == 0) || (fx == SHIFT && k == 0);  // (their own speed)
				double miss = byFeel ? 0 : std::hypot(is.x - to.x, is.y - to.y);
				if (miss > worst) worst = miss;
				if (byFeel && r.get(g.paramId) == (k == 0 ? .3f : .45f) && fx != SHIFT) worst = 1e9;
			}
		check(worst < 8, "...every handle follows the mouse (cells off at worst; loops snap)", worst);
		r.slot(0, SHEAR, .5f, .5f);
		EffectName n;
		n.module = r.m.get(), n.paramId = ids.effect, n.l = l, n.arrows = 30.f, n.box.size = mm2px(Vec(39, 6.8f));
		n.click(Vec(36, 5));
		check(r.get(ids.effect) == SHEAR + 1, "...the down arrow: the next effect", r.get(ids.effect));
		APP->history->undo();
		check(r.get(ids.effect) == SHEAR, "...undo: back", r.get(ids.effect));
		Quality q;
		q.module = r.m.get(), q.paramId = ids.quality, q.l = l, q.stacked = S > 1, q.box.size = mm2px(Vec(24, 19.6f));
		q.click(Vec(2, 2));
		check(r.get(ids.quality) == 0.f, "...a click on Fast", r.get(ids.quality));
		// typing, in the effect's own units
		struct { int fx, which; const char* s; } typed[] = {{SHIFT, 0, "7 st"}, {SHIFT, 0, "-12"}, {MIRROR, 0, "2 kHz"}, {SHEAR, 0, "lows 20"}, {SHEAR, 0, "highs 44 %"}, {MASK, 0, "2 bars"},
			{FEEDBACK, 0, "1/8"}, {EDGE, 1, "time"}, {ROTATE, 0, "-30"}, {PIXELSORT, 0, "-40 dB"}, {BLUR, 0, "300"}};
		for (auto& t : typed) {
			r.slot(0, t.fx, .5f, .5f);
			SlotQuantity* p = static_cast<SlotQuantity*>(r.m->paramQuantities[t.which == 0 ? ids.a : ids.b]);
			p->setDisplayValueString(t.s);
			std::string got = p->getDisplayValueString();
			std::string digits(t.s);
			digits = digits.substr(0, digits.find_last_of("0123456789") + 1);
			if (digits.empty()) digits = t.s;
			check(got.find(digits) != std::string::npos, "...typing \"" + std::string(t.s) + "\" gives \"" + got + "\"", p->getValue());
		}
		APP->engine->removeModule(r.m.get());
	}
	for (int k = 0; k < 4; k++) {
		double pc = 1e9;
		for (int again = 0; again < 3; again++) {  // (the best of three: other programs run too)
			Rig<M> r;
			const int fx[4] = {BLUR, SWIRL, FEEDBACK, SHARPEN};
			for (int i = 0; i < S && k > 0; i++) r.slot(i, fx[i], .9f, .6f);
			if (k == 2) r.m->inputs[ids.inR].channels = 1;
			auto t0 = std::chrono::steady_clock::now();
			const int n = 144000;
			for (int i = 0; i < n; i++) {
				float x = k == 3 ? 0.f : pluck(i % 24000);
				r.m->inputs[ids.inR].setVoltage(-x);
				r.step(x);
			}
			double all = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
			t0 = std::chrono::steady_clock::now();
			volatile float sink = 0;
			for (int i = 0; i < n && k != 3; i++) sink = sink + pluck(i % 24000);
			all -= std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
			pc = std::min(pc, all * 100 * 48000 / n);
		}
		const char* what[4] = {", CPU as it opens (% of a core)", ", CPU, heavy effects, mono", ", CPU, heavy effects, stereo", ", CPU, silence"};
		check(pc < (k == 2 ? cpuStereo : cpuOne), name + what[k], pc);
	}
}

int main(int argc, char** argv) {
	rack::random::init();
	contextSet(new Context);
	APP->engine = new engine::Engine;
	const bool one = argc < 2 || argv[1][0] == '1', four = argc < 2 || argv[1][0] == '4';
	if (one) both<Raster>("RASTER", 6, 12);
	if (one) {  // the same knobs as the first RASTER module had, so its patches open
		Raster m;
		json_t* j = json_loads("[{\"id\":0,\"value\":9},{\"id\":1,\"value\":0.31},{\"id\":2,\"value\":0.62},{\"id\":3,\"value\":0.8},{\"id\":5,\"value\":0},{\"id\":6,\"value\":2},{\"id\":7,\"value\":-3.5},{\"id\":8,\"value\":98},{\"id\":9,\"value\":3}]", 0, nullptr);
		m.paramsFromJson(j);
		SlotSettings s = m.settings(0, false);
		check(s.fx == 9 && std::fabs(s.a - .31f) < 1e-6 && std::fabs(s.b - .62f) < 1e-6 && std::fabs(s.amount - .8f) < 1e-6 && m.params[Raster::QUALITY_PARAM].getValue() == 0.f
			&& m.params[Raster::STAMP_PARAM].getValue() == 2.f && m.params[Raster::OUTPUT_PARAM].getValue() == -3.5f && m.params[Raster::TEMPO_PARAM].getValue() == 98.f && m.params[Raster::PULSE_PARAM].getValue() == 3.f,
			"RASTER, a patch of the old module opens with its settings", s.fx);
	}
	if (four) {
		both<RasterX4>("RASTER X4", 9, 18);
		typedef Rig<RasterX4> R;
		const Ids ids = RasterX4::where();
		{  // slots in a row are RASTER's: X4 with one slot in use is RASTER with that effect, a look-ahead per slot later
			R r;
			Rig<Raster> s;
			r.slot(0, SHIFT, .7f, .5f);
			s.slot(0, SHIFT, .7f, .5f);
			const int more = r.m->latency(2048, 48000.f) - s.m->latency(2048, 48000.f);
			std::vector<float> a, b;
			for (int i = 0; i < 144000; i++) a.push_back(r.step(pluck(i))), b.push_back(s.step(pluck(i)));
			double e = 0, f = 0;
			for (int i = 48000; i < 144000; i++) e += a[i] * a[i], f += b[i - more] * b[i - more];
			check(std::fabs(db(e, f)) < 0.5, "RASTER X4, one slot in use: as loud as RASTER (dB)", db(e, f));
			check(true, "...and later by (ms)", more / 48.);
		}
		{  // Mix all at 0: the sound as it came in, bit by bit, only late
			R r;
			r.set(ids.mixAll, 0);
			r.slot(1, ROTATE, .9f, .5f);
			const int late = r.m->latency(2048, 48000.f);
			double worst = 0;
			std::vector<float> x;
			for (int i = 0; i < 48000; i++) {
				x.push_back(pluck(i));
				float y = r.step(x.back());
				if (i >= late) worst = std::max(worst, (double) std::fabs(y - x[i - late]));
			}
			check(worst < 1e-5, "RASTER X4, Mix all at 0: what came in, exactly as late as the edits (V off)", worst);
		}
		{  // Mix all moved while it plays: no click
			R r;
			float was = 0, still = 0, most = 0;
			for (int i = 0; i < 192000; i++) {
				if (i >= 96000) r.set(ids.mixAll, i / 12000 % 2), r.set(ids.output, i / 12000 % 2 ? 0.f : -6.f);
				float y = r.step(3.f * std::sin(i * .02f));
				if (i > 48000) (i < 96000 ? still : most) = std::max(i < 96000 ? still : most, std::fabs(y - was));
				was = y;
			}
			check(most < 1.6 * still, "RASTER X4, Mix all and Output jump: the largest step, times the sound's own", most / still);
		}
		{  // a slot off = empty; the four in their order
			R r, s;
			r.slot(0, SHEAR, .7f, .5f), r.slot(1, BLUR, .7f, .5f), r.set(ids.on + 1, 0);
			s.slot(0, SHEAR, .7f, .5f);
			double off = 0, order = 0;
			for (int i = 0; i < 72000; i++) off = std::max(off, (double) std::fabs(r.step(pluck(i)) - s.step(pluck(i))));
			check(off == 0, "RASTER X4, a slot off is as if empty (V off)", off);
			R a, b;
			a.slot(0, SHIFT, .7f, .5f), a.slot(1, MIRROR, .5f, .5f), b.slot(0, MIRROR, .5f, .5f), b.slot(1, SHIFT, .7f, .5f);
			for (int i = 0; i < 72000; i++) order = std::max(order, (double) std::fabs(a.step(pluck(i)) - b.step(pluck(i))));
			check(order > .1, "...and two effects the other way round sound different (V)", order);
		}
		{  // Output, up to the limiter
			R r;
			r.slot(0, OFF, .5f, .5f);
			r.set(ids.output, 24);
			float top = 0, least = 1;
			for (int i = 0; i < 96000; i++) {
				top = std::max(top, std::fabs(r.step(pluck(i))));
				least = std::min(least, r.m->limited.load());
			}
			check(top <= 10.f && top > 3.f, "RASTER X4, Output +24 dB: held by the limiter (V)", top);
			check(least < .5f, "...and the panel is told so (dB)", 20 * std::log10(least));
			r.set(ids.output, 0), r.cv(ids.outputIn, 1.f), r.cv(ids.mixAllIn, -4.f);
			check(std::fabs(r.m->output(true) - 4.8f) < 1e-5 && std::fabs(r.m->mixAll(true) - .6f) < 1e-6, "...CV on Output and Mix all (dB)", r.m->output(true));
		}
	}
	std::printf(failures ? "\n%d FAILED\n" : "\nall ok\n", failures);
	std::fflush(stdout);
	_Exit(failures ? 1 : 0);
}
