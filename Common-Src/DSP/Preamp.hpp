#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <variant>

#include "AirwindowsPre.hpp"
#include "ConsoleColour.hpp"

namespace sms::dsp {

/** PRE model (Docs/AI/PREAMP.md). N-73, S-4KB, A-2520, TAPE, TUBE and FUZZ are ports of Airwindows
 * algorithms (MIT, AirwindowsPre.hpp: Channel9 Neve/API/SSL cores, ToTape9, Tube2);
 * the other types are original waveshapers with closed-form antiderivatives, evaluated with
 * first-order anti-derivative anti-aliasing (ADAA). Display names are generic on purpose. */
enum class PreampType : int { clean = 0, n73, s4kb, a2520, tape, tube, fuzz, diode, clip, valve, german, warm };
inline constexpr int kPreampTypeCount = 12; // RECT (12) and HALF (13) were removed in 1.3.13; saved ones load as CLEAN

inline constexpr std::array<const char*, kPreampTypeCount> kPreampLabels{
    "CLEAN", "N-73", "S-4KB", "A-2520", "TAPE", "TUBE", "FUZZ", "DIODE", "CLIP", "VALVE", "GERMAN", "WARM"};

[[nodiscard]] inline PreampType preampTypeFromValue(const float value) noexcept
{
    if (!std::isfinite(value))
        return PreampType::clean;
    const int index = static_cast<int>(std::lround(value));
    return index < 0 || index >= kPreampTypeCount ? PreampType::clean : static_cast<PreampType>(index);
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

// CLIP: symmetric clipper, linear to 0.5, quadratic soft knee, hard ceiling at 1.
[[nodiscard]] inline Curve clipCurve(const float u) noexcept
{
    constexpr float knee = 0.5f;
    constexpr float ceiling = 1.0f;
    constexpr float end = 2.0f * ceiling - knee; // the knee meets the ceiling here
    constexpr float span = 4.0f * (ceiling - knee);
    const float a = std::abs(u);
    const float sign = u < 0.0f ? -1.0f : 1.0f;
    if (a <= knee)
        return {u, 0.5f * u * u};
    if (a < end) {
        const float d = a - knee;
        return {sign * (a - d * d / span), 0.5f * a * a - d * d * d / (3.0f * span)};
    }
    constexpr float areaAtEnd = 0.5f * end * end - (end - knee) * (end - knee) * (end - knee) / (3.0f * span);
    return {sign * ceiling, areaAtEnd + ceiling * (a - end)};
}

// VALVE: biased algebraic curve (slower, brighter saturation than TUBE's tanh, less bias).
[[nodiscard]] inline Curve valveCurve(const float u) noexcept
{
    constexpr float a = 0.3f;
    const float r0 = std::sqrt(1.0f + a * a);
    const float slope = 1.0f / (r0 * r0 * r0);
    const float r = std::sqrt(1.0f + (u + a) * (u + a));
    return {((u + a) / r - a / r0) / slope, (r - u * (a / r0)) / slope};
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
    void reset() noexcept { previousU_ = previousArea_ = dcIn_ = dcOut_ = tone_ = body_ = 0.0f; primed_ = false; }

    /** `input` already includes the INPUT gain; `headroom` scales the curve's knee. */
    [[nodiscard]] float process(const PreampType type, const float input, const float headroom,
                                const float toneCoefficient, const float makeup,
                                const float bodyCoefficient = 0.0f) noexcept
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
        case PreampType::clip: y = adaa(clipCurve, u, previousU_, previousArea_, primed_); break;
        case PreampType::valve: y = adaa(valveCurve, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::german: y = adaa(biasedTanh<350>, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::warm: y = adaa(biasedTanh<300>, u, previousU_, previousArea_, primed_); asymmetric = true; break;
        case PreampType::clean: return input;
        }
        y *= headroom * makeup;
        if (asymmetric) { // remove the DC an asymmetric curve adds (about 5 Hz at 48 kHz)
            const float out = y - dcIn_ + 0.9993f * dcOut_;
            dcIn_ = y;
            dcOut_ = std::abs(out) < 1.0e-20f ? 0.0f : out;
            y = dcOut_;
        }
        if (bodyCoefficient > 0.0f) { // WARM: low-mid shelf, +25 % of the band below ~250 Hz
            body_ += bodyCoefficient * (y - body_);
            if (std::abs(body_) < 1.0e-20f) body_ = 0.0f;
            y = (y + 0.25f * body_) * 0.89f; // net about unity around 200 Hz, a little less above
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
    float body_ = 0.0f;
    bool primed_ = false;
};

/** FUZZ: a Big Muff style model in original code (documented topology, no third-party source):
 * input highpass, two cascaded antiparallel-diode clippers (asinh, first-order ADAA) with an
 * interstage trim, then the mid-scooped tone blend (lowpass 800 Hz + highpass 2.2 kHz). */
class FuzzMuff {
public:
    void configure(const double sampleRate) noexcept
    {
        if (sampleRate == rate_) return;
        rate_ = sampleRate;
        hp_.highpass(sampleRate, 70.0, 0.707);
        low_ = 1.0 - std::exp(-2.0 * airwindows::kPi * 800.0 / sampleRate);
        high_ = 1.0 - std::exp(-2.0 * airwindows::kPi * 2200.0 / sampleRate);
    }
    void reset() noexcept
    {
        const double rate = rate_;
        *this = FuzzMuff{};
        configure(rate);
    }

    [[nodiscard]] double process(double x) noexcept
    {
        x = hp_.process(x);
        const double a = stage(x * 2.5, p1_, a1_, primed1_) * 0.4;
        const double b = stage(a * 3.0, p2_, a2_, primed2_);
        lowState_ += low_ * (b - lowState_);
        highState_ += high_ * (b - highState_);
        lowState_ = std::abs(lowState_) < 1.0e-30 ? 0.0 : lowState_;
        highState_ = std::abs(highState_) < 1.0e-30 ? 0.0 : highState_;
        return 0.7 * lowState_ + 0.7 * (b - highState_);
    }

private:
    static double stage(const double u, double& previous, double& previousArea, bool& primed) noexcept
    {
        const double area = u * std::asinh(u) - std::sqrt(1.0 + u * u);
        double out = std::asinh(u);
        if (primed && std::abs(u - previous) > 1.0e-6)
            out = (area - previousArea) / (u - previous);
        else if (primed)
            out = std::asinh(0.5 * (u + previous));
        primed = true;
        previous = u;
        previousArea = area;
        return out;
    }

    colour::Biquad hp_{};
    double rate_ = 0.0, low_ = 0.0, high_ = 0.0, lowState_ = 0.0, highState_ = 0.0;
    double p1_ = 0.0, a1_ = 0.0, p2_ = 0.0, a2_ = 0.0;
    bool primed1_ = false, primed2_ = false;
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
            reset();
        }
        gain_ = gain;
        headroom_ = type_ == PreampType::a2520 ? 1.5f : 1.0f;
        // Auto-gain: the more INPUT pushes past 0 dB, the more the output is trimmed back.
        const float drive = std::clamp(std::log2(std::max(gain, 1.0e-3f)) * (1.0f / 2.0f), 0.0f, 1.0f);
        float trim = 1.0f;
        double cutoff = 0.0;
        switch (type_) {
        case PreampType::fuzz: trim = 1.12f; cutoff = 8000.0; break;
        case PreampType::diode: trim = 1.22f; break;
        case PreampType::s4kb: trim = 1.1f; break;
        case PreampType::tape: cutoff = 14000.0; break;
        case PreampType::german: trim = 1.12f; cutoff = 6500.0; break;
        case PreampType::warm: cutoff = 5000.0; break;
        default: break;
        }
        configureAirwindows(drive);
        makeup_ = 1.0f + (trim - 1.0f) * drive;
        tone_ = cutoff > 0.0
            ? static_cast<float>(1.0 - std::exp(-6.283185307179586 * cutoff / sampleRate_)) : 0.0f;
        bodyCoefficient_ = type_ == PreampType::warm
            ? static_cast<float>(1.0 - std::exp(-6.283185307179586 * 250.0 / sampleRate_)) : 0.0f;
    }

    void reset() noexcept
    {
        left_.reset();
        right_.reset();
        std::visit([](auto& engine) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(engine)>, std::monostate>)
                for (auto& channel : engine) channel.reset();
        }, aw_);
    }

