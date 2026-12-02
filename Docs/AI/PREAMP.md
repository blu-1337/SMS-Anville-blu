# PRE preamp (vintage model, 1.3.11; stackable since 1.3.12)

PRE is the fourth vintage model (`VintageModel::pre`, value 3, appended; the popup lists Off, PRE, GSP1200 Sampler, GS950 Unit). It replaced the 1.3.8/1.3.9 INPUT-side PRE: INPUT is plain gain again and the `kParameterPreampType` host parameter was removed before any release. A project saved by those builds loads without a PRE type (no migration). Display names are generic. Since 1.3.11 N-73, S-4KB, A-2520, TAPE, TUBE and FUZZ are ports of Airwindows algorithms (MIT, `Common-Src/DSP/AirwindowsPre.hpp`); the other types are original waveshapers.

## Behaviour

- `VintageSettings::voicing` holds the `PreampType` (0 CLEAN .. 13 HALF) for model 3; `sanitize` clamps it to 13 for PRE and to 5 for the other models. `vintageWithModel` picks N-73 and 9 dB of drive on entering PRE and restores voicing Open and 0 dB on leaving. `driveDb` is the preamp's input gain; `mix` is dry/wet; bits, rate and tone are unused.
- `VintageProcessor` lane keys: 8 + type (PRE with CLEAN is key 0, an exact bypass). Only PRE lanes touch `Lane::preamp`; the other models never run any preamp code, so PRE costs nothing unless selected (tested: a drum model after PRE equals one after any other model). PRE does not switch a pad to the linear read (`vintageColoursRead`).
- Works wherever vintage does: per pad (not in Export Processed) and global (each bus).
- Every curve has unity small-signal slope, so a quiet signal keeps its level and a driven one saturates.

## DSP (`Common-Src/DSP/Preamp.hpp`)

Types 1-6 (Airwindows, double precision, `AirwindowsPre.hpp`; see the table). The rest, per channel: curve `s(u)` with closed-form antiderivative `F`, first-order ADAA `y = (F(u) - F(u1)) / (u - u1)` (falls back to `s` of the midpoint for tiny steps; no oversampling), optional DC blocker (asymmetric types) and tone one-pole.

| Index | Label | Curve | Extras |
| --- | --- | --- | --- |
| 0 | CLEAN | none | bypass |
| 1 | N-73 | Airwindows Channel9, Neve mode | highpass, slew clamp; makeup 0.804 |
| 2 | S-4KB | Airwindows Channel9, API mode | makeup 0.803 |
| 3 | A-2520 | Airwindows Channel9, SSL mode | makeup 0.804 |
| 4 | TAPE | Airwindows ToTape9 (defaults, no flutter) | makeup 1.08 |
| 5 | TUBE | Airwindows Tube2 (Tube 0.5) | makeup 0.435 |
| 6 | FUZZ | Airwindows Distortion, Mojo mode | makeup 0.645 |
| 7 | DIODE | exponential knee, ceilings 1 / 0.85 | DC blocker, trim |
| 8 | CLIP | linear to 0.5, quadratic knee, hard ceiling 1 (odd harmonics) | none |
| 9 | VALVE | biased algebraic curve (bias 0.3): brighter, more 3rd than TUBE | DC blocker |
| 10 | GERMAN | tanh with bias 0.35, dark and chewy | DC blocker, 6.5 kHz one-pole, trim |
| 11 | WARM | tanh with bias 0.3, broadcast-tube warmth | DC blocker, 5 kHz one-pole, +25 % band below 250 Hz |
| 12 | RECT | full-wave rectifier abs(tanh), octave-up grit | DC blocker |
| 13 | HALF | half-wave rectifier max(tanh, 0) | DC blocker, fixed +4.6 dB (it loses level by design) |

Auto-gain: a trim (at most +1.7 dB) fades in as DRIVE rises from 0 to +12 dB so driven levels of all types stay within about 4 dB of TAPE. `Preamp::configure` runs at the vintage control rate, every 16 samples (one `log2`); `process` has no allocation, lock or I/O, and states below 1e-20 flush to zero. A type change resets the states.

## Airwindows ports (1.3.11)

Source: github.com/airwindows/airwindows, master commit `3db867bb543dc19a334e77736873a3010e7ffa97`, `plugins/WinVST/<Name>/<Name>Proc.cpp` (`processDoubleReplacing`) for Channel9, ToTape9, Tube2 and Distortion; MIT, licence in `licenses/Airwindows-MIT.txt`, packaged by `scripts/package_licenses.py`. Mono objects, per-sample, no allocation. The console modes differ in highpass corner, slew limit and (at 88.2 kHz and above) a 2-pole lowpass; Drive follows the auto-gain amount. Dropped from the originals: the 1e-17 denormal noise (explicit flush instead), ToTape9 flutter, bias and its ClipOnly3 stage (latency), input and output gains (the chain has them). Makeup constants were measured for unity small-signal level; TUBE (+0.55) and FUZZ (+0.4) trim further as DRIVE rises, because both lose level when pushed. TAPE settles to about -200 dB, not exact zero, after silence (its head-bump integrator). ToTape9 keeps at most 15 averaging points (rates up to 352 kHz). Engines live in a `std::variant`, one at a time, to keep each `VintageProcessor` lane small (64 pads each own one); `anvillesampler_core_tests` links with an 8 MB stack for that reason. PRE DRIVE spans 0-72 dB (`kVintagePreMaximumDriveDb`, default 9 dB; other models 24 dB).

## UI

The VINTAGE popup grew to 600 x 270. Model buttons are indexed by model value (`layout::vintageModelSlot` gives the display order). Choosing PRE shows 13 type buttons (`vintagePreType`, two rows of seven, grouped by character; the target is `vintageVoicing` with the type as index) and only the DRIVE and MIX knobs. The button reads `VINTAGE: PRE <type>`.

## Tests and cost

`preamp` (CLEAN exactness, bounded and finite, no denormals, level spread, harmonics, the vintage chain), `ui-input-routing` (PRE in the popup), `ui-geometry` (layout, model order). Measured in Release: 0.04-0.21 % of one core per type (48 kHz stereo).
