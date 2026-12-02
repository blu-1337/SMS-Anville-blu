# PRE preamp (vintage model, 1.3.10)

PRE is the fourth vintage model (`VintageModel::pre`, value 3, appended; the popup lists Off, PRE, GSP1200 Sampler, GS950 Unit). It replaced the 1.3.8/1.3.9 INPUT-side PRE: INPUT is plain gain again and the `kParameterPreampType` host parameter was removed before any release. A project saved by those builds loads without a PRE type (no migration). Display names are generic; the models are original waveshapers, not ports.

## Behaviour

- `VintageSettings::voicing` holds the `PreampType` (0 CLEAN .. 13 HALF) for model 3; `sanitize` clamps it to 13 for PRE and to 5 for the other models. `vintageWithModel` picks N-73 and 9 dB of drive on entering PRE and restores voicing Open and 0 dB on leaving. `driveDb` is the preamp's input gain; `mix` is dry/wet; bits, rate and tone are unused.
- `VintageProcessor` lane keys: 8 + type (PRE with CLEAN is key 0, an exact bypass). Only PRE lanes touch `Lane::preamp`; the other models never run any preamp code, so PRE costs nothing unless selected (tested: a drum model after PRE equals one after any other model). PRE does not switch a pad to the linear read (`vintageColoursRead`).
- Works wherever vintage does: per pad (not in Export Processed) and global (each bus).
- Every curve has unity small-signal slope, so a quiet signal keeps its level and a driven one saturates.

## DSP (`Common-Src/DSP/Preamp.hpp`)

Per channel: curve `s(u)` with closed-form antiderivative `F`, first-order ADAA `y = (F(u) - F(u1)) / (u - u1)` (falls back to `s` of the midpoint for tiny steps; no oversampling), optional DC blocker (asymmetric types) and tone one-pole.

| Index | Label | Curve | Extras |
| --- | --- | --- | --- |
| 0 | CLEAN | none | bypass |
| 1 | N-73 | tanh with bias 0.18 (even harmonics) | DC blocker |
| 2 | S-4KB | u / sqrt(1 + u^2), tight symmetric | trim up to +0.8 dB |
| 3 | A-2520 | cubic soft clip, hard knee, headroom 1.5 | none |
| 4 | TAPE | tanh | 14 kHz one-pole |
| 5 | TUBE | tanh with bias 0.55 | DC blocker |
| 6 | FUZZ | asymmetric hard clip +0.6 / -0.8 | DC blocker, 8 kHz one-pole, trim |
| 7 | DIODE | exponential knee, ceilings 1 / 0.85 | DC blocker, trim |
| 8 | CLIP | linear to 0.5, quadratic knee, hard ceiling 1 (odd harmonics) | none |
| 9 | VALVE | biased algebraic curve (bias 0.3): brighter, more 3rd than TUBE | DC blocker |
| 10 | GERMAN | tanh with bias 0.35, dark and chewy | DC blocker, 6.5 kHz one-pole, trim |
| 11 | WARM | tanh with bias 0.3, broadcast-tube warmth | DC blocker, 5 kHz one-pole, +25 % band below 250 Hz |
| 12 | RECT | full-wave rectifier abs(tanh), octave-up grit | DC blocker |
| 13 | HALF | half-wave rectifier max(tanh, 0) | DC blocker, fixed +4.6 dB (it loses level by design) |

Auto-gain: a trim (at most +1.7 dB) fades in as DRIVE rises from 0 to +12 dB so driven levels of all types stay within about 4 dB of TAPE. `Preamp::configure` runs at the vintage control rate, every 16 samples (one `log2`); `process` has no allocation, lock or I/O, and states below 1e-20 flush to zero. A type change resets the states.

## UI

The VINTAGE popup grew to 600 x 270. Model buttons are indexed by model value (`layout::vintageModelSlot` gives the display order). Choosing PRE shows 13 type buttons (`vintagePreType`, two rows of seven, grouped by character; the target is `vintageVoicing` with the type as index) and only the DRIVE and MIX knobs. The button reads `VINTAGE: PRE <type>`.

## Tests and cost

`preamp` (CLEAN exactness, bounded and finite, no denormals, level spread, harmonics, the vintage chain), `ui-input-routing` (PRE in the popup), `ui-geometry` (layout, model order). Measured in Release: 0.04-0.21 % of one core per type (48 kHz stereo).
