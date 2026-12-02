# Monitor preamp (1.3.8, extended in 1.3.9)

The INPUT gain can drive a saturating preamp stage on the monitored input. Display names are generic; the models are original waveshapers, not ports or copies of any product.

## Behaviour

- Host parameter `kParameterPreampType` (appended, ID 73, integer 0-13, default 0, saved with the project, so one host gesture is one undo step; old projects load CLEAN). Engine: `EngineSettings::preampType`, set from `PluginControls`.
- Only the monitored input (`SamplerEngine::process`, where `monitorGain` applied). Recorded PCM, pad playback and OUT are untouched. CLEAN takes the old expression `in * monitorGain` (bit-identical; tested).
- The INPUT gain multiplies the signal before the curve, so pushing INPUT drives the stage; every curve has unity small-signal slope, so a quiet signal keeps its level and a driven one saturates.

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

Auto-gain: a trim (at most +1.7 dB) fades in as INPUT rises from 0 to +12 dB so driven levels of all types stay within about 4 dB of TAPE. `Preamp::configure` runs per block from `setSettings` (one `log2`); `process` has no allocation, lock or I/O, and states below 1e-20 flush to zero. A type change resets the states.

## UI

`PRE` button under the INPUT value label (`layout::preampButton`, shows the type when not CLEAN). It opens a modal two-column list (`preampMenuBox`; display order `preampSlotValue`, grouped by character; values are append-only; `InteractiveType::preampButton/preampItem` with the type value as index) in every view; a pick sends one `editSamplerParameter` gesture around `setControlValue`; any other click, the wheel (swallowed) or Escape closes it. `SamplerUiSession::preampMenu()` holds the open flag, `SamplerUiState::preampType` the type.

## Tests and cost

`preamp` (CLEAN exactness, bounded and finite for inputs up to 100 and gains -24..+12 dB, no denormals, level spread, harmonic content, engine path, CPU), `ui-input-routing` (list, gesture), `core` (parameter ID/count). Measured in Release: 0.04-0.21 % of one core per type (48 kHz stereo).
