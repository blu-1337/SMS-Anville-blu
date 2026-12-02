#include "../src/core/PlaybackVoice.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <vector>

// GSP pitch mode (Docs/AI/VINTAGE-FX.md): 26041.67 Hz machine clock, 12-bit, drop/repeat, held.
namespace {
using midichopper::PlaybackVoice;

void check(const bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

constexpr double kRate = 48000.0;

struct Source {
    midichopper::SampleStoragePool pool{1U};
    midichopper::SampleStoragePool::Storage* storage = nullptr;
    PlaybackVoice::Parameters parameters;

    explicit Source(const std::uint32_t frames, const double hz)
    {
        midichopper::PadData data;
        data.sampleRate = kRate;
        data.frames = frames;
        data.stereo.resize(frames * 2U);
        for (std::uint32_t i = 0; i < frames; ++i) {
            const auto value = static_cast<float>(
                0.5 * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate));
            data.stereo[i * 2U] = value;
            data.stereo[i * 2U + 1U] = -value;
        }
        storage = pool.prepareImport(data, kRate, frames);
        check(storage != nullptr, "prepare source");
        storage->references.store(1U);
        parameters.frames = frames;
        parameters.sourceSampleRate = kRate;
        parameters.sampleRate = kRate;
    }

    std::vector<float> render(PlaybackVoice::Parameters p, const std::uint32_t count,
                              std::vector<float>* right = nullptr)
    {
        PlaybackVoice voice;
        voice.start(p, 127U, PlaybackVoice::Mode::Loop, -1, 1U);
        std::vector<float> out(count, 0.0f);
        for (auto& sample : out) {
            float l = 0.0f, r = 0.0f;
            static_cast<void>(voice.render(pool, storage, p.frames, p.sourceSampleRate, l, r));
            sample = l;
            if (right != nullptr)
                right->push_back(r);
        }
        return out;
    }
};

// Relative magnitude of `hz` in the signal (Goertzel), skipping the attack.
double magnitude(const std::vector<float>& x, const double hz, const double rate = kRate)
{
    const double w = 2.0 * std::numbers::pi * hz / rate;
    double re = 0.0, im = 0.0;
    for (std::size_t i = 4800U; i < x.size(); ++i) {
        const double window = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi *
            static_cast<double>(i - 4800U) / static_cast<double>(x.size() - 4800U));
        re += x[i] * window * std::cos(w * static_cast<double>(i));
        im -= x[i] * window * std::sin(w * static_cast<double>(i));
    }
    return std::hypot(re, im) / static_cast<double>(x.size() - 4800U);
}

void offIsBitIdentical()
{
    Source source(48000U, 1000.0);
    source.parameters.mixer.tuneSemitones = 0.37f;
    auto toggled = source.parameters;
    toggled.mixer.gsp = 1.0f;
    PlaybackVoice reference, back;
    reference.start(source.parameters, 127U, PlaybackVoice::Mode::Loop, -1, 1U);
    back.start(toggled, 127U, PlaybackVoice::Mode::Loop, -1, 1U);
    for (unsigned frame = 0U; frame < 2000U; ++frame) {
        if (frame == 100U)
            check(back.refresh(source.parameters), "GSP Off refresh keeps the voice");
        float l0 = 0, r0 = 0, l1 = 0, r1 = 0;
        static_cast<void>(reference.render(source.pool, source.storage, 48000U, kRate, l0, r0));
        static_cast<void>(back.render(source.pool, source.storage, 48000U, kRate, l1, r1));
        if (frame >= 700U) // 10 ms fade = 480 frames
            check(std::bit_cast<std::uint32_t>(l0) == std::bit_cast<std::uint32_t>(l1) &&
                      std::bit_cast<std::uint32_t>(r0) == std::bit_cast<std::uint32_t>(r1),
                  "switching GSP Off returns to the exact interpolated output");
    }
}

// Every DAC step has the same length at any host rate: no snapping to host samples.
void constantStepLengths()
{
    for (const double host : {44100.0, 48000.0, 96000.0}) {
        sms::dsp::GspDac dac;
        double previous = 0.0;
        std::size_t edges = 0U;
        for (unsigned frame = 0U; frame < 20000U; ++frame) {
            static_cast<void>(dac.process(host, [&](const double age) {
                const double at = static_cast<double>(frame) - age;
                if (edges > 1U) // the first call primes the DAC, it is not an edge
                    check(std::abs(at - previous - host / sms::dsp::kGspMachineRateHz) < 1.0e-6,
                          "every GSP step has the same length");
                previous = at;
                ++edges;
                return sms::dsp::GspFrame{};
            }));
        }
        check(edges > 5000U, "the GSP DAC keeps ticking");
    }
}

// A tone through GSP keeps its level and gains no jitter noise; content above the input
// low-pass does not fold down.
void cleanSamplingAndClock()
{
    for (const double host : {44100.0, 48000.0}) {
        Source tone(48000U, 1000.0);
        tone.parameters.sampleRate = host;
        tone.parameters.mixer.gsp = 1.0f;
        const auto out = tone.render(tone.parameters, 40000U);
        const double main = magnitude(out, 1000.0, host);
        check(main > 0.11, "GSP keeps the level of a mid tone");
        for (const double hz : {2500.0, 4300.0, 6700.0, 8900.0})
            check(magnitude(out, hz, host) < main * 0.002, "no jitter noise between the images");
        Source high(48000U, 19000.0);
        high.parameters.sampleRate = host;
        high.parameters.mixer.gsp = 1.0f;
        check(magnitude(high.render(high.parameters, 40000U), 26041.67 - 19000.0, host) < 0.006,
              "the input low-pass keeps 19 kHz from folding down");
    }
}

