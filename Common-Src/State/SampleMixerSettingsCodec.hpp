#pragma once

#include "DSP/SampleMixerSettings.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sms::state {

/** MX10 = the twelve MX7 fields, the eight VintageSettings fields in declaration order (MX8),
 * the GSP flag (MX9), then the ENTROPY amount. */
[[nodiscard]] inline std::string encodeSampleMixerSettings(
    const dsp::SampleMixerSettings& requested)
{
    const auto settings = dsp::sanitize(requested);
    const auto& v = settings.vintage;
    char encoded[512]{};
    std::snprintf(encoded, sizeof(encoded),
                  "MX10;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;"
                  "%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g",
                  settings.gainDecibels, settings.pan, settings.tuneSemitones,
                  settings.lowpass, settings.highpass, settings.filterSlope, settings.dirty,
                  settings.reverse, settings.globalMixer, settings.chokeGroup,
                  settings.outputBus, settings.holdLoop,
                  v.model, v.voicing, v.bits, v.rateHz, v.driveDb, v.toneOctaves, v.mix,
                  v.resonance, settings.gsp, settings.entropy);
    return encoded;
}

[[nodiscard]] inline bool decodeSampleMixerSettings(
    const char* const encoded, dsp::SampleMixerSettings& destination) noexcept
{
    if (encoded == nullptr || std::strncmp(encoded, "MX", 2U) != 0)
        return false;
    int version = 0;
    const char* cursor = encoded + 2U;
    if (std::strncmp(cursor, "10;", 3U) == 0) {
        version = 10;
        cursor += 3U;
    } else if (cursor[0] >= '1' && cursor[0] <= '9' && cursor[1] == ';') {
        version = cursor[0] - '0';
        cursor += 2U;
    } else {
        return false;
    }
    // Slot 11 = hold loop: states older than MX7 had no such field and always looped, so they decode as On.
    // Slots 12-19 = vintage FX: states older than MX8 decode Off (the defaults).
    // Slot 20 = GSP: states older than MX9 decode Off. Slot 21 = ENTROPY: older than MX10 decode 0.
    const dsp::VintageSettings off{};
    float values[22]{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f,
                     off.model, off.voicing, off.bits, off.rateHz, off.driveDb,
                     off.toneOctaves, off.mix, off.resonance, 0.0f, 0.0f};
    constexpr std::size_t kCounts[11]{0U, 3U, 7U, 8U, 9U, 10U, 11U, 12U, 20U, 21U, 22U};
    const std::size_t count = kCounts[version];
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
    if (*cursor != '\0')
        return false;
    dsp::SampleMixerSettings decoded;
    decoded.gainDecibels = values[0];
    decoded.pan = values[1];
    decoded.tuneSemitones = values[2];
    decoded.lowpass = values[3];
    decoded.highpass = values[4];
    decoded.filterSlope = values[5];
    decoded.dirty = values[6];
    decoded.reverse = values[7];
    decoded.globalMixer = values[8];
    decoded.chokeGroup = values[9];
    decoded.outputBus = values[10];
    decoded.holdLoop = values[11];
    decoded.vintage = {values[12], values[13], values[14], values[15], values[16], values[17],
                       values[18], values[19]};
    decoded.gsp = values[20];
    decoded.entropy = values[21];
    destination = dsp::sanitize(decoded);
    return true;
}

} // namespace sms::state
