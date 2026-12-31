//! The RASTER plugin's own engine, for tests/raster_match.cpp (see tests/README.md). Raw f32 to stdout.
//!   raster-ref slot FX   one slot on made-up pictures: 6 settings, 700 columns each, both sizes; all bins of every 7th column
//!   raster-ref pghi N    phases of made-up columns
//!   raster-ref engine N  audio through all four slots, chain N
#![allow(dead_code)]
#[path = "../../../../raster/src/engine.rs"]
mod engine;
#[path = "../../../../raster/src/fx.rs"]
mod fx;
#[path = "../../../../raster/src/limiter.rs"]
mod limiter;
#[path = "../../../../raster/src/pghi.rs"]
mod pghi;
#[path = "../../../../raster/src/stamp.rs"]
mod stamp;

use fx::*;
use std::io::Write;

struct Rng(u32);
impl Rng {
    fn next(&mut self) -> f32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        (self.0 >> 8) as f32 / 16777216.0
    }
}

/// Column `t` of a made-up picture: lines that glide, hits, noise, silence, and flat parts (equally loud bins).
fn picture(t: u64, bins: usize, rng: &mut Rng, col: &mut [f32]) {
    let part = (t / 50) % 6;
    for k in 0..bins {
        let mut v = 0.0f32;
        if part != 3 {
            let glide = (t % 200) as f32 * 0.25;
            for h in 1..12 {
                let d = (k as f32 - h as f32 * (20.0 + glide)).abs();
                if d < 3.0 {
                    v = v.max(0.9 - 0.04 * h as f32 - 0.15 * d);
                }
            }
            if t % 25 == 0 {
                v = v.max(0.7);
            }
            if part == 1 {
                v = v.max(rng.next() * 0.5);
            }
            if part == 4 && k > 100 && k < 300 {
                v = 0.5;
            }
        }
        col[k] = v;
    }
}

