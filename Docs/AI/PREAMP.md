# PRE preamp (vintage model, 1.3.11; chain 1.3.12; revised 1.3.13)

PRE is the fourth vintage model (`VintageModel::pre`, value 3, appended; the popup lists Off, PRE, GSP1200 Sampler, GS950 Unit). It replaced the 1.3.8/1.3.9 INPUT-side PRE: INPUT is plain gain again and the `kParameterPreampType` host parameter was removed before any release. A project saved by those builds loads without a PRE type (no migration). Display names are generic. Since 1.3.11 N-73, S-4KB, A-2520, TAPE, TUBE and FUZZ are ports of Airwindows algorithms (MIT, `Common-Src/DSP/AirwindowsPre.hpp`); the other types are original waveshapers.

## Behaviour

- `VintageSettings::voicing` holds the `PreampType` (0 CLEAN .. 11 WARM) for model 3; `sanitize` sends a retired type to CLEAN (5 max for the other models). `vintageWithModel` picks N-73 and 9 dB of drive on entering PRE and restores voicing Open and 0 dB on leaving. `driveDb` is the preamp's input gain; `mix` is dry/wet; bits, rate and tone are unused.
- `VintageProcessor` lane keys: 8 + type (PRE with CLEAN is key 0, an exact bypass). Only PRE lanes touch `Lane::preamp`; the other models never run any preamp code, so PRE costs nothing unless selected (tested: a drum model after PRE equals one after any other model). PRE does not switch a pad to the linear read (`vintageColoursRead`).
- Works wherever vintage does: per pad (not in Export Processed) and global (each bus).
- Every curve has unity small-signal slope, so a quiet signal keeps its level and a driven one saturates.

## DSP (`Common-Src/DSP/Preamp.hpp`)

Types 1-6 (Airwindows, double precision, `AirwindowsPre.hpp`; see the table). The rest, per channel: curve `s(u)` with closed-form antiderivative `F`, first-order ADAA `y = (F(u) - F(u1)) / (u - u1)` (falls back to `s` of the midpoint for tiny steps; no oversampling), optional DC blocker (asymmetric types) and tone one-pole.

| Index | Label | Curve | Extras |
| --- | --- | --- | --- |
| 0 | CLEAN | none | bypass |
| 1 | CONSOLE | Airwindows Channel9, Neve mode | highpass, slew clamp |
| 2 | (retired S-4KB) | loads as CONSOLE (1.3.15) | - |
| 3 | (retired A-2520) | loads as CONSOLE (1.3.15) | - |
| 4 | TAPE | Airwindows ToTape9 (defaults, no flutter) | makeup 1.08 |
| 5 | TUBE | Airwindows Tube2 (Tube 0.5) | makeup 0.435 |
| 6 | FUZZ | original Big Muff style model: highpass 70 Hz, two asinh (antiparallel diode) clippers with first-order ADAA, mid-scooped tone blend | no third-party code; makeup 0.4 |
| 7 | DIODE | exponential knee, ceilings 1 / 0.85 | DC blocker, trim |
| 8 | CLIP | linear to 0.5, quadratic knee, hard ceiling 1 (odd harmonics) | none |
| 9 | VALVE | biased algebraic curve (bias 0.3): brighter, more 3rd than TUBE | DC blocker |
| 10 | GERMAN | tanh with bias 0.35, dark and chewy | DC blocker, 6.5 kHz one-pole, trim |
| 11 | WARM | tanh with bias 0.3, broadcast-tube warmth | DC blocker, 5 kHz one-pole, +25 % band below 250 Hz |

Auto-gain: a trim (at most +1.7 dB) fades in as DRIVE rises from 0 to +12 dB so driven levels of all types stay within about 4 dB of TAPE. `Preamp::configure` runs at the vintage control rate, every 16 samples (one `log2`); `process` has no allocation, lock or I/O, and states below 1e-20 flush to zero. A type change resets the states.

## Airwindows ports (1.3.11)

github.com/airwindows/airwindows, master commit `3db867bb543dc19a334e77736873a3010e7ffa97`, `plugins/WinVST/<Name>/<Name>Proc.cpp` (`processDoubleReplacing`) for Channel9, ToTape9 and Tube2; MIT, `licenses/Airwindows-MIT.txt`, packaged by `scripts/package_licenses.py`. Mono, per-sample, no allocation. Dropped: denormal noise, ToTape9 flutter, bias and ClipOnly3 (latency), input and output gains. Makeup constants give unity at low level; TUBE (+0.55) trims further with DRIVE. TAPE settles to about -200 dB after silence. Engines sit in a `std::variant`, one at a time, so a voice stays small; `anvillesampler_core_tests` links with an 8 MB stack.

## UI

The VINTAGE popup grew to 600 x 270. Model buttons are indexed by model value (`layout::vintageModelSlot` gives the display order). Choosing PRE shows 13 type buttons (`vintagePreType`, two rows of seven, grouped by character; the target is `vintageVoicing` with the type as index) and only the DRIVE and MIX knobs. The button reads `VINTAGE: PRE <type>`.

## Tests and cost

`preamp` (CLEAN exactness, bounded and finite, no denormals, level spread, harmonics, the vintage chain), `ui-input-routing` (PRE in the popup), `ui-geometry` (layout, model order). Measured in Release: 0.04-0.21 % of one core per type (48 kHz stereo).

## 1.3.13

PRE drive is 0-48 dB (default 9). RECT and HALF were removed: a saved type 12 or 13 (and anything above 11) loads as CLEAN. S-4KB now uses the SSL core and A-2520 the API core (they were swapped in 1.3.11); their colour code is in `ConsoleColour.hpp` and `preamp` tests check a measurable difference (60 Hz tilt, 3.5 kHz tilt, 2nd harmonic). FUZZ replaced Airwindows Distortion (Mojo): a third-party port was not found, so the model above is original. Airwindows Distortion is no longer used.

## 1.3.14

The invented colour on S-4KB and A-2520 (tight lows, presence, low shelf, mids, transformer term) was removed: a real SSL does not cut bass. The three consoles are plain Channel9 modes and differ only by its own per-mode drive, slew and high-drive behaviour. `preamp` test `consoleCharacter` asserts every console is within 1 dB of its 1 kHz level from 50 Hz to 10 kHz and at most 2 dB down at 30 Hz (Channel9's own highpass: N-73 -1.7, S-4KB -1.2, A-2520 -0.9 dB at 30 Hz).

## 1.3.15

N-73, S-4KB and A-2520 merged into one type, CONSOLE (Channel9 Neve mode). Type values 2 and 3 stay reserved and load as CONSOLE (`sanitize`, `preampTypeFromValue`); their curves and the Channel9 SSL/API wiring are gone. The type grid is 9 buttons, 5 + 4 centred, 104 px wide on the 568 px inner width.
