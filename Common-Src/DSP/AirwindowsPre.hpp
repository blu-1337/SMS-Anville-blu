#pragma once

// Mono ports of Airwindows algorithms used by the PRE model of the VINTAGE chain.
//
// Airwindows (c) 2018 Chris Johnson, MIT licence (licenses/Airwindows-MIT.txt),
// https://github.com/airwindows/airwindows, master commit 3db867bb543dc19a334e77736873a3010e7ffa97.
// Sources (plugins/WinVST/<Name>/<Name>Proc.cpp, processDoubleReplacing):
//   Channel9  -> Channel9   (Neve / API / SSL console modes)
//   ToTape9   -> ToTape9    (Dubly encode, hysteresis, TapeHack2/TapeHack, head bump, Dubly decode)
//   Tube2     -> Tube2
//   Distortion (Mojo mode)  -> Distortion
// Changes from the originals: one channel per object; the 1e-17 "fpd" denormal-noise injection
// and the commented-out dither are dropped (denormals are flushed explicitly); ToTape9 runs with
// the plugin's default knobs except Flutter = 0 and Bias = 0.5 (neutral) so the PRE adds no latency
// or pitch modulation, and its ClipOnly3 stage (one-sample latency) is left out; INPUT and OUTPUT
// are handled by the vintage chain. No allocation, no locks: safe on the audio thread.

#include <algorithm>
#include <array>
#include <cmath>

namespace sms::dsp::airwindows {

inline constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] inline double sanitiseState(const double x) noexcept
{
    return std::abs(x) < 1.18e-37 ? 0.0 : x;
}

/** Channel9 console: highpass + Spiral/Density saturation + slew clamp; mode = 0 Neve, 1 API, 2 SSL. */
class Channel9 {
public:
    static constexpr int kModes = 5; // 0 Neve, 1 API, 2 SSL, 3 Teac, 4 Mackie

    void configure(const int mode, const double sampleRate, const double drive) noexcept
    {
        static constexpr double iir[kModes] = {0.005832, 0.004096, 0.004913, 0.009216, 0.011449};
        static constexpr double thr[kModes] = {0.33362176, 0.59969536, 0.84934656, 0.149, 0.092};
        static constexpr double cut[kModes] = {28811.0, 27216.0, 23011.0, 18544.0, 19748.0};
        const int m = std::clamp(mode, 0, kModes - 1);
        const double overallscale = sampleRate / 44100.0;
        iirAmount_ = iir[m] / overallscale;
        threshold_ = thr[m];
        density_ = std::clamp(drive, 0.0, 1.0) * 2.0; // plugin B = drive, density = B * 2
        phattity_ = std::max(density_ - 1.0, 0.0);
        if (density_ > 1.0) density_ = 1.0;
        nonLin_ = 5.0 - density_;
        const double normalised = cut[m] / sampleRate;
        if (normalised != cutoff_) {
            cutoff_ = normalised;
            lowpass(a_, 1.618033988749894848204586);
            lowpass(b_, 0.618033988749894848204586);
        }
    }

    void reset() noexcept { *this = Channel9{}; }

    [[nodiscard]] double process(double x) noexcept
    {
        if (cutoff_ < 0.49999) x = filter(a_, x);
        const double dielectric = std::abs(2.0 - ((x + nonLin_) / nonLin_));
        double& iir = flip_ ? iirA_ : iirB_;
        iir = sanitiseState(iir);
        iir = (iir * (1.0 - (iirAmount_ * dielectric))) + (x * iirAmount_ * dielectric);
        x -= iir; // highpass section
        const double dry = x;
        x = std::clamp(x, -1.0, 1.0);
        const double phat = std::sin(x * 1.57079633);
        x *= 1.2533141373155;
        const double dist = std::sin(x * std::abs(x)) / ((std::abs(x) == 0.0) ? 1.0 : std::abs(x));
        x = dist; // purest form is full Spiral
        if (density_ < 1.0) x = (dry * (1.0 - density_)) + (dist * density_);
        if (phattity_ > 0.0) x = (x * (1.0 - phattity_)) + (phat * phattity_);

        double clamp = (lastB_ - lastC_) * 0.381966011250105;
        clamp -= (lastA_ - lastB_) * 0.6180339887498948482045;
        clamp += x - lastA_; // regular slew clamping added
        lastC_ = lastB_;
        lastB_ = lastA_;
        lastA_ = x;
        if (clamp > threshold_) x = lastB_ + threshold_;
        if (-clamp > threshold_) x = lastB_ - threshold_;
        lastA_ = (lastA_ * 0.381966011250105) + (x * 0.6180339887498948482045);
        flip_ = !flip_;
        if (cutoff_ < 0.49999) x = filter(b_, x);
        return x;
    }

private:
    struct Biquad {
        double c[5]{};      // a0 a1 a2 b1 b2
        double s[4]{};      // x1 x2 y1 y2 (direct form 1)
    };

