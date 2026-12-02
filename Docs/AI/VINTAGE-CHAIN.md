# Vintage chain (1.3.12)

`Common-Src/DSP/VintageChain.hpp`. `VintageChain` = three `VintageSettings` (module 0 PRE, 1 GSP1200 = model 1, 2 GS950 = model 2; each module's model is fixed) plus two masks: `enabled` and `remembered`. Invariant: `enabled != 0` implies `remembered == 0`. `VintageSettings::outputDb` (-24..+12, appended, default 0) is the module OUTPUT; `VintageProcessor` applies it as a 20 ms-ramped gain after the module (an off module, or PRE with CLEAN or Mix 0, is an exact bypass and skips it).

- Order: `VintageChainProcessor` runs three `VintageProcessor`s, PRE, GSP1200, GS950. An off module is that processor's exact bypass (no CPU); its own 10 ms crossfade covers toggling. Per voice and per bus: three processors.
- OFF (`vintageChainPressOff`): on set: `remembered = enabled; enabled = 0`; bypassed with a memory: restore it; both empty: nothing (no write). A module button (`vintageChainPressModule`): while `enabled == 0 && remembered != 0` it restores the set first, then toggles the pressed bit.
- Reads: `vintageColoursRead(chain)` and `vintageDrumAudible(chain)` look only at the enabled GSP1200 and GS950 modules, so PRE still keeps the clean read.
- State: `global_vintage` and per-pad `pad_mix_NN` accept `VC1;enabled;remembered;` + 8 floats per module (voicing, bits, rate, drive, tone, mix, resonance, output); `VF1` still decodes and becomes that module on. Pad mixers are MX11 (twelve mixer fields, GSP, ENTROPY, 26 chain floats); MX8-MX10 decode their single model on, older MX decode nothing on. The engine keeps the chain as 26 atomics per pad and in the global seqlock.
- UI: four buttons (OFF, PRE, GSP1200, GS950) in `vintageModel(i)` slots; `SamplerUiState::vintageModule` (UI only) selects the shown module; knob 6 is OUTPUT; PRE drive reaches 48 dB. The IN and OUT faders (`levelFader`) are hit-tested behind the modal popup, so using them does not close it (the earlier close-on-click was the popup's outside-click dismissal).
- Tests: `vintage-chain` (order, OFF memory, migration, OUTPUT, bounded, CPU), `ui-input-routing` (buttons and OFF), `state-codec`, `project-state`.


## 1.3.13 UI

Model buttons are tabs: they only choose the module whose controls show (`vintageModel`). A small switch under each module tab (`vintageToggle`, index = model value) turns that module on or off and also shows it. A switch pressed while OFF holds a set restores the set and then toggles that module. PRE drive is 0-48 dB. PRE lays out DRIVE as the large centre knob with MIX and OUTPUT either side (`vintagePreKnob`).
