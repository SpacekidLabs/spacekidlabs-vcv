#pragma once
// WEIRD FUZZ's engine: a line for line port of the plugin's src/fuzz.rs (0.1.0),
// checked bit for bit against it (tests/README.md). SPOT, RESTART or BACK (WOUND's engine, one spot, plus
// ORDER) into CRUNCH (ODD DIODE's), the same again 45 % further round (x2), 1-BIT (BITCRUSH's), as loud as
// the dry sound, MIX.
//
// Rack only, with `rack` on, because Rack makes up for nobody's delay and patches are heavy:
// - the second pass runs only while x2 is on, so without it the sound is one pass late, not two;
// - one channel is worked out while both sides are the same (ORDER is what makes them differ);
// - the sound may go to 10 V before it bends (the plugin: 0 dBFS, 5 V here).
//
// The diode and 1-BIT are ODD DIODE's and BITCRUSH's with only what is used here, worked out up to four at a
// time (left and right, both passes, several voices): the same bits as src/OddDiode.hpp and src/Bitcrush.hpp.
#include "Wound.hpp"
#include "OddDiode.hpp"
#include "Bitcrush.hpp"

namespace weirdfuzz {

using lanes::F4;
using lanes::D2;

enum Mode { SPOT, RESTART, BACK };

struct Controls {
	Mode mode = SPOT;
	float speed = 1.6f; // RESTART: how many times too fast, 1..4
	float turn = 0.7f;  // BACK: where it turns round, 0.05..0.95
	float spot = 0.05f; // where in each cycle the spot sits, 0..1
	float tight = 0.97f;
	float crunch = 12.f; // dB, 0..20; below 1 dB the diode fades out
	bool ge = false;     // germanium on the up side too
	bool twice = false, bit = false;
	float bitRate = 4000.f; // Hz
	float order = 0.f, mix = 1.f;