void aliasingUpAndDown()
{
    Source source(48000U, 10000.0);
    for (const float tune : {12.0f, -12.0f}) {
        auto off = source.parameters;
        off.mixer.tuneSemitones = tune;
        auto on = off;
        on.mixer.gsp = 1.0f;
        // Up: 20 kHz at a 26041.67 Hz clock folds to 6041.67 Hz.
        // Down: repeats make a 13020.83 Hz stored rate; 5 kHz images at 8020.83 Hz.
        const double alias = tune > 0.0f ? 6041.67 : 8020.83;
        const double wet = magnitude(source.render(on, 48000U), alias);
        const double dry = magnitude(source.render(off, 48000U), alias);
        check(wet > 0.01 && wet > 20.0 * dry, tune > 0.0f ? "pitching up with GSP aliases"
                                                          : "pitching down with GSP aliases");
    }
}

// The drum vintage model pitches by drop/repeat like the machine; the rack model keeps linear.
void drumModelDropRepeats()
{
    Source source(48000U, 3000.0);
    auto drum = source.parameters;
    drum.mixer.tuneSemitones = -5.0f;
    sms::dsp::VintageSettings drumModel;
    drumModel.model = 1.0f;
    drumModel.voicing = 5.0f; // Raw: no output filter
    drum.mixer.vintage = sms::dsp::vintageChainFromLegacy(drumModel);
    auto both = drum;
    both.mixer.gsp = 1.0f;
    const auto alone = source.render(drum, 12000U);
    const auto withFlag = source.render(both, 12000U);
    double worst = 0.0;
    for (std::size_t i = 4800U; i < alone.size(); ++i)
        worst = std::max(worst, std::abs(static_cast<double>(alone[i]) - withFlag[i]));
    check(worst < 2.0 / 2048.0, "the drum model reads like GSP without pressing GSP");
    auto rack = drum;
    drumModel.model = 2.0f;
    rack.mixer.vintage = sms::dsp::vintageChainFromLegacy(drumModel);
    auto rackGsp = rack;
    rackGsp.mixer.gsp = 1.0f;
    check(source.render(rack, 12000U) != source.render(rackGsp, 12000U),
          "the rack model keeps its linear read");
}

void globalTuneAndFlagDriveIt()
{
    Source source(48000U, 3000.0);
    auto pad = source.parameters;
    pad.mixer.gsp = 1.0f;
    pad.mixer.tuneSemitones = 7.0f;
    auto global = source.parameters;
    global.global.gsp = true;
    global.global.tuneSemitones = 7.0f;
    check(source.render(pad, 6000U) == source.render(global, 6000U),
          "global TUNE drives GSP exactly like pad TUNE; the global flag works like the pad flag");
    auto bypassed = global;
    bypassed.mixer.globalMixer = 0.0f;
    auto untuned = pad;
    untuned.mixer.tuneSemitones = 0.0f;
    check(source.render(bypassed, 6000U) == source.render(untuned, 6000U),
          "with GLOBAL MIXER off the global TUNE does not apply; global GSP still does");
}

void reverseLoopBoundsAndLiveTune()
{
    Source source(37U, 2000.0);
    for (const float reverse : {0.0f, 1.0f}) {
        auto p = source.parameters;
        p.mixer.gsp = 1.0f;
        p.mixer.reverse = reverse;
        p.playback.start = 0.2f;
        p.playback.end = 0.9f;
        p.playback.attackSeconds = 0.0f;
        PlaybackVoice voice;
        voice.start(p, 127U, PlaybackVoice::Mode::Loop, -1, 1U);
        for (unsigned frame = 0U; frame < 20000U; ++frame) {
            p.mixer.tuneSemitones = static_cast<float>(static_cast<int>(frame % 97U) - 48) * 0.5f;
            if (frame % 7U == 0U)
                check(voice.refresh(p), "live tune keeps the looping GSP voice");
            float l = 0.0f, r = 0.0f;
            check(voice.render(source.pool, source.storage, 37U, kRate, l, r), "loop keeps playing");
            check(std::isfinite(l) && std::abs(l) <= 0.75f && std::abs(l + r) < 1.0e-6f,
                  "GSP reads stay inside the source in reverse and loop");
            check(voice.position() >= 7.0 && voice.position() < 34.0, "loop bounds hold");
        }
    }
    check(sms::dsp::gspQuantize(1.0f) == 2047.0f / 2048.0f && sms::dsp::gspQuantize(-1.0f) == -1.0f &&
              sms::dsp::gspQuantize(0.0001f) == 0.0f,
          "12-bit mid-tread quantiser clamps to -2048..2047");
}
} // namespace

int main()
{
    offIsBitIdentical();
    constantStepLengths();
    cleanSamplingAndClock();
    aliasingUpAndDown();
    drumModelDropRepeats();
    globalTuneAndFlagDriveIt();
    reverseLoopBoundsAndLiveTune();
    std::cout << "GSP pitch tests passed\n";
}
