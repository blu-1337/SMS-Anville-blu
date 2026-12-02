#include "StateCodec.hpp"
#include "Audio/WaveformSummary.hpp"
#include "WaveformDetailProtocol.hpp"
#include "ChopEditorProtocol.hpp"
#include "EditorSnapshotProtocol.hpp"
#include "PadStructureProtocol.hpp"
#include "PadColorState.hpp"
#include "CaptureActionProtocol.hpp"
#include "PlaybackRequest.hpp"
#include "PadDirectionRequest.hpp"
#include "PadAnalysisProtocol.hpp"
#include "PadQuickEditCodec.hpp"
#include "State/VintageSettingsCodec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

constexpr char kBase64Alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::vector<std::uint8_t> decodeFixture(const std::string& encoded)
{
    std::vector<std::uint8_t> bytes;
    for (std::size_t offset = 0; offset < encoded.size(); offset += 4U) {
        const auto value = [&](const std::size_t index) -> std::uint32_t {
            if (encoded[offset + index] == '=') return 0U;
            for (std::uint32_t candidate = 0; candidate < 64U; ++candidate)
                if (kBase64Alphabet[candidate] == encoded[offset + index])
                    return candidate;
            std::abort();
        };
        const std::uint32_t group = (value(0U) << 18U) | (value(1U) << 12U) |
                                    (value(2U) << 6U) | value(3U);
        bytes.push_back(static_cast<std::uint8_t>(group >> 16U));
        if (encoded[offset + 2U] != '=')
            bytes.push_back(static_cast<std::uint8_t>(group >> 8U));
        if (encoded[offset + 3U] != '=')
            bytes.push_back(static_cast<std::uint8_t>(group));
    }
    return bytes;
}

std::string encodeFixture(const std::vector<std::uint8_t>& bytes)
{
    std::string encoded;
    for (std::size_t offset = 0; offset < bytes.size(); offset += 3U) {
        const std::uint32_t a = bytes[offset];
        const std::uint32_t b = offset + 1U < bytes.size() ? bytes[offset + 1U] : 0U;
        const std::uint32_t c = offset + 2U < bytes.size() ? bytes[offset + 2U] : 0U;
        const std::uint32_t group = (a << 16U) | (b << 8U) | c;
        encoded.push_back(kBase64Alphabet[(group >> 18U) & 63U]);
        encoded.push_back(kBase64Alphabet[(group >> 12U) & 63U]);
        encoded.push_back(offset + 1U < bytes.size()
            ? kBase64Alphabet[(group >> 6U) & 63U] : '=');
        encoded.push_back(offset + 2U < bytes.size()
            ? kBase64Alphabet[group & 63U] : '=');
    }
    return encoded;
}

void setU32(std::vector<std::uint8_t>& bytes, const std::size_t offset,
            const std::uint32_t value)
{
    for (std::size_t byte = 0; byte < 4U; ++byte)
        bytes[offset + byte] = static_cast<std::uint8_t>(value >> (byte * 8U));
}

void setU16(std::vector<std::uint8_t>& bytes, const std::size_t offset,
            const std::uint16_t value)
{
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
}

