# SpaceKidLabs for VCV Rack

VCV Rack 2 modules by [SpaceKidLabs](https://spacekidlabs.com), in one plugin: **FAX**, **MARBLE**, **GENDY**, **ALIAS**, **PV SYNTH**, **ODD DIODE**, **PHASER**, **ALIAS FILTER**, **COIL**, **WEIRD FUZZ**, **RASTER** and **RASTER X4**.

## FAX

Sends your sound down a fax or phone line as a 1-bit picture and plays back what prints. A C++ port of the
FAX plugin's engine (0.0.2), in a 12HP panel in the plugin's own look.

<img src="docs/fax-rack.png" alt="FAX in VCV Rack" width="180" height="380">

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

<img src="docs/marble-rack.png" alt="MARBLE in VCV Rack" width="150" height="380">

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

## GENDY

Dynamic stochastic synthesis after Xenakis, as a 16HP oscillator: a waveform of breakpoints whose heights and
durations walk at random, cycle after cycle. The sound is a C++ port of the [GENDY](https://github.com/SpacekidLabs/gendy)
plugin's engine (one oscillator, no Interact), checked bit for bit against it ([tests/README.md](tests/README.md)).

<img src="docs/gendy-rack.png" alt="GENDY in VCV Rack" width="240" height="380">

- **Screen**: the first channel's breakpoints, the one being read in coral, the walk and barrier top left, the point count, evolving or frozen.
- **Mutation**: Time (how far durations walk), Amp (how far heights walk). **Wave**: Points (3–24), Evol (how fast it walks). Each has a CV jack right under it.
- **Sound**: Pitch (±4 octaves around C4), FM trimpot, Freeze (latches), Reset (start over from the shape), ATK / REL (an envelope on both outs, opened by GATE).
- **Jacks**: V/Oct (sets the channel count, poly up to 16), FM (exponential, through the trimpot), Gate (with nothing patched the envelope stays open),
  Freeze gate (frozen while high, with the button), Reset trigger, Time/Amp/Evol CV (10 V = full), Points CV (10 V = +21), Out L / Out R.
  Out L alone is mono; with R patched, channels spread across the field by Width (one channel stays in the middle). About ±5 V, soft ceiling at 6 V.
- **Right-click menu**: Walk (uniform, gaussian, cauchy, logistic, hénon), Barrier (reflect, wrap, fold), Shape (sine, triangle, saw, pulse,
  random, noise; a new shape restarts the wave), Even evolution across pitch, Curve, Smooth, Range, Tone, Width, Seed, Output. All saved with the patch.

`scripts/make_gendy_svgs.py` draws GENDY's panel, knobs and buttons.

## ALIAS

A saw whose harmonics fold back at a virtual sample rate you move, as a 12HP poly oscillator: harmonic k·f lands at
k·f folded into 0…rate/2, like aliasing in a sample-rate reducer but without the steps, so it sweeps smoothly. The
sound is a C++ port of the [ALIAS](https://github.com/SpacekidLabs/alias) plugin's oscillator; its envelopes, LFO,
filter and voices are left out, to be patched.

<img src="docs/alias-rack.png" alt="ALIAS in VCV Rack" width="180" height="380">

- **Screen**: the folded spectrum of the first channel, as in the plugin. 0 Hz on the left wall, rate/2 on the right, a bar per harmonic as tall as it is loud. Red bars landed straight, blue ones bounced back off a wall.
- **RATE** and **TRACK / FIXED**: Tracked sets the rate as a ratio of the note (1.05–40×, the same colour on every key); Fixed sets it in Hz (100 Hz–20 kHz, every note folds differently).
- **TILT** (bright to dark), **SPREAD** (harmonics across the stereo field), **FM** (exponential, from the FM jack), **RATE CV** (trimpot, 1 V/oct at 100 %).
- **Jacks**: V/OCT (sets the channel count, poly up to 16), FM, RATE, TILT, SPREAD CV, GATE with **ATK / REL** (an envelope on both outs; unpatched, it stays open), Out L / Out R. Out L alone is mono. About ±5 V a voice, clean up to 6 V, soft ceiling at 10 V.
- **Right-click menu**: Tune (±24 semitones), Output (−24 to +12 dB).

`scripts/make_alias_svgs.py` draws ALIAS's panel, switch and knob parts; `tests/alias_check.cpp` checks the oscillator.

## PV SYNTH

A WAV played through a phase vocoder, as a 20HP poly voice: stretch it, freeze it, scrub it and play it in tune on
any note, with the formants kept or moved and a morph into a second sample. The engine is a C++ port of the
[PV Synth](https://github.com/SpacekidLabs/PV_SYNTH) plugin's (analysis, playheads, onset re-alignment, noise and smear,
pitch shift, formant correction, morph, unison); its gesture, drone and mono/glide modes, MTS-ESP and velocity are left out.

<img src="docs/pv-synth-rack.png" alt="PV SYNTH in VCV Rack" width="300" height="380">

- **Sample**: drop a WAV on the module or load one from the right-click menu. The screen shows the sample, its name, the playheads and two loop markers to drag. No sounds come with it.
- **POSITION** (where playheads start; moves them live, scrubs at SPEED 0), **SPEED** (−4 to 4×, below 0 = backwards), **SMEAR** (random phase, clear to a wash), **FORMANT** (±24 st; 0 keeps the sample's colour on every note), **MORPH** (into sample B). A CV jack under each.
- Trimpots: **TRANS** (keeps attacks sharp), **NOISE**, **SPREAD** (each channel starts elsewhere and drifts), **ATK / REL**.
- **FREEZE** and **PING-PONG** buttons; FREEZE also as a gate jack.
- **Jacks**: V/OCT (sets the channel count, poly up to 16; 0 V = the root note), GATE (restarts at POSITION and opens ATK/REL; unpatched, it stays open), FREEZE, RESET (every playhead back to POSITION), Out L / Out R. Out L alone is mono.
- **Right-click menu**: load / remove sample B and its pitch, loop mode (loop, ping-pong, one shot), gate restart, FFT size (2048 or 4096), morph mode (blend or colour), root note, fine tune, unison (copies, detune, width), Output. Both samples are saved in the patch.

`scripts/make_pvsynth_svgs.py` draws its panel and buttons; `tests/pvsynth_check.cpp` and `tests/pvsynth_module_check.cpp` check the engine and the module.

## ODD DIODE

A fuzz from a diode pair with a different diode on each side of the wave, next to odd harmonics, as a 10HP
stereo poly effect. The engine is a C++ port of the [ODD DIODE](https://github.com/SpacekidLabs/odd-diode)
plugin's, with its auto-gain; the plugin's harmonic levels and harmonics drive stay at their defaults.

<img src="docs/odd-diode-rack.png" alt="ODD DIODE in VCV Rack" width="150" height="380">

- **Screen**: a slow sine through the real circuit at ten input levels. The top half (the up diode) in lavender, the bottom half (the down diode) in cream, so a lopsided pair shows two shapes.
- **Diodes** (up · down): Silicon · silicon, Germanium · LED, Germanium · germanium.
- **DRIVE** (0–36 dB), **BIAS** (pushes the wave toward one diode), **CAP** (both sides, 1–150 nF), **ODD** (blend from the diodes to the odd harmonics), **TONE** (800 Hz–20 kHz), **MIX**.
- Auto-gain is always on: DRIVE, the pair, BIAS, CAP and ODD keep about the same loudness.
- **Jacks**: CV for DRIVE (3.6 dB a volt), BIAS (20 % a volt), ODD and MIX (10 % a volt); In L / In R (R normalled to L, poly up to 16), Out L / Out R. Bypass passes the input through.
- **Right-click menu**: Quality, Low (4x oversampling, lighter) or High (8x, less aliasing).

## PHASER

The SpaceKidLabs phaser as a 10HP stereo poly effect: a chain of allpass stages that each drift a
little on their own, with feedback that stays in tune all the way up. The engine is a C++ port of the
[PHASER](https://github.com/SpacekidLabs/phaser) plugin's, the same sound sample for sample.

<img src="docs/phaser-rack.png" alt="PHASER in VCV Rack" width="150" height="380">

- **Screen**: a live notch map of the last 2.5 seconds. Time runs across, frequency goes up, and the notches are the dark bands. A cream line follows the middle of the sweep.
- **Stages**: 4, 8 or 12, or **DUAL** (two chains of 8, the second 2.3 times higher).
- **RATE** (0.02–5 Hz), **DEPTH** (how far the sweep goes), **CENTRE** (the middle of the sweep), **FEEDBK** (sharper peaks between the notches), **DRIFT** (how far each stage wanders), **MIX**.
- **CLOCK**: one pulse a beat locks the sweep to it. While it's patched, RATE picks how long one sweep takes, from 1/4 triplet to 4 bars (2 bars at the default).
- **Jacks**: CV for RATE (10 % a volt), CENTRE (V/OCT) and FEEDBK (9 % a volt), CLOCK; In L / In R (R normalled to L, poly up to 16), Out L / Out R. Bypass passes the input through.
- A safety limit keeps the outputs within ±10 V: with Dual or high feedback the lows under the sweep can add up far past that. Below 10 V it does nothing.
- **Right-click menu**: Motion (Sweep, or Hits: the notches jump up on loud hits and glide back down), the Iron, Round and Dark Top switches, and sliders for Cross, Space, Orbit, Level, and the Hits sensitivity and glide.

## ALIAS FILTER

A digital ceiling you move, as a 10HP stereo poly effect. Highs above the ceiling are not cut: they
fold back down below it, like a converter running too slow, but without the extra copies a
bitcrusher leaves. The engine is a C++ port of the
[ALIAS FILTER](https://github.com/SpacekidLabs/alias-filter) plugin's, the same sound sample for sample.

<img src="docs/alias-filter-rack.png" alt="ALIAS FILTER in VCV Rack" width="150" height="380">

- **Screen**: the spectrum with the ceiling as a blue wall and the floor as a red one. Folded partials show where they bounced to, with a grey mark where they came from.
- **CEILING** (200 Hz–20 kHz, 2.4 kHz to start), the big blue knob.
- **FLOOR**, the big red knob: all the way left is off. From there up it folds the lows up, sitting 6 down to 1 octave under the ceiling, so the two move together.
- **FM** (two-way, 0 in the middle, 1 octave a volt at 100 %), **RESO** (what touches the ceiling rings), **WIDE** (left ceiling down, right up), **MIX**.
- **Jacks**: CV for FLOOR and RESO (10 % a volt), V/OCT and FM for the ceiling; In L / In R (R normalled to L, poly up to 16), Out L / Out R. Bypass passes the input through.
- The outputs stay within ±10 V. Same delay as the plugin: 512 samples at 48 kHz, about 11 ms.

## COIL

A raw 14HP poly oscillator made of up to 128 harmonics, where the phase of each one is turned by how high it is.
Holding the twist still barely changes the sound; while it moves, the harmonics chirp apart and snap back. The
oscillator is a C++ port of the [COIL](https://github.com/SpacekidLabs/coil) plugin's.

<img src="docs/coil-rack.png" alt="COIL in VCV Rack" width="210" height="380">

- **Screen**: the first channel's harmonics 1 to 12 as strands, the fundamental in orange. They slide as the twist moves; the ones a series leaves out are dotted lines.
- **TWIST** (0 to 200 rad): move it, or patch an envelope or LFO into its CV (10 rad a volt), to hear the chirp.
- **SPIN** (±10 Hz, 1 Hz a volt): a steady twist, so held notes beat and ring inharmonic.
- **BRIGHT**: up keeps the high harmonics loud. **STRETCH**: down for dull metal, up for bells. **RIPPLE**: formants across the harmonics. A CV jack under each.
- **SERIES**: all harmonics, no thirds (every third one gone), or Möbius (only the square-free ones, some upside down).
- **SPREAD**: the harmonics across the stereo field. **ATK / REL**: 1 ms to 2 s and 5 ms to 5 s.
- **Jacks**: V/OCT and GATE (poly up to 16; GATE opens ATK/REL, unpatched it stays open), Out L / Out R. Out L alone is mono.
- **Right-click menu**: Ripple density and sweep, Tune, Output.

`scripts/make_coil_svgs.py` draws its panel, faders and switch; `tests/coil_check.cpp` and `tests/coil_module_check.cpp` check the engine and the module.

## WEIRD FUZZ

A fuzz that bends every cycle of the sound before it distorts it, as a 10HP stereo poly effect. The engine is a
C++ port of the [WEIRD FUZZ](https://github.com/SpacekidLabs/weird-fuzz) plugin's, the same sound sample for sample.

<img src="docs/weird-fuzz-rack.png" alt="WEIRD FUZZ in VCV Rack" width="150" height="380">

The words are the controls: drag one sideways, and its letters change the way the sound does. The red wave on top is one cycle after the bend and the crunch.

- **SPOT, RESTART, BACK** (the small words) pick how each cycle is bent. SPOT winds it tight around one place: drag sideways for where, up and down for how tight. RESTART reads it 1 to 4 times too fast and starts it again. BACK plays it forwards, then backwards from the needle.
- **CRUNCH**: 0 to 20 dB into a pair of diodes, **Si** (silicon and germanium) or **Ge** (germanium on both sides).
- **×2**: click it for a second bend and crunch. **1-BIT**: click it for a 1-bit sound, drag it for the rate (1 to 16 kHz).
- **ORDER** adds a fold after a smear, minus the same smear after the fold. **MIX** blends in the dry sound, in time with the wet.
- About as loud as the dry sound whatever you turn. The outputs stay within ±10 V.
- **Jacks**: CV for SPOT (10 % a volt, and it goes round; in RESTART and BACK it moves those), CRUNCH (2 dB a volt), 1-BIT and ORDER (10 % a volt); In L / In R (R normalled to L, poly up to 16), Out L / Out R. Bypass passes the input through.
- It needs whole cycles to bend them, so the sound comes out about 27 ms late, 55 ms with ×2 on.

`scripts/make_weirdfuzz_svgs.py` draws its panel; `tests/weirdfuzz_match.cpp` and `tests/weirdfuzz_module_check.cpp` check the engine and the module.

## RASTER

Image effects for sound, as a 12HP stereo effect. What comes in is drawn as a picture, time across and pitch up; an
image effect edits the picture, and the edited picture is played. The engine is a C++ port of the
[RASTER](https://github.com/SpacekidLabs/raster) plugin's; every effect gives the same picture, bit for bit.

<img src="docs/raster-rack.png" alt="RASTER in VCV Rack" width="180" height="380">

- **Screen**: the sound as it came in on the left, after the effect on the right. Black was there before, pink is what the effect added, grey what it took away.
- **Effect**: click its name for the list, or the arrows for the next one: Blur, Sharpen, Edge, Shift, Shear, Rotate, Mirror, Pixel Sort, Shuffle, Posterize, Mask, Swirl, Grow, Feedback, Datamosh.
- **Two knobs and Mix**: drag the round handles on the picture, or the bars. The knobs are named and shown in the effect's own units, and you can type in them too. A bar's mark is the knob, its strip what is heard with CV.
- **Fast / Sharp**: Sharp hears low notes better, Fast is sooner. The sound comes out about 60 ms late, 31 ms on Fast.
- **Jacks**: CV for the effect (0 to 10 V goes through all of them), both knobs and Mix (10 % a volt); **Clock** sets the tempo for Mask, Feedback and Datamosh; **Mosh** starts a new key in Datamosh; In L / In R (R normalled to L), Out L / Out R. Bypass passes the input through.
- **Right-click menu**: the shape Mask uses, what a clock pulse is (1/16, 1/8, 1/4, 24 PPQN), the tempo without a clock, Output.

## RASTER X4

RASTER with four effects one after the other, as in the plugin, in 34HP.

<img src="docs/raster-x4-rack.png" alt="RASTER X4 in VCV Rack" width="510" height="380">

- **Screen**: the sound as it came in, then the picture after each effect. Click an empty picture to pick an effect for it.
- Each effect has its own two knobs, Mix, a square that switches it off, and four CV jacks, named after what they move.
- Feedback sends its echoes back to the first effect, so all four edit every repeat.
- **Mix all** (the sound as it came in against all the edits, in time with each other) and **Output** (±24 dB), each with CV. A limiter holds the outputs at about 5 V, and shows what it takes off.
- The sound comes out about 92 ms late, 47 ms on Fast. The rest is as on RASTER.

`scripts/make_raster_svgs.py` draws both panels; `tests/raster_compare.sh`, `tests/raster_check.cpp` and `tests/raster_module_check.cpp` check the engine and the modules.