    void lowpass(Biquad& q, const double Q) const noexcept
    {
        const double K = std::tan(kPi * cutoff_);
        const double norm = 1.0 / (1.0 + K / Q + K * K);
        q.c[0] = K * K * norm;
        q.c[1] = 2.0 * q.c[0];
        q.c[2] = q.c[0];
        q.c[3] = 2.0 * (K * K - 1.0) * norm;
        q.c[4] = (1.0 - K / Q + K * K) * norm;
    }

    static double filter(Biquad& q, const double x) noexcept
    {
        double y = q.c[0] * x + q.c[1] * q.s[0] + q.c[2] * q.s[1] - q.c[3] * q.s[2] - q.c[4] * q.s[3];
        q.s[1] = q.s[0];
        q.s[0] = x;
        y = sanitiseState(y);
        q.s[3] = q.s[2];
        q.s[2] = y;
        return y;
    }

    Biquad a_{}, b_{};
    double iirA_ = 0.0, iirB_ = 0.0;
    double lastA_ = 0.0, lastB_ = 0.0, lastC_ = 0.0;
    double iirAmount_ = 0.005832;
    double threshold_ = 0.33362176;
    double density_ = 0.0, phattity_ = 0.0, nonLin_ = 5.0;
    double cutoff_ = -1.0;
    bool flip_ = false;
};

/** Tube2 with Input = 1 and Tube = 0.5 (the plugin's default tube amount). */
class Tube2 {
public:
    void configure(const double sampleRate) noexcept { highRate_ = sampleRate / 44100.0 > 1.9; }
    void reset() noexcept { *this = Tube2{}; }

    [[nodiscard]] double process(double x) noexcept
    {
        constexpr int powerfactor = 5; // (9 * (1 - 0.5)) + 1
        constexpr double asymPad = powerfactor;
        constexpr double gainscaling = 1.0 / (powerfactor + 1);
        constexpr double outputscaling = 1.0 + (1.0 / powerfactor);
        if (highRate_) { const double s = x; x += prevA_; prevA_ = s; x *= 0.5; }
        x = std::clamp(x, -1.0, 1.0);
        x /= asymPad; // flatten bottom, point top of sine waveshaper
        double sharpen = -x;
        sharpen = sharpen > 0.0 ? 1.0 + std::sqrt(sharpen) : 1.0 - std::sqrt(-sharpen);
        x -= x * std::abs(x) * sharpen * 0.25;
        x *= asymPad;
        double factor = x; // original Tube algorithm: powerfactor widens the linear region
        for (int i = 0; i < powerfactor; ++i) factor *= x;
        if ((powerfactor % 2 == 1) && (x != 0.0)) factor = (factor / x) * std::abs(x);
        factor *= gainscaling;
        x -= factor;
        x *= outputscaling;
        if (highRate_) { const double s = x; x += prevC_; prevC_ = s; x *= 0.5; }
        double slew = prevE_ - x; // hysteresis and spiky fuzz
        if (highRate_) { const double s = x; x += prevE_; prevE_ = s; x *= 0.5; } else prevE_ = x;
        slew = slew > 0.0 ? 1.0 + (std::sqrt(slew) * 0.5) : 1.0 - (std::sqrt(-slew) * 0.5);
        x -= x * std::abs(x) * slew * gainscaling;
        x = std::clamp(x, -0.52, 0.52);
        return x * 1.923076923076923;
    }

private:
    double prevA_ = 0.0, prevC_ = 0.0, prevE_ = 0.0;
    bool highRate_ = false;
};

/** ToTape9, mono, default knobs (see the file header for the omissions). */
class ToTape9 {
public:
    void configure(const double sampleRate) noexcept
    {
        if (sampleRate == sampleRate_) return;
        sampleRate_ = sampleRate;
        const double overallscale = sampleRate / 44100.0;
        // The original goes up to 32 points (rates above 352 kHz); 15 is plenty and keeps the state small.
        slewsing_ = std::clamp(static_cast<int>(std::floor(overallscale * 2.0)), 2, 15);
        iirEncFreq_ = 0.5 / overallscale; // Shape 0.5
        iirDecFreq_ = 0.5 / overallscale;
        headBumpDrive_ = (0.5 * 0.1) / overallscale;
        headBumpMix_ = 0.5 * 0.5;
        headBumpCubic_ = 0.0618 / std::sqrt(overallscale);
        overallscale_ = overallscale;
        const double frequency = (((0.5 * 0.5) * 175.0) + 25.0) / sampleRate; // HeadFrq 0.5 -> 68.75 Hz
        bump(hdbA_, frequency);
        bump(hdbB_, frequency * 0.9375);
    }

