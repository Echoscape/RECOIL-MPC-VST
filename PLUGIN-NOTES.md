# Recoil (ECHOSCAPE): drum layering for the MPC

An original ECHOSCAPE insert effect in the spirit of Cableguys Snapback, with a glitch-themed screen. Put it on a drum track. Recoil detects every hit and adds two layers:

* **TRANSIENT** starts on the hit: clicks, snaps, air, sizzle, clap tails, sub thumps.
* **SNAPBACK** is placed *before* the hit so it **ends exactly on it**: reverse swells, suck-ins, spin-ups, stutters. This creates movement between the beats.

## Look-ahead and latency

A sound can only be placed before a hit if Recoil hears the hit early. So Recoil delays the track by the **Lookahead** time (Off, 50, 100, 200 or 400 ms; default 200) and reports that latency to the MPC. The reported latency also includes 4 ms of room for negative Shift and a 1.5 ms limiter look-ahead.

* If the MPC compensates plugin latency on your setup, everything stays in time.
* If it doesn't, the track plays late by that amount. In that case, nudge the track or use a shorter Lookahead.
* Snapback samples longer than the look-ahead start part-way through, so they still end on the hit.
* With Lookahead **Off** there is no delay, and Snapback layers can only start on the hit.

## Triggering

* **Trigger**: Audio, MIDI, or Audio + MIDI.
* **Algorithm**:
  * **Drums**: a fast, attack-weighted detector.
  * **General**: smoother, for percussion, hats and bass.
  * **Complex**: three bands, any of which can fire; for dense loops.
* **Threshold**: the minimum hit level.
* **Detail**: how much quieter than recent hits a hit can be and still trigger.
  * 50% ignores ghost notes. 100% catches them.
  * It also sets how sharp an attack must be.
* **Response**: the minimum time between triggers.
* **Det Low Cut / Det High Cut**: the range the detector listens to. For example, high-pass to trigger only from snares.
* **Monitor**: hear what the detector hears, with a click on every trigger.

Each hit is confirmed 3 ms after it starts. That is how its real peak is known for Detail and Dynamics without moving the layer off the hit.

## Per layer (T = Transient, S = Snapback)

* Switches: On, Solo, Reverse, Polarity.
* **Sample**: the layer's sound.
* **Volume**: −∞ to +6 dB.
* **Pitch**: ±12 st.
* **Shift**: ±4 ms, to line up phase.
* **Attack**: fade-in, 0.1–200 ms. **Decay**: 10 ms to Hold.
* **Low Cut / High Cut**.
* **Width**: 0–200%.
* **Pan**, plus **Pan Follow**, which places the layer where the hit sits in the stereo field.
* **Dynamics**: 0% = fixed level, 100% = follows how hard each hit is.

## Output

**Dry**, **Layers**, the transient-aware **Limiter** with **Ceiling**, click-free **Bypass** (to the equally delayed dry, so nothing jumps) and **Output**.

## Samples (and the sample pool)

The **Sample** knobs browse one list:

1. **32 built-in ECHOSCAPE layers**, made from scratch for Recoil:
   * 16 Transient: Analog Click, Tape Knock, Vinyl Pop, Rim Tap, Finger Snap, Stereo Sizzle, Air Puff, Digi Blip, Metal Ping, Bit Zap, Clap Tail, Wood Block, Sub Thump, Glitch Crunch, Shaker Tick, Laser Tick.
   * 16 Snapback: Reverse Cymbal, Reverse Snare, Noise Suck, Tape Spin-Up, Vinyl Rewind, Reverse Clap, Glitch Stutter-In, Reverse Reverb, Riser Short, Reverse 808, Laser Rise, Reverse Hat, Air Inhale, Bitcrush Build, Reverse Chord Blip, Granular Rush.
2. **Your WAVs** in `Recoil Samples/` at the root of the MPC drive (sub-folders are fine).
3. **Your projects' sample pools.**
   * Akai's SDK doesn't give plugins the live sample pool of the open project.
   * Instead, Recoil scans the drive (up to 3 folders deep) for the pool folders that saved MPC projects keep next to their `.xpj` files (`<project>_[ProjectData]`).
   * Each sample is listed with its project's name ("Pool: My Beat").
   * Save the project once and its samples appear the next time Recoil loads.

Notes on the list:
* It is read when the plugin loads, up to 4096 files.
* Samples load in the background, and only once a knob stops moving.
* Up to 6 s per layer is used.
* Projects remember the chosen samples by file name.

## The visualizer (PERFORM page, F1)

* **Scope:** the selected Snapback waveform runs into the **HIT** line and the Transient waveform starts from it, so you can see how the layers stack. Your own samples show a generic frame.
* **Hit burst:** a glitch burst fires on every detected hit, which makes setting the Threshold easy.
* **Meter:** an output meter.
* **Labels:** sample names and sources.
* **Switches:** On/Solo for each layer, Bypass, Limiter and Monitor.
* **XY pad:** layer balance, with Snapback volume across and Transient volume up and down.
* **Readouts:** Threshold, Detail, Lookahead and Algorithm.

How it moves: an MPC skin can't draw live, so each moving part is a "film strip" of images that follows a display parameter Recoil updates about 40 times a second.

## Presets (13)

Analog Snap · Vinyl Air · Hyperpop Glitch Hit · Tape Rewind Kick · Clap Tail Lift · Sizzle Top · Sub Boom · Laser Pop · Foley Snap · Riser Snare · Granular Rush · Slushwave Haze · Clean Click

## Pages

| Key | Page |
|---|---|
| F1 | PERFORM, plus a TRIGGER sub-tab |
| F2 | TRANSIENT |
| F3 | SNAPBACK |
| F4 | OUTPUT |

**PERFORM Q-Links:**
* 1–2: layer samples
* 3–4: layer volumes
* 5–6: Threshold and Detail
* 7–8: pitches
* 9–10: T Decay and S Attack
* 11–12: shifts
* 13–14: Dry and Layers
* 15: T Width
* 16: Output

## Build

```
python3 tools/make_samples.py                      # (re)make the built-in layers (numpy)
python3 tools/build.py <this>/plugins/Recoil --target native
python3 <this>/plugins/Recoil/skin/build_skins.py --sdk .   # needs Pillow + numpy
python3 tools/build.py <this>/plugins/Recoil
```

## Tested (native build, `tests/recoil_test.cpp`)

The test runs on a fake MPC drive containing a project pool and a `Recoil Samples` folder, using a 4-bar loop.

* **Detection:** Detail 50% gives exactly 16 layers for 16 hits, ignoring the ghost notes. Detail 100% catches them.
* **Timing:**
  * The Transient layer starts within 7 samples (0.16 ms) of each delayed hit.
  * Snapback energy in the 50 ms before each hit is about 950× what remains after it.
* **Bypass:** sample-exact against the dry signal delayed by the reported latency.
* **Limiter:** holds a −1 dB ceiling with both layers at +6 dB.
* **Library:** the pool sample is found as "Pool: My Beat", loads in the background and plays.
* **Presets:** all 13 run clean.
* **host_sim:** passes on 13 seeds, including a byte-identical state round-trip.
* **Not tested here:** whether the MPC compensates the reported latency on your OS version. Check it with Bypass on and off.