    [[nodiscard]] bool active() const noexcept { return type_ != PreampType::clean; }
    [[nodiscard]] PreampType type() const noexcept { return type_; }

    void process(const float inL, const float inR, float& outL, float& outR) noexcept
    {
        if (airwindows_) {
            const double l = processAirwindows(0, static_cast<double>(inL) * static_cast<double>(gain_));
            const double r = processAirwindows(1, static_cast<double>(inR) * static_cast<double>(gain_));
            outL = static_cast<float>(l * static_cast<double>(awMakeup_));
            outR = static_cast<float>(r * static_cast<double>(awMakeup_));
            return;
        }
        outL = left_.process(type_, inL * gain_, headroom_, tone_, makeup_, bodyCoefficient_);
        outR = right_.process(type_, inR * gain_, headroom_, tone_, makeup_, bodyCoefficient_);
    }

private:
    template <typename Engine>
    Engine& engine() noexcept
    {
        if (!std::holds_alternative<Engine>(aw_)) aw_.template emplace<Engine>(); // fixed-size, no allocation
        return std::get<Engine>(aw_);
    }

    void configureAirwindows(const float drive) noexcept
    {
        airwindows_ = false;
        awMakeup_ = 1.0f;
        const double rate = sampleRate_;
        switch (type_) {
        case PreampType::n73: case PreampType::s4kb: case PreampType::a2520: {
            airwindows_ = true;
            const int mode = static_cast<int>(type_) - static_cast<int>(PreampType::n73); // Neve, API, SSL
            // Channel9 Drive (density) follows the auto-gain amount: 0.5 (full Spiral) .. 1.0 (+ Density).
            const auto console = type_ == PreampType::n73 ? colour::Console::neve
                               : type_ == PreampType::s4kb ? colour::Console::ssl : colour::Console::api;
            for (auto& c : engine<std::array<colour::ConsoleVoice, 2>>())
                c.configure(console, rate, 0.5 + 0.5 * static_cast<double>(drive));
            awMakeup_ = kConsoleMakeup[mode];
            break;
        }
        case PreampType::tape:
            airwindows_ = true;
            for (auto& t : engine<std::array<airwindows::ToTape9, 2>>()) t.configure(rate);
            awMakeup_ = kTapeMakeup;
            break;
        case PreampType::tube:
            airwindows_ = true;
            for (auto& t : engine<std::array<airwindows::Tube2, 2>>()) t.configure(rate);
            awMakeup_ = kTubeMakeup * (1.0f + 0.55f * drive); // Tube2 compresses hard when driven: trim back in
            break;
        case PreampType::fuzz:
            airwindows_ = true;
            for (auto& d : engine<std::array<FuzzMuff, 2>>()) d.configure(rate);
            awMakeup_ = kFuzzMakeup * (1.0f + 0.4f * drive); // the fold loses level when driven
            break;
        default: break;
        }
    }