	bool same(const Controls& o) const { return sameButMix(o) && mix == o.mix; }
	bool sameButMix(const Controls& o) const {
		return mode == o.mode && speed == o.speed && turn == o.turn && spot == o.spot && tight == o.tight && crunch == o.crunch
			&& ge == o.ge && twice == o.twice && bit == o.bit && bitRate == o.bitRate && order == o.order;
	}
};

static const float SECOND = 0.45f; // the second spot sits this far round from the first

inline float fract(float x) { return x - std::trunc(x); }
inline float turnAt(float turn, bool second) { return wound::clampf(second ? fract(turn + SECOND) : turn, 0.05f, 0.95f); }

inline wound::Controls wind(const Controls& c, bool second) {
	wound::Controls w;
	if (c.mode == RESTART) {
		w.read = wound::RESTART;
		w.how = wound::clampf(c.speed, 1.f, 4.f);
	}
	else if (c.mode == BACK) {
		w.read = wound::BACK;
		w.how = turnAt(c.turn, second);
	}
	w.wind = 1.f;
	w.order = second ? 0.f : c.order;
	w.spots = 1;
	w.place[0] = second ? fract(c.spot + SECOND) : c.spot;
	w.tight[0] = c.tight;
	w.place[1] = w.place[2] = w.tight[1] = w.tight[2] = 0.f;
	return w;
}

struct Frame {
	float v[2];
	Frame(float l = 0.f, float r = 0.f) : v{l, r} {}
	float operator[](int i) const { return v[i]; }
	float& operator[](int i) { return v[i]; }
};

// The last sounds; at(d) is what went in d frames ago (0 = the last one).
struct Line {
	std::vector<Frame> buf;
	size_t pos = 0;
	explicit Line(int n) : buf(wound::nextPow2(n + 1)) {}
	void push(Frame x) {
		pos = (pos + 1) & (buf.size() - 1);
		buf[pos] = x;
	}
	Frame at(int d) const { return buf[(pos - (size_t) d) & (buf.size() - 1)]; }
};

// ---- the diode: ODD DIODE's without its harmonics and bias, 4x oversampled

// The resampling filter: as it is, and its four phases side by side. One for everybody.
struct DiodeKernel {
	static const int TAPS = 65, SLOTS = 17;
	F4 taps[16], phase[SLOTS];
	float last;
	DiodeKernel() {
		odddiode::Oversampler o(odddiode::LOW);
		for (int i = 0; i < 64; i++) taps[i / 4][i % 4] = o.h[i];
		last = o.h[64];
		for (int q = 0; q < SLOTS; q++) phase[q] = lanes::load(o.poly[q]);
	}
	static const DiodeKernel& get() {
		static const DiodeKernel k;
		return k;
	}
};

// What the settings make of the diodes.
struct Drive {
	bool ge = false;
	float drive = 1.f, mix = 1.f, isUp = 0.f, isDown = 0.f, nUp = 1.f, nDown = 1.f, norm = 1.f;
	Drive() {}
	explicit Drive(const Controls& c) : ge(c.ge), drive(std::pow(10.f, std::max(c.crunch, 0.f) / 20.f)), mix(wound::clampf(c.crunch, 0.f, 1.f)) { // no crunch at all: the diode steps out
		odddiode::Kind up = ge ? odddiode::GERMANIUM : odddiode::SILICON, down = odddiode::GERMANIUM;
		odddiode::model(up, isUp, nUp);
		odddiode::model(down, isDown, nDown);
		nUp *= odddiode::VT;
		nDown *= odddiode::VT;
		norm = 1.f / (odddiode::knee(up) + odddiode::knee(down));
	}
};

struct Diode {
	// The voltage over the diodes, and what they do at the voltage `at`: their two exponentials, their current
	// over the capacitor, and the slope. Often a step starts just where that was worked out last.
	float v = 0.f, at = NAN, up = 0.f, down = 0.f, flow = 0.f, slope = 1.f;
	bool ge = false;
	float dcX = 0.f, dcY = 0.f, z1 = 0.f, z2 = 0.f;
	int slot = 0, group = 0, pos = 0;
	float was = 0.f, norm = 0.f; // `v` a sample ago, and the job's `norm`
	uint32_t still = 0; // for how many samples nothing went in, moved or came out
	float dry[odddiode::LATENCY] = {};
	float in[2 * DiodeKernel::SLOTS] = {}; // newest first, written twice
	F4 out[2 * DiodeKernel::SLOTS] = {};   // four in one, newest first, written twice
};

struct Diodes {
	static constexpr float CAP = 47e-9f;
	float dt, rc, perRc, dcR;
	odddiode::Biquad tone;
	const DiodeKernel& k;
	explicit Diodes(float sr) : dt(1.f / (sr * 4.f)), rc(odddiode::R * CAP), perRc(1.f / rc), dcR(1.f - 2.f * (float) M_PI * 10.f / sr), k(DiodeKernel::get()) { tone.setLp(sr, 11000.f, 0.707f); }

	struct Job {
		Diode* ch;
		const Drive* d;
		float norm; // (follows `d` a little later)
		float x, y;
	};

	static const int MOST = 64; // 16 voices, two passes, two sides

	struct Batch {
		Job* busy[MOST];
		int n = 0;
		F4 lo[MOST]; // four voltages each
		Batch() {}
	};

	// First the voltages, then the sound. Something else can be done in between: the voltages take long, but
	// leave a chip's hands free.
	void solve(Job* jobs, int n, Batch& b) const {
		// Whatever has long been still stays so: everything it remembers is the same all the way through.
		for (int i = 0; i < n; i++) {
			const Diode& c = *jobs[i].ch;
			if (jobs[i].x == 0.f && c.still > 2 * DiodeKernel::SLOTS && c.ge == jobs[i].d->ge && c.norm == jobs[i].norm) jobs[i].y = 0.f;
			else b.busy[b.n++] = jobs + i;
		}
		F4 hi[MOST];
		for (int i = 0; i < b.n; i++) hi[i] = up(*b.busy[i]);
		if (b.n == 1) solveFew<1>(b.busy, hi, b.lo);
		else if (b.n == 2) solveFew<2>(b.busy, hi, b.lo);
		else if (b.n == 3) solveFew<3>(b.busy, hi, b.lo);
		else if (b.n == 4) solveFew<4>(b.busy, hi, b.lo);
		else if (b.n) solveMany(b.busy, b.n, hi, b.lo);
	}
	void sound(Batch& b) const {
		int i = 0;
		for (; i + 4 <= b.n; i += 4) down<4>(b.busy + i, b.lo + i);
		if (b.n - i == 1) down<1>(b.busy + i, b.lo + i);
		else if (b.n - i == 2) down<2>(b.busy + i, b.lo + i);
		else if (b.n - i == 3) down<3>(b.busy + i, b.lo + i);
	}

private:
	static float expo(float x) { return std::exp(__builtin_expect(x > 80.f, 0) ? 80.f : x); }