std::uint32_t crc32(const std::vector<std::uint8_t>& bytes,
                    const std::size_t offset)
{
    std::uint32_t crc = 0xffffffffU;
    for (std::size_t index = offset; index < bytes.size(); ++index) {
        crc ^= bytes[index];
        for (unsigned bit = 0; bit < 8U; ++bit)
            crc = (crc >> 1U) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

bool sameFloatBits(const float left, const float right)
{
    return std::memcmp(&left, &right, sizeof(float)) == 0;
}

void check(const bool condition, const char* const message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void roundTrip()
{
    midichopper::PadData original;
    original.sampleRate = 44100.0;
    original.frames = 6;
    const std::uint32_t sampleBits[]{
        0x00000000U, 0x80000000U, 0x3fc00000U, 0xc0100000U,
        0x00000001U, 0x80000001U, 0x7f7fffffU, 0xff7fffffU,
        0x00800000U, 0x322bcc77U, 0x3dcccccdU, 0xbdcccccdU};
    original.stereo.resize(12U);
    for (std::size_t index = 0; index < original.stereo.size(); ++index)
        std::memcpy(&original.stereo[index], &sampleBits[index], sizeof(float));

    const std::string encoded = midichopper::plugin::encodePadState(original, 44100U);
    check(!encoded.empty(), "encoded state is not empty");

    midichopper::plugin::DecodedPadState decoded;
    check(midichopper::plugin::decodePadState(encoded.c_str(), decoded), "valid state decodes");
    check(decoded.sourceSampleRate == 44100U, "sample rate round-trips");
    check(decoded.pad.frames == original.frames, "frame count round-trips");
    check(decoded.pad.stereo.size() == original.stereo.size(), "channel data size round-trips");
    for (std::size_t index = 0; index < original.stereo.size(); ++index)
        check(sameFloatBits(decoded.pad.stereo[index], original.stereo[index]),
              "float32 round-trip preserves every PCM bit");
}

void floatV2WireFixture()
{
    // Independently constructed with Python struct.pack('<f') and
    // zlib.crc32(payload); includes signed zero, subnormal, and >full-scale PCM.
    constexpr char fixture[] =
        "U1NQMQIAAgCAuwAABAAAACAAAAC71ma7AAAAAAAAAIAAAMA/AAAQwAEAAAAAAACAzczMPc3MzL0=";
    const auto raw = decodeFixture(fixture);
    check(raw.size() == 56U && encodeFixture(raw) == fixture,
          "fixed float-v2 fixture has expected Base64 framing");

    const std::uint32_t expectedBits[]{
        0x00000000U, 0x80000000U, 0x3fc00000U, 0xc0100000U,
        0x00000001U, 0x80000000U, 0x3dcccccdU, 0xbdcccccdU};
    midichopper::PadData original;
    original.sampleRate = 48000.0;
    original.frames = 4U;
    original.stereo.resize(8U);
    for (std::size_t index = 0; index < original.stereo.size(); ++index)
        std::memcpy(&original.stereo[index], &expectedBits[index], sizeof(float));
    check(midichopper::plugin::encodePadState(original, 48000U) == fixture,
          "encoder matches independently calculated float-v2 wire fixture");
    midichopper::plugin::DecodedPadState decoded;
    check(midichopper::plugin::decodePadState(fixture, decoded) &&
          decoded.sourceSampleRate == 48000U && decoded.pad.frames == 4U,
          "fixed float-v2 wire fixture decodes");
    for (std::size_t index = 0; index < decoded.pad.stereo.size(); ++index)
        check(sameFloatBits(decoded.pad.stereo[index], original.stereo[index]),
              "fixed float-v2 fixture restores exact PCM bits");
}

void legacyStateFixtures()
{
    // Fixed output from the tagged v0.0.5 SSP1/SP1 encoder
    // (SMS-Midichopper-v0.0.5, StateCodec.cpp); do not replace these with
    // strings produced by the current encoder. Input samples were
    // {0.5, -0.25, 1, -1} at 48 kHz, quantized to signed PCM16.
    constexpr char legacyPad[] = "U1NQMQEAAgCAuwAAAgAAAAgAAAAy9vZ8AEAA4P9/AYA=";
    midichopper::plugin::DecodedPadState decodedPad;
    check(midichopper::plugin::decodePadState(legacyPad, decodedPad),
          "released SSP1 audio fixture decodes");
    check(decodedPad.sourceSampleRate == 48000U && decodedPad.pad.frames == 2U,
          "released SSP1 fixture retains sample rate and frame count");
    constexpr float expectedSamples[]{
        16384.0f / 32767.0f, -8192.0f / 32767.0f, 1.0f, -1.0f};
    check(decodedPad.pad.stereo.size() == 4U,
          "released SSP1 fixture restores two stereo frames");
    for (std::size_t index = 0; index < decodedPad.pad.stereo.size(); ++index)
        check(std::abs(decodedPad.pad.stereo[index] - expectedSamples[index]) < 1.0e-6f,
              "released SSP1 PCM16 samples decode exactly within quantization");
    const auto upgraded = midichopper::plugin::encodePadState(
        decodedPad.pad, decodedPad.sourceSampleRate);
    midichopper::plugin::DecodedPadState upgradedAgain;
    check(!upgraded.empty() && midichopper::plugin::decodePadState(
              upgraded.c_str(), upgradedAgain) &&
          upgradedAgain.pad.stereo.size() == decodedPad.pad.stereo.size(),
          "released PCM16 state can be saved in the current format and restored");
    for (std::size_t index = 0; index < decodedPad.pad.stereo.size(); ++index)
        check(sameFloatBits(upgradedAgain.pad.stereo[index], decodedPad.pad.stereo[index]),
              "legacy decode and new save preserve decoded PCM bits");
    auto corruptLegacy = decodeFixture(legacyPad);
    corruptLegacy[24U] ^= 1U;
    midichopper::plugin::DecodedPadState untouched;
    untouched.pad.stereo = {0.125f};
    check(!midichopper::plugin::decodePadState(encodeFixture(corruptLegacy).c_str(), untouched) &&
          untouched.pad.stereo.size() == 1U && untouched.pad.stereo[0] == 0.125f,
          "corrupt released PCM16 state is rejected without changing destination");

    // Fixed SP1 output from the same tagged codec, including its original
    // decimal formatting; this verifies the historical wire representation.
    constexpr char legacyPlayback[] =
        "SP1;0.125;0.875;0.0120000001;0.25;0.625;1.5";
    sms::dsp::SamplePlaybackSettings playback;
    check(midichopper::plugin::decodePlaybackSettings(legacyPlayback, playback),
          "released SP1 playback fixture decodes");
    check(std::abs(playback.start - 0.125f) < 1.0e-6f &&
          std::abs(playback.end - 0.875f) < 1.0e-6f &&
          std::abs(playback.attackSeconds - 0.012f) < 1.0e-6f &&
          std::abs(playback.decaySeconds - 0.25f) < 1.0e-6f &&
          std::abs(playback.sustainLevel - 0.625f) < 1.0e-6f &&
          std::abs(playback.releaseSeconds - 1.5f) < 1.0e-6f,
          "released SP1 fixture restores each playback and envelope value");

    // MX1 is the three-field format introduced by cc572192; the
    // fixture is literal so a future encoder change cannot make this check vacuous.
    constexpr char legacyMixer[] = "MX1;-7.25;0.375;-11.5";
    sms::dsp::SampleMixerSettings mixer;
    check(midichopper::plugin::decodeMixerSettings(legacyMixer, mixer),
          "legacy MX1 mixer fixture decodes");
    check(std::abs(mixer.gainDecibels + 7.25f) < 1.0e-6f &&
          std::abs(mixer.pan - 0.375f) < 1.0e-6f &&
          std::abs(mixer.tuneSemitones + 11.5f) < 1.0e-6f &&
          mixer.lowpass == 0.0f && mixer.highpass == 0.0f &&
          mixer.filterSlope == 1.0f && mixer.dirty == 0.0f && mixer.reverse == 0.0f &&
          mixer.globalMixer == 1.0f,
          "legacy MX1 values restore and newer effects default to bypass");
}

void longPadStateRoundTrip()
{
    midichopper::PadData original;
    original.sampleRate = 1000.0;
    original.frames = 31000U;
    original.stereo.assign(static_cast<std::size_t>(original.frames) * 2U, 0.25f);
    const auto encoded = midichopper::plugin::encodePadState(original, 1000U);
    check(!encoded.empty(), "state saves a pad longer than 30 seconds");
    midichopper::plugin::DecodedPadState decoded;
    check(midichopper::plugin::decodePadState(encoded.c_str(), decoded) &&
          decoded.pad.frames == original.frames,
          "long pad restores with its full frame count");
}

void rejectsDamage()
{
    midichopper::PadData original;
    original.sampleRate = 48000.0;
    original.frames = 1;
    original.stereo = {0.1f, -0.1f};
    std::string encoded = midichopper::plugin::encodePadState(original, 48000U);
    check(encoded.size() > 8U, "test state has payload");

    midichopper::plugin::DecodedPadState decoded;
    decoded.pad.sampleRate = 12345.0;
    decoded.pad.frames = 1U;
    decoded.pad.peak = 0.75f;
    decoded.pad.rms = 0.5f;
    decoded.pad.stereo = {0.25f, -0.5f};
    decoded.pad.generation = 91U;
    decoded.sourceSampleRate = 12345U;
    const auto rejectedWithoutChange = [&](const char* const input, const char* const message) {
        check(!midichopper::plugin::decodePadState(input, decoded), message);
        check(decoded.sourceSampleRate == 12345U && decoded.pad.sampleRate == 12345.0 &&
              decoded.pad.frames == 1U && decoded.pad.peak == 0.75f &&
              decoded.pad.rms == 0.5f && decoded.pad.stereo.size() == 2U &&
              decoded.pad.stereo[0] == 0.25f && decoded.pad.stereo[1] == -0.5f &&
              decoded.pad.generation == 91U,
              "failed state decode preserves the complete destination sentinel");
    };
    const auto raw = decodeFixture(encoded);
    check(raw.size() == 32U && encodeFixture(raw) == encoded,
          "small valid state fixture has independently checked Base64 framing");
    check(midichopper::plugin::decodePadState(encoded.c_str(), decoded),
          "valid control state decodes before malformed cases");
    decoded.pad.sampleRate = 12345.0;
    decoded.pad.frames = 1U;
    decoded.pad.peak = 0.75f;
    decoded.pad.rms = 0.5f;
    decoded.pad.stereo = {0.25f, -0.5f};
    decoded.pad.generation = 91U;
    decoded.sourceSampleRate = 12345U;

    for (std::size_t length = 0U; length < raw.size(); ++length) {
        const std::vector<std::uint8_t> truncated(raw.begin(), raw.begin() + length);
        const auto text = encodeFixture(truncated);
        rejectedWithoutChange(text.c_str(), "every byte truncation of state is rejected");
    }
    for (std::size_t length = 0U; length < encoded.size(); ++length) {
        const auto truncated = encoded.substr(0U, length);
        rejectedWithoutChange(truncated.c_str(), "every encoded-string truncation of state is rejected");
    }

    const auto rejectedMutation = [&](const std::size_t offset, const std::uint8_t value,
                                      const char* const message) {
        auto damaged = raw;
        damaged[offset] = value;
        const auto text = encodeFixture(damaged);
        rejectedWithoutChange(text.c_str(), message);
    };
    rejectedMutation(0U, static_cast<std::uint8_t>('X'), "bad state magic is rejected");
    auto badVersion = raw;
    setU16(badVersion, 4U, 3U);
    auto text = encodeFixture(badVersion);
    rejectedWithoutChange(text.c_str(), "unsupported state version is rejected");
    auto downgradedVersion = raw;
    setU16(downgradedVersion, 4U, 1U);
    text = encodeFixture(downgradedVersion);
    rejectedWithoutChange(text.c_str(), "float payload cannot be relabeled as legacy PCM16");
    rejectedMutation(6U, 1U, "non-stereo state channel count is rejected");

    auto damagedRate = raw;
    setU32(damagedRate, 8U, 0U);
    text = encodeFixture(damagedRate);
    rejectedWithoutChange(text.c_str(), "zero state sample rate is rejected");
    auto damagedFrames = raw;
    setU32(damagedFrames, 12U, UINT32_MAX);
    text = encodeFixture(damagedFrames);
    rejectedWithoutChange(text.c_str(), "state frame count above the limit is rejected");
    auto damagedLength = raw;
    setU32(damagedLength, 16U, 7U);
    text = encodeFixture(damagedLength);
    rejectedWithoutChange(text.c_str(), "state payload length mismatch is rejected");
    auto trailingBytes = raw;
    trailingBytes.push_back(0U);
    text = encodeFixture(trailingBytes);
    rejectedWithoutChange(text.c_str(), "state trailing bytes beyond declared payload are rejected");
    for (std::size_t payloadByte = 24U; payloadByte < raw.size(); ++payloadByte) {
        auto damagedPayload = raw;
        damagedPayload[payloadByte] ^= 1U;
        text = encodeFixture(damagedPayload);
        rejectedWithoutChange(text.c_str(), "every changed state payload byte is rejected by CRC");
    }
    rejectedMutation(20U, static_cast<std::uint8_t>(raw[20U] ^ 1U),
                     "state checksum mismatch is rejected");

    std::string badPadding = encoded;
    check(!badPadding.empty() && badPadding.back() == '=',
          "state control fixture has one Base64 padding byte");
    badPadding.pop_back();
    rejectedWithoutChange(badPadding.c_str(), "missing Base64 padding is rejected");
    rejectedWithoutChange("AAAA====", "excess Base64 padding is rejected");
    rejectedWithoutChange("AA=A", "misplaced Base64 padding is rejected");
    rejectedWithoutChange("not base64", "invalid Base64 alphabet is rejected");
    rejectedWithoutChange(nullptr, "null state is rejected");

    auto invalidToEncode = original;
    invalidToEncode.frames = UINT32_MAX;
    check(midichopper::plugin::encodePadState(invalidToEncode, 48000U).empty(),
          "oversized frame count cannot be encoded");
    invalidToEncode = original;
    invalidToEncode.stereo.pop_back();
    check(midichopper::plugin::encodePadState(invalidToEncode, 48000U).empty(),
          "stereo sample count mismatch cannot be encoded");
    check(midichopper::plugin::encodePadState(original, 0U).empty(),
          "zero source sample rate cannot be encoded");
    for (const float invalid : {std::numeric_limits<float>::quiet_NaN(),
                                std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity()}) {
        invalidToEncode = original;
        invalidToEncode.stereo[0] = invalid;
        check(midichopper::plugin::encodePadState(invalidToEncode, 48000U).empty(),
              "non-finite audio cannot be encoded");
    }

    for (const std::uint32_t invalidBits : {0x7fc00000U, 0x7f800000U, 0xff800000U}) {
        auto invalidPayload = raw;
        setU32(invalidPayload, 24U, invalidBits);
        setU32(invalidPayload, 20U, crc32(invalidPayload, 24U));
        const auto invalidState = encodeFixture(invalidPayload);
        rejectedWithoutChange(invalidState.c_str(),
                              "valid-CRC float-v2 state rejects NaN and infinities");
    }
}

void playbackAndMixerRejectMalformedFields()
{
    const char* const invalidPlayback[] = {
        "SP1;nan;0;0;0;1;0", "SP1;0;inf;0;0;1;0",
        "SP1;1e999;0;0;0;1;0", "SP1;0;0;0;0;1",
        "SP1;0;0;0;0;1;0;0", "SP1;0;0;0;0;1;0junk",
    };
    sms::dsp::SamplePlaybackSettings playback;
    const auto setPlaybackSentinel = [&] {
        playback = {0.2f, 0.8f, 0.3f, 0.4f, 0.6f, 0.5f};
    };
    const auto playbackSentinelPreserved = [&] {
        check(playback.start == 0.2f && playback.end == 0.8f &&
              playback.attackSeconds == 0.3f && playback.decaySeconds == 0.4f &&
              playback.sustainLevel == 0.6f && playback.releaseSeconds == 0.5f,
              "failed SP1 decode preserves destination settings");
    };
    for (const char* const invalid : invalidPlayback) {
        setPlaybackSentinel();
        check(!midichopper::plugin::decodePlaybackSettings(invalid, playback),
              "SP1 rejects non-finite, overflow, missing, extra and trailing fields");
        playbackSentinelPreserved();
    }
    check(midichopper::plugin::decodePlaybackSettings(
              "SP1;-1;2;31;-1;2;99", playback) && playback.start == 0.0f &&
          playback.end == 1.0f && playback.attackSeconds == 30.0f &&
          playback.decaySeconds == 0.0f && playback.sustainLevel == 1.0f &&
          playback.releaseSeconds == 30.0f,
          "finite out-of-range SP1 values clamp to playback limits");

    const char* const invalidMx1[] = {
        "MX1;nan;0;0", "MX1;0;inf;0", "MX1;1e999;0;0",
        "MX1;0;0", "MX1;0;0;0;1", "MX1;0;0;0junk",
    };
    const char* const invalidMx2[] = {
        "MX2;nan;0;0;0;0;0;0", "MX2;0;inf;0;0;0;0;0",
        "MX2;1e999;0;0;0;0;0;0", "MX2;0;0;0;0;0;0",
        "MX2;0;0;0;0;0;0;0;1", "MX2;0;0;0;0;0;0;0junk",
    };
    const char* const invalidMx3[] = {
        "MX3;nan;0;0;0;0;0;0;0", "MX3;0;inf;0;0;0;0;0;0",
        "MX3;0;0;0;0;0;0;0", "MX3;0;0;0;0;0;0;0;0;1",
        "MX3;0;0;0;0;0;0;0;0junk", "MX3;0;0;0;0;0;0;0;nan",
        "MX3;0;0;0;0;0;0;0;1e999",
    };
    const char* const invalidMx4[] = {
        "MX4;nan;0;0;0;0;0;0;0;1", "MX4;0;0;0;0;0;0;0;0;inf",
        "MX4;0;0;0;0;0;0;0;0;1e999", "MX4;0;0;0;0;0;0;0;0",
        "MX4;0;0;0;0;0;0;0;0;1;0", "MX4;0;0;0;0;0;0;0;0;1junk",
        "MX4;0;0;0;0;0;0;0;0;nan",
    };
    sms::dsp::SampleMixerSettings mixer;
    const auto setMixerSentinel = [&] {
        mixer = {-7.0f, 0.25f, 6.0f, 0.2f, 0.3f, 2.0f, 1.0f, 1.0f, 0.0f};
    };
    const auto mixerSentinelPreserved = [&] {
        check(mixer.gainDecibels == -7.0f && mixer.pan == 0.25f &&
              mixer.tuneSemitones == 6.0f && mixer.lowpass == 0.2f &&
              mixer.highpass == 0.3f && mixer.filterSlope == 2.0f &&
              mixer.dirty == 1.0f && mixer.reverse == 1.0f && mixer.globalMixer == 0.0f,
              "failed MX decode preserves destination settings");
    };
    for (const char* const invalid : invalidMx1) {
        setMixerSentinel();
        check(!midichopper::plugin::decodeMixerSettings(invalid, mixer),
              "MX1 rejects non-finite, overflow, missing, extra and trailing fields");
        mixerSentinelPreserved();
    }
    for (const char* const invalid : invalidMx2) {
        setMixerSentinel();
        check(!midichopper::plugin::decodeMixerSettings(invalid, mixer),
              "MX2 rejects non-finite, overflow, missing, extra and trailing fields");
        mixerSentinelPreserved();
    }
    for (const char* const invalid : invalidMx3) {
        setMixerSentinel();
        check(!midichopper::plugin::decodeMixerSettings(invalid, mixer),
              "MX3 rejects non-finite, overflow, missing, extra and trailing fields");
        mixerSentinelPreserved();
    }
    for (const char* const invalid : invalidMx4) {
        setMixerSentinel();
        check(!midichopper::plugin::decodeMixerSettings(invalid, mixer),
              "MX4 rejects non-finite, overflow, missing, extra and trailing fields");
        mixerSentinelPreserved();
    }
    check(midichopper::plugin::decodeMixerSettings(
              "MX4;0;0;0;0;0;0;0;0;0.49", mixer) && mixer.globalMixer == 0.0f,
          "MX4 normalizes global mixer values below the boolean threshold to bypass");
    check(midichopper::plugin::decodeMixerSettings(
              "MX4;0;0;0;0;0;0;0;0;0.5", mixer) && mixer.globalMixer == 1.0f,
          "MX4 normalizes global mixer values at the boolean threshold to enabled");
    check(midichopper::plugin::decodeMixerSettings(
              "MX4;0;0;0;0;0;0;0;0;-2", mixer) && mixer.globalMixer == 0.0f &&
          midichopper::plugin::decodeMixerSettings(
              "MX4;0;0;0;0;0;0;0;0;2", mixer) && mixer.globalMixer == 1.0f,
          "MX4 normalizes finite out-of-range global mixer values");
    check(midichopper::plugin::decodeMixerSettings(
              "MX3;0;0;0;0;0;0;0;0.49", mixer) && mixer.reverse == 0.0f,
          "MX3 normalizes reverse values below the boolean threshold to forward");
    check(midichopper::plugin::decodeMixerSettings(
              "MX3;0;0;0;0;0;0;0;0.5", mixer) && mixer.reverse == 1.0f,
          "MX3 normalizes reverse values at the boolean threshold to reverse");
    check(midichopper::plugin::decodeMixerSettings(
              "MX2;-90;2;48;2;-1;8;1.5", mixer) &&
          mixer.gainDecibels == sms::dsp::kMinimumSampleGainDecibels &&
          mixer.pan == sms::dsp::kMaximumSamplePan &&
          mixer.tuneSemitones == sms::dsp::kMaximumTuneSemitones &&
          mixer.lowpass == 1.0f && mixer.highpass == 0.0f &&
          mixer.filterSlope == 2.0f && mixer.dirty == 1.0f && mixer.reverse == 0.0f,
          "finite out-of-range MX2 values clamp to mixer limits");
    mixer.reverse = 1.0f;
    check(midichopper::plugin::decodeMixerSettings("MX2;0;0;0;0;0;1;0", mixer) &&
          mixer.reverse == 0.0f,
          "older MX2 states always restore forward playback");
    mixer.reverse = 1.0f;
    check(midichopper::plugin::decodeMixerSettings("MX1;0;0;0", mixer) &&
          mixer.reverse == 0.0f,
          "older MX1 states always restore forward playback");
}

void editorStateRoundTrip()
{
    sms::dsp::SamplePlaybackSettings original;
    original.start = 0.125f;
    original.end = 0.875f;
    original.attackSeconds = 0.012f;
    original.decaySeconds = 0.25f;
    original.sustainLevel = 0.625f;
    original.releaseSeconds = 1.5f;
    const std::string encoded = midichopper::plugin::encodePlaybackSettings(original);
    sms::dsp::SamplePlaybackSettings decoded;
    check(midichopper::plugin::decodePlaybackSettings(encoded.c_str(), decoded),
          "sample editor settings decode");
    check(std::abs(decoded.start - original.start) < 1.0e-6f, "cut start round-trips");
    check(std::abs(decoded.end - original.end) < 1.0e-6f, "cut end round-trips");
    check(std::abs(decoded.releaseSeconds - original.releaseSeconds) < 1.0e-6f,
          "ADSR release round-trips");
    check(!midichopper::plugin::decodePlaybackSettings("SP1;broken", decoded),
          "malformed editor state is rejected");

    const float stereo[] = {-1.0f, 0.5f, -0.25f, 1.0f};
    const auto summary = sms::audio::summarizeStereo(
        midichopper::kPadCount - 1U, stereo, 2U);
    const std::string waveform = sms::audio::encodeWaveformSummary(summary);
    sms::audio::WaveformSummary restored;
    check(sms::audio::decodeWaveformSummary(waveform, restored),
          "waveform summary transport decodes");
    check(restored.pad == midichopper::kPadCount - 1U && restored.frames == 2U,
          "waveform summary identity round-trips for every bank");
    check(std::abs(restored.sampleRate - 48000.0) < 0.5,
          "waveform summary sample rate round-trips");
    check(restored.minimum[0] < -0.99f && restored.maximum[0] > 0.49f,
          "waveform summary retains min/max peaks");
    std::string malformedWaveform = waveform;
    malformedWaveform.insert(malformedWaveform.find(';', 4U), "junk");
    check(!sms::audio::decodeWaveformSummary(malformedWaveform, restored),
          "waveform summary rejects partially parsed pad field");
}

void mixerStateRoundTrip()
{
    sms::dsp::SampleMixerSettings original;
    original.gainDecibels = -7.25f;
    original.pan = 0.375f;
    original.tuneSemitones = -11.5f;
    original.lowpass = 0.6f;
    original.highpass = 0.2f;
    original.filterSlope = 2.0f;
    original.dirty = 1.0f;
    original.reverse = 1.0f;
    original.chokeGroup = 5.0f;
    original.outputBus = 3.0f;
    const std::string encoded = midichopper::plugin::encodeMixerSettings(original);
    check(encoded.rfind("MX11;", 0U) == 0U, "mixer settings use the MX11 state version");
    sms::dsp::SampleMixerSettings decoded;
    check(midichopper::plugin::decodeMixerSettings(encoded.c_str(), decoded),
          "sample mixer settings decode");
    check(decoded.chokeGroup == 5.0f && decoded.outputBus == 3.0f,
          "choke group and output bus round-trip");
    sms::dsp::SampleMixerSettings other;
    check(midichopper::plugin::decodeMixerSettings("MX4;0;0;0;0;0;0;0;0;1", other) &&
              other.chokeGroup == 0.0f, "MX4 states decode with the choke group Off");
    check(midichopper::plugin::decodeMixerSettings("MX5;0;0;0;0;0;0;0;0;1;4", other) &&
              other.chokeGroup == 4.0f && other.outputBus == 0.0f,
          "MX5 states decode with the output on Main");
    check(midichopper::plugin::decodeMixerSettings("MX6;0;0;0;0;0;0;0;0;1;99;99", other) &&
              other.chokeGroup == 8.0f && other.outputBus == 16.0f,
          "choke group and output bus are clamped");
    check(sms::dsp::SampleMixerSettings{}.holdLoop == 0.0f &&
              sms::dsp::sanitize(sms::dsp::SampleMixerSettings{}).holdLoop == 0.0f,
          "hold loop defaults Off for new pads");
    original.holdLoop = 1.0f;
    check(midichopper::plugin::decodeMixerSettings(
              midichopper::plugin::encodeMixerSettings(original).c_str(), decoded) &&
              decoded.holdLoop == 1.0f, "hold loop On round-trips");
    original.holdLoop = 0.0f;
    check(midichopper::plugin::decodeMixerSettings(
              midichopper::plugin::encodeMixerSettings(original).c_str(), decoded) &&
              decoded.holdLoop == 0.0f, "hold loop Off round-trips");
    check(midichopper::plugin::decodeMixerSettings("MX6;0;0;0;0;0;0;0;0;1;2;3", other) &&
              other.holdLoop == 1.0f, "MX6 states decode with the hold loop On");
    check(midichopper::plugin::decodeMixerSettings("MX1;0;0;0", other) && other.holdLoop == 1.0f &&
              midichopper::plugin::decodeMixerSettings("MX5;0;0;0;0;0;0;0;0;1;4", other) &&
              other.holdLoop == 1.0f,
          "older saved pads keep looping (their stored behaviour)");
    check(std::abs(decoded.gainDecibels - original.gainDecibels) < 1.0e-6f,
          "mixer gain round-trips");
    check(std::abs(decoded.pan - original.pan) < 1.0e-6f,
          "mixer pan round-trips");
    check(std::abs(decoded.tuneSemitones - original.tuneSemitones) < 1.0e-6f,
          "mixer tune round-trips");
    check(decoded.lowpass == original.lowpass &&
          decoded.highpass == original.highpass &&
          decoded.filterSlope == original.filterSlope &&
          decoded.dirty == original.dirty && decoded.reverse == original.reverse &&
          decoded.globalMixer == 1.0f,
          "mixer effects round-trip");
    original.globalMixer = 0.0f;
    check(midichopper::plugin::decodeMixerSettings(
              midichopper::plugin::encodeMixerSettings(original).c_str(), decoded) &&
          decoded.globalMixer == 0.0f,
          "bypassed global mixer round-trips");
    for (const char* const legacy : {"MX1;0;0;0", "MX2;0;0;0;0;0;0;0",
                                    "MX3;0;0;0;0;0;0;0;0"}) {
        decoded.globalMixer = 0.0f;
        check(midichopper::plugin::decodeMixerSettings(legacy, decoded) &&
              decoded.globalMixer == 1.0f,
              "all pre-MX4 mixer states restore global mixer enabled");
    }
    for (const float nonfinite : {std::numeric_limits<float>::quiet_NaN(),
                                 std::numeric_limits<float>::infinity(),
                                 -std::numeric_limits<float>::infinity()}) {
        original.globalMixer = nonfinite;
        check(sms::dsp::sanitize(original).globalMixer == 1.0f &&
              midichopper::plugin::decodeMixerSettings(
                  midichopper::plugin::encodeMixerSettings(original).c_str(), decoded) &&
              decoded.globalMixer == 1.0f,
              "non-finite requested global mixer settings default to enabled");
    }
    check(!midichopper::plugin::decodeMixerSettings("MX1;broken", decoded) &&
          !midichopper::plugin::decodeMixerSettings("MX2;0;0;0;0;0;1", decoded) &&
          !midichopper::plugin::decodeMixerSettings("MX3;0;0;0;0;0;1;0", decoded) &&
          !midichopper::plugin::decodeMixerSettings("SP1;0;0;0", decoded),
          "malformed and wrong-version mixer state is rejected");

    check(midichopper::plugin::decodeMixerSettings("MX2;0;0;0;0;0;0;0", decoded) &&
          decoded.filterSlope == 0.0f && decoded.reverse == 0.0f,
          "MX2 mixer state defaults to 6 dB slope and forward playback");
    check(midichopper::plugin::decodeMixerSettings("MX1;-90;2;48", decoded),
          "finite out-of-range mixer state decodes safely");
    check(decoded.gainDecibels == sms::dsp::kMinimumSampleGainDecibels &&
          decoded.pan == sms::dsp::kMaximumSamplePan &&
          decoded.tuneSemitones == sms::dsp::kMaximumTuneSemitones,
          "decoded mixer state clamps to supported ranges");
    check(decoded.lowpass == 0.0f && decoded.highpass == 0.0f &&
          decoded.filterSlope == 1.0f && decoded.dirty == 0.0f,
          "legacy mixer state restores with effects bypassed");
}

bool sameVintage(const sms::dsp::VintageSettings& a, const sms::dsp::VintageSettings& b)
{
    return a == b;
}

bool sameVintage(const sms::dsp::VintageChain& a, const sms::dsp::VintageChain& b)
{
    return a == b;
}

// MX8 appends the vintage FX fields; every older version decodes them Off.
void vintageMixerCodec()
{
    sms::dsp::SampleMixerSettings original;
    original.gainDecibels = -3.5f;
    original.pan = -0.25f;
    original.tuneSemitones = 0.23f;
    original.chokeGroup = 2.0f;
    original.outputBus = 7.0f;
    original.holdLoop = 1.0f;
    original.vintage = sms::dsp::vintageChainFromLegacy({2.0f, 1.0f, 9.5f, 31234.5f, 7.25f, -1.125f, 0.625f, 0.875f});
    const auto encoded = midichopper::plugin::encodeMixerSettings(original);
    check(encoded.rfind("MX11;", 0U) == 0U &&
              std::count(encoded.begin(), encoded.end(), ';') == 40,
          "MX11 carries twelve mixer fields, the GSP flag, ENTROPY and the 26 chain floats");
    sms::dsp::SampleMixerSettings decoded;
    check(midichopper::plugin::decodeMixerSettings(encoded.c_str(), decoded) &&
              sameVintage(decoded.vintage, original.vintage) &&
              decoded.gainDecibels == original.gainDecibels && decoded.pan == original.pan &&
              decoded.tuneSemitones == original.tuneSemitones &&
              decoded.chokeGroup == 2.0f && decoded.outputBus == 7.0f && decoded.holdLoop == 1.0f,
          "MX8 round-trips every vintage field exactly");
    midichopper::plugin::PadQuickEditDelta quick;
    quick.hasGain = quick.hasPan = true;
    quick.gainDecibels = 2.0f;
    quick.pan = 0.5f;
    check(sameVintage(midichopper::plugin::applyPadQuickEdit(original, quick).vintage,
                      original.vintage),
          "a Main-view quick edit (QE1) keeps the pad's vintage fields");

    struct Legacy {
        const char* text;
        float gain, pan, tune, lowpass, highpass, slope, dirty, reverse, globalMixer, choke, bus, hold;
    };
    const Legacy legacy[]{
        {"MX1;-6;0.5;3", -6, 0.5f, 3, 0, 0, 1, 0, 0, 1, 0, 0, 1},
        {"MX2;-6;0.5;3;0.25;0.5;2;1", -6, 0.5f, 3, 0.25f, 0.5f, 2, 1, 0, 1, 0, 0, 1},
        {"MX3;-6;0.5;3;0.25;0.5;2;1;1", -6, 0.5f, 3, 0.25f, 0.5f, 2, 1, 1, 1, 0, 0, 1},
        {"MX4;-6;0.5;3;0.25;0.5;2;1;1;0", -6, 0.5f, 3, 0.25f, 0.5f, 2, 1, 1, 0, 0, 0, 1},
        {"MX5;-6;0.5;3;0.25;0.5;2;1;1;0;4", -6, 0.5f, 3, 0.25f, 0.5f, 2, 1, 1, 0, 4, 0, 1},
        {"MX6;-6;0.5;3;0.25;0.5;2;1;1;0;4;9", -6, 0.5f, 3, 0.25f, 0.5f, 2, 1, 1, 0, 4, 9, 1},
        {"MX7;-6;0.5;3;0.25;0.5;2;1;1;0;4;9;0", -6, 0.5f, 3, 0.25f, 0.5f, 2, 1, 1, 0, 4, 9, 0},
    };
    for (const auto& entry : legacy) {
        sms::dsp::SampleMixerSettings restored;
        restored.vintage = original.vintage; // a stale destination must not leak through
        check(midichopper::plugin::decodeMixerSettings(entry.text, restored),
              "every released mixer version still decodes");
        check(sameVintage(restored.vintage, sms::dsp::VintageChain{}) &&
                  restored.vintage.enabled == 0U,
              "MX1-MX7 decode with vintage FX Off");
        check(restored.gainDecibels == entry.gain && restored.pan == entry.pan &&
                  restored.tuneSemitones == entry.tune && restored.lowpass == entry.lowpass &&
                  restored.highpass == entry.highpass && restored.filterSlope == entry.slope &&
                  restored.dirty == entry.dirty && restored.reverse == entry.reverse &&
                  restored.globalMixer == entry.globalMixer && restored.chokeGroup == entry.choke &&
                  restored.outputBus == entry.bus && restored.holdLoop == entry.hold,
              "MX1-MX7 other fields decode exactly as before MX8");
    }

    // MX9 appends the GSP flag after the vintage fields; MX1-MX8 decode it Off.
    auto gspOn = original;
    gspOn.gsp = 1.0f;
    const auto gspEncoded = midichopper::plugin::encodeMixerSettings(gspOn);
    sms::dsp::SampleMixerSettings gspDecoded;
    check(midichopper::plugin::decodeMixerSettings(gspEncoded.c_str(), gspDecoded) &&
              gspDecoded.gsp == 1.0f && sameVintage(gspDecoded.vintage, original.vintage),
          "MX9 round-trips the GSP flag and keeps the vintage fields");
    sms::dsp::SampleMixerSettings fromMx8;
    fromMx8.gsp = 1.0f; // a stale destination must not leak through
    check(midichopper::plugin::decodeMixerSettings(
              "MX8;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0", fromMx8) &&
              fromMx8.gsp == 0.0f && fromMx8.vintage.enabled == 2U &&
              fromMx8.vintage.module[1].bits == 12.0f,
          "MX8 decodes with GSP Off and its vintage fields intact");
    for (const auto& entry : legacy) {
        sms::dsp::SampleMixerSettings restored;
        restored.gsp = 1.0f;
        check(midichopper::plugin::decodeMixerSettings(entry.text, restored) && restored.gsp == 0.0f,
              "MX1-MX7 decode with GSP Off");
    }
    sms::dsp::SampleMixerSettings quickGsp = gspOn;
    check(midichopper::plugin::applyPadQuickEdit(gspOn, quick).gsp == 1.0f && quickGsp.gsp == 1.0f,
          "a Main-view quick edit (QE1) keeps the pad's GSP flag");
    // MX10 appends ENTROPY after the GSP flag; MX1-MX9 decode it 0, every other field kept.
    auto entropyOn = gspOn;
    entropyOn.entropy = 0.375f;
    const auto entropyEncoded = midichopper::plugin::encodeMixerSettings(entropyOn);
    sms::dsp::SampleMixerSettings entropyDecoded;
    check(midichopper::plugin::decodeMixerSettings(entropyEncoded.c_str(), entropyDecoded) &&
              entropyDecoded.entropy == 0.375f && entropyDecoded.gsp == 1.0f &&
              sameVintage(entropyDecoded.vintage, original.vintage) &&
              entropyDecoded.gainDecibels == original.gainDecibels,
          "MX10 round-trips ENTROPY and keeps every older field");
    sms::dsp::SampleMixerSettings fromMx9;
    fromMx9.entropy = 1.0f; // a stale destination must not leak through
    check(midichopper::plugin::decodeMixerSettings(
              "MX9;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;1", fromMx9) &&
              fromMx9.entropy == 0.0f && fromMx9.gsp == 1.0f && fromMx9.vintage.enabled == 2U,
          "MX9 decodes with ENTROPY 0 and its GSP and vintage fields intact");
    for (const auto& entry : legacy) {
        sms::dsp::SampleMixerSettings restored;
        restored.entropy = 1.0f;
        check(midichopper::plugin::decodeMixerSettings(entry.text, restored) && restored.entropy == 0.0f,
              "MX1-MX7 decode with ENTROPY 0");
    }
    check(midichopper::plugin::applyPadQuickEdit(entropyOn, quick).entropy == 0.375f,
          "a Main-view quick edit (QE1) keeps the pad's ENTROPY");
    sms::dsp::SampleMixerSettings over;
    check(midichopper::plugin::decodeMixerSettings(
              "MX10;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;0;5", over) && over.entropy == 1.0f &&
              midichopper::plugin::decodeMixerSettings(
                  "MX10;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;0;-2", over) && over.entropy == 0.0f,
          "MX10 ENTROPY clamps to 0..1");
    for (const char* const invalid : {"MX10;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;0",
                                      "MX10;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;0;0;0",
                                      "MX11;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;0;0",
                                      "MX1;0", "MX10", "MX10;"}) {
        sms::dsp::SampleMixerSettings untouched;
        untouched.entropy = 0.5f;
        check(!midichopper::plugin::decodeMixerSettings(invalid, untouched) && untouched.entropy == 0.5f,
              "MX10 with a wrong field count or an unknown version is rejected");
    }
    for (const char* const invalid : {"MX9;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0",
                                      "MX9;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;1;0"}) {
        sms::dsp::SampleMixerSettings untouched;
        untouched.gsp = 1.0f;
        check(!midichopper::plugin::decodeMixerSettings(invalid, untouched) && untouched.gsp == 1.0f,
              "MX9 with a wrong field count is rejected");
    }

    sms::dsp::SampleMixerSettings clamped;
    check(midichopper::plugin::decodeMixerSettings(
              "MX8;0;0;0;0;0;0;0;0;1;0;0;0;7;-3;40;100;99;-9;3;-1", clamped) &&
              clamped.vintage.enabled == 1U && clamped.vintage.module[0].voicing == 0.0f &&
              clamped.vintage.module[0].bits == 16.0f && clamped.vintage.module[0].rateHz == 4000.0f &&
              clamped.vintage.module[0].driveDb == 72.0f && clamped.vintage.module[0].toneOctaves == -2.0f &&
              clamped.vintage.module[0].mix == 1.0f && clamped.vintage.module[0].resonance == 0.0f,
          "MX8 vintage values clamp to their ranges");
    for (const char* const invalid : {
             "MX8;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1",       // 19 fields
             "MX8;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;0",   // 21 fields
             "MX8;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0;",    // trailing separator
             "MX8;0;0;0;0;0;0;0;0;1;0;0;0;nan;3;12;26000;0;0;1;0",   // non-finite
             "MX8;0;0;0;0;0;0;0;0;1;0;0;0;1;3;12;26000;0;0;1;0x",    // trailing junk
             "MX9;0;0;0", "MXA;0;0;0", "MX0;0;0;0", "MX8"}) {
        sms::dsp::SampleMixerSettings untouched;
        untouched.vintage = original.vintage;
        check(!midichopper::plugin::decodeMixerSettings(invalid, untouched) &&
                  sameVintage(untouched.vintage, original.vintage),
              "malformed MX8 is rejected and leaves the destination unchanged");
    }
    check(sms::dsp::defaultRateHz(sms::dsp::VintageModel::drum12) == sms::dsp::kVintageDrumRateHz &&
              sms::dsp::defaultRateHz(sms::dsp::VintageModel::rack12) == 40000.0f,
          "each model has its own default rate");
    sms::dsp::VintageSettings nonfinite{std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
        -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN()};
    check(sameVintage(sms::dsp::sanitize(nonfinite), sms::dsp::VintageSettings{}),
          "non-finite vintage values fall back to the defaults (Off)");
}

void globalVintageCodec()
{
    const sms::dsp::VintageSettings original{1.0f, 0.0f, 8.0f, 12000.0f, 18.0f, 1.5f, 0.5f, 0.25f};
    const auto encoded = sms::state::encodeVintageSettings(original);
    check(encoded.rfind("VF1;", 0U) == 0U, "global vintage uses VF1");
    sms::dsp::VintageSettings decoded;
    check(sms::state::decodeVintageSettings(encoded.c_str(), decoded) &&
              sameVintage(decoded, original),
          "VF1 round-trips every field exactly");
    check(sms::state::encodeVintageSettings({}) == "VF1;0;3;12;26041.6699;0;0;1;0",
          "the VF1 default is Off");
    for (const char* const invalid : {"", "VF1", "VF1;", "VF1;1;3;12;26000;0;0;1",
                                      "VF1;1;3;12;26000;0;0;1;0;0", "VF1;1;3;12;26000;0;0;1;0;",
                                      "VF1;1;3;12;inf;0;0;1;0", "VF2;1;3;12;26000;0;0;1;0",
                                      "VF1;1;3;12;26000;0;0;1;0 "}) {
        sms::dsp::VintageSettings untouched = original;
        check(!sms::state::decodeVintageSettings(invalid, untouched) &&
                  sameVintage(untouched, original),
              "malformed VF1 is rejected and leaves the destination unchanged");
    }
    sms::dsp::VintageSettings untouched = original;
    check(!sms::state::decodeVintageSettings(nullptr, untouched), "VF1 rejects null");
}

void editorSnapshotProtocolRoundTrip()
{
    namespace plugin = midichopper::plugin;
    plugin::EditorSnapshotRequest request{UINT64_MAX, 63U}, decodedRequest;
    check(plugin::decodeEditorSnapshotRequest(plugin::encodeEditorSnapshotRequest(request), decodedRequest) &&
          decodedRequest.sequence == request.sequence && decodedRequest.pad == request.pad,
          "editor request retains sequence and final pad identity");
    for (const auto invalid : {"ES1;0;0", "ES1;1;64", "ES1;1;-1", "ES1;1;0;", "ES1;1",
             "ES1;18446744073709551616;0", "ES2;1;0", "0"})
        check(!plugin::decodeEditorSnapshotRequest(invalid, decodedRequest),
              "malformed editor snapshot requests rejected");
    plugin::EditorSnapshotReply reply;
    reply.request = request;
    reply.waveform.pad = 63U;
    reply.waveform.frames = UINT32_MAX;
    reply.waveform.sampleRate = 768000.0;
    reply.waveform.minimum.fill(-1.0f);
    reply.waveform.maximum.fill(1.0f);
    reply.playback.start = 0.25f;
    reply.playback.attackSeconds = 0.125f;
    reply.mixer.pan = -0.5f;
    reply.mixer.dirty = 1.0f;
    reply.mixer.reverse = 1.0f;
    reply.mixer.globalMixer = 0.0f;
    const auto encoded = plugin::encodeEditorSnapshotReply(reply);
    plugin::EditorSnapshotReply decoded;
    check(encoded.size() < 8192U && plugin::decodeEditorSnapshotReply(encoded, decoded) &&
          decoded.request.sequence == reply.request.sequence &&
          decoded.waveform.frames == reply.waveform.frames &&
          decoded.waveform.minimum[0] == -1.0f && decoded.playback.start == 0.25f &&
          decoded.playback.attackSeconds == 0.125f && decoded.mixer.pan == -0.5f && decoded.mixer.dirty == 1.0f &&
          decoded.mixer.reverse == 1.0f && decoded.mixer.globalMixer == 0.0f,
          "one bounded reply carries coherent waveform, playback and mixer values");
    check(!plugin::decodeEditorSnapshotReply(encoded + "|", decoded) &&
          !plugin::decodeEditorSnapshotReply(encoded.substr(0, encoded.rfind('|')), decoded) &&
          !plugin::decodeEditorSnapshotReply(encoded.substr(0, encoded.rfind('|')) + "|MX2;nan", decoded) &&
          !plugin::decodeEditorSnapshotReply(encoded + std::string("\0extra", 6), decoded),
          "missing, extra, non-finite and embedded-null editor reply fields rejected");
    reply.waveform.pad = 62U;
    check(!plugin::decodeEditorSnapshotReply(plugin::encodeEditorSnapshotReply(reply), decoded),
          "editor waveform must belong to envelope pad");
    reply.waveform.pad = 63U;
    reply.request.sequence = 0U;
    check(!plugin::decodeEditorSnapshotReply(plugin::encodeEditorSnapshotReply(reply), decoded),
          "editor reply requires a live request identity");
}

void chopProtocolRoundTrip()
{
    midichopper::plugin::ChopApplyRequest apply;
    apply.firstPad = 16U;
    apply.padCount = 4U;
    apply.boundaryOffsets[0] = -120;
    apply.boundaryOffsets[1] = 0;
    apply.boundaryOffsets[2] = 240;
    const auto encodedApply = midichopper::plugin::encodeChopApplyRequest(apply);
    midichopper::plugin::ChopApplyRequest decodedApply;
    check(midichopper::plugin::decodeChopApplyRequest(encodedApply, decodedApply) &&
          decodedApply.firstPad == 16U && decodedApply.padCount == 4U &&
          decodedApply.boundaryOffsets[0] == -120 &&
          decodedApply.boundaryOffsets[2] == 240,
          "chop apply request round-trips");
    check(!midichopper::plugin::decodeChopApplyRequest("CH1;0;2", decodedApply) &&
          !midichopper::plugin::decodeChopApplyRequest("CH1;63;2;0", decodedApply),
          "invalid chop apply requests are rejected");

    check(!decodedApply.revisionChecked, "legacy cut command retains explicit unguarded identity");
    apply.revisionChecked = true;
    apply.sequence = 123U;
    apply.expectedGenerations = {0U, 2U, UINT64_MAX, 4U};
    check(midichopper::plugin::decodeChopApplyRequest(
              midichopper::plugin::encodeChopApplyRequest(apply), decodedApply) &&
          decodedApply.revisionChecked && decodedApply.sequence == 123U &&
          decodedApply.expectedGenerations == apply.expectedGenerations &&
          decodedApply.boundaryOffsets == apply.boundaryOffsets,
          "revision-checked cut command round-trips with empty-pad and maximum generations");
    for (const auto invalid : {"CH2;0;0;3;1;2;3;0;0", "CH2;1;0;3;1;2;0;0",
             "CH2;1;0;3;1;2;3;0;0;", "CH2;1;0;3;-1;2;3;0;0",
             "CH2;1;0;3;18446744073709551616;2;3;0;0", "CH3;1;0;3;1;2;3;0;0"})
        check(!midichopper::plugin::decodeChopApplyRequest(invalid, decodedApply),
              "malformed revision-checked cut command rejected");

    apply.firstPad = 7U;
    apply.padCount = 3U;
    apply.padsPerBank = 8U;
    apply.midiBankMode = midichopper::MidiBankMode::SelectedBank;
    check(midichopper::plugin::decodeChopApplyRequest(
              midichopper::plugin::encodeChopApplyRequest(apply), decodedApply) &&
          decodedApply.revisionChecked && decodedApply.padsPerBank == 8U &&
          decodedApply.midiBankMode == midichopper::MidiBankMode::SelectedBank &&
          decodedApply.expectedGenerations[2] == UINT64_MAX,
          "CH3 binds a cross-bank Apply to its displayed layout and mapping");
    for (const auto invalid : {"CH3;1;7;3;0;0;1;2;3;0;0", "CH3;1;7;3;9;0;1;2;3;0;0",
             "CH3;1;7;3;8;2;1;2;3;0;0", "CH3;1;8;3;8;0;1;2;3;0;0",
             "CH3;1;7;3;8;0;1;2;3;0;0;", "CH3;1;7;3;8;0;1;2;3;0"})
        check(!midichopper::plugin::decodeChopApplyRequest(invalid, decodedApply),
              "CH3 rejects invalid layout/mapping, hidden source slots and malformed fields");

    midichopper::plugin::ChopSnapshotRequest snapshotRequest{UINT64_MAX, 61U, 3U};
    midichopper::plugin::ChopSnapshotRequest decodedRequest;
    check(midichopper::plugin::decodeChopSnapshotRequest(
              midichopper::plugin::encodeChopSnapshotRequest(snapshotRequest), decodedRequest) &&
          decodedRequest.sequence == snapshotRequest.sequence && decodedRequest.firstPad == 61U,
          "coherent cut baseline request round-trips at final legal pad range");
    for (const auto invalid : {"CQ1;0;0;3", "CQ1;1;62;3", "CQ1;1;0;2", "CQ1;1;0;3;",
             "CQ1;1;0", "CQ2;1;0;3", "CQ1;1;-1;3"})
        check(!midichopper::plugin::decodeChopSnapshotRequest(invalid, decodedRequest),
              "malformed coherent cut baseline request rejected");

    midichopper::plugin::ChopSnapshotReply snapshot;
    snapshot.request = snapshotRequest;
    snapshot.generations = {UINT64_MAX, UINT64_MAX, UINT64_MAX};
    for (std::size_t index = 0; index < snapshot.waveforms.size(); ++index) {
        snapshot.waveforms[index].pad = 61U + static_cast<std::uint32_t>(index);
        snapshot.waveforms[index].frames = UINT32_MAX;
        snapshot.waveforms[index].sampleRate = 768000.0;
        snapshot.waveforms[index].minimum.fill(-1.0f);
        snapshot.waveforms[index].maximum.fill(1.0f);
    }
    const auto encodedSnapshot = midichopper::plugin::encodeChopSnapshotReply(snapshot);
    midichopper::plugin::ChopSnapshotReply decodedSnapshot;
    check(encodedSnapshot.size() < 8192U &&
          midichopper::plugin::decodeChopSnapshotReply(encodedSnapshot, decodedSnapshot) &&
          decodedSnapshot.request.sequence == snapshot.request.sequence &&
          decodedSnapshot.generations == snapshot.generations &&
          decodedSnapshot.waveforms[2].pad == 63U &&
          decodedSnapshot.waveforms[2].frames == UINT32_MAX &&
          decodedSnapshot.waveforms[2].minimum[0] == -1.0f,
          "coherent baseline reply round-trips within transport bound at maximum field widths");
    check(!midichopper::plugin::decodeChopSnapshotReply(encodedSnapshot + "|", decodedSnapshot) &&
          !midichopper::plugin::decodeChopSnapshotReply(
              encodedSnapshot.substr(0, encodedSnapshot.rfind('|')), decodedSnapshot) &&
          !midichopper::plugin::decodeChopSnapshotReply("CS1;1;0;3;1;2;3|broken", decodedSnapshot),
          "missing, extra and malformed baseline waveforms rejected");
    snapshot.waveforms[1].pad = 63U;
    check(!midichopper::plugin::decodeChopSnapshotReply(
              midichopper::plugin::encodeChopSnapshotReply(snapshot), decodedSnapshot),
          "baseline waveforms must have ordered source pad identities");

    midichopper::plugin::ChopApplyStatus status;
    check(midichopper::plugin::decodeChopApplyStatus(
              midichopper::plugin::encodeChopStatus(123U, true), status) &&
          status.sequence == 123U && status.success &&
          midichopper::plugin::decodeChopApplyStatus(
              "CH2;123;ERROR;Samples changed", status) &&
          !status.success && status.message == "Samples changed" &&
          midichopper::plugin::decodeChopSnapshotError(
              "CS1;123;ERROR;Recording active", status) && status.sequence == 123U,
          "cut completion and snapshot errors retain their request sequence");
    check(!midichopper::plugin::decodeChopApplyStatus("CH1;OK", status) &&
          !midichopper::plugin::decodeChopApplyStatus("CH2;0;OK", status) &&
          !midichopper::plugin::decodeChopApplyStatus("CH2;1;OK;extra", status) &&
          !midichopper::plugin::decodeChopSnapshotError("CS1;1;ERROR;", status),
          "unmatched and malformed completion identities rejected");

    const midichopper::plugin::ChopPreviewRequest preview{true, 8U, 8U, 12345U, 23456U};
    const auto encodedPreview = midichopper::plugin::encodeChopPreviewRequest(preview);
    midichopper::plugin::ChopPreviewRequest decodedPreview;
    check(midichopper::plugin::decodeChopPreviewRequest(encodedPreview, decodedPreview) &&
          decodedPreview.play && decodedPreview.firstPad == 8U &&
          decodedPreview.padCount == 8U && decodedPreview.sourceFrame == 12345U &&
          decodedPreview.sourceEndFrame == 23456U,
          "chop preview request round-trips");
    check(!midichopper::plugin::decodeChopPreviewRequest("CP1;2;0;2;0;1", decodedPreview) &&
          !midichopper::plugin::decodeChopPreviewRequest("CP1;1;0;3;50;50", decodedPreview) &&
          !midichopper::plugin::decodeChopPreviewRequest("CP1;1;0;3;0", decodedPreview),
          "invalid chop preview command is rejected");

    midichopper::plugin::ChopMidiPreviewRequest midiPreview;
    midiPreview.active = true;
    midiPreview.firstPad = 20U;
    midiPreview.sourcePadCount = 1U;
    midiPreview.previewPadCount = 2U;
    midiPreview.sourceFrames[0] = 0U;
    midiPreview.sourceEndFrames[0] = 500U;
    midiPreview.sourceFrames[1] = 500U;
    midiPreview.sourceEndFrames[1] = 1000U;
    const auto encodedMidiPreview =
        midichopper::plugin::encodeChopMidiPreviewRequest(midiPreview);
    midichopper::plugin::ChopMidiPreviewRequest decodedMidiPreview;
    check(midichopper::plugin::decodeChopMidiPreviewRequest(
              encodedMidiPreview, decodedMidiPreview) &&
          decodedMidiPreview.active && decodedMidiPreview.firstPad == 20U &&
          decodedMidiPreview.sourcePadCount == 1U &&
          decodedMidiPreview.previewPadCount == 2U &&
          decodedMidiPreview.sourceFrames[1] == 500U &&
          decodedMidiPreview.sourceEndFrames[1] == 1000U,
          "split MIDI preview map round-trips");
    const auto disabledMidiPreview =
        midichopper::plugin::encodeChopMidiPreviewRequest({});
    check(midichopper::plugin::decodeChopMidiPreviewRequest(
              disabledMidiPreview, decodedMidiPreview) && !decodedMidiPreview.active,
          "disabled MIDI preview map round-trips");
    midiPreview.previewPadCount = 0U;
    check(midichopper::plugin::decodeChopMidiPreviewRequest(
              midichopper::plugin::encodeChopMidiPreviewRequest(midiPreview),
              decodedMidiPreview) && decodedMidiPreview.active &&
          decodedMidiPreview.previewPadCount == 0U,
          "loading editor MIDI mute map round-trips");
    check(!midichopper::plugin::decodeChopMidiPreviewRequest(
              "CM1;1;0;3;3;0;4;4;8;8", decodedMidiPreview) &&
          !midichopper::plugin::decodeChopMidiPreviewRequest(
              "CM1;1;0;1;2;0;5;6;4", decodedMidiPreview) &&
          !midichopper::plugin::decodeChopMidiPreviewRequest(
              "CM1;0;extra", decodedMidiPreview),
          "invalid MIDI preview maps are rejected");
}

void padStructureProtocolRoundTrip()
{
    using midichopper::plugin::PadStructureAction;
    using midichopper::plugin::PadStructureRequest;
    PadStructureRequest decoded;

    PadStructureRequest collapse;
    collapse.action = PadStructureAction::collapse;
    collapse.firstPad = 16U;
    collapse.padCount = 12U;
    collapse.targetPad = 19U;
    check(midichopper::plugin::decodePadStructureRequest(
              midichopper::plugin::encodePadStructureRequest(collapse), decoded) &&
          decoded.action == PadStructureAction::collapse &&
          decoded.firstPad == 16U && decoded.padCount == 12U &&
          decoded.targetPad == 19U,
          "collapse request round-trips");

    collapse.action = PadStructureAction::prepareSplit;
    check(midichopper::plugin::decodePadStructureRequest(
              midichopper::plugin::encodePadStructureRequest(collapse), decoded) &&
          decoded.action == PadStructureAction::prepareSplit,
          "split preparation request round-trips");

    PadStructureRequest apply;
    apply.action = PadStructureAction::applySplit;
    apply.planId = 42U;
    apply.splitFrame = 1234U;
    check(midichopper::plugin::decodePadStructureRequest(
              midichopper::plugin::encodePadStructureRequest(apply), decoded) &&
          decoded.action == PadStructureAction::applySplit &&
          decoded.planId == 42U && decoded.splitFrame == 1234U,
          "split apply request round-trips");

    apply.action = PadStructureAction::cancelSplit;
    check(midichopper::plugin::decodePadStructureRequest(
              midichopper::plugin::encodePadStructureRequest(apply), decoded) &&
          decoded.action == PadStructureAction::cancelSplit && decoded.planId == 42U,
          "split cancellation request round-trips");

    sms::audio::WaveformSummary splitWaveform;
    splitWaveform.pad = 20U;
    splitWaveform.frames = 200U;
    splitWaveform.sampleRate = 48000.0;
    splitWaveform.minimum.fill(-0.5f);
    splitWaveform.maximum.fill(0.5f);
    midichopper::plugin::SplitPlanReady ready{42U, 20U, 24U, splitWaveform};
    midichopper::plugin::SplitPlanReady decodedReady;
    check(midichopper::plugin::decodeSplitPlanReady(
              midichopper::plugin::encodeSplitPlanReady(ready), decodedReady) &&
          decodedReady.planId == ready.planId &&
          decodedReady.targetPad == ready.targetPad &&
          decodedReady.emptyPad == ready.emptyPad &&
          decodedReady.waveform.frames == ready.waveform.frames &&
          decodedReady.waveform.minimum.front() < -0.49f,
          "split plan response round-trips");

    ready.emptyPad = 63U;
    check(midichopper::plugin::decodeSplitPlanReady(
              midichopper::plugin::encodeSplitPlanReady(ready), decodedReady) &&
          decodedReady.emptyPad == 63U,
          "split plan supports insertion through multiple later banks");
    apply.action = midichopper::plugin::PadStructureAction::querySplit;
    apply.firstPad = 16U;
    apply.padCount = 8U;
    apply.targetPad = 23U;
    check(midichopper::plugin::decodePadStructureRequest(
              midichopper::plugin::encodePadStructureRequest(apply), decoded) &&
          decoded.action == midichopper::plugin::PadStructureAction::querySplit &&
          decoded.targetPad == 23U,
          "read-only cross-bank split availability query round-trips");
    apply.action = PadStructureAction::queryCollapse;
    check(midichopper::plugin::decodePadStructureRequest(
              midichopper::plugin::encodePadStructureRequest(apply), decoded) &&
          decoded.action == PadStructureAction::queryCollapse &&
          decoded.firstPad == 16U && decoded.padCount == 8U && decoded.targetPad == 23U,
          "read-only collapse count query round-trips");
    check(!midichopper::plugin::decodePadStructureRequest("PS1;G;0;16;16", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;G;0;0;0", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;G;0;16;15;1", decoded),
          "collapse queries reject invalid ranges and extra fields");

    check(!midichopper::plugin::decodePadStructureRequest("PS2;C;0;16;1", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;C;63;2;63", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;A;0;20", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;A;1;0", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;X;1;", decoded) &&
          !midichopper::plugin::decodePadStructureRequest("PS1;X;1;extra", decoded) &&
          !midichopper::plugin::decodeSplitPlanReady("PS1;R;1;20;20;broken", decodedReady),
          "malformed pad structure messages are rejected");
}

void playbackRequests()
{
    using namespace midichopper::plugin;
    PlaybackRequest decoded;
    for (std::uint32_t value = 0U; value <= 64U; ++value) {
        check(decodePlaybackRequest(std::to_string(value), decoded) &&
              decoded.action == PlaybackAction::Toggle &&
              decoded.pad == (value == 0U ? midichopper::kPadCount : value - 1U) &&
              encodePlaybackRequest(decoded) == value,
              "every legacy play/stop payload preserves its pad and sentinel");
    }
    for (const auto action : {PlaybackAction::ToggleLoop, PlaybackAction::Play,
                              PlaybackAction::Loop}) {
        for (std::uint32_t pad = 0U; pad < midichopper::kPadCount; ++pad) {
            const PlaybackRequest request{action, pad};
            check(decodePlaybackRequest(encodePlaybackRequest(request), decoded) &&
                  decoded.action == action && decoded.pad == pad,
                  "new transient playback actions round-trip every pad");
        }
    }
    check(decodePlaybackRequest("65", decoded) && decoded.action == PlaybackAction::ToggleLoop &&
          decoded.pad == midichopper::kPadCount &&
          decodePlaybackRequest("260", decoded) && decoded.action == PlaybackAction::StopAudition &&
          decoded.pad == midichopper::kPadCount,
          "toggle-loop and audition-stop retain their no-pad sentinel");
    for (const auto value : {"", " ", "+1", "-1", " 1", "1 ", "1x", "1\n", "0x1",
                             "130", "195", "261", "324", "325", "4294967296"}) {
        decoded = {PlaybackAction::Loop, 7U};
        check(!decodePlaybackRequest(value, decoded) && decoded.action == PlaybackAction::Loop &&
              decoded.pad == 7U,
              "malformed, overflowing, and invalid action/pad payloads leave commands unchanged");
    }
}

void captureActionsRejectRestoredOrMalformedState()
{
    using midichopper::plugin::captureActionRequestMask;
    check(captureActionRequestMask("finalize") == 0x1U &&
          captureActionRequestMask("undo") == 0x2U &&
          captureActionRequestMask("clear") == 0x4U,
          "capture action requests match the existing audio-block command bits");
    for (const auto value : {"", "0", "1", "CLEAR", "clear_all", "clear;undo",
                             "finalize ", " undo", "unknown"})
        check(captureActionRequestMask(value) == 0U,
              "empty restored and malformed capture requests never run an action");
}

} // namespace

void padDirectionRequestRoundTrip()
{
    using namespace midichopper::plugin;
    PadDirectionRequest request;
    request.pad = 63U;
    request.playback = {0.3f, 0.8f, 0.125f, 0.25f, 0.6f, 0.5f};
    request.mixer.reverse = 1.0f;
    request.mixer.pan = -0.25f;
    request.mixer.globalMixer = 0.0f;
    const auto encoded = encodePadDirectionRequest(request);
    PadDirectionRequest decoded;
    check(decodePadDirectionRequest(encoded, decoded) && decoded.pad == 63U &&
          decoded.playback.start == request.playback.start &&
          decoded.playback.end == request.playback.end &&
          decoded.playback.attackSeconds == request.playback.attackSeconds &&
          decoded.mixer.reverse == 1.0f && decoded.mixer.pan == -0.25f &&
          decoded.mixer.globalMixer == 0.0f,
          "direction action round-trips paired cuts, ADSR and mixer settings");
    const auto reject = [&](const std::string& invalid) {
        check(!decodePadDirectionRequest(invalid, decoded) && decoded.pad == 63U &&
              decoded.playback.start == request.playback.start && decoded.mixer.reverse == 1.0f &&
              decoded.mixer.globalMixer == 0.0f,
              "malformed direction action preserves destination");
    };
    reject("");
    reject("DR2;0|SP1;0;1;0;0;1;0|MX3;0;0;0;0;0;0;0;1");
    reject("DR1;64|SP1;0;1;0;0;1;0|MX3;0;0;0;0;0;0;0;1");
    reject("DR1;-1|SP1;0;1;0;0;1;0|MX3;0;0;0;0;0;0;0;1");
    reject(encoded + "|extra");
    reject(encoded + std::string("\0extra", 6));
    reject("DR1;0|SP1;nan;1;0;0;1;0|MX3;0;0;0;0;0;0;0;1");
    reject("DR1;0|SP1;0;1;0;0;1;0|MX3;0;0;0;0;0;0;0;inf");
    reject(std::string(513U, 'x'));
}

void padTuneCodec()
{
    using namespace midichopper::plugin;
    float tune = 7.0F;
    check(decodePadTune(encodePadTune(0.23F).c_str(), tune) && tune == 0.23F, "pad tune round-trips");
    check(decodePadTune("TN1;-24", tune) && tune == -24.0F, "range limit decodes");
    for (const char* bad : {"", "TN1;", "TN1;25", "TN1;nan", "TN1;1;2", "TN1;1x", "TN2;1", "MX7;1"})
        check(!decodePadTune(bad, tune) && tune == -24.0F, "malformed pad tune is rejected untouched");
}

void padAnalysisProtocolRoundTrip()
{
    using namespace midichopper::plugin;
    PadAnalysisRequest request;
    check(encodePadAnalysisRequest({7U, 63U}) == "AQ1;7;63" &&
          decodePadAnalysisRequest("AQ1;7;63", request) && request.sequence == 7U &&
          request.pad == 63U, "analysis request round-trips");
    for (const char* bad : {"", "AQ1", "AQ1;7", "AQ1;7;64", "AQ1;-1;0", "AQ1;7;1;2",
                            "AQ1;x;1", "AQ2;7;1", "AQ1;7;"})
        check(!decodePadAnalysisRequest(bad, request) && request.sequence == 7U,
              "malformed analysis request is rejected untouched");

    PadAnalysisStatus status;
    status.sequence = 9U;
    status.pad = 5U;
    status.generation = 1234567890123ULL;
    status.state = PadAnalysisState::ready;
    status.result.note.valid = true;
    status.result.note.midi = 41.7702;
    status.result.note.confidence = 0.875F;
    status.result.note.approximate = true;
    status.result.note.rangeLimited = true;
    status.result.chord = {true, 0, sms::analysis::ChordQuality::major7, 0.5F, false};
    status.result.key = {true, 9, true, 0.25F, 0, false};
    status.tune = -3.25F;
    const auto encoded = encodePadAnalysisStatus(status);
    check(encoded == "AR1;9;5;1234567890123;R;41.7702;0.8750;ar;0;4;0.5000;9;1;0.2500;0;0;-3.2500",
          "analysis status wire format");
    PadAnalysisStatus decoded;
    check(decodePadAnalysisStatus(encoded, decoded) && decoded.sequence == 9U && decoded.pad == 5U &&
          decoded.generation == status.generation && decoded.state == PadAnalysisState::ready &&
          decoded.result.note.valid && std::abs(decoded.result.note.midi - 41.7702) < 1.0e-9 &&
          decoded.result.note.hz > 80.0 && decoded.result.note.approximate &&
          !decoded.result.note.gliding && decoded.result.note.rangeLimited &&
          decoded.result.chord.valid && decoded.result.chord.root == 0 &&
          decoded.result.chord.quality == sms::analysis::ChordQuality::major7 &&
          !decoded.result.chord.varies && decoded.result.key.valid && decoded.result.key.tonic == 9 &&
          decoded.result.key.minor && decoded.result.key.runnerUpTonic == 0 &&
          !decoded.result.key.runnerUpMinor && decoded.tune == -3.25F, "analysis status round-trips");

    PadAnalysisStatus empty;
    empty.state = PadAnalysisState::noAudio;
    empty.result.chord.varies = true;
    check(decodePadAnalysisStatus(encodePadAnalysisStatus(empty), decoded) &&
          decoded.state == PadAnalysisState::noAudio && !decoded.result.note.valid &&
          !decoded.result.chord.valid && decoded.result.chord.varies && !decoded.result.key.valid,
          "invalid fields and a varying chord survive");
    for (const auto state : {PadAnalysisState::busy, PadAnalysisState::error}) {
        empty.state = state;
        check(decodePadAnalysisStatus(encodePadAnalysisStatus(empty), decoded) &&
              decoded.state == state, "busy and error states round-trip");
    }

    const std::vector<std::string> fields{"AR1", "9", "5", "1", "R", "41.0000", "0.5000", "-",
                                          "0", "1", "0.5000", "9", "1", "0.2500", "0", "0", "0.0000"};
    const auto join = [&fields](const std::size_t damaged, const char* text) {
        std::string joined;
        for (std::size_t i = 0; i < fields.size(); ++i)
            joined += (i == 0U ? "" : ";") + (i == damaged ? std::string(text) : fields[i]);
        return joined;
    };
    const std::string good = join(fields.size(), "");
    check(decodePadAnalysisStatus(good, decoded), "reference status decodes");
    const std::vector<std::pair<std::size_t, const char*>> damage{
        {0, "AR2"}, {1, "x"}, {2, "64"}, {3, "-1"}, {4, "Q"}, {4, "RR"}, {5, "nan"}, {5, "41x"},
        {5, ""}, {6, "1.5"}, {7, "z"}, {7, "ra"}, {7, ""}, {8, "12"}, {8, "-1"}, {9, "11"},
        {9, "0"}, {10, "-0.1"}, {11, "12"}, {12, "2"}, {13, "inf"}, {14, "-2"}, {15, "2"},
        {16, "25"}, {16, "x"}, {16, "0;0"}};
    for (const auto& [index, text] : damage)
        check(!decodePadAnalysisStatus(join(index, text), decoded),
              "malformed analysis status is rejected");
    check(!decodePadAnalysisStatus(good.substr(0U, good.rfind(';')), decoded) &&
          !decodePadAnalysisStatus("", decoded), "truncated analysis status is rejected");
}

int main()
{
    padDirectionRequestRoundTrip();
    padTuneCodec();
    using namespace midichopper::plugin;
    legacyStateFixtures();
    floatV2WireFixture();
    check(decodePadColorIndex("0", 6) == 0 &&
          decodePadColorIndex("4", 6) == 4 &&
          decodePadColorIndex("6", 6) == 6,
          "saved pad palette indices decode");
    check(decodePadColorIndex("6", 5) == 0 &&
          decodePadColorIndex("7", 6) == 0 &&
          decodePadColorIndex("-1", 6) == 0 &&
          decodePadColorIndex("2x", 6) == 0 &&
          decodePadColorIndex("", 6) == 0,
          "unavailable or malformed pad colors fall back to no color");
    check(decodePadColorIndex("260", 6) == 4 && decodePadFavorite("260") && !decodePadFavorite("4") &&
          !decodePadFavorite("") && !decodePadFavorite("x") && decodePadColorIndex("512", 6) == 0 &&
          decodePadColorIndex("257", 6) == 1, "favorite bit decodes; old values are not favorite");
    const WaveformDetailRequest detail{73U, 12U, 3U, 1000U, 1128U};
    WaveformDetailRequest decodedDetail;
    check(decodeWaveformDetailRequest(encodeWaveformDetailRequest(detail), decodedDetail) &&
          decodedDetail.sequence == 73U && decodedDetail.start == 1000U &&
          decodedDetail.end == 1128U,
          "visible waveform request round-trips its generation and frame range");
    sms::audio::WaveformSummary detailSummary;
    detailSummary.pad = 12U;
    detailSummary.frames = 128U;
    detailSummary.maximum[0] = 0.75f;
    WaveformDetailReply detailReply{detail, detailSummary};
    WaveformDetailReply decodedReply;
    check(decodeWaveformDetailReply(encodeWaveformDetailReply(detailReply), decodedReply) &&
          decodedReply.request.sequence == 73U &&
          decodedReply.waveform.maximum[0] > 0.74f,
          "visible waveform reply preserves identity and detail");
    check(!decodeWaveformDetailRequest("WD1;1;63;3;0;128", decodedDetail) &&
          !decodeWaveformDetailRequest("WD1;1;0;1;2;2", decodedDetail) &&
          !decodeWaveformDetailRequest("WD1;1;0;1;0;128junk", decodedDetail),
          "visible waveform requests reject invalid pad and frame bounds");
    roundTrip();
    longPadStateRoundTrip();
    rejectsDamage();
    playbackAndMixerRejectMalformedFields();
    editorStateRoundTrip();
    mixerStateRoundTrip();
    vintageMixerCodec();
    globalVintageCodec();
    editorSnapshotProtocolRoundTrip();
    chopProtocolRoundTrip();
    padStructureProtocolRoundTrip();
    playbackRequests();
    padAnalysisProtocolRoundTrip();
    captureActionsRejectRestoredOrMalformedState();
    std::cout << "state codec tests passed\n";
}
