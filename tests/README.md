# Tests

## MARBLE checks

`src/Marble.hpp` has no plugin to match: MARBLE was picked from the GRAVITY ear test. `tests/marble_check.cpp` checks that a free run
follows that test's maths (first gap, gaps × Bounce), that levels fall by √Bounce, that a synced run
lands on the grid once per step, and that stepping at 48 kHz fires every planned hit on time.

```bash
c++ -std=c++11 -O2 -ffp-contract=off -Isrc tests/marble_check.cpp -o build/marble_check && build/marble_check
```