    void reset() noexcept
    {
        const double rate = sampleRate_;
        *this = ToTape9{};
        configure(rate);
    }

    [[nodiscard]] double process(double x) noexcept
    {
        // Dubly encode (Tilt 0.5: amount 1.0)
        iirEnc_ = (iirEnc_ * (1.0 - iirEncFreq_)) + (x * iirEncFreq_);
        double highPart = ((x - iirEnc_) * 2.848);
        highPart += avgEnc_;
        avgEnc_ = (x - iirEnc_) * 1.152;
        highPart = std::clamp(highPart, -1.0, 1.0);
        double dubly = std::abs(highPart);
        if (dubly > 0.0) {
            const double adjust = std::log(1.0 + (255.0 * dubly)) / 2.40823996531;
            if (adjust > 0.0) dubly /= adjust;
            compEnc_ = (compEnc_ * (1.0 - iirEncFreq_)) + (dubly * iirEncFreq_);
            x += ((highPart * compEnc_) * 1.0);
        }
        // tiny hysteresis
        double applyHysteresis = (1.0 - std::abs(x)) * (1.0 - std::abs(x)) * 0.012;
        hysteresis_ = std::fmax(std::fmin(hysteresis_ + (x * std::abs(x)), 0.011449), -0.011449) * 0.999;
        x += (hysteresis_ * applyHysteresis);

        // TapeHack2: slew-dependent pre-filter
        double dark = x;
        if (avgPos_ > 31) avgPos_ = 0;
        dark = cascade(avg_, dark);
        double avgSlew = std::fmin(std::abs(lastDark_ - x) * 0.12 * overallscale_, 1.0);
        avgSlew = 1.0 - (1.0 - avgSlew * 1.0 - avgSlew);
        x = (x * (1.0 - avgSlew)) + (dark * avgSlew);
        lastDark_ = dark;

        // TapeHack: degenerate Taylor series of sin()
        x = std::fmax(std::fmin(x, 2.305929007734908), -2.305929007734908);
        const double addtwo = x * x;
        double empower = x * addtwo;
        x -= (empower / 6.0);
        empower *= addtwo;
        x += (empower / 69.0);
        empower *= addtwo;
        x -= (empower / 2530.08);
        empower *= addtwo;
        x += (empower / 224985.6);
        empower *= addtwo;
        x -= (empower / 9979200.0);

        dark = x;
        if (avgPos_ > 31) avgPos_ = 0;
        dark = cascade(post_, dark);
        ++avgPos_;
        x = (x * (1.0 - avgSlew)) + (dark * avgSlew);

        // head bump
        double bumpSample = 0.0;
        headBump_ += (x * headBumpDrive_);
        headBump_ -= (headBump_ * headBump_ * headBump_ * headBumpCubic_);
        const double biq = (headBump_ * hdbA_.a0) + hdbA_.s1;
        hdbA_.s1 = -(biq * hdbA_.b1) + hdbA_.s2; // a1 = 0
        hdbA_.s2 = (headBump_ * hdbA_.a2) - (biq * hdbA_.b2);
        bumpSample = (biq * hdbB_.a0) + hdbB_.s1;
        hdbB_.s1 = -(bumpSample * hdbB_.b1) + hdbB_.s2;
        hdbB_.s2 = (biq * hdbB_.a2) - (bumpSample * hdbB_.b2);
        x += (bumpSample * headBumpMix_);

        // Dubly decode (amount -1.0)
        iirDec_ = (iirDec_ * (1.0 - iirDecFreq_)) + (x * iirDecFreq_);
        highPart = ((x - iirDec_) * 2.628);
        highPart += avgDec_;
        avgDec_ = (x - iirDec_) * 1.372;
        highPart = std::clamp(highPart, -1.0, 1.0);
        dubly = std::abs(highPart);
        if (dubly > 0.0) {
            const double adjust = std::log(1.0 + (255.0 * dubly)) / 2.40823996531;
            if (adjust > 0.0) dubly /= adjust;
            compDec_ = (compDec_ * (1.0 - iirDecFreq_)) + (dubly * iirDecFreq_);
            x += ((highPart * compDec_) * -1.0);
        }
        iirEnc_ = sanitiseState(iirEnc_); iirDec_ = sanitiseState(iirDec_);
        compEnc_ = sanitiseState(compEnc_); compDec_ = sanitiseState(compDec_);
        avgEnc_ = sanitiseState(avgEnc_); avgDec_ = sanitiseState(avgDec_);
        hysteresis_ = sanitiseState(hysteresis_); headBump_ = sanitiseState(headBump_);
        lastDark_ = sanitiseState(lastDark_);
        hdbA_.s1 = sanitiseState(hdbA_.s1); hdbA_.s2 = sanitiseState(hdbA_.s2);
        hdbB_.s1 = sanitiseState(hdbB_.s1); hdbB_.s2 = sanitiseState(hdbB_.s2);
        if (!std::isfinite(x)) { reset(); return 0.0; }
        return x;
    }

private:
    struct Averages {
        std::array<double, 8> a8{};
        std::array<double, 4> a4{};
        std::array<double, 2> a2{};
    };
    struct Bump {
        double a0 = 0.0, a2 = 0.0, b1 = 0.0, b2 = 0.0, s1 = 0.0, s2 = 0.0;
    };