const KNOBS: [(f32, f32, f32, bool); 6] =
    [(0.5, 0.5, 1.0, true), (0.1, 0.9, 1.0, true), (0.9, 0.0, 0.7, true), (1.0, 1.0, 1.0, true), (0.0, 0.3, 0.4, true), (0.72, 0.6, 1.0, false)];

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let n: usize = a[2].parse().unwrap();
    let mut out: Vec<f32> = Vec::new();
    match a[1].as_str() {
        "slot" => {
            for m in [1024usize, 2048] {
                let sr = if m == 1024 { 44_100.0 } else { 48_000.0 };
                let mut geo = Geo::new();
                geo.configure(m, m / 8, sr);
                let mut slot = Slot::new(77);
                let (mut inp, mut to) = (Ring::new(), Ring::new());
                let stamps = stamp::Stamps::default();
                let mut rng = Rng(1234567);
                let mut t = 1u64 << 20;
                for (i, (ka, kb, mix, on)) in KNOBS.iter().enumerate() {
                    // Off in between, so every setting starts afresh once.
                    for fx in [Fx::ALL[n], Fx::Off] {
                        for j in 0..if fx == Fx::Off { 5 } else { 700 } {
                            t += 1;
                            picture(t, geo.bins, &mut rng, inp.col_mut(t));
                            let c = t - LOOK as u64;
                            // One knob glides over the last 100 columns.
                            let glide = if j >= 600 { (j - 600) as f32 * 0.001 } else { 0.0 };
                            let s = SlotSettings { fx, on: *on, amount: *mix, a: (ka + glide).min(1.0), b: *kb };
                            let ctx = SlotCtx {
                                stamp: stamps.slot(i % 4).unwrap(),
                                at_beat: c as f64 * 0.011,
                                bar_beats: 4.0,
                                cols_per_beat: 1.0 / 0.011,
                                mosh: (j / 333) as u32,
                                playing: if j % 200 < 150 { 1.0 } else { 0.25 },
                            };
                            slot.process(s, &inp, to.col_mut(c), c, &geo, &ctx);
                            if j % 7 == 0 {
                                out.extend_from_slice(&to.col(c)[..geo.bins]);
                            }
                        }
                    }
                }
            }
        }
        "pghi" => {
            let m = if n % 2 == 0 { 1024 } else { 2048 };
            let bins = m / 2 + 1;
            let mut p = pghi::Pghi::new(MAX_BINS, 99);
            p.configure(m, m / 8);
            let mut rng = Rng(7654321 + n as u32);
            let mut col = vec![0.0f32; MAX_BINS];
            for t in 0..1200u64 {
                picture(t, bins, &mut rng, &mut col);
                for v in col[..bins].iter_mut() {
                    // n ≥ 2: only a few loudnesses, so many bins are equal.
                    if n >= 2 {
                        *v = (*v * 6.0).round() / 6.0;
                    }
                    *v = if *v <= 0.0 { 0.0 } else { 10f32.powf(v_to_db(*v) / 20.0) * m as f32 / 4.0 };
                }
                p.push(&col[..bins]);
                out.extend_from_slice(&p.phase[..bins]);
                out.extend((0..bins).map(|k| p.cur_mag(k)));
            }
        }
        "engine" => {
            use engine::*;
            let sr = [48_000.0f32, 44_100.0, 48_000.0, 96_000.0, 48_000.0, 48_000.0][n];
            let q = if n == 1 { Quality::Low } else { Quality::High };
            let set = |fx, a, b, amount| SlotSettings { fx, on: true, amount, a, b };
            let off = set(Fx::Off, 0.5, 0.5, 1.0);
            let slots = match n {
                0 => [off; 4],
                1 => [set(Fx::Mirror, 0.5, 0.35, 0.8), set(Fx::PixelSort, 0.36, 0.6, 1.0), set(Fx::Shear, 0.68, 0.5, 1.0), set(Fx::Mask, 0.3, 0.0, 1.0)],
                2 => [set(Fx::Shift, 0.6, 0.5, 1.0), set(Fx::Feedback, 0.4, 0.7, 1.0), set(Fx::Blur, 0.3, 0.1, 1.0), off],
                3 => [set(Fx::Datamosh, 0.4, 0.8, 1.0), set(Fx::Grow, 0.8, 0.5, 1.0), off, set(Fx::Swirl, 0.7, 0.4, 1.0)],
                4 => [set(Fx::Mask, 0.5, 1.0, 1.0), off, set(Fx::Posterize, 0.8, 0.3, 1.0), set(Fx::Edge, 0.5, 0.4, 0.5)],
                _ => [off, set(Fx::Shuffle, 0.4, 0.6, 1.0), set(Fx::Sharpen, 0.5, 0.4, 1.0), set(Fx::Rotate, 0.6, 0.5, 1.0)],
            };
            let mut stamps = Box::new([[0u8; stamp::CELLS]; SLOTS]);
            for (i, s) in stamps.iter_mut().enumerate() {
                s.copy_from_slice(stamp::Stamps::default().slot(i).unwrap());
            }
            let bps = 2.0 / sr as f64;
            let mut input = HopInput { slots, stamps: &stamps, beats_per_sample: bps, bar_beats: 4.0, mosh: 0 };
            let mut e = Engine::new(Plans::new(), 0x2545_F491);
            e.configure(q.fft_size(), sr);
            let mut lim = limiter::Limiter::new(sr);
            let mut rng = Rng(4242);
            let secs = sr as usize * 6;
            for i in 0..secs {
                let t = i as f32 / sr;
                let beat = (t * 2.0).fract();
                let mut x = 0.0;
                if t < 4.0 {
                    for h in 1..8 {
                        x += (std::f32::consts::TAU * ((110.0 * h as f64 * i as f64 / sr as f64).fract() as f32)).sin() * 0.12 / h as f32;
                    }
                    x += (rng.next() - 0.5) * 0.6 * (-beat * 40.0).exp();
                }
                input.mosh = (i / 70_000) as u32;
                let (y, _) = e.process(x, &input, i as f64 * bps);
                let (l, _) = lim.tick(y * 1.5, y * 1.5);
                out.push(l);
            }
        }
        _ => panic!("slot, pghi or engine"),
    }
    let bytes: Vec<u8> = out.iter().flat_map(|v| v.to_le_bytes()).collect();
    std::io::stdout().write_all(&bytes).unwrap();
}
