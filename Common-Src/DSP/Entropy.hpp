#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace sms::dsp {

/** ENTROPY: subtle per-hit humanising (Docs/AI/ENTROPY.md). All ranges scale linearly
 * with the amount; at 0 nothing is drawn and the voice is bit-identical. */
inline constexpr float kEntropyGainDb = 0.5f;       // +-dB
inline constexpr float kEntropyCents = 3.0f;        // +-cents (only on already-resampled reads)
inline constexpr float kEntropyDelayMs = 3.0f;      // 0..ms trigger delay
inline constexpr float kEntropyOffsetMs = 1.5f;     // 0..ms start offset
inline constexpr float kEntropyTone = 0.0043f;      // +-filter amount (about +-3 % cutoff)
inline constexpr float kEntropyPan = 0.03f;         // +-pan
inline constexpr float kEntropyWowCents = 0.3f;     // wow depth (only on resampled reads)
inline constexpr float kEntropyNoise = 1.0e-4f;     // -80 dBFS peak noise floor
inline constexpr std::uint32_t kEntropyControlFrames = 32U;
// A new instance starts here (pads start at 0); projects without ENTROPY load 0.
inline constexpr float kEntropyDefaultGlobal = 0.25f;

[[nodiscard]] inline float entropyAmount(const float pad, const float global) noexcept
{
    const float sum = (std::isfinite(pad) ? pad : 0.0f) + (std::isfinite(global) ? global : 0.0f);
    return std::clamp(sum, 0.0f, 1.0f);
}

[[nodiscard]] constexpr std::uint64_t splitMix64(std::uint64_t& state) noexcept
{
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

/** Uniform in [0, 1). */
[[nodiscard]] inline float unitRandom(std::uint64_t& state) noexcept
{
    return static_cast<float>(splitMix64(state) >> 40U) * (1.0f / 16777216.0f);
}

/** Values drawn once per hit (already scaled by the amount). */
struct EntropyHit {
    float gainDb = 0.0f;
    float cents = 0.0f;
    float delayMs = 0.0f;
    float offsetMs = 0.0f;
    float tone = 0.0f;
    float pan = 0.0f;
    float wowHz = 0.0f;
    float wowPhase = 0.0f;  // 0..1
    std::uint32_t noiseSeed = 1U;
};

[[nodiscard]] inline EntropyHit drawEntropyHit(std::uint64_t seed, const float amount) noexcept
{
    EntropyHit hit;
    const float a = std::clamp(amount, 0.0f, 1.0f);
    const auto bipolar = [&]() noexcept { return unitRandom(seed) * 2.0f - 1.0f; };
    hit.gainDb = bipolar() * kEntropyGainDb * a;
    hit.cents = bipolar() * kEntropyCents * a;
    hit.delayMs = unitRandom(seed) * kEntropyDelayMs * a;
    hit.offsetMs = unitRandom(seed) * kEntropyOffsetMs * a;
    hit.tone = bipolar() * kEntropyTone * a;
    hit.pan = bipolar() * kEntropyPan * a;
    hit.wowHz = 0.3f + 0.5f * unitRandom(seed);
    hit.wowPhase = unitRandom(seed);
    hit.noiseSeed = static_cast<std::uint32_t>(splitMix64(seed)) | 1U;
    return hit;
}

/** xorshift32 noise in [-1, 1). */
[[nodiscard]] inline float entropyNoise(std::uint32_t& state) noexcept
{
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return static_cast<float>(static_cast<std::int32_t>(state)) * (1.0f / 2147483648.0f);
}

/** Cheap sine-like shape for a 0..1 phase (parabolic, no trig): -1..1. */
[[nodiscard]] inline float entropyLfoShape(const float phase) noexcept
{
    const float x = phase * 2.0f - 1.0f;          // -1..1
    return 4.0f * x * (1.0f - std::abs(x));       // one period of a parabolic sine
}

/** Global state value: a decimal 0..1; empty, garbage or non-finite text decodes 0. */
[[nodiscard]] inline float parseEntropyAmount(const char* const text) noexcept
{
    if (text == nullptr || *text == '\0')
        return 0.0f;
    char* end = nullptr;
    const float value = std::strtof(text, &end);
    if (end == text || *end != '\0' || !std::isfinite(value))
        return 0.0f;
    return std::clamp(value, 0.0f, 1.0f);
}

inline void formatEntropyAmount(char* const out, const std::size_t size, const float amount) noexcept
{
    std::snprintf(out, size, "%.9g", static_cast<double>(entropyAmount(amount, 0.0f)));
}

} // namespace sms::dsp
