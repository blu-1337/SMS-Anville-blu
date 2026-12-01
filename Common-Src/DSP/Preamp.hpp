#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sms::dsp {

/** Monitor preamp (Docs/AI/PREAMP.md). Original waveshapers, not ports: every stage is a smooth
 * or piecewise static curve with a closed-form antiderivative, evaluated with first-order
 * anti-derivative anti-aliasing (ADAA). Display names are generic on purpose. */
enum class PreampType : int { clean = 0, n73, s4kb, a2520, tape, tube, fuzz, diode };
inline constexpr int kPreampTypeCount = 8;

inline constexpr std::array<const char*, kPreampTypeCount> kPreampLabels{
    "CLEAN", "N-73", "S-4KB", "A-2520", "TAPE", "TUBE", "FUZZ", "DIODE"};

[[nodiscard]] inline PreampType preampTypeFromValue(const float value) noexcept
{
    if (!std::isfinite(value))
        return PreampType::clean;
    return static_cast<PreampType>(std::clamp(static_cast<int>(std::lround(value)), 0,
                                              kPreampTypeCount - 1));
}

namespace preamp_detail {

struct Curve {
    float value; // s(u): slope 1 at 0
    float area;  // F(u) = integral of s
};

[[nodiscard]] inline float logCosh(const float u) noexcept
{
    const float a = std::abs(u); // log(cosh(u)) without overflow
    return a + std::log1p(std::exp(-2.0f * a)) - 0.69314718f;
}

// tanh with a bias: even harmonics (N-73 transformer, TUBE triode); slope normalised to 1.
template <int Bias1000>
[[nodiscard]] inline Curve biasedTanh(const float u) noexcept
{
    constexpr float a = static_cast<float>(Bias1000) * 0.001f;
    const float t = std::tanh(a);
    const float norm = 1.0f / (1.0f - t * t);
    return {(std::tanh(u + a) - t) * norm, (logCosh(u + a) - t * u) * norm};
}

[[nodiscard]] inline Curve tapeCurve(const float u) noexcept { return {std::tanh(u), logCosh(u)}; }

[[nodiscard]] inline Curve consoleCurve(const float u) noexcept
{
    const float r = std::sqrt(1.0f + u * u); // S-4KB: tight, symmetric
    return {u / r, r};
}

// A-2520: cubic soft clip, hard knee at |u| = 1, odd harmonics.
[[nodiscard]] inline Curve cubicCurve(const float u) noexcept
{
    const float a = std::abs(u);
    if (a <= 1.0f)
        return {u - u * u * u * (1.0f / 3.0f), 0.5f * u * u - u * u * u * u * (1.0f / 12.0f)};
    const float sign = u < 0.0f ? -1.0f : 1.0f;
    return {sign * (2.0f / 3.0f), 5.0f / 12.0f + (2.0f / 3.0f) * (a - 1.0f)};
}

// FUZZ: asymmetric hard clip.
[[nodiscard]] inline Curve fuzzCurve(const float u) noexcept
{
    constexpr float hi = 0.6f;
    constexpr float lo = -0.8f;
    if (u > hi)
        return {hi, 0.5f * hi * hi + hi * (u - hi)};
    if (u < lo)
        return {lo, 0.5f * lo * lo + lo * (u - lo)};
    return {u, 0.5f * u * u};
}

// DIODE: exponential knee, different forward and reverse ceilings.
[[nodiscard]] inline Curve diodeCurve(const float u) noexcept
{
    constexpr float c = 0.85f;
    if (u >= 0.0f) {
        const float e = std::exp(-u);
        return {1.0f - e, u + e - 1.0f};
    }
    const float e = std::exp(u / c);
    return {-c * (1.0f - e), -c * u + c * c * (e - 1.0f)};
}

template <typename Shape>
[[nodiscard]] inline float adaa(const Shape& shape, const float u, float& previousU,
                                float& previousArea, bool& primed) noexcept
{
    const auto now = shape(u);
    if (!primed) { // first sample after a reset: no history to difference against
        primed = true;
        previousU = u;
        previousArea = now.area;
        return now.value;
    }
    const float delta = u - previousU;
    const float out = std::abs(delta) > 1.0e-4f
        ? (now.area - previousArea) / delta
        : shape(0.5f * (u + previousU)).value;
    previousU = u;
    previousArea = now.area;
    return out;
}

} // namespace preamp_detail

