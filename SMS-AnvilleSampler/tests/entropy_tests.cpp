#include "../src/core/PlaybackVoice.hpp"
#include "../src/core/SamplerEngine.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <numbers>
#include <vector>

// ENTROPY (Docs/AI/ENTROPY.md): bounds, determinism, amount 0 bit-identity, delay/offset
// behaviour, the noise floor, and a CPU print (16 voices, off vs 100 %).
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

    Source(const std::uint32_t frames, const bool silent)
    {
        midichopper::PadData data;
        data.sampleRate = kRate;
        data.frames = frames;
        data.stereo.resize(frames * 2U);
        for (std::uint32_t i = 0; i < frames; ++i) {
            const auto value = silent ? 0.0f : static_cast<float>(
                0.5 * std::sin(2.0 * std::numbers::pi * 220.0 * static_cast<double>(i) / kRate));
            data.stereo[i * 2U] = value;
            data.stereo[i * 2U + 1U] = -0.5f * value;
        }
        storage = pool.prepareImport(data, kRate, frames);
        check(storage != nullptr, "prepare source");
        storage->references.store(1U);
        parameters.frames = frames;
        parameters.sourceSampleRate = kRate;
        parameters.sampleRate = kRate;
    }

    bool step(PlaybackVoice& voice, float& l, float& r)
    {
        l = r = 0.0f;
        return voice.render(pool, storage, parameters.frames, parameters.sourceSampleRate, l, r);
    }

    std::vector<float> render(const PlaybackVoice::Parameters& p, const std::uint32_t count,
                              const std::uint64_t order, const std::int16_t note = -1,
                              const PlaybackVoice::Mode mode = PlaybackVoice::Mode::OneShot)
    {
        PlaybackVoice voice;
        voice.start(p, 100U, mode, note, order);
        std::vector<float> out;
        out.reserve(count * 2U);
        for (std::uint32_t i = 0; i < count; ++i) {
            float l = 0.0f, r = 0.0f;
            static_cast<void>(voice.render(pool, storage, p.frames, p.sourceSampleRate, l, r));
            out.push_back(l);
            out.push_back(r);
        }
        return out;
    }
};