	// The voltages after four steps of each: backward Euler, solved by Newton. Everyone takes exactly the
	// steps they would alone; they wait for each other only between the four.
	void solveMany(Job* const* j, int n, const F4* hi, F4* lo) const {
		static const int G = MOST / 4;
		union Row { // one number of everybody
			F4 f[G];
			float a[MOST];
			lanes::I4 m[G];
			int32_t i[MOST];
			Row() {}
		};
		Row isUp, isDown, nUp, nDown, drive, v, x, at, up, down, flow, slope, go, vin[4], out[4];
		int groups = (n + 3) / 4;
		for (int l = 0; l < 4 * groups; l++) {
			const Diode& c = *j[l < n ? l : 0]->ch; // (the empty places repeat the first, and are left alone)
			const Drive& d = *j[l < n ? l : 0]->d;
			isUp.a[l] = d.isUp;
			isDown.a[l] = d.isDown;
			nUp.a[l] = d.nUp;
			nDown.a[l] = d.nDown;
			drive.a[l] = d.drive;
			v.a[l] = c.v;
			at.a[l] = c.ge == d.ge ? c.at : NAN;
			up.a[l] = c.up;
			down.a[l] = c.down;
			flow.a[l] = c.flow;
			slope.a[l] = c.slope;
		}
		for (int g = 0; g < groups; g++) {
			F4 r[4];
			for (int l = 0; l < 4; l++) r[l] = hi[4 * g + l < n ? 4 * g + l : 0];
			lanes::turn(r);
			for (int s = 0; s < 4; s++) vin[s].f[g] = r[s] * drive.f[g] * 0.5f;
		}
		for (int s = 0; s < 4; s++) {
			for (int g = 0; g < groups; g++) {
				x.f[g] = v.f[g];
				go.m[g] = lanes::I4{-1, -1, -1, -1};
			}
			for (int l = n; l < 4 * groups; l++) go.i[l] = 0;
			for (int i = 0; i < 8; i++) {
				int who[MOST], m = 0;
				for (int l = 0; l < n; l++) {
					who[m] = l;
					m += go.i[l] & (x.a[l] != at.a[l]);
				}
				for (int q = 0; q < m; q++) {
					int l = who[q];
					float y = at.a[l] = x.a[l];
					up.a[l] = expo(y / nUp.a[l]);
					down.a[l] = expo(-y / nDown.a[l]);
				}
				lanes::I4 any = {};
				for (int g = 0; g < groups; g++) {
					if (m) {
						F4 u = up.f[g], w = down.f[g], iu = isUp.f[g], iw = isDown.f[g];
						flow.f[g] = (iu * (u - 1.f) - iw * (w - 1.f)) / CAP;
						slope.f[g] = 1.f + dt * (perRc + (iu * u / nUp.f[g] + iw * w / nDown.f[g]) / CAP);
					}
					F4 y = x.f[g], step = ((y - v.f[g]) - dt * ((vin[s].f[g] - y) / rc - flow.f[g])) / slope.f[g];
					x.f[g] = lanes::pick(go.m[g], y - step, y);
					go.m[g] &= ~(lanes::I4) ((step < 1e-7f) & (step > -1e-7f));
					any |= go.m[g];
				}
				lanes::L2 w = (lanes::L2) any;
				if (!(w[0] | w[1])) break;
			}
			for (int l = 0; l < n; l++)
				if (!std::isfinite(x.a[l])) x.a[l] = 0.f;
			for (int g = 0; g < groups; g++) out[s].f[g] = v.f[g] = x.f[g];
		}
		for (int l = 0; l < n; l++) {
			Diode& c = *j[l]->ch;
			c.v = v.a[l];
			c.at = at.a[l];
			c.up = up.a[l];
			c.down = down.a[l];
			c.flow = flow.a[l];
			c.slope = slope.a[l];
			c.ge = j[l]->d->ge;
			lo[l] = F4{out[0].a[l], out[1].a[l], out[2].a[l], out[3].a[l]};
		}
	}
	// The same for a few, one number at a time.
	template <int L>
	void solveFew(Job* const* j, const F4* hi, F4* lo) const {
		float v[L], at[L], flow[L], slope[L];
		for (int l = 0; l < L; l++) {
			Diode& c = *j[l]->ch;
			v[l] = c.v;
			at[l] = c.ge == j[l]->d->ge ? c.at : NAN;
			c.ge = j[l]->d->ge;
			flow[l] = c.flow;
			slope[l] = c.slope;
		}
		for (int s = 0; s < 4; s++) {
			float vin[L], x[L];
			bool go[L];
			for (int l = 0; l < L; l++) {
				vin[l] = hi[l][s] * j[l]->d->drive * 0.5f;
				x[l] = v[l];
				go[l] = true;
			}
			for (int i = 0; i < 8; i++) {
				bool any = false;
				for (int l = 0; l < L; l++) {
					if (!go[l]) continue;
					const Drive& d = *j[l]->d;
					if (x[l] != at[l]) {
						at[l] = x[l];
						float up = j[l]->ch->up = expo(x[l] / d.nUp), down = j[l]->ch->down = expo(-x[l] / d.nDown);
						flow[l] = (d.isUp * (up - 1.f) - d.isDown * (down - 1.f)) / CAP;
						slope[l] = 1.f + dt * (perRc + (d.isUp * up / d.nUp + d.isDown * down / d.nDown) / CAP);
					}
					float step = ((x[l] - v[l]) - dt * ((vin[l] - x[l]) / rc - flow[l])) / slope[l];
					x[l] -= step;
					go[l] = !(std::fabs(step) < 1e-7f);
					any |= go[l];
				}
				if (!any) break;
			}
			for (int l = 0; l < L; l++) lo[l][s] = v[l] = std::isfinite(x[l]) ? x[l] : 0.f;
		}
		for (int l = 0; l < L; l++) {
			Diode& c = *j[l]->ch;
			c.v = v[l];
			c.at = at[l];
			c.flow = flow[l];
			c.slope = slope[l];
		}
	}
	F4 up(Job& j) const {
		Diode& c = *j.ch;
		float in = j.x * 4.f;
		c.slot = c.slot == 0 ? DiodeKernel::SLOTS - 1 : c.slot - 1;
		c.in[c.slot] = c.in[c.slot + DiodeKernel::SLOTS] = in;
		const float* x = c.in + c.slot;
		F4 y = k.phase[0] * in;
		for (int q = 1; q < DiodeKernel::SLOTS; q++) y += k.phase[q] * x[q];
		return y;
	}
	// The voltages to sound: down-sampled, without what stands still, toned down, mixed.
	template <int L>
	void down(Job* const* j, const F4* lo) const {
		// One sum each, from the newest to the oldest.
		const F4* past[4];
		F4 now[4];
		float end[4], sum[4];
		for (int l = 0; l < L; l++) {
			Diode& c = *j[l]->ch;
			F4 y = lo[l] * j[l]->norm;
			now[l] = SKL_SHUFFLE(y, y, 3, 2, 1, 0);
			c.group = c.group == 0 ? DiodeKernel::SLOTS - 1 : c.group - 1;
			c.out[c.group] = c.out[c.group + DiodeKernel::SLOTS] = now[l];
			past[l] = c.out + c.group;
			end[l] = past[l][16][0];
		}
		if (L == 1) {
			float s = -0.f;
			F4 p = k.taps[0] * now[0];
			for (int g = 0;;) {
				s = s + p[0] + p[1] + p[2] + p[3];
				if (++g == 16) break;
				p = k.taps[g] * past[0][g];
			}
			sum[0] = s + k.last * end[0];
		}
		else {
			F4 s = lanes::all(-0.f), e = {};
			for (int g = 0; g < 16; g++) {
				F4 r[4] = {};
				for (int l = 0; l < L; l++) r[l] = g ? past[l][g] : now[l];
				lanes::turn(r);
				F4 h = k.taps[g];
				s += h[0] * r[0];
				s += h[1] * r[1];
				s += h[2] * r[2];
				s += h[3] * r[3];
			}
			for (int l = 0; l < L; l++) e[l] = end[l];
			s += k.last * e;
			for (int l = 0; l < L; l++) sum[l] = s[l];
		}
		for (int l = 0; l < L; l++) {
			Diode& c = *j[l]->ch;
			float x = j[l]->x, wet = sum[l], mix = j[l]->d->mix;
			bool same = x == 0.f && wet == c.dcX && lo[l][0] == lo[l][3];
			float b = wet - c.dcX + dcR * c.dcY;
			c.dcX = wet;
			c.dcY = std::fabs(b) < 1e-20f ? 0.f : b;
			float y = tone.c[0] * b + c.z1;
			c.z1 = tone.c[1] * b - tone.c[3] * y + c.z2;
			c.z2 = tone.c[2] * b - tone.c[4] * y;
			if (!std::isfinite(y)) y = c.z1 = c.z2 = 0.f;
			float late = c.dry[c.pos];
			c.dry[c.pos] = x;
			c.pos = (c.pos + 1) % odddiode::LATENCY;
			j[l]->y = late * (1.f - mix) + y * mix;
			// (the last trace of a voltage is too small to fall any further)
			same = same && c.norm == j[l]->norm && c.v == c.was && c.dcY == 0.f && c.z1 == 0.f && c.z2 == 0.f && j[l]->y == 0.f;
			c.was = c.v;
			c.norm = j[l]->norm;
			c.still = same ? c.still + 1 : 0;
		}
	}
};

// ---- 1-BIT: BITCRUSH's sample and hold at one bit, driven 20 dB

struct OneBit {
	struct Side {
		float ph = 1.f, held = 0.f, z[2][2] = {}, dcX = 0.f, dcY = 0.f;
	};
	float sr;
	Side ch[2];
	bitcrush::Biquad tone[2]; // (the coefficients; every side has its own state)
	float toneHz = 0.f, gateBy, dcR;
	uint32_t quiet = UINT32_MAX / 2, hold;
	float gate = 0.f;
	bool cleared = true;