/** One channel: drive curve, optional DC blocker and a tone one-pole. */
class PreampChannel {
public:
    void reset() noexcept { previousU_ = previousArea_ = dcIn_ = dcOut_ = tone_ = 0.0f; primed_ = false; }

    /** `input` already includes the INPUT gain; `headroom` scales the curve's knee. */
    [[nodiscard]] float process(const PreampType type, const float input, const float headroom,
                                const float toneCoefficient, const float makeup) noexcept
    {
        using namespace preamp_detail;
        const float u = input / headroom;
        float y = 0.0f;
        bool asymmetric = false;
        switch (type) {
        case PreampType::n73: y = adaa(biasedTanh<180>, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::s4kb: y = adaa(consoleCurve, u, previousU_, previousArea_, primed_); break;
        case PreampType::a2520: y = adaa(cubicCurve, u, previousU_, previousArea_, primed_); break;
        case PreampType::tape: y = adaa(tapeCurve, u, previousU_, previousArea_, primed_); break;
        case PreampType::tube: y = adaa(biasedTanh<550>, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::fuzz: y = adaa(fuzzCurve, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::diode: y = adaa(diodeCurve, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::clean: return input;
        }
        y *= headroom * makeup;
        if (asymmetric) { // remove the DC an asymmetric curve adds (about 5 Hz at 48 kHz)
            const float out = y - dcIn_ + 0.9993f * dcOut_;
            dcIn_ = y;
            dcOut_ = std::abs(out) < 1.0e-20f ? 0.0f : out;
            y = dcOut_;
        }
        if (toneCoefficient > 0.0f) { // TAPE and FUZZ lose treble
            tone_ += toneCoefficient * (y - tone_);
            if (std::abs(tone_) < 1.0e-20f) tone_ = 0.0f;
            y = tone_;
        }
        return y;
    }

private:
    float previousU_ = 0.0f;
    float previousArea_ = 0.0f;
    float dcIn_ = 0.0f;
    float dcOut_ = 0.0f;
    float tone_ = 0.0f;
    bool primed_ = false;
};

/** Stereo preamp on the monitored input. CLEAN never touches the signal. */
class Preamp {
public:
    void prepare(const double sampleRate) noexcept
    {
        sampleRate_ = sampleRate > 1.0 ? sampleRate : 48000.0;
        configure(type_, gain_);
    }

    /** `gain` is the INPUT gain (linear). Safe to call every block. */
    void configure(const PreampType type, const float gain) noexcept
    {
        if (type != type_) {
            type_ = type;
            left_.reset();
            right_.reset();
        }
        gain_ = gain;
        headroom_ = type_ == PreampType::a2520 ? 1.5f : 1.0f;
        // Auto-gain: the more INPUT pushes past 0 dB, the more the output is trimmed back.
        const float drive = std::clamp(std::log2(std::max(gain, 1.0e-3f)) * (1.0f / 2.0f), 0.0f, 1.0f);
        const float trim = type_ == PreampType::fuzz ? 1.12f : type_ == PreampType::diode ? 1.22f
            : type_ == PreampType::s4kb ? 1.1f : 1.0f;
        makeup_ = 1.0f + (trim - 1.0f) * drive;
        const double cutoff = type_ == PreampType::tape ? 14000.0 : type_ == PreampType::fuzz ? 8000.0 : 0.0;
        tone_ = cutoff > 0.0
            ? static_cast<float>(1.0 - std::exp(-6.283185307179586 * cutoff / sampleRate_)) : 0.0f;
    }

    [[nodiscard]] bool active() const noexcept { return type_ != PreampType::clean; }
    [[nodiscard]] PreampType type() const noexcept { return type_; }

    void process(const float inL, const float inR, float& outL, float& outR) noexcept
    {
        outL = left_.process(type_, inL * gain_, headroom_, tone_, makeup_);
        outR = right_.process(type_, inR * gain_, headroom_, tone_, makeup_);
    }

private:
    PreampChannel left_;
    PreampChannel right_;
    PreampType type_ = PreampType::clean;
    float gain_ = 1.0f;
    float headroom_ = 1.0f;
    float makeup_ = 1.0f;
    float tone_ = 0.0f;
    double sampleRate_ = 48000.0;
};

} // namespace sms::dsp
