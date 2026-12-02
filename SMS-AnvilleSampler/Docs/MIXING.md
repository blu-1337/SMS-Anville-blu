# Pad and global mixing

The main PLAY view has a **Global Mixer**: Direction, Pan and Dirty, then Tune, Lowpass,
and Highpass. ARM hides it. **SAMPLE EDITOR** has a **Pad Mixer** for the selected
pad: Direction, Gain and Pan beside Dirty, Tune, Lowpass, and Highpass. Slope sits under
the filters.

After Highpass, a divider and **Global Mixer** power button control whether the
selected pad uses global Direction, Pan, Dirty, Tune, Lowpass, and Highpass.
It defaults to enabled, including in older projects, and saves with the pad.
Pad controls and OUT remain active. With Global Direction reversed, toggling bypass
also turns the playing sample at its current source position.

Pad mixer and ADSR edits reach active playback on the next audio block.
Hold and editor Loop repeat the ADSR on every Start/End pass; Release fades each
pass's end, capped to half the pass. Hold note-off uses the full Release from
the current level and loops through the tail. One Shot plays its envelope once.

**Direction** shows dim ▶▶ for Forward and lit ◀◀ for Reverse. Each pad saves its
own direction. Reverse flips the entire waveform in Sample
Editor and mirrors the cut points, preserving the selected raw audio region.
Flipping a playing pad turns it at once, at the same source position, without
restarting ADSR or filters. One Shot finishes once and ignores note-off; Hold repeats until note-off and
release finish. Cut Point Editor and Split Sample always show and preview the
original, unflipped audio. Direction never modifies stored audio.

**Global Direction** is a saved master toggle. It combines with each pad's
setting: Reverse on both means Forward playback. Toggling it turns all active
pads with Global Mixer enabled at their current source positions, keeping
envelopes, tails, filters and polyphony; new triggers use it too. Pad directions
and cut points stay saved independently. Raw previews, monitoring, and per-pad
exports are unaffected.

The vertical faders at the window edges are available in every view. **IN**
sets the monitored input level; **OUT** sets sample playback and raw-preview
level. Their gains are independent: OUT leaves monitoring unchanged, and IN
leaves playback and recorded PCM unchanged. Both range from −24 to +12 dB and
default to 0 dB. Monitor Off/On/Auto still controls whether input is audible.
**PRE**, under IN, picks a preamp for the monitored input: CLEAN (default), consoles N-73, S-4KB, A-2520, TAPE, tubes TUBE, VALVE, WARM, grit GERMAN, DIODE, FUZZ, CLIP, or effects RECT, HALF. Raise IN to drive it. Recordings are never coloured.
The stereo LEDs show raw input and the final output.

Clean playback uses windowed-sinc resampling for Tune and sample-rate conversion,
reducing aliasing when speeding samples up. Pad and global Tune combine. Stored
audio stays unchanged. Dirty retains
its original interpolation and character. High speeds with many voices cost
more CPU.

Drag the fader cap or click its slot; wheel to adjust. Double-click the fader
to reset it to 0 dB; double-click its value for exact entry. Middle-click also
resets, within the selected range. See [numeric entry and keyboard navigation](../README.md#general-controls).
Levels are host parameters saved with projects.

**Lowpass** removes treble as you raise it from 0% to 100%. **Highpass** removes
bass. At 0%, each filter is off. Lowpass is drawn right to left (100% at left), mirroring its drag and wheel; saved values are unchanged. Both add resonance as you turn them farther
from off. **Slope** selects 6, 12, or 24 dB per octave: click the pad
or global button to cycle, or use the wheel. Steeper slopes cut faster.

**Dirty** is a sliding on/off switch. It folds pad playback to mono, holds it at a
26.04 kHz source clock, and reduces it to 12-bit resolution. Dirty runs before
filtering and tune. You can enable it for one pad or for every pad using the
global switch. Monitoring the input remains clean. The pad effects are saved
with each pad; global effects are host parameters saved with the project.

**Tune** (pad and global) moves in whole semitones when dragged or wheeled. Hold Ctrl, Alt or Shift for free fine tuning in cents; a typed value can be anything. Older projects keep their saved values until you drag.

Drag or wheel Lowpass and Highpass. Double-click or middle-click a knob to reset
it; double-click its value to type one. Click Dirty to toggle it.

Global Pan, Tune, Lowpass, Highpass, and OUT also have per-control modes and
custom ranges. The [knob settings manual](../README.md#knob-settings) explains
Normal, Quantized, Zero Snap, remapping, range restoration, and session/default
storage. These settings reinterpret global host values; IN and pad controls
are unaffected.

## Choke groups

The Sample Editor has a **CHOKE** button beside the Global Mixer button. Click it to open a list, then pick
Off or a group from 1 to 8. When a pad starts, from MIDI, the mouse or an audition, every
other playing pad in the same group fades out over 5 ms and stops. Retriggering the same pad
works as before. Cut voices do not count toward the voice limit. The group is stored with the
pad's mixer settings and follows copy, move and split.

## Multi-out

The plugin has 16 auxiliary stereo outputs after the main pair. In the Sample Editor, the
**OUT** chip opens a list to pick Main or Out 1 to 16 for the pad. A pad on Out N plays only on that
output, not on Main. Main keeps its level control and monitoring. In FL Studio, open the plugin
wrapper's Processing tab and route each output to a mixer track. If the host leaves an output
disabled, that pad is silent.

## Hold looping

The Sample Editor LOOP button is always shown (dimmed outside HOLD) and is off for new pads. Saved pads keep their setting; pads saved before it existed still loop.

## GSP pitch mode

**GSP** plays a pad like a 12-bit 26 kHz drum machine: pitch drops or repeats samples, so down is grittier, up crunchier. Per pad:
editor button under Tune, or header button (the detection panel's pad). All pads: under Global Tune.
