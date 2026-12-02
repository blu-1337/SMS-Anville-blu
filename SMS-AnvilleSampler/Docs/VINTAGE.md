# Vintage FX

A preamp and two 12-bit sampler colours for single pads or the whole mix.

- **Pad**: open **Sample Editor** and click **VINTAGE: OFF**. The button then
  reads **FX:** plus the models on, and colours only that pad.
- **Global**: click **VINTAGE** under **GLOBAL MIXER** in the main view. It
  colours the main output and every extra output.

## Chain

The three models are **independent switches**; any combination can be on, and
they always run in the order **PRE, then GSP1200 Sampler, then GS950 Unit**.
The three **tabs** only choose which model's controls the panel shows; the small
**checkbox** inside each tab turns that model on or off. Every model keeps its own knobs, including an
**Output** knob (-24 to +12 dB, 0 dB by default, double-click resets) that applies
after that model only.

**OFF** switches everything off and remembers which models were on; press it again
to bring back exactly that set. With nothing on and nothing remembered it does
nothing. Pressing a model's switch while OFF is holding a set restores that set and
then toggles that model. Older projects load with their one model on.

## Models

- **PRE**: a preamp saturator. Pick one of 11 types (consoles N-73, S-4KB, A-2520; TAPE; tubes TUBE, VALVE, WARM; grit GERMAN, DIODE, FUZZ; CLIP), then raise **Drive** and set **Mix**. It leaves the pad's read alone.
- **GSP1200 Sampler**: drum-machine colour with a voicing row: **Sweep** (filter
  moves on each hit), **Dark**, **Mid**, **Open**, **Bright**, **Raw** (no filter).
- **GS950 Unit**: rack-sampler colour with a steep filter and **Resonance**.

Each model starts with its own default **Rate**.

On a pad, GSP1200 Sampler also repitches like the machine: samples are dropped or
repeated at 26.04 kHz, with no smoothing. **Raw** is the crunchiest voicing. The
global GSP1200 Sampler only colours the mix, so use the **GSP** button to get
that pitch behaviour on every pad.

## Knobs

**Bits**, **Rate**, **Drive** (PRE goes up to 48 dB, the others 24 dB), **Tone** (moves the filter),
**Mix**, **Resonance** (GS950 Unit only), **Input** and **Output**. Each model reads left to right as Input, its character knobs (**Drive** is the large one), Mix, Output. **Input** (-24 to +24 dB) pushes the model harder; on PRE it adds to Drive.

Drag up or down, or use the wheel. Double-click or middle-click resets a knob.
Click outside, **X** or **Escape** closes the panel; the IN and OUT faders stay usable behind it. Selecting another pad,
changing view or arming also closes it.

## Saving and undo

Both are saved with the project. Pad changes can be undone; global changes
cannot. Neither is available for host automation. Export Processed does not
apply Vintage. Buttons are unavailable while armed.

## ENTROPY

**ENTROPY** adds tiny per-hit variation so repeated hits sound less robotic:
volume (up to 0.5 dB), pan, start point, trigger timing (up to 3 ms), filter
cutoff, a fraction-of-a-cent wow and a -80 dBFS noise floor while a pad sounds.
Pitch and wow apply only to pads that are already repitched. Set it per pad
(Sample Editor, right of HIGHPASS) or for every pad (**GLOBAL MIXER**, in the
TUNE row); the two add up to 100%. A new instance starts at 25% globally and 0
per pad; older projects load with 0, which plays exactly as before. Double- or
middle-click resets a knob to 25% (global) or 0 (pad). Saved with the project; pad
changes can be undone, the global knob cannot.
