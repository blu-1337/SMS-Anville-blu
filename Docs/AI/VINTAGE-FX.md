# Vintage FX (DSP and state 1.2.91, UI 1.2.94)

Two 12-bit sampler colours. UI names: model 1 = "GSP1200 Sampler" (drum), model 2 = "GS950 Unit" (rack). User page: [VINTAGE](../../SMS-AnvilleSampler/Docs/VINTAGE.md). Code: [VintageSettings](../../Common-Src/DSP/VintageSettings.hpp), [VintageProcessor](../../Common-Src/DSP/VintageProcessor.hpp).

## Settings

`sms::dsp::VintageSettings` (floats, `sanitize` clamps, non-finite -> default):

| Field | Range | Default |
| --- | --- | --- |
| model | 0 Off, 1 drum, 2 rack | 0 |
| voicing (drum only) | 0 Sweep, 1 Dark, 2 Mid, 3 Open, 4 Bright, 5 Raw | 3 |
| bits | 4-16 | 12 |
| rateHz | 4000-48000 | 26041.67 (`defaultRateHz`: rack 40000; the UI resets Rate on a model change) |
| driveDb | 0-24 | 0 |
| toneOctaves | -2..2 (scales every model cutoff) | 0 |
| mix | 0-1 | 1 |
| resonance (rack only) | 0-1, 0 = authentic non-resonant Butterworth | 0 |

## Chain and placement

Processor: drive (level-compensated soft clip) -> bus pre-filter -> mid-tread quantiser -> hold at `rateHz` with 2-point polyBLEP (wet one sample late, dry delayed to match) -> model filter -> dry/wet. Drum: Dark..Bright = one-pole + 2 SVF table, Sweep = 4 one-poles opening to 18 kHz per hit and closing to 1 kHz (70 ms), Raw = none. Rack: 6th-order Butterworth at rate/2.5 x 2^tone; resonance raises the last stage Q to 8 and trims level (peak about +5 dB).

- **Pad** (`SampleMixerSettings::vintage`): first on the pad, in `PlaybackVoice::render` right after the read, before pad/global filters, envelope, gain and pan. While the rack model is on, the read is 2-tap linear (pitched playback keeps aliasing); the sinc and linear reads crossfade over 10 ms on a live change. The drum model (1.3.5) uses the GSP read instead (fixed 26041.67 Hz clock; quantised there only when GSP is on). The global bus cannot repitch. `start` triggers Sweep; a retrigger keeps filter states. Not applied by Export Processed (like LP/HP/DIRTY).
- **Global**: `SamplerEngine::setGlobalVintage` (any non-audio thread, seqlock of 8 atomics, adopted per block). One bus instance (with pre-filter) on main and on each of the 16 aux outputs, on the summed buses after the voices, before raw previews and output gain. An idle bus (100 ms digital silence, tail < -120 dB) clears its state and costs two compares per frame.

## Real-time rules

`setTarget`/`process` use fixed members only. Bits, rate (log), drive, tone, resonance ramp 20 ms with coefficients every 16 samples; mix ramps per sample. A model, voicing or Off/On (or Mix 0) change crossfades old and new chains over 10 ms; further changes wait. Off and Mix 0 are exact bypasses after the fade (tested bit-identical). States below 1e-20 are flushed.

## State

- Pad: mixer codec **MX8** = MX7's 12 floats + the 8 fields above; MX1-MX7 decode Off. Engine `Pad` has 8 `mixerVintage*` atomics. Every path that moves whole `SampleMixerSettings` (clipboard, swap, gap collapse, split shift, undo, history imports) moves vintage like the other mixer fields; TUNE (TN1) and quick edits (QE1) edit the live settings and keep it. The UI re-sends what it decoded (MX8), so it cannot reset vintage.
- Global: key `global_vintage` (last state, hints 0, default and garbage = Off), value `VF1;model;voicing;bits;rate;drive;tone;mix;resonance`. Not a host parameter, not undoable.

## PRE model (1.3.10)

Model 3 runs [PRE](PREAMP.md); `voicing` is its type.

## Stackable chain (1.3.12)

The three models are independent switches; see [VINTAGE-CHAIN.md](VINTAGE-CHAIN.md).

## UI (1.2.94)

- `src/ui/VintagePanel*` (layout, labels, input, rendering). `SamplerUiState::vintagePopup` is -1, a pad, or 64 (global).
- Buttons: `globalVintage` (main view, hidden while armed), `padVintage` (Sample Editor, inert while armed). The popup is modal (no click-through; Escape, X or outside closes) and is dropped when its pad, view or ARMED state changes. An open list or note menu swallows the click first.
- Pad clicks, knob-drag release and double/middle-click reset send `VF1;...` on `pad_mix_NN`: `UndoController::applyPadVintage` sets only vintage as its own step (no 500 ms coalescing). The wheel sends MX9 and coalesces. A pad drag is audible on release; a global drag is live.

## GSP pitch mode (1.2.93)

1.3.5 research found no better open-source reader.

- Read (1.3.6, `Common-Src/DSP/GspPitch.hpp`), in place of the sinc/linear read. Sampling: stored sample `k` is the source at `k * src/26041.67` frames from the region start, through a ~13 kHz windowed-sinc low-pass computed per DAC tick (stateless, no per-pad copy to rebuild on edits). Playback: a fixed 26041.67 Hz DAC clock latches the last stored sample at the playback position (drop/repeat, TUNE only changes the position speed), 12-bit, held; edges are 2-point polyBLEP band-limited, one host frame of latency. DIRTY, vintage, filters, envelope follow. A live toggle crossfades 10 ms; Off is bit-identical.
- Effective = global OR pad. Pad: `SampleMixerSettings::gsp`, mixer codec **MX9** = MX8 + flag (MX1-MX8 decode Off), engine atomic `mixerGsp`, undoable, moves with the other mixer fields. Global: key `global_gsp` ("1"/"0", last state, hints 0, garbage/empty = Off), `SamplerEngine::setGlobalGsp`; not a host parameter, not undoable.
- UI: `globalMixerGsp` (under global TUNE) is the global switch. Pad buttons: `topGsp` (header; detection/TUNE target = last played, else selected, even with detection Off; disabled without target or on empty visible pad) and `padGsp` (under pad TUNE). Lit when effective; with global on, clicks only show a status. A click sends `GS1;T` on `pad_mix_NN` (`UndoController::togglePadGsp`, one undo step); `GS1;?` queries the flag (reply `GS1;0|1`).

Tests: `gsp-pitch`, `vintage-processor`, `playback-voice`, `state-codec`, `pad-workflows`, `project-state` and the UI suites.
