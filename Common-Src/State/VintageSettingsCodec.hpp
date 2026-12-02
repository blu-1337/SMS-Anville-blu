#pragma once

#include "DSP/VintageChain.hpp"
#include "DSP/VintageSettings.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sms::state {

/** Global vintage FX: "VF1;model;voicing;bits;rate;drive;tone;mix;resonance". */
[[nodiscard]] inline std::string encodeVintageSettings(const dsp::VintageSettings& requested)
{
    const auto v = dsp::sanitize(requested);
    char encoded[256]{};
    std::snprintf(encoded, sizeof(encoded), "VF1;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g",
                  v.model, v.voicing, v.bits, v.rateHz, v.driveDb, v.toneOctaves, v.mix,
                  v.resonance);
    return encoded;
}

/** Rejects anything malformed; the destination is untouched on failure. */
[[nodiscard]] inline bool decodeVintageSettings(const char* const encoded,
                                                dsp::VintageSettings& destination) noexcept
{
    if (encoded == nullptr || std::strncmp(encoded, "VF1;", 4U) != 0)
        return false;
    const char* cursor = encoded + 4U;
    float values[8]{};
    for (std::size_t index = 0; index < 8U; ++index) {
        char* end = nullptr;
        values[index] = std::strtof(cursor, &end);
        if (end == cursor || !std::isfinite(values[index]))
            return false;
        cursor = end;
        if (index + 1U != 8U) {
            if (*cursor != ';')
                return false;
            ++cursor;
        }
    }
    if (*cursor != '\0')
        return false;
    destination = dsp::sanitize(dsp::VintageSettings{values[0], values[1], values[2], values[3],
                                                     values[4], values[5], values[6], values[7]});
    return true;
}

/** Vintage chain: "VC2;enabled;remembered;" then per module (PRE, GSP1200, GS950) voicing, bits,
 * rate, drive, tone, mix, resonance, output, input. "VC1" (1.3.12, no input) and a legacy "VF1"
 * single model (that module switched on) also decode. */
[[nodiscard]] inline std::string encodeVintageChain(const dsp::VintageChain& chain)
{
    float values[dsp::kVintageChainFloats];
    dsp::vintageChainToFloats(chain, values);
    std::string encoded = "VC2";
    char field[32];
    for (const float value : values) {
        std::snprintf(field, sizeof(field), ";%.9g", value);
        encoded += field;
    }
    return encoded;
}

/** Reads exactly `count` finite floats separated by ';' to the end of the text. */
[[nodiscard]] inline bool parseVintageFloats(const char* cursor, float* const values, const std::size_t count) noexcept
{
    for (std::size_t index = 0; index < count; ++index) {
        char* end = nullptr;
        values[index] = std::strtof(cursor, &end);
        if (end == cursor || !std::isfinite(values[index]))
            return false;
        cursor = end;
        if (index + 1U != count) {
            if (*cursor != ';')
                return false;
            ++cursor;
        }
    }
    return *cursor == '\0';
}

[[nodiscard]] inline bool decodeVintageChain(const char* const encoded, dsp::VintageChain& destination) noexcept
{
    if (encoded == nullptr)
        return false;
    if (std::strncmp(encoded, "VF1;", 4U) == 0) {
        dsp::VintageSettings legacy;
        if (!decodeVintageSettings(encoded, legacy))
            return false;
        destination = dsp::vintageChainFromLegacy(legacy);
        return true;
    }
    if (std::strncmp(encoded, "VC1;", 4U) == 0) {
        float values[dsp::kVintageChainFloats1312]{};
        if (!parseVintageFloats(encoded + 4U, values, dsp::kVintageChainFloats1312))
            return false;
        destination = dsp::vintageChainFromFloats1312(values);
        return true;
    }
    if (std::strncmp(encoded, "VC2;", 4U) != 0)
        return false;
    float values[dsp::kVintageChainFloats]{};
    if (!parseVintageFloats(encoded + 4U, values, dsp::kVintageChainFloats))
        return false;
    destination = dsp::vintageChainFromFloats(values);
    return true;
}

} // namespace sms::state
