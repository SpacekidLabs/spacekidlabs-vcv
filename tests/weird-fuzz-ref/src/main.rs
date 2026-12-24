// Renders WEIRD FUZZ's own engine (../weird-fuzz: src/fuzz.rs) for tests/weirdfuzz_match.cpp to compare
// with (see tests/README.md).
#![allow(dead_code)]
#[path = "../../../../weird-fuzz/src/crush/mod.rs"]
mod crush;
#[path = "../../../../weird-fuzz/src/fuzz.rs"]
mod fuzz;
#[path = "../../../../weird-fuzz/src/od/mod.rs"]
mod od;
#[path = "../../../../weird-fuzz/src/wound.rs"]
mod wound;

use fuzz::{Controls, Engine, Mode};
use std::io::Write;

fn main() {
    let v: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    let sr = match v { 9 => 44100., 10 => 96000., _ => 48000. };
    let mut c = Controls::default(); // Tight Early
    match v {
        1 => { c.spot = 0.15; c.tight = 0.95; c.crunch = 11.; c.twice = true; }
        2 => { c.tight = 0.; c.order = 1.; c.crunch = 14.; }
        3 => { c.spot = 0.5; c.tight = 0.75; c.crunch = 0.; c.bit = true; c.bit_rate = 3000.; }
        4 => { c.mode = Mode::Restart; c.twice = true; c.ge = true; }
        5 => { c.mode = Mode::Back; c.turn = 0.3; c.order = 0.5; c.mix = 0.6; }
        6 => { c.tight = 0.; c.crunch = 0.; }
        8 => { c.twice = true; c.bit = true; c.ge = true; }
        _ => {}
    }
    let mut e = Engine::new(sr);
    if v != 7 { e.settle(&c); }
    let n = (sr * 3.) as usize;
    let mut out = std::io::BufWriter::new(std::io::stdout());
    for i in 0..n {
        let tt = i as f32 / sr;
        // Everything changes while it runs
        if v == 7 || v == 9 || v == 10 {
            c.mode = [Mode::Spot, Mode::Restart, Mode::Back][(tt * 2.) as usize % 3];
            c.spot = (tt * 0.7).fract();
            c.speed = 1. + tt;
            c.turn = 0.05 + 0.3 * tt;
            c.crunch = 10. - 10. * (std::f32::consts::TAU * tt / 1.5).cos();
            c.order = if tt > 0.8 && tt < 1.2 { 0. } else { 0.7 };
            c.twice = (tt * 3.) as usize % 2 == 1;
            c.bit = (tt * 5.) as usize % 3 == 1;
            c.bit_rate = 1000. + 4000. * tt;
            c.ge = tt > 1.4;
            c.mix = if tt > 2. { 0.5 } else { 1. };
        }
        let on = if tt < 1. || tt > 1.7 { 1. } else { 0. };
        let l = on * (0.5 * ((55. * tt).fract() * 2. - 1.) + 0.2 * (std::f32::consts::TAU * 330. * tt).sin());
        let r = on * 0.8 * (-2. * tt).exp() * ((82.5 * tt).fract() * 2. - 1.);
        let y = e.process([l, r], if v == 8 { 1 } else { 2 }, &c);
        for s in [y[0], if v == 8 { y[0] } else { y[1] }, e.dry_now[0], e.dry_now[1]] {
            out.write_all(&s.to_le_bytes()).unwrap();
        }
    }
}
