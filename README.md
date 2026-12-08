# SpaceKidLabs for VCV Rack

VCV Rack 2 modules by [SpaceKidLabs](https://spacekidlabs.com), in one plugin: **FAX** and **MARBLE**.

## FAX

Sends your sound down a fax or phone line as a 1-bit picture and plays back what prints. A C++ port of the
FAX plugin's engine (0.0.2), in a 12HP panel in the plugin's own look.

![FAX in VCV Rack](docs/fax-rack.png)

- **Paper**: the left line of the first channel, printing as it plays (newest line at the print head).
- **FAX / PHONE**: a wide fax line, or the sound squeezed through an 8 kHz phone line first. The LINE gate flips it.
- **Dither, Resolution, Mix**, and the line's damage: **Noise, Dropouts, Skew, Paper feed**. CV in for all seven, 10 V = full range, added to the knob.
- **In L / In R** (R normalled to L), **Out L / Out R**, polyphonic up to 16 channels. Latency: 390 samples at 48 kHz.
- Right-click: the plugin's 14 presets and Output.
- Silence in, silence out: unlike the plugin (for now), line noise is not printed where there is no sound.

`scripts/make_fax_svgs.py` draws its panel.

## MARBLE

Two dropped marbles, made for Rack (no plugin version). A trigger or the DROP button drops a marble, and it
bounces: a run of hits that gets faster and softer as it settles. Each gap is BOUNCE times the last one, and
each hit is softer by √BOUNCE.

![MARBLE in VCV Rack](docs/marble-rack.png)

- **BOUNCE**: how fast the gaps shrink (0.45× to 0.95× the last gap). **DROP**: the drop height, the time to the first hit (15 ms to 2 s), so how long the whole run lasts. Both have a CV input (10 V = a full turn).
- **TRIG** in drops the marble; a trigger while it still bounces picks it up and drops it again. The knobs are read at the drop.
- **Out**: TRIG, a 1 ms trigger on every hit, and VEL, the last hit's velocity (0–10 V, held). The LEDs flash with them; the DROP button lights while the marble bounces.
- **Screen**: each marble's whole run as a dim path, the marble where it is now, and a tick under the floor for every hit.
- **Right-click menu**: *Sync to the triggers* (off, or 4/8/16/32 steps per gap between incoming triggers: hits snap to those steps, so a synced marble settles in ratchets), *Hit on the drop too*.

`scripts/make_marble_svgs.py` draws its panel, knobs, jacks and button; `tests/marble_check.cpp` checks the engine.

## Build

Needs the [Rack 2 SDK](https://vcvrack.com/manual/PluginDevelopmentTutorial) in `../Rack-SDK` (or set `RACK_DIR`).

```bash
make install
```

Panel text is drawn in code from `res/fonts`. The SpaceKidLabs lockup is `res/spacekidlabs-logo.svg`.

## License

GPL-3.0-or-later (full text in [LICENSE](LICENSE)). Third-party material: [THIRD_PARTY.md](THIRD_PARTY.md).
