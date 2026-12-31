// src/Raster.hpp against the RASTER plugin's own engine (tests/raster-ref/src/main.rs, same made-up input).
//   raster_match slot|pghi|engine N   writes raw f32, as raster-ref does. Build and run lines: tests/README.md.
#include "Raster.hpp"
#include <memory>
using namespace raster;

struct Rng {
	uint32_t x;
	float next() {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		return (float) (x >> 8) / 16777216.f;
	}
};

static void picture(uint64_t t, int bins, Rng& rng, float* col) {
	uint64_t part = (t / 50) % 6;
	for (int k = 0; k < bins; k++) {
		float v = 0.f;
		if (part != 3) {
			float glide = (float) (t % 200) * 0.25f;
			for (int h = 1; h < 12; h++) {
				float d = std::fabs((float) k - (float) h * (20.f + glide));
				if (d < 3.f) v = std::max(v, 0.9f - 0.04f * (float) h - 0.15f * d);
			}
			if (t % 25 == 0) v = std::max(v, 0.7f);
			if (part == 1) v = std::max(v, rng.next() * 0.5f);
			if (part == 4 && k > 100 && k < 300) v = 0.5f;
		}
		col[k] = v;
	}
}

struct Knobs { float a, b, mix; bool on; };
static const Knobs KNOBS[6] = {{0.5f, 0.5f, 1.f, true}, {0.1f, 0.9f, 1.f, true}, {0.9f, 0.f, 0.7f, true},
	{1.f, 1.f, 1.f, true}, {0.f, 0.3f, 0.4f, true}, {0.72f, 0.6f, 1.f, false}};

static std::vector<float> out;
static uint8_t stamps[4][CELLS];

static void slot(int fx) {
	for (int m : {1024, 2048}) {
		std::unique_ptr<Geo> geo(new Geo);
		geo->configure(m, m / 8, m == 1024 ? 44100.f : 48000.f);
		Slot s(77);
		Ring inp, to;
		Rng rng = {1234567};
		uint64_t t = 1u << 20;
		for (int i = 0; i < 6; i++)
			for (int pass = 0; pass < 2; pass++)
				for (int j = 0; j < (pass || fx == OFF ? 5 : 700); j++) {
					t++;
					picture(t, geo->bins, rng, inp.col(t));
					uint64_t c = t - LOOK;
					float glide = j >= 600 ? (float) (j - 600) * 0.001f : 0.f;
					SlotSettings k;
					k.fx = pass ? (int) OFF : fx;
					k.on = KNOBS[i].on;
					k.amount = KNOBS[i].mix;
					k.a = std::min(KNOBS[i].a + glide, 1.f);
					k.b = KNOBS[i].b;
					SlotCtx ctx = {stamps[i % 4], (double) c * 0.011, 4.0, 1.0 / 0.011, (uint32_t) (j / 333), j % 200 < 150 ? 1.f : 0.25f};
					s.process(k, inp, to.col(c), c, *geo, ctx);
					if (j % 7 == 0) out.insert(out.end(), to.col(c), to.col(c) + geo->bins);
				}
	}
}

static void pghi(int n) {
	int m = n % 2 == 0 ? 1024 : 2048, bins = m / 2 + 1;
	Pghi p(99);
	p.configure(m, m / 8);
	Rng rng = {7654321u + (uint32_t) n};
	std::vector<float> col(MAX_BINS);
	for (uint64_t t = 0; t < 1200; t++) {
		picture(t, bins, rng, col.data());
		for (int k = 0; k < bins; k++) {
			float& v = col[k];
			if (n >= 2) v = std::round(v * 6.f) / 6.f;
			v = v <= 0.f ? 0.f : std::pow(10.f, v_to_db(v) / 20.f) * (float) m / 4.f;
		}
		p.push(col.data());
		out.insert(out.end(), p.phase.begin(), p.phase.begin() + bins);
		for (int k = 0; k < bins; k++) out.push_back(p.cur_mag(k));
	}
}

static SlotSettings set(int fx, float a, float b, float mix) {
	SlotSettings s;
	s.fx = fx;
	s.a = a;
	s.b = b;
	s.amount = mix;
	return s;
}
static void engine(int n) {
	const float SR[6] = {48000.f, 44100.f, 48000.f, 96000.f, 48000.f, 48000.f}, sr = SR[n];
	const SlotSettings off;
	const SlotSettings chains[6][4] = {
		{off, off, off, off},
		{set(MIRROR, 0.5f, 0.35f, 0.8f), set(PIXELSORT, 0.36f, 0.6f, 1.f), set(SHEAR, 0.68f, 0.5f, 1.f), set(MASK, 0.3f, 0.f, 1.f)},
		{set(SHIFT, 0.6f, 0.5f, 1.f), set(FEEDBACK, 0.4f, 0.7f, 1.f), set(BLUR, 0.3f, 0.1f, 1.f), off},
		{set(DATAMOSH, 0.4f, 0.8f, 1.f), set(GROW, 0.8f, 0.5f, 1.f), off, set(SWIRL, 0.7f, 0.4f, 1.f)},
		{set(MASK, 0.5f, 1.f, 1.f), off, set(POSTERIZE, 0.8f, 0.3f, 1.f), set(EDGE, 0.5f, 0.4f, 0.5f)},
		{off, set(SHUFFLE, 0.4f, 0.6f, 1.f), set(SHARPEN, 0.5f, 0.4f, 1.f), set(ROTATE, 0.6f, 0.5f, 1.f)}};
	const double bps = 2.0 / sr;
	HopInput<4> in;
	for (int i = 0; i < 4; i++) {
		in.slots[i] = chains[n][i];
		in.stamps[i] = stamps[i];
	}
	in.beats_per_sample = bps;
	std::unique_ptr<Engine<4>> e(new Engine<4>(0x2545F491));
	e->configure(n == 1 ? 1024 : 2048, sr);
	Limiter lim;
	lim.init(sr);
	Rng rng = {4242};
	for (int i = 0; i < (int) sr * 6; i++) {
		float t = (float) i / sr, beat = t * 2.f - std::floor(t * 2.f), x = 0.f;
		if (t < 4.f) {
			for (int h = 1; h < 8; h++) {
				double ph = 110.0 * h * i / (double) sr;
				x += std::sin(TAU_F * (float) (ph - std::floor(ph))) * 0.12f / (float) h;
			}
			x += (rng.next() - 0.5f) * 0.6f * std::exp(-beat * 40.f);
		}
		in.mosh = (uint32_t) (i / 70000);
		float l = e->process(x, in, i * bps) * 1.5f, r = l;
		lim.tick(l, r);
		out.push_back(l);
	}
}

int main(int argc, char** argv) {
	if (argc < 3) return 1;
	for (int i = 0; i < 4; i++) make_pattern((Pattern) i, stamps[i], 0x12345678 + i);
	std::string what = argv[1];
	int n = std::atoi(argv[2]);
	if (what == "slot") slot(n);
	else if (what == "pghi") pghi(n);
	else engine(n);
	std::fwrite(out.data(), 4, out.size(), stdout);
	return 0;
}