	explicit OneBit(float r) : sr(r), gateBy(1.f - std::exp(-1.f / (0.01f * r))), dcR(1.f - 2.f * (float) M_PI * 20.f / r), hold((uint32_t) (0.06f * r)) {}

	Frame run(Frame x, int n, float rate) {
		float hz = 2000.f + rate / 3.f, adv = rate / sr;
		if (std::fabs(hz - toneHz) >= 0.5f) {
			toneHz = hz;
			tone[0].setLp(sr, hz, 0.5411961f);
			tone[1].setLp(sr, hz, 1.306563f);
		}
		float lvl = std::max(std::fabs(x[0]), n > 1 ? std::fabs(x[1]) : 0.f);
		if (lvl > bitcrush::SILENT) quiet = 0;
		else if (quiet < UINT32_MAX) quiet++;
		bool open = quiet < hold;
		gate += ((open ? 1.f : 0.f) - gate) * gateBy;
		if (!open && gate < 1e-4f) {
			gate = 0.f;
			if (!cleared) {
				ch[0] = ch[1] = Side();
				cleared = true;
			}
		}
		else cleared = false;
		Frame y;
		for (int i = 0; i < n; i++) {
			Side& k = ch[i];
			k.ph = adv >= 1.f ? 1.f : k.ph + adv;
			if (k.ph >= 1.f) {
				if (adv < 1.f) k.ph -= std::floor(k.ph);
				k.held = bitcrush::bitsQ(x[i] * 10.f, 1);
			}
			float w = k.held / 10.f;
			for (int f = 0; f < 2; f++) {
				const float* c = tone[f].c;
				float o = c[0] * w + k.z[f][0];
				k.z[f][0] = c[1] * w - c[3] * o + k.z[f][1];
				k.z[f][1] = c[2] * w - c[4] * o;
				if (!std::isfinite(o)) o = k.z[f][0] = k.z[f][1] = 0.f;
				w = o;
			}
			float d = w - k.dcX + dcR * k.dcY;
			k.dcX = w;
			k.dcY = d;
			y[i] = d * gate;
			if (!std::isfinite(y[i])) {
				k = Side();
				y[i] = 0.f;
			}
		}
		if (n < 2) y[1] = y[0];
		return y;
	}
};

// Keeps the wet sound as loud as the dry one: one pass, two and 1-BIT each have a level of their own, so
// switching is at the right level at once. 1-BIT's is learned only while it sounds.
struct Match {
	double sr;
	wound::Weigh weigh;
	D2 z[2][2][2][2] = {}; // left and right; the dry sound and one pass, two and 1-BIT
	double dry = 0., wet[3] = {}, now = 0., seen = 0., heard = 0.;
	double bitDry = 0., bitNow = 0., bitSeen = 0., bitHeard = 0.;
	uint32_t bitOn = 0;
	float peak[3] = {};
	uint32_t held[3] = {};
	double fresh = 0.;
	Controls last;
	uint32_t tick = 0;
	float goal[3] = {1.f, 1.f, 1.f}, gain[3] = {1.f, 1.f, 1.f};

