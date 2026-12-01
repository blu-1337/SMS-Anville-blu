#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace sms::dsp {

/** GSP pitch mode (SP-1200 style). Two stages:
 * sampling: the source is low-passed (about 13 kHz) and sampled evenly on a 26041.67 Hz grid;
 * playback: a fixed 26041.67 Hz DAC clock picks a stored sample by drop/repeat (no
 * interpolation) and holds it. Its step edges fall between host samples and are band-limited
 * with a 2-point polyBLEP, so every step has the same length at any host rate. */
inline constexpr double kGspMachineRateHz = 26041.67;
inline constexpr double kGspInputCutoffHz = 13000.0;
inline constexpr float kGspQuantizeSteps = 2048.0f; // 12-bit signed: -2048 .. 2047

[[nodiscard]] inline float gspQuantize(const float value) noexcept
{
    const float steps = std::round(value * kGspQuantizeSteps);
    return std::clamp(steps, -kGspQuantizeSteps, kGspQuantizeSteps - 1.0f) / kGspQuantizeSteps;
}

// Hann-windowed sinc, one side, indexed in zero crossings; built at load time, not on use.
inline constexpr int kGspKernelCrossings = 6;
inline constexpr int kGspKernelResolution = 256;
inline const auto kGspKernel = [] {
    std::array<float, kGspKernelCrossings * kGspKernelResolution + 2> table{};
    for (int i = 0; i < kGspKernelCrossings * kGspKernelResolution; ++i) {
        const double x = std::numbers::pi * i / kGspKernelResolution;
        const double sinc = i == 0 ? 1.0 : std::sin(x) / x;
        const double window = 0.5 + 0.5 * std::cos(x / kGspKernelCrossings);
        table[static_cast<std::size_t>(i)] = static_cast<float>(sinc * window);
    }
    return table;
}();

struct GspFrame {
    float left = 0.0f;
    float right = 0.0f;
};

/** Stored sample at fractional source position `centre`: the source seen through the input
 * low-pass. `read(index)` takes any index (the caller folds it into the region). Stateless, so
 * reverse, loops and live edits need nothing; it runs once per DAC tick, not per host frame. */
template <typename Read>
[[nodiscard]] GspFrame gspSample(const double centre, const double sourceRate, Read&& read) noexcept
{
    // Zero crossings per source frame; a source slower than twice the cutoff keeps its band.
    const double density = std::min(1.0, 2.0 * kGspInputCutoffHz / sourceRate);
    const double halfWidth = kGspKernelCrossings / density;
    const auto first = static_cast<long long>(std::ceil(centre - halfWidth));
    const auto last = static_cast<long long>(std::floor(centre + halfWidth));
    GspFrame sum;
    float total = 0.0f;
    for (long long index = first; index <= last; ++index) {
        const double at = std::abs(static_cast<double>(index) - centre) * density * kGspKernelResolution;
        const auto entry = std::min(static_cast<std::size_t>(at), kGspKernel.size() - 2U);
        const float part = static_cast<float>(at - static_cast<double>(entry));
        const float weight = kGspKernel[entry] + (kGspKernel[entry + 1U] - kGspKernel[entry]) * part;
        const GspFrame frame = read(index);
        sum.left += frame.left * weight;
        sum.right += frame.right * weight;
        total += weight;
    }
    if (total > 0.0f) { // unity gain at DC for every fractional position
        sum.left /= total;
        sum.right /= total;
    }
    return sum;
}

/** The fixed-rate DAC and its conversion to the host rate (one host frame of latency). */
class GspDac {
public:
    void reset() noexcept { primed_ = false; }

    /** One host frame. `value(age)` returns the sample latched by a tick that happened `age`
     * host frames ago (0 <= age < 1 at host rates above the machine rate). */
    template <typename Value>
    [[nodiscard]] GspFrame process(const double hostRate, Value&& value) noexcept
    {
        const double increment = kGspMachineRateHz / hostRate; // ticks per host frame
        if (!primed_) {
            primed_ = true;
            phase_ = 0.0;
            held_ = pending_ = value(0.0);
        }
        GspFrame previous = pending_;
        GspFrame correction;
        phase_ += increment;
        while (phase_ >= 1.0) { // at most once unless the host runs below the machine rate
            phase_ -= 1.0;
            const double age = phase_ / increment;
            const GspFrame next = value(age);
            const float t = static_cast<float>(std::min(age, 1.0));
            const float before = 0.5f * t * t;
            const float after = 0.5f * (1.0f - t) * (1.0f - t);
            previous.left += (next.left - held_.left) * before;
            previous.right += (next.right - held_.right) * before;
            correction.left -= (next.left - held_.left) * after;
            correction.right -= (next.right - held_.right) * after;
            held_ = next;
        }
        pending_ = {held_.left + correction.left, held_.right + correction.right};
        return previous;
    }

    /** Ticks elapsed since the last DAC edge, 0..1 (tests). */
    [[nodiscard]] double phase() const noexcept { return phase_; }

private:
    bool primed_ = false;
    double phase_ = 0.0;
    GspFrame held_{};
    GspFrame pending_{};
};

} // namespace sms::dsp