    [[nodiscard]] double processAirwindows(const std::size_t channel, const double x) noexcept
    {
        double y = 0.0;
        std::visit([&](auto& e) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(e)>, std::monostate>) y = e[channel].process(x);
        }, aw_);
        return std::abs(y) < 1.0e-20 ? 0.0 : y; // silence decays to an exact zero
    }

    static constexpr float kConsoleMakeup[3] = {0.804f, 0.803f, 0.804f};
    static constexpr float kTapeMakeup = 1.08f;
    static constexpr float kTubeMakeup = 0.435f;
    static constexpr float kFuzzMakeup = 0.645f;

    // One engine at a time: the active type's state only (ToTape9 is the largest).
    std::variant<std::monostate, std::array<colour::ConsoleVoice, 2>, std::array<airwindows::ToTape9, 2>,
                 std::array<airwindows::Tube2, 2>, std::array<FuzzMuff, 2>> aw_{};
    bool airwindows_ = false;
    float awMakeup_ = 1.0f;
    PreampChannel left_;
    PreampChannel right_;
    PreampType type_ = PreampType::clean;
    float gain_ = 1.0f;
    float headroom_ = 1.0f;
    float makeup_ = 1.0f;
    float tone_ = 0.0f;
    float bodyCoefficient_ = 0.0f;
    double sampleRate_ = 48000.0;
};

} // namespace sms::dsp
