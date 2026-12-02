#pragma once

// Stackable vintage chain (1.3.12): PRE -> GSP1200 -> GS950, each an independent toggle with its
// own knobs and OUTPUT, plus an OFF master bypass that remembers the set that was on.
// Docs/AI/VINTAGE-FX.md.

#include "VintageProcessor.hpp"
#include "VintageSettings.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace sms::dsp {

inline constexpr int kVintageModuleCount = 3;
inline constexpr int kVintageModulePre = 0;
inline constexpr int kVintageModuleGsp = 1; // GSP1200 Sampler (model drum12)
inline constexpr int kVintageModuleRack = 2; // GS950 Unit (model rack12)
/** Floats per chain: enabled mask, remembered mask, then 9 per module (everything but the model). */
inline constexpr std::size_t kVintageChainFloats = 2U + 9U * static_cast<std::size_t>(kVintageModuleCount);

[[nodiscard]] constexpr VintageModel vintageModuleModel(const int module) noexcept
{
    return module == kVintageModulePre ? VintageModel::pre
         : module == kVintageModuleGsp ? VintageModel::drum12 : VintageModel::rack12;
}

/** The settings a module starts from (the model is fixed per module). */
[[nodiscard]] inline VintageSettings defaultVintageModule(const int module) noexcept
{
    VintageSettings value;
    const auto model = vintageModuleModel(module);
    value.model = static_cast<float>(static_cast<int>(model));
    value.rateHz = defaultRateHz(model);
    if (model == VintageModel::pre) { // a type and enough drive to hear it
        value.voicing = 1.0f;
        value.driveDb = 9.0f;
    }
    return value;
}

struct VintageChain {
    std::array<VintageSettings, kVintageModuleCount> module{
        defaultVintageModule(0), defaultVintageModule(1), defaultVintageModule(2)};
    std::uint8_t enabled = 0;    // bit per module: on
    std::uint8_t remembered = 0; // set pressed OFF stored; non-zero only while enabled == 0

    friend bool operator==(const VintageChain&, const VintageChain&) = default;
};

[[nodiscard]] inline VintageChain sanitize(VintageChain chain) noexcept
{
    for (int i = 0; i < kVintageModuleCount; ++i) {
        auto& m = chain.module[static_cast<std::size_t>(i)];
        m.model = static_cast<float>(static_cast<int>(vintageModuleModel(i)));
        m = sanitize(m);
    }
    chain.enabled &= 7U;
    chain.remembered &= 7U;
    if (chain.enabled != 0U)
        chain.remembered = 0U;
    return chain;
}

[[nodiscard]] inline bool vintageModuleOn(const VintageChain& chain, const int module) noexcept
{
    return (chain.enabled >> module & 1U) != 0U;
}

/** What the processor runs for one module: its own settings while on, Off otherwise. */
[[nodiscard]] inline VintageSettings vintageModuleEffective(const VintageChain& chain,
                                                            const int module) noexcept
{
    auto value = chain.module[static_cast<std::size_t>(module)];
    if (!vintageModuleOn(chain, module))
        value.model = 0.0f;
    return value;
}

/** OFF: everything off, remembering the set; again: that exact set back. Nothing on and nothing
 * remembered: no effect, however often it is pressed. */
[[nodiscard]] inline VintageChain vintageChainPressOff(VintageChain chain) noexcept
{
    if (chain.enabled != 0U) {
        chain.remembered = chain.enabled;
        chain.enabled = 0U;
    } else if (chain.remembered != 0U) {
        chain.enabled = chain.remembered;
        chain.remembered = 0U;
    }
    return chain;
}

/** A module button toggles that module. While bypassed it first brings back the remembered set,
 * then toggles the pressed module (pressing a remembered one leaves it off). */
[[nodiscard]] inline VintageChain vintageChainPressModule(VintageChain chain, const int module) noexcept
{
    if (chain.enabled == 0U && chain.remembered != 0U) {
        chain.enabled = chain.remembered;
        chain.remembered = 0U;
    }
    chain.enabled = static_cast<std::uint8_t>(chain.enabled ^ (1U << module));
    return sanitize(chain);
}

/** A pre-1.3.12 single model becomes that module switched on (Off: everything off, defaults). */
[[nodiscard]] inline VintageChain vintageChainFromLegacy(const VintageSettings& legacy) noexcept
{
    VintageChain chain;
    const int model = static_cast<int>(std::clamp(std::round(legacy.model), 0.0f, 3.0f));
    if (model == 0)
        return chain;
    const int module = model == 3 ? kVintageModulePre : model == 1 ? kVintageModuleGsp : kVintageModuleRack;
    chain.module[static_cast<std::size_t>(module)] = legacy;
    chain.enabled = static_cast<std::uint8_t>(1U << module);
    return sanitize(chain);
}

