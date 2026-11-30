# ENTROPY (1.3.1)

Subtle per-hit humanising. Code: [Entropy](../../Common-Src/DSP/Entropy.hpp) (constants, SplitMix64 draw, noise, LFO shape, state text), `PlaybackVoice` (apply). User page: [Vintage FX](../../SMS-AnvilleSampler/Docs/VINTAGE.md).

## Amount

Effective = clamp(pad + global, 0, 1), latched at note-on (global applies to every pad, not gated by GLOBAL MIXER). At 0 nothing is drawn or applied: output is bit-identical (`entropy` test).

## Per hit (drawn once at note-on, linear in the amount)

Seed: voice order x constant XOR trigger note (deterministic). Values at 100 %:

| Component | Range | Notes |
| --- | --- | --- |
| Volume | +-0.5 dB | multiplies pad gain |
| Pan | +-3 % | added before the clamp |
| Pitch | +-3 cents | only when the read is already resampled (step != 1) |
| Trigger delay | 0-3 ms | silent countdown in `render`; nothing advances |
| Start offset | 0-1.5 ms | at most 1/8 of the region, whole frames on unity-rate pads, 16-frame fade-in; loop passes restart at the region start |
| Filter cutoff | +-0.0043 amount (about +-3 %) | only an active pad/global LP/HP; an open filter stays open |

## Continuous

- Wow: parabolic LFO 0.3-0.8 Hz, 0.3 cent deep, updated every 32 frames; only on resampled reads.
- Noise: two xorshift32 draws per frame, 1e-4 peak (-80 dBFS) x amount, added after the filters, so voice gain (velocity, envelope, choke, fade) gates it.

## Performance (16 voices, Release, ns per voice-frame)

Unity read 16.4 off / 15.4 on (noise only); sinc read 129.5 / 131.3; unity + LP 16.0 / 17.2. Pitch and wow on a unity-rate pad would force the sinc kernel (15.6 -> 125 ns), so they are dropped there. Figures print from the `entropy` test.

## Timing rules

Note-off during the delay goes to the envelope as usual (an attack at level 0 ends at once). A choke during the delay stops the voice at once. Retrigger draws again. Voice limits and choke groups see the voice as playing during the delay.

## State

- Pad: `SampleMixerSettings::entropy`, mixer codec **MX10** = MX9 + amount (MX1-MX9 decode 0), engine atomic `mixerEntropy`; moves with the other mixer fields (copy, swap, arrange, undo); QE1/TN1/GS1/RS1 edit live settings and keep it.
- Global: key `global_entropy` (last state, hints 0, `%.9g`; empty or garbage = 0), `SamplerEngine::setGlobalEntropy`. A new instance starts at 25 % (`kEntropyDefaultGlobal`, set by the plugin; the engine itself starts at 0); pads start at 0. Restoring a pad mixer older than MX10 (a pre-ENTROPY project, which lacks the key) sets 0. Not a host parameter, not undoable.

## UI

Index 7 of the mixer knobs. Pad `mixerKnob(7)` {634, 590, 80, 72}, right of HIGHPASS; `padVintage` moved to {722, 604, 124, 34}. Global `globalMixerKnob(7)` {1162, 486, 54, 72}, fourth in the TUNE/LP/HP row (x 994/1050/1106/1162, 54 wide); `globalVintage` {994, 600, 222, 32}; global GSP {998, 561, 46, 22}, SLOPE {1055, 561, 100, 22}. Pad edits use the coalescing pad mixer path (reset = one undo step); global uses `MixerInteractionHost::setGlobalEntropy`. Double/middle-click reset to 25 % (global) or 0 (pad), value labels take typed percentages.