	// What stays the same.
	double nowTime, longTime, shortTime;
	float glide, fall;
	uint32_t holdPeak, holdBit;

	explicit Match(float r) : sr(r), weigh(r), nowTime(0.05 * sr), longTime(1.5 * sr), shortTime(0.15 * sr), glide((float) (1. / (0.02 * sr))), fall((float) (1. / (0.3 * sr))),
		holdPeak((uint32_t) (0.25 * sr)), holdBit((uint32_t) (0.5 * sr)) {}

	// `known`: `c` is what it was the last time.
	void run(Frame dryIn, const Frame wetIn[3], int channels, const Controls& c, bool known) {
		const double SHORT = 0.15;
		if (!known && !c.sameButMix(last)) {
			last = c;
			last.mix = 1.f;
			fresh = 4. * SHORT * sr;
		}
		double d = 0., w[3] = {};
		for (int ch = 0; ch < std::min(channels, 2); ch++) {
			D2 one = weigh.run(z[ch][0], dryIn[ch], wetIn[0][ch]), two = weigh.run(z[ch][1], wetIn[1][ch], wetIn[2][ch]);
			one *= one;
			two *= two;
			d += one[0];
			w[0] += one[1];
			w[1] += two[0];
			w[2] += two[1];
		}
		now += (d - now) / nowTime;
		if (now > 1e-9 && now > 1e-4 * dry) {
			heard += 1.;
			fresh = std::max(fresh - 1., 0.);
			seen = std::min(seen + 1., fresh > 0. ? shortTime : longTime);
			dry += (d - dry) / seen;
			for (int k = 0; k < 2; k++) wet[k] += (w[k] - wet[k]) / seen;
		}
		bitNow += (w[2] - bitNow) / nowTime;
		bitOn = bitNow > 0.01 ? holdBit : bitOn ? bitOn - 1 : 0;
		if (bitOn) {
			bitHeard += 1.;
			bitSeen = std::min(bitSeen + 1., fresh > 0. ? shortTime : longTime);
			bitDry += (d - bitDry) / bitSeen;
			wet[2] += (w[2] - wet[2]) / bitSeen;
		}
		const Frame* xs[3] = {&dryIn, &wetIn[0], &wetIn[1]};
		for (int k = 0; k < 3; k++) {
			float top = std::max(std::fabs((*xs[k])[0]), std::fabs((*xs[k])[1]));
			// (without branches: which it is, is hard to guess)
			bool up = top >= peak[k];
			float less = held[k] ? peak[k] : peak[k] - peak[k] * fall;
			peak[k] = up ? top : less;
			held[k] = up ? holdPeak : held[k] ? held[k] - 1 : 0;
		}
		tick = (tick + 1) % 16;
		if (tick == 0 && dry > 0.) {
			double sure = std::min(heard / (0.1 * sr), 1.);
			for (int k = 0; k < 2; k++) goal[k] = (float) wound::clampd(std::pow(dry / std::max(wet[k], 1e-4 * dry), 0.5 * sure), 0.03, 32.);
			sure = std::min(bitHeard / (0.1 * sr), 1.);
			if (sure > 0.) goal[2] = (float) wound::clampd(std::pow(bitDry / std::max(wet[2], 1e-9), 0.5 * sure), 1e-3, 32.);
		}
		for (int k = 0; k < 3; k++) gain[k] += (goal[k] - gain[k]) * glide;
	}
	// The three gains now, held under the dry sound's peaks (1-BIT peaks at 1).
	void gains(float out[3]) const {
		static const float OVER[3] = {2.f, 2.f, 1.4f};
		const float top[3] = {peak[1], peak[2], 1.f};
		for (int k = 0; k < 3; k++) out[k] = std::min(gain[k], OVER[k] * peak[0] / std::max(top[k], 1e-9f));
	}
};

struct Engine {
	float sr;
	wound::Engine w[2];
	Diode d[2][2]; // pass, side
	Diodes diodes;
	OneBit crush;
	int pass; // how late one pass is
	Line in, once; // what went in; one pass
	Match matched;
	float twice = 0.f, bit = 0.f, step; // crossfades
	uint32_t tick = 0, quiet = UINT32_MAX / 2, hold;
	float gate = 0.f, gateStep;
	Frame dryNow; // the dry sound, in time with the output

