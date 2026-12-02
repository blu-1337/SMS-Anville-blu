#pragma once

#include "DSP/Preamp.hpp"

#include <algorithm>
#include <cmath>

namespace sms::dsp {

/** Vintage 12-bit colour (Docs/AI/VINTAGE-FX.md). UI names: drum12 = "GSP1200 Sampler",
 * rack12 = "GS950 Unit". Values are floats so codecs and atomics stay uniform. */
/** pre (1.3.10) is appended so saved values stay valid; the UI lists it right after Off. */
enum class VintageModel : int { off = 0, drum12 = 1, rack12 = 2, pre = 3 };
/** Drum-model output filter; ignored by the rack model. */
enum class VintageVoicing : int { sweep = 0, dark = 1, mid = 2, open = 3, bright = 4, raw = 5 };

inline constexpr float kVintageDrumRateHz = 26041.67f; // 20 MHz / 768
inline constexpr float kVintageRackRateHz = 40000.0f;
inline constexpr float kVintageMinimumBits = 4.0f;
inline constexpr float kVintageMaximumBits = 16.0f;
inline constexpr float kVintageMinimumRateHz = 4000.0f;
inline constexpr float kVintageMaximumRateHz = 48000.0f;
inline constexpr float kVintageMaximumDriveDb = 24.0f;
inline constexpr float kVintagePreMaximumDriveDb = 2.0f * kVintageMaximumDriveDb; // PRE: 48 dB
inline constexpr float kVintageMaximumToneOctaves = 2.0f;
inline constexpr float kVintageMinimumOutputDb = -24.0f; // per-module OUTPUT, after the module
inline constexpr float kVintageMaximumOutputDb = 12.0f;
inline constexpr float kVintageMinimumInputDb = -24.0f; // per-module INPUT, ahead of the module
inline constexpr float kVintageMaximumInputDb = 24.0f;
inline constexpr int kVintageVoicingCount = 6;

struct VintageSettings {
    float model = 0.0f;      // VintageModel
    float voicing = 3.0f;    // VintageVoicing, default Open; for the PRE model a PreampType
    float bits = 12.0f;      // 4..16, fractional while smoothing
    float rateHz = kVintageDrumRateHz;
    float driveDb = 0.0f;    // 0..24 (PRE: 0..48)
    float toneOctaves = 0.0f; // -2..2, scales every model filter cutoff
    float mix = 1.0f;        // 0..1
    float resonance = 0.0f;  // 0..1, rack model only; 0 = authentic non-resonant Butterworth
    float outputDb = 0.0f;   // -24..+12, module OUTPUT after the module (1.3.12), appended
    float inputDb = 0.0f;    // -24..+24, module INPUT ahead of the module (1.3.13), appended; PRE adds it to DRIVE

    friend bool operator==(const VintageSettings&, const VintageSettings&) = default;
};

[[nodiscard]] inline VintageModel vintageModel(const VintageSettings& settings) noexcept
{
    return static_cast<VintageModel>(static_cast<int>(settings.model));
}

[[nodiscard]] inline VintageVoicing vintageVoicing(const VintageSettings& settings) noexcept
{
    return static_cast<VintageVoicing>(static_cast<int>(settings.voicing));
}

/** Rate a model starts from; the UI resets Rate to this on a model change. */
[[nodiscard]] inline float defaultRateHz(const VintageModel model) noexcept
{
    return model == VintageModel::rack12 ? kVintageRackRateHz : kVintageDrumRateHz;
}

[[nodiscard]] inline VintageSettings sanitize(VintageSettings value) noexcept
{
    const VintageSettings defaults{};
    const auto finiteOr = [](const float candidate, const float fallback) noexcept {
        return std::isfinite(candidate) ? candidate : fallback;
    };
    value.model = std::clamp(std::round(finiteOr(value.model, defaults.model)), 0.0f, 3.0f);
    value.voicing = std::clamp(std::round(finiteOr(value.voicing, defaults.voicing)), 0.0f,
                               static_cast<float>(value.model == 3.0f ? 255 : kVintageVoicingCount - 1));
    if (value.model == 3.0f && value.voicing > static_cast<float>(kPreampTypeCount - 1))
        value.voicing = 0.0f; // a retired PRE type (RECT, HALF) loads as CLEAN
    if (value.model == 3.0f && (value.voicing == 2.0f || value.voicing == 3.0f))
        value.voicing = 1.0f; // S-4KB and A-2520 (retired in 1.3.15) load as CONSOLE
    value.bits = std::clamp(finiteOr(value.bits, defaults.bits),
                            kVintageMinimumBits, kVintageMaximumBits);
    value.rateHz = std::clamp(finiteOr(value.rateHz, defaults.rateHz),
                              kVintageMinimumRateHz, kVintageMaximumRateHz);
    value.driveDb = std::clamp(finiteOr(value.driveDb, defaults.driveDb), 0.0f,
                               value.model == 3.0f ? kVintagePreMaximumDriveDb : kVintageMaximumDriveDb);
    value.toneOctaves = std::clamp(finiteOr(value.toneOctaves, defaults.toneOctaves),
                                   -kVintageMaximumToneOctaves, kVintageMaximumToneOctaves);
    value.mix = std::clamp(finiteOr(value.mix, defaults.mix), 0.0f, 1.0f);
    value.resonance = std::clamp(finiteOr(value.resonance, defaults.resonance), 0.0f, 1.0f);
    value.outputDb = std::clamp(finiteOr(value.outputDb, defaults.outputDb), kVintageMinimumOutputDb,
                                kVintageMaximumOutputDb);
    value.inputDb = std::clamp(finiteOr(value.inputDb, defaults.inputDb), kVintageMinimumInputDb,
                               kVintageMaximumInputDb);
    return value;
}

/** The models that recolour a pad's read (linear read, GSP drop/repeat); PRE only saturates. */
[[nodiscard]] inline bool vintageColoursRead(const VintageSettings& settings) noexcept
{
    return settings.model >= 0.5f && settings.model < 2.5f && settings.mix > 0.0f;
}

/** True when the processor can produce anything but the dry input. */
[[nodiscard]] inline bool vintageAudible(const VintageSettings& settings) noexcept
{
    return settings.model >= 0.5f && settings.mix > 0.0f;
}

} // namespace sms::dsp
