// Runs the WEIRD FUZZ module itself (src/WeirdFuzzModule.cpp) without Rack's window: its delay with and without
// x2, switching x2, 1-BIT and both sides, voices side by side, loudness, CV, silence, bad CV, the 10 V limit, poly, the panel's
// dragging and undo, CPU. Build and run lines: tests/README.md.
// The check starts Rack's engine and undo itself, which GCC refuses a plugin: these come before rack.hpp's rule.
#include <context.hpp>
#include <engine/Engine.hpp>
#include <history.hpp>
#undef PRIVATE
#include "../src/WeirdFuzzModule.cpp"
#include <chrono>
#include <cstdio>

Plugin* pluginInstance = nullptr;

static int failures = 0;
static void check(bool ok, const char* what, double got) {
	std::printf("%s  %-72s %.4f\n", ok ? "ok  " : "FAIL", what, got);
	if (!ok) failures++;
}
static const float SR = 48000.f;
typedef WeirdFuzz M;

struct Rig {
	std::unique_ptr<M> m;
	Module::ProcessArgs args;
	Rig() {
		m.reset(new M);
		m->resetEngines(SR);
		args.sampleRate = SR;
		args.sampleTime = 1.f / SR;
		args.frame = 0;
		m->outputs[0].channels = m->outputs[1].channels = 1; // as if patched
		m->inputs[M::IN_L_INPUT].channels = 1;
	}
	void set(int id, float v) { m->params[id].setValue(v); }
	void cv(int id, float v) {
		m->inputs[id].channels = 1;
		m->inputs[id].setVoltage(v);
	}
	float step(float in) {
		m->inputs[M::IN_L_INPUT].setVoltage(in);
		m->process(args);
		return m->outputs[0].getVoltage();
	}
	float right() { return m->outputs[1].getVoltage(); }
};
static float saw(float f, int i) { return 5.f * (2.f * (float) std::fmod((double) f * i / SR, 1.) - 1.f); }
static float pluckAt(int i) { return saw(110, i) * 0.4f * std::exp(-3.f * (i % 24000) / SR); }
static double db(double a, double b) { return 10. * std::log10(a / b); }