	// Rack only (see above).
	bool rack;
	int warm = 0;                  // frames the second pass has run since it woke up
	uint32_t asleep = UINT32_MAX / 2; // frames since ORDER last sounded
	int running = 0;               // channels worked out

	static int passLatency(float sr) { return wound::Engine::latencyFor(sr) + odddiode::LATENCY; }

	explicit Engine(float r, bool forRack = false) : sr(r), w{wound::Engine(r), wound::Engine(r)}, diodes(r), crush(r),
		pass(passLatency(r)), in(2 * pass), once(pass), matched(r), step(1.f / (0.02f * r)), hold((uint32_t) (0.15f * r)), gateStep(1.f / (0.05f * r)), rack(forRack) {
		if (rack) w[0].limit = w[1].limit = 2.f;
	}

	// Start with these controls, without fading in from others.
	void settle(const Controls& c) {
		for (int i = 0; i < 2; i++) w[i].settle(wind(c, i == 1));
		norm = Drive(c).norm;
		twice = c.twice ? 1.f : 0.f;
		bit = c.bit ? 1.f : 0.f;
		warm = 1 << 30;
	}

	// The left side's state for the right one too: until now they were the same.
	void split() {
		for (int i = 0; i < 2; i++) {
			w[i].split();
			d[i][1] = d[i][0];
		}
		crush.ch[1] = crush.ch[0];
		std::memcpy(matched.z[1], matched.z[0], sizeof(matched.z[0]));
	}

