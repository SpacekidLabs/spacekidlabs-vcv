// Runs the COIL module itself (src/CoilModule.cpp) without Rack's window: level, the gate and
// resting channels, mono V/OCT under a poly gate, bad CV, and CPU. Build and run: tests/README.md.
#include "../src/CoilModule.cpp"
#include <chrono>
#include <cstdio>

Plugin* pluginInstance = nullptr;

static int failures = 0;
static void check(bool ok, const char* what, double got) {
	std::printf("%s  %-62s %.4f\n", ok ? "ok  " : "FAIL", what, got);
	if (!ok) failures++;
}

static const float SR = 48000.f;
typedef Coil M;

struct Rig {
	std::unique_ptr<M> m;
	Module::ProcessArgs args;
	Rig() {
		m.reset(new M);
		args.sampleRate = SR;
		args.sampleTime = 1.f / SR;
		args.frame = 0;
		m->outputs[0].channels = m->outputs[1].channels = 1; // as if patched
	}
	void in(int id, float v, int channels = 1) {
		m->inputs[id].channels = channels;
		for (int c = 0; c < channels; c++) m->inputs[id].setVoltage(v, c);
	}
	// The loudest volt over n samples, on both outs and every channel
	float run(int n) {
		float top = 0.f;
		for (int i = 0; i < n; i++) {
			m->process(args);
			for (int o = 0; o < 2; o++)
				for (int c = 0; c < m->outputs[o].getChannels(); c++) {
					float v = m->outputs[o].getVoltage(c);
					if (!std::isfinite(v)) return INFINITY;
					top = std::max(top, std::fabs(v));
				}
		}
		return top;
	}
	double cpu(int n) {
		double best = 1e9;
		for (int rep = 0; rep < 8; rep++) {
			auto t0 = std::chrono::steady_clock::now();
			for (int i = 0; i < n; i++) m->process(args);
			best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() * SR / n * 100);
		}
		return best;
	}
};

int main() {
	rack::random::init();
	contextSet(new Context);
	APP->engine = new engine::Engine;

	{ Rig r; float v = r.run(48000); check(v > 2 && v <= 8, "as it opens: it drones, under 8 V (V)", v); }
	{ Rig r; r.m->params[M::OUTPUT_PARAM].setValue(12.f); r.m->params[M::BRIGHT_PARAM].setValue(1.f); float v = r.run(48000); check(v <= 8.0001f, "Output +12 dB, full Bright: the ceiling holds 8 V (V)", v); }
	{ Rig r; r.in(M::GATE_INPUT, 0.f); r.run(48000 * 2); float v = r.run(4800); check(v == 0.f, "gate low: silent (V)", v);
#ifndef OLD
	  check(r.m->resting[0], "...and the channel rests", r.m->resting[0]);
	  // Twist moved 100 rad while resting: the note that follows starts on pitch, without a chirp.
	  r.in(M::TWIST_INPUT, 10.f); r.in(M::GATE_INPUT, 10.f); r.run(1);
	  float want = 2.f * dsp::FREQ_C4 / SR; check(std::fabs(r.m->osc[0].inc[1] / want - 1.f) < 1e-3, "twist moved while resting: harmonic 2 on pitch (ratio)", r.m->osc[0].inc[1] / want);
#endif
	  v = r.run(4800); check(v > 1, "gate high: it sounds again (V)", v); }
#ifndef OLD
	{ Rig r; r.in(M::GATE_INPUT, 10.f, 4); r.in(M::VOCT_INPUT, 1.f); r.run(64); float want = 2.f * dsp::FREQ_C4 / SR;
	  check(std::fabs(r.m->osc[3].inc[0] / want - 1.f) < 1e-3, "4 gates, one V/OCT cable: channel 4 follows it (ratio)", r.m->osc[3].inc[0] / want);
	  check(r.m->outputs[0].getChannels() == 4, "...and 4 channels out", r.m->outputs[0].getChannels()); }
	{ Rig r; float top = 0; // everything wild, with NaN and infinity on every jack now and then
	  for (int i = 0; i < M::INPUTS_LEN; i++) r.in(i, 0.f, 3);
	  for (int i = 0; i < 200000; i++) {
	    for (int k = 0; k < M::INPUTS_LEN; k++) for (int c = 0; c < 3; c++) r.m->inputs[k].setVoltage(i % 5000 == k ? NAN : i % 7000 == k ? INFINITY : 24.f * (random::uniform() - 0.5f), c);
	    top = std::max(top, r.run(1));
	  }
	  check(top <= 8.0001f, "noise, NaN and infinity on every jack: finite, under 8 V (V)", top);
	  for (int i = 0; i < M::INPUTS_LEN; i++) r.in(i, i == M::GATE_INPUT ? 10.f : 0.f, 3);
	  r.run(4800); float v = r.run(4800); check(v > 1 && v <= 8, "...and it plays on afterwards (V)", v); }
#endif
	{ Rig r; double pc = r.cpu(24000); check(pc < 2, "CPU as it opens, 1 channel (% of a core)", pc); }
	{ Rig r; r.in(M::VOCT_INPUT, -1.f, 16); double pc = r.cpu(24000); check(pc < 25, "CPU, 16 channels at C3 (% of a core)", pc);
	  r.in(M::RIPPLE_INPUT, 8.f, 16); r.in(M::GATE_INPUT, 10.f, 16); pc = r.cpu(24000); check(pc < 25, "CPU, 16 channels + ripple sweep + gates (% of a core)", pc);
	  r.in(M::GATE_INPUT, 0.f, 16); r.run(48000); pc = r.cpu(24000); check(pc < 25, "CPU, 16 channels with their gates closed (% of a core)", pc); }
	std::printf(failures ? "\n%d FAILED\n" : "\nall ok\n", failures);
	std::fflush(stdout);
	_Exit(failures ? 1 : 0);
}
