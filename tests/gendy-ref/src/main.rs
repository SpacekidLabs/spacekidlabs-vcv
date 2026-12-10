use gendy_dsp::*;
use std::io::Write;
fn variant(v: usize) -> (f32, Settings) {
    let mut s = Settings::default();
    let mut f = 220.;
    match v {
        0 => {}
        1 => s.distribution = Distribution::Gaussian,
        2 => s.distribution = Distribution::Cauchy,
        3 => s.distribution = Distribution::Logistic,
        4 => s.distribution = Distribution::Henon,
        5 => { s.barrier = Barrier::Wrap; s.amplitude = 0.9; s.time = 0.9; s.rate = 0.9; }
        6 => { s.barrier = Barrier::Fold; s.amplitude = 0.9; s.time = 0.9; s.rate = 0.9; }
        7 => { s.points = 3; s.curve = 0.; }
        8 => { s.points = 4; s.curve = 1.; }
        9 => { s.points = 24; f = 1500.; }
        10 => { s.walk = Walk { smoothness: 0.7, range: 0.3 }; s.rate = 0.8; }
        11 => { s.even = true; f = 40.; }
        12 => { s.seed = 7; s.distribution = Distribution::Henon; s.rate = 1.; s.amplitude = 1.; s.time = 1.; }
        13 => { s.freeze = true; f = 3000.; }
        _ => unreachable!(),
    }
    (f, s)
}
fn main() {
    let v: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    let (f, mut s) = variant(v);
    let mut o = Oscillator::new(0x123456789abc);
    let mut out = std::io::BufWriter::new(std::io::stdout());
    for i in 0..400_000 {
        if i == 200_000 { s.points = (s.points + 5).min(24); }
        let x = o.sample(f, 192000., &s);
        out.write_all(&x.to_le_bytes()).unwrap();
    }
}
