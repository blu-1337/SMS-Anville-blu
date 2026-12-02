#pragma once

#include "SampleStoragePool.hpp"
#include "DSP/AdsrEnvelope.hpp"
#include "DSP/ColorEffects.hpp"
#include "DSP/Entropy.hpp"
#include "DSP/GspPitch.hpp"
#include "DSP/SampleMixerSettings.hpp"
#include "DSP/SamplePlaybackSettings.hpp"
#include "DSP/SincResampler.hpp"
#include "DSP/VintageChain.hpp"
#include "DSP/VintageProcessor.hpp"

#include <cstdint>

namespace midichopper {

/** Audio-owner DSP runtime for one pad. Storage and publication belong to the engine. */
class PlaybackVoice {
public:
    enum class Mode : std::uint8_t { OneShot, Hold, Loop };
    struct GlobalSettings {
        float pan = 0.0f;
        float tuneSemitones = 0.0f;
        float lowpass = 0.0f;
        float highpass = 0.0f;
        float filterSlope = 0.0f;
        float dirty = 0.0f;
        bool reverse = false;
        bool gsp = false; // global GSP: applies to every pad, not gated by GLOBAL MIXER
        float entropy = 0.0f; // global ENTROPY 0..1, added to the pad's own; not gated by GLOBAL MIXER
    };
    struct Parameters {
        std::uint32_t frames = 0;
        double sourceSampleRate = 48000.0;
        double sampleRate = 48000.0;
        sms::dsp::SamplePlaybackSettings playback;
        sms::dsp::SampleMixerSettings mixer;
        GlobalSettings global;
    };

    /** The engine supplies non-empty source frames and sanitized settings. */
    void start(const Parameters& parameters, std::uint8_t velocity, Mode mode,
               std::int16_t triggerNote, std::uint64_t order) noexcept;
    /** Requires an active voice and non-empty source frames. False asks the
     * engine to hard-stop its pad and clear audition ownership. */
    [[nodiscard]] bool refresh(const Parameters& parameters) noexcept;
    /** True reports a stop that the engine must publish, including an idle envelope. */
    [[nodiscard]] bool release(const sms::dsp::SamplePlaybackSettings& playback) noexcept;
    void redirect(std::uint32_t frames, bool reverse) noexcept;
    /** Requires an active voice and its matching immutable storage/metadata.
     * Adds to the existing mix in pad order; returns whether the voice remains active. */
    [[nodiscard]] bool render(const SampleStoragePool& pool,
        const SampleStoragePool::Storage* storage, std::uint32_t frames,
        double sourceSampleRate, float& left, float& right) noexcept;

    /** Rate reconfiguration suspends playback without resetting its DSP/ownership. */
    void suspend() noexcept { playing_ = false; }
    /** Capture/clear/reset only reset activity, age, and the envelope. */
    void reset() noexcept;
    void hardStop() noexcept;
    /** Fades the voice linearly to silence over `frames`, then frees it (choke groups). */
    void choke(std::uint32_t frames) noexcept
    {
        if (playing_ && chokeLeft_ == 0U && frames != 0U)
            chokeLeft_ = chokeTotal_ = frames;
    }
    [[nodiscard]] bool choking() const noexcept { return chokeLeft_ != 0U; }