bool sameBits(const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

void drawnValuesStayInBounds()
{
    using namespace sms::dsp;
    for (const float amount : {1.0f, 0.5f, 0.1f}) {
        for (std::uint64_t seed = 0; seed < 20000U; ++seed) {
            const auto h = drawEntropyHit(seed * 7919U, amount);
            check(std::abs(h.gainDb) <= kEntropyGainDb * amount, "gain within +-0.5 dB x amount");
            check(std::abs(h.cents) <= kEntropyCents * amount, "pitch within +-3 cents x amount");
            check(h.delayMs >= 0.0f && h.delayMs <= kEntropyDelayMs * amount, "delay within 0-3 ms x amount");
            check(h.offsetMs >= 0.0f && h.offsetMs <= kEntropyOffsetMs * amount, "offset within 0-1.5 ms x amount");
            check(std::abs(h.tone) <= kEntropyTone * amount, "tone shift within a few percent x amount");
            check(std::abs(h.pan) <= kEntropyPan * amount, "pan within +-3 % x amount");
            check(h.wowHz >= 0.3f && h.wowHz <= 0.8f && h.wowPhase >= 0.0f && h.wowPhase < 1.0f,
                  "wow rate and phase stay in range");
            check((h.noiseSeed & 1U) == 1U, "noise seed is never zero");
        }
    }
    const auto zero = drawEntropyHit(12345U, 0.0f);
    check(zero.gainDb == 0.0f && zero.cents == 0.0f && zero.delayMs == 0.0f && zero.offsetMs == 0.0f &&
              zero.tone == 0.0f && zero.pan == 0.0f, "amount 0 draws nothing audible");
    for (int i = 0; i <= 1000; ++i) {
        const float shape = entropyLfoShape(static_cast<float>(i) / 1000.0f);
        check(shape >= -1.0f && shape <= 1.0f, "LFO shape stays within -1..1");
    }
    std::uint32_t state = 1U;
    for (int i = 0; i < 100000; ++i) {
        const float n = entropyNoise(state);
        check(n >= -1.0f && n < 1.0f, "noise stays within -1..1");
    }
    check(entropyAmount(0.7f, 0.6f) == 1.0f && entropyAmount(0.2f, 0.3f) == 0.5f &&
              entropyAmount(-1.0f, 0.25f) == 0.0f && entropyAmount(NAN, 0.25f) == 0.25f,
          "effective amount = clamp(pad + global, 0, 1)");
    check(parseEntropyAmount("0.25") == 0.25f && parseEntropyAmount("") == 0.0f &&
              parseEntropyAmount(nullptr) == 0.0f && parseEntropyAmount("x") == 0.0f &&
              parseEntropyAmount("0.5x") == 0.0f && parseEntropyAmount("nan") == 0.0f &&
              parseEntropyAmount("3") == 1.0f, "global state text decodes 0 unless valid");
}

void drawsAreDeterministic()
{
    const auto a = sms::dsp::drawEntropyHit(42U, 1.0f);
    const auto b = sms::dsp::drawEntropyHit(42U, 1.0f);
    const auto c = sms::dsp::drawEntropyHit(43U, 1.0f);
    check(std::memcmp(&a, &b, sizeof(a)) == 0, "a fixed seed draws the same values");
    check(a.gainDb != c.gainDb && a.delayMs != c.delayMs, "another seed draws other values");
    Source source(48000U, false);
    auto p = source.parameters;
    p.mixer.entropy = 1.0f;
    check(sameBits(source.render(p, 4000U, 9U, 36), source.render(p, 4000U, 9U, 36)),
          "a voice with a fixed order and note renders identically");
    check(!sameBits(source.render(p, 4000U, 9U, 36), source.render(p, 4000U, 10U, 36)),
          "consecutive hits differ");
}

void amountZeroIsBitIdentical()
{
    for (const bool tuned : {false, true}) {
        Source source(24000U, false);
        auto p = source.parameters;
        if (tuned) {
            p.mixer.tuneSemitones = 0.37f;
            p.mixer.lowpass = 0.3f;
        }
        const auto reference = source.render(p, 30000U, 1U);
        // Other orders and notes seed other draws; at amount 0 nothing is drawn or applied.
        check(sameBits(reference, source.render(p, 30000U, 77U, 60)),
              "amount 0 output does not depend on the voice order or note");
        auto explicitZero = p;
        explicitZero.mixer.entropy = 0.0f;
        explicitZero.global.entropy = 0.0f;
        check(sameBits(reference, source.render(explicitZero, 30000U, 5U, 12)),
              "amount 0 renders bit-identically");
        auto negative = p;
        negative.mixer.entropy = 0.0f;
        negative.global.entropy = -1.0f; // clamps to 0
        check(sameBits(reference, source.render(negative, 30000U, 3U)), "a negative sum clamps to 0");
        PlaybackVoice voice;
        voice.start(p, 100U, PlaybackVoice::Mode::OneShot, -1, 8U);
        check(voice.entropyAmount() == 0.0f && voice.entropyDelayFrames() == 0U &&
                  voice.position() == 0.0, "amount 0: no delay and no start offset");
    }
    Source silent(24000U, true);
    for (const float sample : silent.render(silent.parameters, 20000U, 4U))
        check(sample == 0.0f, "amount 0 adds no noise floor");
}

void delayOffsetAndNoise()
{
    Source source(48000U, false);
    auto p = source.parameters;
    p.global.entropy = 1.0f; // global applies to every pad
    std::uint32_t maxDelay = 0U;
    for (std::uint64_t order = 1U; order < 400U; ++order) {
        PlaybackVoice voice;
        voice.start(p, 100U, PlaybackVoice::Mode::OneShot, 36, order);
        const auto delay = voice.entropyDelayFrames();
        maxDelay = std::max(maxDelay, delay);
        check(delay <= 144U, "trigger delay at most 3 ms");
        const double offset = voice.position();
        check(offset >= 0.0 && offset <= 72.0 && offset == std::floor(offset),
              "unity-rate start offset: whole frames, at most 1.5 ms");
        float l = 0.0f, r = 0.0f;
        for (std::uint32_t i = 0; i < delay; ++i) {
            check(source.step(voice, l, r) && l == 0.0f && r == 0.0f, "the delay is silent");
            check(voice.position() == offset, "nothing advances during the delay");
        }
        static_cast<void>(source.step(voice, l, r));
        check(voice.position() == offset + 1.0, "unity pads keep a unity step (no pitch, no wow)");
    }
    check(maxDelay > 100U, "delays use most of the 0-3 ms range");

    // A short region limits the offset to an eighth of it.
    auto shortRegion = p;
    shortRegion.playback.end = 160.0f / 48000.0f;
    for (std::uint64_t order = 1U; order < 100U; ++order) {
        PlaybackVoice voice;
        voice.start(shortRegion, 100U, PlaybackVoice::Mode::OneShot, -1, order);
        check(voice.position() <= 20.0, "the offset stays within an eighth of the region");
    }

    // Note-off and choke during the delay.
    std::uint64_t delayed = 1U;
    for (;; ++delayed) {
        PlaybackVoice probe;
        probe.start(p, 100U, PlaybackVoice::Mode::Hold, 36, delayed);
        if (probe.entropyDelayFrames() > 20U) break;
    }
    {
        PlaybackVoice voice;
        voice.start(p, 100U, PlaybackVoice::Mode::Hold, 36, delayed);
        float l = 0.0f, r = 0.0f;
        static_cast<void>(source.step(voice, l, r));
        const bool stopped = voice.release(p.playback);
        int frames = 0;
        bool active = !stopped;
        while (active && frames < 48000) {
            active = source.step(voice, l, r);
            ++frames;
        }
        check(!active && !voice.playing(), "a note-off during the delay still ends the voice");
    }
    {
        PlaybackVoice voice;
        voice.start(p, 100U, PlaybackVoice::Mode::Hold, 36, delayed);
        voice.choke(48U);
        float l = 0.0f, r = 0.0f;
        check(!source.step(voice, l, r) && !voice.playing(), "a choke during the delay stops at once");
    }

    // Noise floor: below -80 dBFS, present only while the voice sounds.
    Source silent(9600U, true);
    auto quiet = silent.parameters;
    quiet.mixer.entropy = 1.0f;
    PlaybackVoice voice;
    voice.start(quiet, 127U, PlaybackVoice::Mode::OneShot, -1, 3U);
    float peak = 0.0f;
    float l = 0.0f, r = 0.0f;
    int frames = 0;
    while (silent.step(voice, l, r) && frames < 20000) {
        peak = std::max({peak, std::abs(l), std::abs(r)});
        ++frames;
    }
    check(peak > 0.0f && peak <= 1.0e-4f * 1.06f, "noise floor at or below -80 dBFS at 100 %");
    check(!voice.playing(), "the noise stops with the voice");
}

void engineGlobalAmount()
{
    midichopper::SamplerEngine engine;
    check(engine.globalEntropy() == 0.0f, "global ENTROPY defaults to 0");
    engine.setGlobalEntropy(0.4f);
    check(engine.globalEntropy() == 0.4f, "global ENTROPY stores its amount");
    engine.setGlobalEntropy(9.0f);
    check(engine.globalEntropy() == 1.0f, "global ENTROPY clamps to 1");
    engine.setGlobalEntropy(NAN);
    check(engine.globalEntropy() == 0.0f, "a non-finite global ENTROPY is 0");
}

double nanosPerVoiceFrame(Source& source, const PlaybackVoice::Parameters& p)
{
    constexpr int kVoices = 16;
    constexpr std::uint32_t kFrames = 48000U * 4U;
    std::vector<PlaybackVoice> voices(kVoices);
    double best = 1.0e30;
    for (int pass = 0; pass < 3; ++pass) {
        for (int v = 0; v < kVoices; ++v)
            voices[static_cast<std::size_t>(v)].start(p, 100U, PlaybackVoice::Mode::Loop, -1,
                                                      static_cast<std::uint64_t>(v + 1));
        float sink = 0.0f;
        const auto begin = std::chrono::steady_clock::now();
        for (std::uint32_t i = 0; i < kFrames; ++i) {
            float l = 0.0f, r = 0.0f;
            for (auto& voice : voices)
                static_cast<void>(voice.render(source.pool, source.storage, p.frames,
                                               p.sourceSampleRate, l, r));
            sink += l + r;
        }
        const auto elapsed = std::chrono::duration<double, std::nano>(
            std::chrono::steady_clock::now() - begin).count();
        if (sink == 12345.678f) std::cout << ""; // keep the work
        best = std::min(best, elapsed / (static_cast<double>(kFrames) * kVoices));
    }
    return best;
}

void cpuPrint()
{
    Source source(48000U, false);
    const auto print = [&](const char* name, PlaybackVoice::Parameters off) {
        auto on = off;
        on.mixer.entropy = 1.0f;
        const double a = nanosPerVoiceFrame(source, off);
        const double b = nanosPerVoiceFrame(source, on);
        std::cout << "entropy CPU " << name << ": off " << a << " ns, 100% " << b
                  << " ns per voice-frame (16 voices, loop)\n";
    };
    auto unity = source.parameters;
    print("unity read", unity);
    auto tuned = unity;
    tuned.mixer.tuneSemitones = 0.5f; // sinc read: pitch + wow applied
    print("tuned (sinc) read", tuned);
    auto filtered = unity;
    filtered.mixer.lowpass = 0.4f;
    print("unity + LP filter", filtered);
    // What pitch/wow would cost on a unity pad: a 0.01-cent tune forces the sinc kernel.
    auto forced = unity;
    forced.mixer.tuneSemitones = 0.0001f;
    std::cout << "entropy CPU reference: unity read " << nanosPerVoiceFrame(source, unity)
              << " ns vs forced sinc " << nanosPerVoiceFrame(source, forced) << " ns\n";
}
} // namespace

int main()
{
    drawnValuesStayInBounds();
    drawsAreDeterministic();
    amountZeroIsBitIdentical();
    delayOffsetAndNoise();
    engineGlobalAmount();
    cpuPrint();
    std::cout << "entropy tests passed\n";
    return 0;
}