/** True while a GSP1200 or GS950 module is audible: those recolour a pad's read. */
[[nodiscard]] inline bool vintageColoursRead(const VintageChain& chain) noexcept
{
    return vintageColoursRead(vintageModuleEffective(chain, kVintageModuleGsp)) ||
           vintageColoursRead(vintageModuleEffective(chain, kVintageModuleRack));
}

/** True while the GSP1200 module can colour the sound. */
[[nodiscard]] inline bool vintageDrumAudible(const VintageChain& chain) noexcept
{
    return vintageAudible(vintageModuleEffective(chain, kVintageModuleGsp));
}

[[nodiscard]] inline bool vintageAnyAudible(const VintageChain& chain) noexcept
{
    for (int i = 0; i < kVintageModuleCount; ++i)
        if (vintageAudible(vintageModuleEffective(chain, i)))
            return true;
    return false;
}

inline void vintageChainToFloats(const VintageChain& requested, float (&out)[kVintageChainFloats]) noexcept
{
    const auto chain = sanitize(requested);
    out[0] = static_cast<float>(chain.enabled);
    out[1] = static_cast<float>(chain.remembered);
    std::size_t at = 2U;
    for (const auto& m : chain.module) {
        out[at++] = m.voicing;
        out[at++] = m.bits;
        out[at++] = m.rateHz;
        out[at++] = m.driveDb;
        out[at++] = m.toneOctaves;
        out[at++] = m.mix;
        out[at++] = m.resonance;
        out[at++] = m.outputDb;
        out[at++] = m.inputDb;
    }
}

[[nodiscard]] inline VintageChain vintageChainFromFloats(const float (&in)[kVintageChainFloats]) noexcept
{
    VintageChain chain;
    const auto mask = [](const float v) noexcept {
        return static_cast<std::uint8_t>(std::isfinite(v) ? std::clamp(static_cast<int>(std::lround(v)), 0, 7) : 0);
    };
    chain.enabled = mask(in[0]);
    chain.remembered = mask(in[1]);
    std::size_t at = 2U;
    for (auto& m : chain.module) {
        m.voicing = in[at++];
        m.bits = in[at++];
        m.rateHz = in[at++];
        m.driveDb = in[at++];
        m.toneOctaves = in[at++];
        m.mix = in[at++];
        m.resonance = in[at++];
        m.outputDb = in[at++];
        m.inputDb = in[at++];
    }
    return sanitize(chain);
}

/** The 1.3.12 layout (8 floats per module, no INPUT) widened to the current one. */
inline constexpr std::size_t kVintageChainFloats1312 = 2U + 8U * static_cast<std::size_t>(kVintageModuleCount);
[[nodiscard]] inline VintageChain vintageChainFromFloats1312(const float (&in)[kVintageChainFloats1312]) noexcept
{
    float widened[kVintageChainFloats]{};
    widened[0] = in[0];
    widened[1] = in[1];
    for (std::size_t module = 0; module < static_cast<std::size_t>(kVintageModuleCount); ++module) {
        for (std::size_t field = 0; field < 8U; ++field)
            widened[2U + module * 9U + field] = in[2U + module * 8U + field];
        widened[2U + module * 9U + 8U] = 0.0f; // INPUT 0 dB
    }
    return vintageChainFromFloats(widened);
}

/** The three module processors in fixed order PRE -> GSP1200 -> GS950. A module that is off is an
 * exact bypass (no work); each module's own 10 ms crossfade covers toggling. */
class VintageChainProcessor {
public:
    void prepare(const double hostRate, const bool bus = false) noexcept
    {
        for (auto& p : processors_)
            p.prepare(hostRate, bus);
    }

    void setTarget(const VintageChain& requested, const bool immediate = false) noexcept
    {
        const auto chain = sanitize(requested);
        if (!immediate && chain == target_)
            return;
        target_ = chain;
        for (int i = 0; i < kVintageModuleCount; ++i)
            processors_[static_cast<std::size_t>(i)].setTarget(vintageModuleEffective(chain, i), immediate);
    }

    void trigger() noexcept
    {
        for (auto& p : processors_)
            p.trigger();
    }

    void reset() noexcept
    {
        for (auto& p : processors_)
            p.reset();
    }

    [[nodiscard]] bool bypassed() const noexcept
    {
        return processors_[0].bypassed() && processors_[1].bypassed() && processors_[2].bypassed();
    }

    [[nodiscard]] const VintageChain& target() const noexcept { return target_; }

    void process(float& left, float& right) noexcept
    {
        for (auto& p : processors_)
            p.process(left, right);
    }

private:
    std::array<VintageProcessor, kVintageModuleCount> processors_{};
    VintageChain target_{};
};

} // namespace sms::dsp