    [[nodiscard]] bool looping() const noexcept
    { return mode_ == Mode::Loop || (mode_ == Mode::Hold && holdLoop_); }
    [[nodiscard]] bool playing() const noexcept { return playing_; }
    /** 0 = sinc read, 1 = vintage linear read (tests). */
    [[nodiscard]] float vintageReadBlend() const noexcept { return readBlend_; }
    [[nodiscard]] Mode mode() const noexcept { return mode_; }
    [[nodiscard]] std::int16_t triggerNote() const noexcept { return triggerNote_; }
    [[nodiscard]] bool reverse() const noexcept { return reverse_; }
    [[nodiscard]] std::uint64_t order() const noexcept { return order_; }
    [[nodiscard]] double position() const noexcept { return position_; }
    /** ENTROPY (tests): the effective amount and the values drawn at the last note-on. */
    [[nodiscard]] float entropyAmount() const noexcept { return entropy_; }
    [[nodiscard]] const sms::dsp::EntropyHit& entropyHit() const noexcept { return entropyHit_; }
    [[nodiscard]] std::uint32_t entropyDelayFrames() const noexcept { return delayLeft_; }

private:
    bool playing_ = false;
    Mode mode_ = Mode::OneShot;
    std::int16_t triggerNote_ = -1; // MIDI ownership survives bank/mapping changes; -1 for auditions.
    bool reverse_ = false; // latched at trigger; local mixer edits affect the next voice
    std::uint64_t order_ = 0;
    double position_ = 0.0;
    double step_ = 1.0;
    std::uint32_t startFrame_ = 0;
    std::uint32_t endFrame_ = 0;
    std::uint32_t chokeLeft_ = 0;
    std::uint32_t chokeTotal_ = 0;
    bool releaseFromEnd_ = false;
    bool noteReleased_ = false;
    bool holdLoop_ = false; // latched at trigger: Hold mode wraps while held
    float velocityGain_ = 1.0f;
    float gainLeft_ = 1.0f;
    float gainRight_ = 1.0f;
    bool dirty_ = false;
    sms::dsp::SincResampler resampler_;
    sms::dsp::ColorFilters padFilters_;
    sms::dsp::ColorFilters globalFilters_;
    sms::dsp::AdsrEnvelope envelope_;
    // Pad vintage FX, first on the pad. While the rack model is on, the read is a 2-tap
    // linear read (pitched playback keeps its aliasing; the drum model drop/repeats, below); readBlend_ crossfades
    // the sinc and linear reads over 10 ms so a live model change does not click.
    void configureVintage(const sms::dsp::VintageChain& settings, double sampleRate,
                          bool fresh) noexcept;
    sms::dsp::VintageChainProcessor vintage_;
    double vintageRate_ = 0.0;
    float readBlend_ = 0.0f;  // 0 = sinc read, 1 = linear read
    float readTarget_ = 0.0f;
    float readStep_ = 1.0f / 480.0f;
    // GSP pitch mode (global OR pad), or the pad's drum vintage model, replaces the interpolating read; computed from the
    // position and a fixed-rate DAC clock (Common-Src/DSP/GspPitch.hpp). gspBlend_ fades a live toggle over 10 ms.
    void configureGsp(const Parameters& parameters, bool fresh) noexcept;
    float gspBlend_ = 0.0f;  // 0 = normal read, 1 = GSP read
    float gspTarget_ = 0.0f;
    bool gspQuantize_ = false; // GSP flag on; the drum model alone quantises by its own Bits
    sms::dsp::GspDac gspDac_;
    double hostRate_ = 48000.0;
    double gspSourceRate_ = 48000.0;
    // ENTROPY (Common-Src/DSP/Entropy.hpp): drawn once per note-on from a SplitMix64 seeded by
    // the voice order; nothing is drawn or applied at amount 0 (bit-identical output).
    void applyEntropyGains(float gain, float pan) noexcept;
    [[nodiscard]] sms::dsp::SampleMixerSettings entropyFilters(
        const sms::dsp::SampleMixerSettings& mixer) const noexcept;
    float entropy_ = 0.0f;
    sms::dsp::EntropyHit entropyHit_{};
    float entropyGain_ = 1.0f;
    double entropyPitch_ = 1.0;   // applied only when the read is already resampled
    std::uint32_t delayLeft_ = 0; // trigger delay: output frames still silent
    std::uint32_t fadeLeft_ = 0;  // start-offset fade-in
    std::uint32_t noiseState_ = 1U;
    float noiseAmp_ = 0.0f;
    bool wowActive_ = false;
    float wowPhase_ = 0.0f;
    float wowIncrement_ = 0.0f;   // per control block
    float wowDepth_ = 0.0f;       // ratio deviation
    double wowFactor_ = 1.0;
    std::uint32_t wowCounter_ = 0;
};

} // namespace midichopper