int main() {
	rack::random::init();
	contextSet(new Context);
	APP->engine = new engine::Engine;
	const int one = weirdfuzz::Engine::passLatency(SR);

	for (int two = 0; two < 2; two++) {
	  Rig r; r.set(M::TIGHT_PARAM, 0); r.set(M::CRUNCH_PARAM, 0); r.set(M::TWICE_PARAM, two);
	  double err = 0, all = 0; int late = one * (1 + two);
	  for (int i = 0; i < 72000; i++) { float y = r.step(3.f * std::sin(i * 0.05f)); if (i > 48000) { float x = 3.f * std::sin((i - late) * 0.05f); err += (y - x) * (y - x); all += x * x; } }
	  check(db(err, all) < -50, two ? "nothing turned up, x2: untouched, two passes late (dB)" : "nothing turned up: untouched, one pass late (dB)", db(err, all));
	  check(true, "...late (ms)", late / 48.); }
	{ // as Rack plays it is what the plugin plays, only sooner (levels aside: it is louder allowed)
	  Rig r; weirdfuzz::Engine plug(SR); Controls c; plug.settle(c); std::vector<float> a, b;
	  for (int i = 0; i < 144000; i++) { float x = pluckAt(i) * 0.5f; a.push_back(r.step(x)); b.push_back(5.f * plug.process(weirdfuzz::Frame(x / 5, x / 5), 2, c)[0]); }
	  double err = 0, all = 0; for (int i = 96000; i < 144000; i++) { err += std::pow(a[i - one] - b[i], 2); all += b[i] * b[i]; }
	  check(db(err, all) < -30, "as it opens: the plugin's sound, a pass sooner (difference, dB)", db(err, all)); }
	const char* names[6] = {"as it opens", "x2", "1-BIT", "x2 + 1-BIT + ORDER", "RESTART", "BACK"};
	for (int k = 0; k < 6; k++) {
	  Rig r; if (k == 1 || k == 3) r.set(M::TWICE_PARAM, 1); if (k == 2 || k == 3) r.set(M::BIT_PARAM, 1); if (k == 3) r.set(M::ORDER_PARAM, 60); if (k > 3) r.set(M::MODE_PARAM, k - 3);
	  wound::Weigh wt(SR); double z[2][2][2] = {}, a = 0, b = 0;
	  for (int i = 0; i < 192000; i++) { float x = pluckAt(i), y = r.step(x); double p = wt.run(z[0], x), q = wt.run(z[1], y); if (i > 96000) { a += p * p; b += q * q; } }
	  check(std::fabs(db(b, a)) < 2.5, (std::string("as loud as what goes in, ") + names[k] + " (dB)").c_str(), db(b, a)); }
	{ // x2 on and off while it plays: no part louder or quieter than 4 dB, no step bigger than the sound has
	  Rig r; float was = 0, still = 0, most = 0; double in = 0, out = 0, worst = 0;
	  for (int i = 0; i < 480000; i++) { bool sw = i >= 192000; if (sw) r.set(M::TWICE_PARAM, (i / 24000) % 2);
	    float x = saw(110, i) * 0.3f, y = r.step(x); (sw ? most : still) = std::max(sw ? most : still, i > 48000 ? std::fabs(y - was) : 0.f); was = y;
	    in += x * x; out += y * y; if (i % 4800 == 4799) { if (sw) worst = std::max(worst, std::fabs(db(out, in))); in = out = 0; } }
	  check(most < 1.6 * still, "x2 on and off: the largest step, times the largest without", most / still);
	  check(worst < 6, "...and the level stays (worst 0.1 s, dB, unweighted)", worst); }
	{ Rig r; r.set(M::TWICE_PARAM, 1); for (int i = 0; i < 48000; i++) r.step(pluckAt(i)); r.set(M::TWICE_PARAM, 0); for (int i = 0; i < 4800; i++) r.step(pluckAt(i));
	  check(r.m->engine[0]->warm == 0, "x2 off: the second pass sleeps", r.m->engine[0]->warm); }
	{ // both sides from one cable: worked out once, and again from ORDER on
	  Rig r; double diff = 0, far = 0; float was = 0, before = 0, at = 0; for (int i = 0; i < 96000; i++) { r.step(saw(110, i) * 0.4f); diff = std::max(diff, (double) std::fabs(r.m->outputs[0].getVoltage() - r.right())); before = std::max(before, i > 48000 ? std::fabs(r.right() - was) : 0.f); was = r.right(); }
	  check(diff == 0 && r.m->engine[0]->running == 1, "one cable in, ORDER 0: one side worked out, both the same (V)", diff);
	  r.set(M::ORDER_PARAM, 50); for (int i = 96000; i < 98400; i++) { r.step(saw(110, i) * 0.4f); at = std::max(at, std::fabs(r.right() - was)); was = r.right(); }
	  for (int i = 98400; i < 144000; i++) { r.step(saw(110, i) * 0.4f); far = std::max(far, (double) std::fabs(r.m->outputs[0].getVoltage() - r.right())); }
	  check(at < 1.3 * before, "...ORDER up: the right side joins without a step (times the sound's own)", at / before); check(far > 0.1, "...and ORDER is wide (V)", far); }
	{ // ORDER up with x2 on: the second pass has a right side at once
	  Rig r; r.set(M::TWICE_PARAM, 1); double l = 0, q = 0, least = 9;
	  for (int i = 0; i < 100800; i++) { if (i == 96000) r.set(M::ORDER_PARAM, 50); float y = r.step(saw(110, i) * 0.4f); l += y * y; q += r.right() * r.right(); if (i % 480 == 479) { if (i > 96000) least = std::min(least, std::sqrt(q / l)); l = q = 0; } }
	  check(least > 0.7, "...also with x2 on (the right side's least level, times the left's)", least); }
	{ // voices worked out side by side are what each would be alone, playing or silent
	  const int V = 5; std::vector<std::unique_ptr<Rig>> alone; Rig r; double diff = 0, all = 0; r.set(M::TWICE_PARAM, 1); r.set(M::ORDER_PARAM, 20); r.m->inputs[M::IN_L_INPUT].channels = r.m->inputs[M::CRUNCH_INPUT].channels = V;
	  for (int v = 0; v < V; v++) { alone.emplace_back(new Rig); alone[v]->set(M::TWICE_PARAM, 1); alone[v]->set(M::ORDER_PARAM, 20); }
	  for (int i = 0; i < 48000; i++) {
	    for (int v = 0; v < V; v++) { r.m->inputs[M::IN_L_INPUT].setVoltage((i / 6000 + v) % 3 ? saw(60 + 37 * v, i) * 0.5f : 0.f, v); r.m->inputs[M::CRUNCH_INPUT].setVoltage(v - 3.f, v); }
	    r.m->process(r.args);
	    for (int v = 0; v < V; v++) { Rig& a = *alone[v]; a.cv(M::CRUNCH_INPUT, v - 3.f); float y = a.step(r.m->inputs[M::IN_L_INPUT].getVoltage(v)); for (int o = 0; o < 2; o++) diff = std::max(diff, (double) std::fabs(a.m->outputs[o].getVoltage() - r.m->outputs[o].getVoltage(v))); all += y * y; } }
	  check(diff == 0 && all > 1000, "five voices at once: each exactly as alone (V)", diff); }
	{ Rig r; float v[4] = {3.f, 0, 0, 0}; r.set(M::SPOT_PARAM, 90);
	  check(std::fabs(r.m->controls(v, 0, 0, 0, 100).spot - 0.2f) < 1e-4, "SPOT CV goes round: 90 % + 3 V", r.m->controls(v, 0, 0, 0, 100).spot);
	  r.set(M::MODE_PARAM, 1); v[0] = 1.f; check(std::fabs(r.m->controls(v, 0, 0, 0, 100).speed - 1.9f) < 1e-4, "...RESTART 1.6x + 1 V", r.m->controls(v, 0, 0, 0, 100).speed);
	  v[1] = 1.f; v[2] = 5.f; v[3] = 2.f; Controls k = r.m->controls(v, 12, 1, 10, 100);
	  check(k.crunch == 14.f && std::fabs(k.bitRate - 8000.f) < 1 && std::fabs(k.order - 0.3f) < 1e-5, "CRUNCH, 1-BIT and ORDER CV (Hz)", k.bitRate); }
	for (int k = 0; k < 2; k++) {
	  Rig r; if (k) { r.set(M::TWICE_PARAM, 1); r.set(M::BIT_PARAM, 1); r.set(M::ORDER_PARAM, 100); r.set(M::CRUNCH_PARAM, 20); }
	  float worst = 0; for (int i = 0; i < 48000; i++) r.step(saw(110, i)); for (int i = 0; i < 96000; i++) { float y = r.step(0); if (i > 0.26f * SR) worst = std::max(worst, std::fabs(y)); }
	  check(worst == 0.f, k ? "silence in, silence out, everything up (V)" : "silence in, silence out (V)", worst); }
	{ Rig r; bool ok = true; float top = 0; // everything wild, with NaN and infinity on every jack
	  for (int i = 0; i < M::INPUTS_LEN; i++) r.m->inputs[i].channels = 1;
	  for (int i = 0; i < 300000; i++) {
	    for (int k = 0; k < M::INPUTS_LEN; k++) r.m->inputs[k].setVoltage(i % 5000 == k ? NAN : i % 7000 == k ? INFINITY : 24.f * (random::uniform() - 0.5f));
	    if (i % 3000 == 0) for (int k = 0; k < M::PARAMS_LEN; k++) { ParamQuantity* q = r.m->paramQuantities[k]; q->setImmediateValue(q->getMinValue() + random::uniform() * q->getRange()); }
	    r.m->process(r.args);
	    for (int o = 0; o < 2; o++) { float v = r.m->outputs[o].getVoltage(); ok = ok && std::isfinite(v); top = std::max(top, std::fabs(v)); }
	  }
	  check(ok, "noise, NaN and infinity on every jack, all knobs: stays finite", ok); check(top <= 10.001f, "...and never over 10 V", top);
	  for (int i = 0; i < M::INPUTS_LEN; i++) r.m->inputs[i].channels = 0; r.m->inputs[M::IN_L_INPUT].channels = 1; r.set(M::MIX_PARAM, 100); r.set(M::BIT_PARAM, 0);
	  double e = 0; for (int i = 0; i < 48000; i++) { float y = r.step(saw(110, i)); e += y * y / 48000; } check(e > 0.5, "...and it still sounds after (V rms)", std::sqrt(e)); }
	{ // the panel: dragging, clicking, undo
	  Rig r; r.m->id = 7; APP->engine->addModule(r.m.get()); APP->history = new history::State; widget::EventContext ec;
	  FuzzWord w; w.module = r.m.get(); w.paramId = M::CRUNCH_PARAM; w.ids = {M::CRUNCH_PARAM}; w.word = fuzzwords::W_CRUNCH; w.r = Rect(Vec(), mm2px(Vec(40, 10)));
	  w.x = w.place(r.m->shown(false)); w.move(Vec(8, 0)); check(std::fabs(r.m->params[M::CRUNCH_PARAM].getValue() - 16.f) < 0.01, "a word follows the mouse: a fifth of its width (dB)", r.m->params[M::CRUNCH_PARAM].getValue());
	  FuzzWord q; q.module = r.m.get(); q.paramId = M::SPEED_PARAM; q.ids = {M::SPEED_PARAM}; q.word = fuzzwords::W_RESTART; q.r = w.r; q.x = q.place(r.m->shown(false));
	  q.move(Vec(-100, 0)); check(r.m->params[M::SPEED_PARAM].getValue() == 4.f, "RESTART far left: 4x", r.m->params[M::SPEED_PARAM].getValue()); q.move(Vec(200, 0)); check(r.m->params[M::SPEED_PARAM].getValue() == 1.f, "RESTART far right: 1x", r.m->params[M::SPEED_PARAM].getValue());
	  FuzzWord b; b.module = r.m.get(); b.paramId = M::RATE_PARAM; b.ids = {M::RATE_PARAM, M::BIT_PARAM}; b.word = fuzzwords::W_BIT; b.r = w.r;
	  widget::Widget::DragStartEvent s; s.context = &ec; s.button = GLFW_MOUSE_BUTTON_LEFT; widget::Widget::DragEndEvent e; e.context = &ec; e.button = GLFW_MOUSE_BUTTON_LEFT;
	  b.onDragStart(s); b.onDragEnd(e); check(r.m->params[M::BIT_PARAM].getValue() == 1.f, "a click on 1-BIT: on", r.m->params[M::BIT_PARAM].getValue());
	  APP->history->undo(); check(r.m->params[M::BIT_PARAM].getValue() == 0.f, "...undo: off", r.m->params[M::BIT_PARAM].getValue());
	  Blocks bl; size_t n = 0; for (float rows = 8; rows <= 38; rows += 0.37f) { bl.make(fuzzwords::W_BIT, 2.9f, rows); n = std::max(n, bl.ink.size()); for (auto& i : bl.ink) if (i.pos.x < 0 || i.pos.x + i.size.x > 1.0001f || i.pos.y + i.size.y > 1.0001f || i.size.x <= 0 || i.size.y <= 0) n = 1 << 20; }
	  check(n > 50 && n < 5000, "1-BIT's blocks stay inside the word (most at once)", n);
	  APP->engine->removeModule(r.m.get()); }
	const char* cpu[6] = {"CPU as it opens, one cable in (% of a core)", "CPU, stereo in", "CPU, stereo in, x2 + 1-BIT + ORDER", "CPU, 16 channels, one side", "CPU, 16 stereo channels, everything", "CPU, silence, after a while"};
	const double most[6] = {3, 4, 8, 36, 110, 1};
	for (int k = 0; k < 6; k++) { double pc = 1e9; for (int again = 0; again < 3; again++) { // (the best of three: other programs run too)
	  Rig r; bool poly = k == 3 || k == 4, all = k == 2 || k == 4; int ch = poly ? 16 : 1, n = poly ? 24000 : 96000;
	  r.m->inputs[M::IN_L_INPUT].channels = ch; if (k == 1 || all) r.m->inputs[M::IN_R_INPUT].channels = ch; if (k == 3) r.m->outputs[1].channels = 0;
	  if (all) { r.set(M::TWICE_PARAM, 1); r.set(M::BIT_PARAM, 1); r.set(M::ORDER_PARAM, 60); }
	  if (k == 5) { for (int i = 0; i < 48000; i++) r.step(saw(55, i)); for (int i = 0; i < 96000; i++) r.step(0); }
	  auto t0 = std::chrono::steady_clock::now();
	  for (int i = 0; i < n; i++) { for (int c = 0; c < ch; c++) { r.m->inputs[M::IN_L_INPUT].setVoltage(k == 5 ? 0.f : saw(55.f * (c + 1), i), c); r.m->inputs[M::IN_R_INPUT].setVoltage(k == 5 ? 0.f : saw(41.f * (c + 1), i), c); } r.m->process(r.args); if (k == 3) r.m->outputs[1].channels = 0; }
	  pc = std::min(pc, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() * 100 * SR / n); }
	  check(pc < most[k], cpu[k], pc);
	}
	std::printf(failures ? "\n%d FAILED\n" : "\nall ok\n", failures);
	std::fflush(stdout);
	_Exit(failures ? 1 : 0);
}
