#pragma once

// Console voices for the PRE model. The saturation core is Airwindows Channel9 (MIT, see
// AirwindowsPre.hpp); the audible differences between the three consoles are built here from
// documented circuit character, in original code:
//   N-73  Neve: Channel9 Neve mode as is (slow highpass corner, wide slew limit).
//   S-4KB SSL 4000 B/E: tight lows (highpass ahead of the saturation), symmetric odd-harmonic grit,
//         crisp upper mids (+2.5 dB peak at 3.5 kHz and +1.5 dB shelf above 8 kHz).
//   A-2520 API 2520 op-amp and output transformer: low-end bump (+3 dB below 90 Hz), forward mids
//         (+2.5 dB at 1.6 kHz), a little even-harmonic asymmetry from the transformer.

#include "AirwindowsPre.hpp"

#include <algorithm>
#include <cmath>

namespace sms::dsp::colour {

/** Direct form 1 biquad, RBJ cookbook designs. */
class Biquad {
public:
    void highpass(const double fs, const double f, const double q) noexcept
    {
        const double w = 2.0 * airwindows::kPi * f / fs, c = std::cos(w), a = std::sin(w) / (2.0 * q);
        set((1.0 + c) * 0.5, -(1.0 + c), (1.0 + c) * 0.5, 1.0 + a, -2.0 * c, 1.0 - a);
    }
    void peak(const double fs, const double f, const double q, const double gainDb) noexcept
    {
        const double A = std::pow(10.0, gainDb / 40.0), w = 2.0 * airwindows::kPi * f / fs;
        const double c = std::cos(w), a = std::sin(w) / (2.0 * q);
        set(1.0 + a * A, -2.0 * c, 1.0 - a * A, 1.0 + a / A, -2.0 * c, 1.0 - a / A);
    }
    void lowShelf(const double fs, const double f, const double gainDb) noexcept
    {
        const double A = std::pow(10.0, gainDb / 40.0), w = 2.0 * airwindows::kPi * f / fs;
        const double c = std::cos(w), s = std::sin(w), b = 2.0 * std::sqrt(A) * (s / std::sqrt(2.0) * 0.5 * 2.0);
        set(A * ((A + 1.0) - (A - 1.0) * c + b), 2.0 * A * ((A - 1.0) - (A + 1.0) * c),
            A * ((A + 1.0) - (A - 1.0) * c - b), (A + 1.0) + (A - 1.0) * c + b,
            -2.0 * ((A - 1.0) + (A + 1.0) * c), (A + 1.0) + (A - 1.0) * c - b);
    }
    void highShelf(const double fs, const double f, const double gainDb) noexcept
    {
        const double A = std::pow(10.0, gainDb / 40.0), w = 2.0 * airwindows::kPi * f / fs;
        const double c = std::cos(w), s = std::sin(w), b = 2.0 * std::sqrt(A) * (s / std::sqrt(2.0) * 0.5 * 2.0);
        set(A * ((A + 1.0) + (A - 1.0) * c + b), -2.0 * A * ((A - 1.0) + (A + 1.0) * c),
            A * ((A + 1.0) + (A - 1.0) * c - b), (A + 1.0) - (A - 1.0) * c + b,
            2.0 * ((A - 1.0) - (A + 1.0) * c), (A + 1.0) - (A - 1.0) * c - b);
    }
    void bypass() noexcept { set(1.0, 0.0, 0.0, 1.0, 0.0, 0.0); }
    void reset() noexcept { x1_ = x2_ = y1_ = y2_ = 0.0; }

    [[nodiscard]] double process(const double x) noexcept
    {
        const double y = b0_ * x + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
        x2_ = x1_;
        x1_ = x;
        y2_ = y1_;
        y1_ = std::abs(y) < 1.0e-30 ? 0.0 : y;
        return y1_;
    }

private:
    void set(const double b0, const double b1, const double b2, const double a0, const double a1,
             const double a2) noexcept
    {
        b0_ = b0 / a0; b1_ = b1 / a0; b2_ = b2 / a0; a1_ = a1 / a0; a2_ = a2 / a0;
    }
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
    double x1_ = 0.0, x2_ = 0.0, y1_ = 0.0, y2_ = 0.0;
};

enum class Console { neve, ssl, api };

class ConsoleVoice {
public:
    void configure(const Console console, const double sampleRate, const double drive) noexcept
    {
        console_ = console;
        const int mode = console == Console::neve ? 0 : console == Console::api ? 1 : 2; // Channel9 mode
        core_.configure(mode, sampleRate, drive);
        if (sampleRate == rate_ && console == designed_)
            return;
        rate_ = sampleRate;
        designed_ = console;
        pre_.bypass();
        for (auto& b : post_) b.bypass();
        dcCoefficient_ = 1.0 - std::exp(-2.0 * airwindows::kPi * 8.0 / sampleRate);
        if (console == Console::ssl) {
            pre_.highpass(sampleRate, 90.0, 0.707);
            post_[0].peak(sampleRate, 3500.0, 0.8, 2.5);
            post_[1].highShelf(sampleRate, 8000.0, 1.5);
        } else if (console == Console::api) {
            post_[0].lowShelf(sampleRate, 90.0, 3.0);
            post_[1].peak(sampleRate, 1600.0, 0.9, 2.5);
        }
    }

    void reset() noexcept { *this = ConsoleVoice{}; }

    [[nodiscard]] double process(double x) noexcept
    {
        if (console_ == Console::ssl) x = pre_.process(x);
        double y = core_.process(x);
        if (console_ == Console::api) { // transformer asymmetry: a little second harmonic, DC removed
            y += 0.2 * y * y;
            dc_ += dcCoefficient_ * (y - dc_);
            dc_ = std::abs(dc_) < 1.0e-30 ? 0.0 : dc_;
            y -= dc_;
        }
        if (console_ != Console::neve) {
            y = post_[0].process(y);
            y = post_[1].process(y);
        }
        return y;
    }

private:
    airwindows::Channel9 core_{};
    Biquad pre_{};
    std::array<Biquad, 2> post_{};
    Console console_ = Console::neve;
    Console designed_ = Console::neve;
    double rate_ = 0.0;
    double dc_ = 0.0;
    double dcCoefficient_ = 0.0;
};

} // namespace sms::dsp::colour
