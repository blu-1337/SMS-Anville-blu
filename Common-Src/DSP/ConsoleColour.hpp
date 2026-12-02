#pragma once

// Console voices for the PRE model: Airwindows Channel9 (MIT, see AirwindowsPre.hpp) in its
// Neve, API and SSL modes, ported faithfully. 1.3.14 removed the invented EQ colour (tight lows,
// presence, low shelf, mids, transformer term): the three consoles differ only by Channel9's own
// per-mode drive, slew and high-drive harmonic behaviour, and stay flat in the low drive range.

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
        const int mode = console == Console::neve ? 0 : console == Console::api ? 1 : 2; // Channel9 mode
        core_.configure(mode, sampleRate, drive);
    }

    void reset() noexcept { *this = ConsoleVoice{}; }

    [[nodiscard]] double process(const double x) noexcept { return core_.process(x); }

private:
    airwindows::Channel9 core_{};
};

} // namespace sms::dsp::colour
