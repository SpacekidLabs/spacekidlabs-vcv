# Tests

## MARBLE checks

`src/Marble.hpp` has no plugin to match: MARBLE was picked from the GRAVITY ear test. `tests/marble_check.cpp` checks that a free run
follows that test's maths (first gap, gaps × Bounce), that levels fall by √Bounce, that a synced run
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
