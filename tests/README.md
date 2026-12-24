# Tests

## MARBLE checks

`src/Marble.hpp` has no plugin to match: `tests/marble_check.cpp` checks that a free run
follows the bounce maths (first gap, gaps × Bounce), that levels fall by √Bounce, that a synced run
lands on the grid once per step, and that stepping at 48 kHz fires every planned hit on time.

```bash
c++ -std=c++11 -O2 -ffp-contract=off -Isrc tests/marble_check.cpp -o build/marble_check && build/marble_check
```

## GENDY match test

`src/Gendy.hpp` is a port of `gendy/crates/gendy-dsp` (the [GENDY](https://github.com/SpacekidLabs/gendy) plugin's engine).
These two programs run the same 14 settings (every walk, barrier, point count, curve, smooth/range,
even, seed, freeze, and a point-count change halfway) and write raw f32 samples. They must be equal.

Needs the gendy repo next to this one (`../gendy`).

```bash
cargo build --release --manifest-path tests/gendy-ref/Cargo.toml
clang++ -std=c++11 -O3 -funsafe-math-optimizations -fno-unsafe-math-optimizations -ffp-contract=off -Isrc tests/gendy_match.cpp -o build/gendy_match
for v in $(seq 0 13); do cmp <(tests/gendy-ref/target/release/gendy-ref $v) <(build/gendy_match $v) && echo "$v same"; done
```

# PV SYNTH checks

`src/PvSynth.hpp` is a port of [PV Synth](https://github.com/SpacekidLabs/PV_SYNTH)'s phase vocoder
(`src/analysis.rs`, `engine.rs`, `stft.rs`, `loader.rs`). It can't match bit for bit: the FFT differs
(pffft here, realfft there). `tests/pvsynth_check.cpp` runs the plugin's own engine tests (level and
pitch at speed 1 and 0.25, freeze, a fifth up frozen at 4096, full smear, formants, morph 0 / 0.5 / 1,
one shot, ping-pong, no click on a restart) and one number taken from the plugin's engine: a 440 Hz
sine an octave up while it plays gives 873.78 Hz at 0.6512 of the level there, and 873.5 / 0.6512 here.
`tests/pvsynth_module_check.cpp` runs the module itself without Rack's window: loading through the
worker thread, the hand-off to the audio thread, ungated drone, a gated 3-note chord and its release,
freeze + smear + formant, RESET, morph into B, swapping A while it plays, and CPU for 16 voices.

```bash
clang++ -std=c++11 -O2 -I../Rack-SDK/include -I../Rack-SDK/dep/include -Isrc tests/pvsynth_check.cpp \
  -L../Rack-SDK -lRack -o build/pvsynth_check
DYLD_LIBRARY_PATH=../Rack-SDK build/pvsynth_check build
clang++ -std=c++11 -O3 -funsafe-math-optimizations -Wno-deprecated-declarations -I../Rack-SDK/include \
  -I../Rack-SDK/dep/include -Isrc tests/pvsynth_module_check.cpp -L../Rack-SDK -lRack -o build/pvsynth_module_check
DYLD_LIBRARY_PATH=../Rack-SDK build/pvsynth_module_check a.wav b.wav build/pvsynth_module.wav
```

2026-12-11: all ok. CPU, 16 voices at 48 kHz on this Mac (M-series): 6 % of a core, 10 % with Morph,
24 % / 42 % with Unison 4.

# COIL checks

`tests/coil_check.cpp` checks the oscillator (`src/Coil.hpp`): the harmonic series, a moving twist without
clicks, Spin, Stretch, the three series. `tests/coil_module_check.cpp` runs the module itself: level, the 8 V
ceiling, the gate and resting channels, mono V/OCT under a poly gate, NaN on every jack, CPU.

```bash
clang++ -std=c++11 -O3 -funsafe-math-optimizations -ffp-contract=off -I../Rack-SDK/include -I../Rack-SDK/dep/include -Isrc tests/coil_check.cpp -o build/coil_check && build/coil_check
clang++ -std=c++11 -O3 -funsafe-math-optimizations -ffp-contract=off -I../Rack-SDK/include -I../Rack-SDK/dep/include -Isrc tests/coil_module_check.cpp -L../Rack-SDK -lRack -o build/coil_module_check
DYLD_LIBRARY_PATH=../Rack-SDK build/coil_module_check
```

# WEIRD FUZZ match test + module check

`src/WeirdFuzz.hpp` is a port of `weird-fuzz/src/fuzz.rs` (the [WEIRD FUZZ](https://github.com/SpacekidLabs/weird-fuzz) plugin's engine).
Its files are compiled in by path, so it needs the weird-fuzz repo next to this one (`../weird-fuzz`). 11 settings: as it opens, x2,
ORDER alone, 1-BIT, RESTART and BACK, nothing turned up, everything changing while it runs (48, 44.1, 96 kHz)
and mono. Compared: both outputs and the dry sound. `Engine(sr, true)` is how the module runs it (see the header).

```bash
cargo build --release --manifest-path tests/weird-fuzz-ref/Cargo.toml
clang++ -std=c++11 -O3 -funsafe-math-optimizations -fno-unsafe-math-optimizations -ffp-contract=off -Isrc tests/weirdfuzz_match.cpp -o build/weirdfuzz_match
for v in $(seq 0 10); do cmp <(tests/weird-fuzz-ref/target/release/weird-fuzz-ref $v) <(build/weirdfuzz_match $v) && echo "$v same"; done
```

All 11 are the same, bit for bit (WEIRD FUZZ 0.1.0).

`tests/weirdfuzz_module_check.cpp` runs the module itself: its delay with and without x2, the plugin's sound,
loudness, switching x2, one cable in, voices side by side, CV, silence, NaN on every jack, the 10 V limit,
dragging and undo, CPU.

```bash
clang++ -std=c++11 -O3 -funsafe-math-optimizations -fno-unsafe-math-optimizations -ffp-contract=off -I../Rack-SDK/include -I../Rack-SDK/dep/include -Isrc tests/weirdfuzz_module_check.cpp -L../Rack-SDK -lRack -o build/weirdfuzz_module_check
DYLD_LIBRARY_PATH=../Rack-SDK build/weirdfuzz_module_check
```