    static void bump(Bump& b, const double frequency) noexcept
    {
        constexpr double reso = 0.618033988749894848204586;
        const double K = std::tan(kPi * frequency);
        const double norm = 1.0 / (1.0 + K / reso + K * K);
        b.a0 = K / reso * norm;
        b.a2 = -b.a0;
        b.b1 = 2.0 * (K * K - 1.0) * norm;
        b.b2 = (1.0 - K / reso + K * K) * norm;
    }

    // The original's chain of boxcar means (32, 16, 8, 4, 2 points, as many as the rate allows).
    double cascade(Averages& s, double d) noexcept
    {
        const int n = slewsing_;
        if (n > 7) { s.a8[static_cast<std::size_t>(avgPos_ % 8)] = d; d = mean(s.a8.data(), 8); }
        if (n > 3) { s.a4[static_cast<std::size_t>(avgPos_ % 4)] = d; d = mean(s.a4.data(), 4); }
        if (n > 1) { s.a2[static_cast<std::size_t>(avgPos_ % 2)] = d; d = mean(s.a2.data(), 2); }
        return d;
    }

    static double mean(const double* v, const int count) noexcept
    {
        double sum = 0.0;
        for (int i = 0; i < count; ++i) sum += v[i];
        return sum / count;
    }

    Averages avg_{}, post_{};
    Bump hdbA_{}, hdbB_{};
    double sampleRate_ = 0.0, overallscale_ = 1.0;
    double iirEnc_ = 0.0, iirDec_ = 0.0, compEnc_ = 1.0, compDec_ = 1.0, avgEnc_ = 0.0, avgDec_ = 0.0;
    double iirEncFreq_ = 0.5, iirDecFreq_ = 0.5;
    double hysteresis_ = 0.0, headBump_ = 0.0, lastDark_ = 0.0;
    double headBumpDrive_ = 0.0, headBumpMix_ = 0.0, headBumpCubic_ = 0.0;
    int slewsing_ = 2;
    int avgPos_ = 0;
};

/** Distortion, "Mojo" mode (flattens very softly, then folds), Input/Output 0 dB, fully wet. */
class DistortionMojo {
public:
    void configure(const double sampleRate) noexcept
    {
        stages_ = std::clamp(static_cast<int>(std::floor(sampleRate / 25000.0)), 0, 8);
    }
    void reset() noexcept { in_.fill(0.0); out_.fill(0.0); }

    [[nodiscard]] double process(double x) noexcept
    {
        for (int i = 0; i < stages_; ++i) {
            const double t = (x + in_[static_cast<std::size_t>(i)]) * 0.5;
            in_[static_cast<std::size_t>(i)] = x;
            x = t;
        }
        const double mojo = std::pow(std::abs(x), 0.25);
        if (mojo > 0.0) x = (std::sin(x * mojo * kPi * 0.5) / mojo) * 0.987654321;
        for (int i = 1; i < (stages_ / 2); ++i) {
            const double t = (x + out_[static_cast<std::size_t>(i)]) * 0.5;
            out_[static_cast<std::size_t>(i)] = x;
            x = t;
        }
        return x;
    }

private:
    std::array<double, 9> in_{}, out_{};
    int stages_ = 1;
};

} // namespace sms::dsp::airwindows
