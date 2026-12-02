#pragma once

// Vintage FX popup: layout and pure value mapping (Docs/AI/VINTAGE-FX.md).

#include "DSP/VintageChain.hpp"
#include "DSP/VintageSettings.hpp"
#include "MidichopperLayout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>

namespace midichopper::ui {

namespace layout {

inline constexpr sms::ui::Rect globalVintage{994.0f, 600.0f, 222.0f, 32.0f};
inline constexpr sms::ui::Rect padVintage{722.0f, 604.0f, 124.0f, 34.0f};
inline constexpr sms::ui::Rect vintagePanel{260.0f, 226.0f, 600.0f, 270.0f};
inline constexpr sms::ui::Rect vintageClose{824.0f, 234.0f, 28.0f, 24.0f};

/** Model buttons by model VALUE (0 Off, 1 GSP1200 Sampler, 2 GS950 Unit, 3 PRE); the display
 * order is Off, PRE, GSP1200 Sampler, GS950 Unit. */
inline constexpr int vintageModelCount = 4;
[[nodiscard]] constexpr int vintageModelSlot(const int model) noexcept
{
    return model == 3 ? 1 : model == 0 ? 0 : model + 1;
}

/** Tabs: OFF and one per module; a tab only shows that module's controls. */
[[nodiscard]] constexpr sms::ui::Rect vintageModel(const int model) noexcept
{
    // OFF is narrow; the three module tabs share the rest of the 568 px inner width, 8 px apart.
    const int slot = vintageModelSlot(model);
    return slot == 0 ? sms::ui::Rect{276.0f, 262.0f, 88.0f, 24.0f}
                     : sms::ui::Rect{372.0f + static_cast<float>(slot - 1) * 160.0f, 262.0f, 152.0f, 24.0f};
}

/** The on/off checkbox inside a module tab's right end (model 1..3; OFF has none). This is its
 * whole hit area: a full-height 32 px strip; the box itself is drawn centred in it. */
[[nodiscard]] constexpr sms::ui::Rect vintageToggle(const int model) noexcept
{
    const auto tab = vintageModel(model);
    return {tab.x + tab.width - 32.0f, tab.y, 32.0f, tab.height};
}

[[nodiscard]] constexpr sms::ui::Rect vintageVoicing(const int index) noexcept
{
    return {276.0f + static_cast<float>(index) * 96.0f, 318.0f, 88.0f, 24.0f}; // 6 x 88, 8 px gaps = 568
}

/** PRE types in the grouped order consoles, tape, tubes, grit, clip: 11 buttons, 6 per row, centred. */
inline constexpr std::array<int, 9> vintagePreSlotType{1, 4, 5, 9, 11, 7, 6, 8, 10};
[[nodiscard]] constexpr sms::ui::Rect vintagePreType(const int slot) noexcept
{
    const float indent = slot / 5 == 0 ? 0.0f : 58.0f; // 5 + 4: five 104 px columns, the 4-button row centred
    return {276.0f + indent + static_cast<float>(slot % 5) * 116.0f,
            318.0f + static_cast<float>(slot / 5) * 28.0f, 104.0f, 24.0f};
}

/** One signal-flow row for every module: INPUT, the character knobs, MIX, OUTPUT. DRIVE is the
 * primary knob and is drawn larger; all knobs share one top edge, label row and readout row, and the
 * row is centred in the popup with equal gaps. Knob indices: 0 BITS, 1 RATE, 2 DRIVE, 3 TONE, 4 MIX,
 * 5 RESONANCE, 6 OUTPUT, 7 INPUT. Models: 1 GSP1200, 2 GS950, 3 PRE. */
[[nodiscard]] constexpr int vintageKnobCountFor(const int model) noexcept
{
    return model == 3 ? 4 : model == 1 ? 7 : 8;
}

[[nodiscard]] constexpr int vintageKnobAtSlot(const int model, const int slot) noexcept
{
    constexpr int pre[]{7, 2, 4, 6};
    constexpr int gsp[]{7, 0, 1, 2, 3, 4, 6};
    constexpr int rack[]{7, 0, 1, 2, 3, 5, 4, 6};
    return model == 3 ? pre[slot] : model == 1 ? gsp[slot] : rack[slot];
}

inline constexpr float vintageKnobTop = 376.0f;
inline constexpr float vintageKnobHeight = 100.0f;
/** Inside a knob cell: label row 0..12, ticks reach radius + 9 around the centre, readout row below them. */
inline constexpr float vintageKnobCenterY = 50.0f;
inline constexpr float vintageValueY = 82.0f;
[[nodiscard]] constexpr float vintageKnobRadius(const int index) noexcept { return index == 2 ? 26.0f : 16.0f; }
[[nodiscard]] constexpr float vintageKnobWidth(const int model, const int index) noexcept
{
    return model == 3 ? (index == 2 ? 112.0f : 88.0f) : (index == 2 ? 88.0f : 58.0f);
}
/** The row spans the full 568 px inner width, flush with the voicing row, with equal gaps. */
[[nodiscard]] constexpr float vintageKnobGap(const int model) noexcept
{
    const int count = vintageKnobCountFor(model);
    float sum = 0.0f;
    for (int slot = 0; slot < count; ++slot)
        sum += vintageKnobWidth(model, vintageKnobAtSlot(model, slot));
    return (568.0f - sum) / static_cast<float>(count - 1);
}

[[nodiscard]] constexpr sms::ui::Rect vintageKnobFor(const int model, const int index) noexcept
{
    const int count = vintageKnobCountFor(model);
    float x = 276.0f;
    for (int slot = 0; slot < count; ++slot) {
        const int at = vintageKnobAtSlot(model, slot);
        if (at == index)
            return {x, vintageKnobTop, vintageKnobWidth(model, at), vintageKnobHeight};
        x += vintageKnobWidth(model, at) + vintageKnobGap(model);
    }
    return {0.0f, 0.0f, 0.0f, 0.0f}; // the model has no such knob
}

[[nodiscard]] constexpr sms::ui::Rect vintageValueFor(const int model, const int index) noexcept
{
    const auto knob = vintageKnobFor(model, index);
    return {knob.x, knob.y + vintageValueY, knob.width, 18.0f};
}

} // namespace layout

/** Popup target: a global pad index, or the global (bus) settings. -1 is closed. */
inline constexpr int kVintageGlobalTarget = 64;
/** Knob indices: bits, rate, drive, tone, mix, resonance, output, input (see layout::vintageKnobFor). */
inline constexpr int kVintageKnobCount = 8;

[[nodiscard]] inline const char* vintageModelName(const int model) noexcept
{
    return model == 1 ? "GSP1200 Sampler" : model == 2 ? "GS950 Unit" : model == 3 ? "PRE" : "Off";
}

/** Tab captions: the checkbox takes the tab's right end, so module tabs use short names. */
[[nodiscard]] inline const char* vintageTabName(const int model) noexcept
{
    return model == 1 ? "GSP1200" : model == 2 ? "GS950" : model == 3 ? "PRE" : "OFF";
}

/** No knobs while Off; resonance belongs to the GS950 Unit. */
[[nodiscard]] inline bool vintageKnobShown(const sms::dsp::VintageSettings& v,
                                           const int knob) noexcept
{
    const auto model = sms::dsp::vintageModel(v);
    if (model == sms::dsp::VintageModel::pre) // drive, mix and output only
        return knob == 2 || knob == 4 || knob == 6 || knob == 7;
    return model != sms::dsp::VintageModel::off && knob >= 0 && knob < kVintageKnobCount &&
           (knob != 5 || model == sms::dsp::VintageModel::rack12);
}

[[nodiscard]] inline float vintageKnobFraction(const sms::dsp::VintageSettings& v,
                                               const int knob) noexcept
{
    using namespace sms::dsp;
    switch (knob) {
    case 0: return (v.bits - kVintageMinimumBits) / (kVintageMaximumBits - kVintageMinimumBits);
    case 1: return std::log(v.rateHz / kVintageMinimumRateHz) /
                   std::log(kVintageMaximumRateHz / kVintageMinimumRateHz);
    case 2: return v.driveDb / (v.model == 3.0f ? kVintagePreMaximumDriveDb : kVintageMaximumDriveDb);
    case 3: return (v.toneOctaves + kVintageMaximumToneOctaves) / (2.0f * kVintageMaximumToneOctaves);
    case 4: return v.mix;
    case 5: return v.resonance;
    case 6: return (v.outputDb - kVintageMinimumOutputDb) / (kVintageMaximumOutputDb - kVintageMinimumOutputDb);
    default: return (v.inputDb - kVintageMinimumInputDb) / (kVintageMaximumInputDb - kVintageMinimumInputDb);
    }
}

[[nodiscard]] inline sms::dsp::VintageSettings vintageWithKnob(sms::dsp::VintageSettings v,
                                                               const int knob,
                                                               float fraction) noexcept
{
    using namespace sms::dsp;
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    switch (knob) {
    case 0:
        v.bits = std::round(kVintageMinimumBits +
                            fraction * (kVintageMaximumBits - kVintageMinimumBits));
        break;
    case 1:
        v.rateHz = kVintageMinimumRateHz *
                   std::pow(kVintageMaximumRateHz / kVintageMinimumRateHz, fraction);
        break;
    case 2: v.driveDb = fraction * (v.model == 3.0f ? kVintagePreMaximumDriveDb : kVintageMaximumDriveDb); break;
    case 3: v.toneOctaves = (2.0f * fraction - 1.0f) * kVintageMaximumToneOctaves; break;
    case 4: v.mix = fraction; break;
    case 5: v.resonance = fraction; break;
    case 6:
        v.outputDb = std::round(2.0f * (kVintageMinimumOutputDb +
                         fraction * (kVintageMaximumOutputDb - kVintageMinimumOutputDb))) * 0.5f; // 0.5 dB steps
        break;
    default:
        v.inputDb = std::round(2.0f * (kVintageMinimumInputDb +
                         fraction * (kVintageMaximumInputDb - kVintageMinimumInputDb))) * 0.5f;
        break;
    }
    return sanitize(v);
}

/** One wheel notch: a whole bit, otherwise a fraction of the knob travel. */
[[nodiscard]] inline sms::dsp::VintageSettings vintageStepped(sms::dsp::VintageSettings v,
    const int knob, const float notches, const bool fine) noexcept
{
    if (knob == 0) {
        v.bits = std::round(v.bits) + (notches > 0.0f ? 1.0f : -1.0f);
        return sms::dsp::sanitize(v);
    }
    return vintageWithKnob(v, knob,
        vintageKnobFraction(v, knob) + notches * (fine ? 0.005f : 0.025f));
}

[[nodiscard]] inline sms::dsp::VintageSettings vintageWithDefault(sms::dsp::VintageSettings v,
                                                                  const int knob) noexcept
{
    const sms::dsp::VintageSettings defaults{};
    switch (knob) {
    case 0: v.bits = defaults.bits; break;
    case 1: v.rateHz = sms::dsp::defaultRateHz(sms::dsp::vintageModel(v)); break;
    case 2: v.driveDb = v.model == 3.0f ? 9.0f : defaults.driveDb; break; // PRE default: 9 dB
    case 3: v.toneOctaves = defaults.toneOctaves; break;
    case 4: v.mix = defaults.mix; break;
    case 5: v.resonance = defaults.resonance; break;
    case 6: v.outputDb = defaults.outputDb; break; // OUTPUT: 0 dB
    default: v.inputDb = defaults.inputDb; break;  // INPUT: 0 dB
    }
    return v;
}

/** Module (0 PRE, 1 GSP1200, 2 GS950) behind a model button value (1 GSP1200, 2 GS950, 3 PRE); -1 for OFF. */
[[nodiscard]] constexpr int vintageModuleOfModel(const int model) noexcept
{
    return model == 3 ? sms::dsp::kVintageModulePre : model == 1 ? sms::dsp::kVintageModuleGsp
         : model == 2 ? sms::dsp::kVintageModuleRack : -1;
}

/** A click on a model button: OFF is the memory bypass, a module button toggles that module. */
[[nodiscard]] inline sms::dsp::VintageChain vintageChainPress(const sms::dsp::VintageChain& chain,
                                                              const int model) noexcept
{
    const int module = vintageModuleOfModel(model);
    return module < 0 ? sms::dsp::vintageChainPressOff(chain) : sms::dsp::vintageChainPressModule(chain, module);
}

[[nodiscard]] inline sms::dsp::VintageChain vintageChainWithModule(sms::dsp::VintageChain chain, const int module,
                                                                   const sms::dsp::VintageSettings& settings) noexcept
{
    chain.module[static_cast<std::size_t>(std::clamp(module, 0, sms::dsp::kVintageModuleCount - 1))] = settings;
    return sms::dsp::sanitize(chain);
}

inline void vintageKnobText(char* const out, const std::size_t size,
                            const sms::dsp::VintageSettings& v, const int knob) noexcept
{
    switch (knob) {
    case 0: std::snprintf(out, size, "%.0f", v.bits); break;
    case 1: std::snprintf(out, size, "%.1f kHz", v.rateHz / 1000.0f); break;
    case 2: std::snprintf(out, size, "%.1f dB", v.driveDb); break;
    case 3: std::snprintf(out, size, "%+.2f oct", v.toneOctaves); break;
    case 4: std::snprintf(out, size, "%.0f%%", v.mix * 100.0f); break;
    case 5: std::snprintf(out, size, "%.0f%%", v.resonance * 100.0f); break;
    case 6: std::snprintf(out, size, "%+.1f dB", v.outputDb); break;
    default: std::snprintf(out, size, "%+.1f dB", v.inputDb); break;
    }
}

/** The pad button is narrower. One module on reads as before ("VINTAGE: PRE N-73"); several read
 * "VINTAGE: PRE+GSP+GS950"; none (also while OFF holds a set) reads OFF. */
inline void vintageButtonText(char* const out, const std::size_t size,
                              const sms::dsp::VintageChain& chain, const bool pad) noexcept
{
    const char* const prefix = pad ? "FX" : "VINTAGE";
    int count = 0;
    int only = 0;
    for (int i = 0; i < sms::dsp::kVintageModuleCount; ++i)
        if (sms::dsp::vintageModuleOn(chain, i)) {
            ++count;
            only = i;
        }
    if (count == 0) {
        std::snprintf(out, size, "%s: OFF", prefix);
    } else if (count == 1) {
        const auto& v = chain.module[static_cast<std::size_t>(only)];
        if (only == sms::dsp::kVintageModulePre)
            std::snprintf(out, size, "%s: PRE %s", prefix,
                          sms::dsp::kPreampLabels[static_cast<std::size_t>(std::clamp(
                              static_cast<int>(v.voicing), 0, sms::dsp::kPreampTypeCount - 1))]);
        else
            std::snprintf(out, size, "%s: %s", prefix, vintageModelName(static_cast<int>(v.model)));
    } else {
        char names[24]{};
        std::size_t used = 0U;
        for (int i = 0; i < sms::dsp::kVintageModuleCount; ++i)
            if (sms::dsp::vintageModuleOn(chain, i)) {
                const char* const name = i == 0 ? "PRE" : i == 1 ? "GSP" : (pad ? "950" : "GS950");
                used += static_cast<std::size_t>(std::snprintf(names + used, sizeof(names) - used, "%s%s",
                                                                used > 0U ? "+" : "", name));
            }
        std::snprintf(out, size, "%s: %s", prefix, names);
    }
}

} // namespace midichopper::ui
