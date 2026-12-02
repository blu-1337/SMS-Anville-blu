#pragma once

#include "DSP/SampleMixerSettings.hpp"
#include "VintageSettingsCodec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sms::state {

/** MX12 = the twelve MX7 fields, the GSP flag, the ENTROPY amount, then the 29 vintage chain floats
 * (enabled, remembered, three modules of nine; MX11 had eight per module, no INPUT). MX8-MX10 carried one VintageSettings after the
 * twelve fields (MX9 added the GSP flag, MX10 ENTROPY): they decode as that model switched on. */
[[nodiscard]] inline std::string encodeSampleMixerSettings(
    const dsp::SampleMixerSettings& requested)
{
    const auto settings = dsp::sanitize(requested);
    char encoded[640]{};
    int length = std::snprintf(encoded, sizeof(encoded),
                  "MX12;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g;%.9g",
                  settings.gainDecibels, settings.pan, settings.tuneSemitones,
                  settings.lowpass, settings.highpass, settings.filterSlope, settings.dirty,
                  settings.reverse, settings.globalMixer, settings.chokeGroup,
                  settings.outputBus, settings.holdLoop, settings.gsp, settings.entropy);
    float chain[dsp::kVintageChainFloats];
    dsp::vintageChainToFloats(settings.vintage, chain);
    for (const float value : chain)
        length += std::snprintf(encoded + length, sizeof(encoded) - static_cast<std::size_t>(length),
                                ";%.9g", value);
    return encoded;
}

[[nodiscard]] inline bool decodeSampleMixerSettings(
    const char* const encoded, dsp::SampleMixerSettings& destination) noexcept
{
    if (encoded == nullptr || std::strncmp(encoded, "MX", 2U) != 0)
        return false;
    int version = 0;
    const char* cursor = encoded + 2U;
    if (std::strncmp(cursor, "12;", 3U) == 0) {
        version = 12;
        cursor += 3U;
    } else if (std::strncmp(cursor, "11;", 3U) == 0) {
        version = 11;
        cursor += 3U;
    } else if (std::strncmp(cursor, "10;", 3U) == 0) {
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
    if (version >= 11) { // MX11: chain of 8 floats per module; MX12 adds INPUT
        const std::size_t chainFloats = version == 12 ? dsp::kVintageChainFloats : dsp::kVintageChainFloats1312;
        float head[14]{};
        float chain[dsp::kVintageChainFloats]{};
        const std::size_t total = 14U + chainFloats;
        for (std::size_t index = 0; index < total; ++index) {
            char* end = nullptr;
            const float value = std::strtof(cursor, &end);
            if (end == cursor || !std::isfinite(value))
                return false;
            if (index < 14U)
                head[index] = value;
            else
                chain[index - 14U] = value;
            cursor = end;
            if (index + 1U != total) {
                if (*cursor != ';')
                    return false;
                ++cursor;
            }
        }
        if (*cursor != '\0')
            return false;
        dsp::SampleMixerSettings decoded;
        decoded.gainDecibels = head[0];
        decoded.pan = head[1];
        decoded.tuneSemitones = head[2];
        decoded.lowpass = head[3];
        decoded.highpass = head[4];
        decoded.filterSlope = head[5];
        decoded.dirty = head[6];
        decoded.reverse = head[7];
        decoded.globalMixer = head[8];
        decoded.chokeGroup = head[9];
        decoded.outputBus = head[10];
        decoded.holdLoop = head[11];
        decoded.gsp = head[12];
        decoded.entropy = head[13];
        if (version == 12) {
            decoded.vintage = dsp::vintageChainFromFloats(chain);
        } else {
            float old[dsp::kVintageChainFloats1312];
            std::copy(chain, chain + dsp::kVintageChainFloats1312, old);
            decoded.vintage = dsp::vintageChainFromFloats1312(old);
        }
        destination = dsp::sanitize(decoded);
        return true;
    }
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
    decoded.vintage = dsp::vintageChainFromLegacy(dsp::VintageSettings{
        values[12], values[13], values[14], values[15], values[16], values[17], values[18], values[19]});
    decoded.gsp = values[20];
    decoded.entropy = values[21];
    destination = dsp::sanitize(decoded);
    return true;
}

} // namespace sms::state