	// A frame in parts, so that the diodes of several voices can be worked out side by side: `begin` asks for
	// up to four of them, `between`, and `end` has the sound. `channels` 1: only the left side matters. `same`: x[0] is x[1].
	int begin(Frame x, int channels, const Controls& c, bool same, Diodes::Job* jobs) {
		if (rack) {
			asleep = c.order > 0.f || w[0].kSmooth > 0.f ? 0 : asleep < UINT32_MAX ? asleep + 1 : asleep;
			// (a second after ORDER, both sides have forgotten it)
			int need = channels > 1 && !(same && asleep > (uint32_t) sr) ? 2 : 1;
			if (need == 2 && running == 1) split();
			running = channels = need;
		}
		sides = std::min(channels, 2);
		known = begun && c.same(now);
		if (!known) {
			if (!begun || c.crunch != now.crunch || c.ge != now.ge) drive = Drive(c);
			for (int i = 0; i < 2; i++) wc[i] = wind(c, i == 1);
			now = c;
			begun = true;
		}
		if (tick == 0) norm = drive.norm;
		tick = (tick + 1) % 32;

		in.push(x);
		float y[2][2];
		w[0].hear(x.v, 0.);
		w[0].sound(w[0].n, sides, wc[0], y[0], known);
		// What goes into the second pass now is heard later, so its diodes can go with the first one's.
		both = !rack || c.twice || twice > 0.f;
		if (both) w[1].sound(w[1].n + 1, sides, wc[1], y[1], known && secondKnown);
		secondKnown = both;
		int n = 0;
		for (int i = 0; i < (both ? 2 : 1); i++)
			for (int side = 0; side < sides; side++) jobs[n++] = {&d[i][side], &drive, norm, y[i][side], 0.f};
		return n;
	}
	// (once the diodes are at work)
	void between() {
		w[0].wind();
		if (both) w[1].wind();
	}
	Frame end(const Diodes::Job* jobs) {
		const Controls& c = now;
		Frame a, b;
		for (int side = 0; side < sides; side++) {
			a[side] = jobs[side].y;
			if (both) b[side] = jobs[sides + side].y;
		}
		if (both) {
			w[1].listen(a.v, 0.);
			if (warm < 1 << 30) warm++;
		}
		else warm = 0;

		// The second pass is heard once it is full and has learned its level.
		bool ready = !rack || warm > pass + (int) (0.1f * sr);
		twice += wound::clampf((c.twice && ready ? 1.f : 0.f) - twice, -step, step);
		float t = twice;
		Frame dry;
		if (!rack) {
			once.push(a);
			a = once.at(pass);
			dry = in.at(2 * pass);
		}
		else {
			if (warm <= pass) b = a; // not full yet: its level starts from one pass's
			Frame d1 = in.at(pass), d2 = in.at(2 * pass);
			dry = Frame(d1[0] * (1.f - t) + d2[0] * t, d1[1] * (1.f - t) + d2[1] * t);
		}
		Frame y(a[0] * (1.f - t) + b[0] * t, a[1] * (1.f - t) + b[1] * t);
		Frame z = crush.run(y, sides, c.bitRate);
		bit += wound::clampf((c.bit ? 1.f : 0.f) - bit, -step, step);
		z = Frame(z[0] * 10.f, z[1] * 10.f);
		float k = bit;
		dryNow = dry;
		const Frame wets[3] = {a, b, z};
		matched.run(dry, wets, sides, c, known);
		// Silence in, silence out: 150 ms after the input stops, over 50 ms.
		bool silent = std::max(std::fabs(dry[0]), std::fabs(dry[1])) < 3e-5f;
		quiet = silent ? (quiet < UINT32_MAX ? quiet + 1 : quiet) : 0;
		gate = quiet < hold ? 1.f : std::max(gate - gateStep, 0.f);
		float g[3];
		matched.gains(g);
		float m = wound::clampf(c.mix, 0.f, 1.f);
		Frame out;
		for (int i = 0; i < 2; i++) {
			float wet = (a[i] * g[0] * (1.f - t) + b[i] * g[1] * t) * (1.f - k) + z[i] * g[2] * k;
			out[i] = dry[i] * (1.f - m) + wet * gate * m;
		}
		if (rack && sides < 2) out[1] = out[0];
		return out;
	}
	Frame process(Frame x, int channels, const Controls& c, bool same = false) {
		Diodes::Job jobs[4];
		Diodes::Batch batch;
		diodes.solve(jobs, begin(x, channels, c, same, jobs), batch);
		between();
		diodes.sound(batch);
		return end(jobs);
	}

private:
	// The settings of this frame, and what is made of them.
	Controls now;
	bool begun = false, known = false, secondKnown = false, both = false;
	int sides = 1;
	wound::Controls wc[2];
	Drive drive;
	float norm = 1.f;
};

} // namespace weirdfuzz
