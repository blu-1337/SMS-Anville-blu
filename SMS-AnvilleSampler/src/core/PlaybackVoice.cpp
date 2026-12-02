#include "PlaybackVoice.hpp"

#include <algorithm>
#include <cmath>

namespace midichopper {

namespace {
constexpr std::uint32_t kEntropyFadeFrames = 16U; // start-offset fade-in (0.33 ms at 48 kHz)
}

void PlaybackVoice::start(const Parameters& parameters, const std::uint8_t velocity,
                          const Mode mode, const std::int16_t triggerNote,
                          const std::uint64_t order) noexcept {
    const auto& global = parameters.global;
    const auto sampleRate = parameters.sampleRate;
    const bool fresh = !playing_; // a retrigger keeps the vintage filter states
    mode_ = mode;
    holdLoop_ = parameters.mixer.holdLoop >= 0.5f;
    triggerNote_ = triggerNote;
    const auto frameCount = parameters.frames;
    const auto& mixer = parameters.mixer;
    const bool globalMixer = mixer.globalMixer >= 0.5f;
    auto playback = parameters.playback;
    if (globalMixer && global.reverse) playback = sms::dsp::mirroredRegion(playback);
    const auto startFrame = std::min(frameCount - 1U, static_cast<std::uint32_t>(
        std::floor(static_cast<double>(playback.start) * frameCount)));
    const auto endFrame = std::clamp(static_cast<std::uint32_t>(
        std::ceil(static_cast<double>(playback.end) * frameCount)), startFrame + 1U, frameCount);
    startFrame_ = startFrame;
    endFrame_ = endFrame;
    releaseFromEnd_ = false;
    noteReleased_ = false;
    chokeLeft_ = chokeTotal_ = 0U;
    velocityGain_ = static_cast<float>(velocity) / 127.0f;
    const double sourceRate = parameters.sourceSampleRate;
    reverse_ = (mixer.reverse >= 0.5f) != (globalMixer && global.reverse);
    position_ = static_cast<double>(startFrame);
    entropy_ = sms::dsp::entropyAmount(mixer.entropy, global.entropy);
    entropyHit_ = {};
    entropyGain_ = 1.0f;
    entropyPitch_ = 1.0;
    delayLeft_ = fadeLeft_ = 0U;
    noiseAmp_ = 0.0f;
    wowActive_ = false;
    wowFactor_ = 1.0;
    wowCounter_ = 0U;
    if (entropy_ > 0.0f) {
        const std::uint64_t seed = order * 0xD1B54A32D192ED03ULL ^
            static_cast<std::uint64_t>(static_cast<std::uint16_t>(triggerNote));
        entropyHit_ = sms::dsp::drawEntropyHit(seed, entropy_);
        entropyGain_ = std::pow(10.0f, entropyHit_.gainDb / 20.0f);
        entropyPitch_ = std::exp2(static_cast<double>(entropyHit_.cents) / 1200.0);
        delayLeft_ = static_cast<std::uint32_t>(entropyHit_.delayMs * 0.001 * sampleRate);
        noiseState_ = entropyHit_.noiseSeed;
        noiseAmp_ = sms::dsp::kEntropyNoise * entropy_;
        wowPhase_ = entropyHit_.wowPhase;
        wowIncrement_ = static_cast<float>(entropyHit_.wowHz * sms::dsp::kEntropyControlFrames /
                                           std::max(1.0, sampleRate));
        wowDepth_ = sms::dsp::kEntropyWowCents * entropy_ * (0.69314718f / 1200.0f);
        wowFactor_ = 1.0 + static_cast<double>(wowDepth_ * sms::dsp::entropyLfoShape(wowPhase_));
        // Start offset in playback frames (reverse is already folded in), at most 1/8 of the
        // region; loop passes restart at the region start. A short fade avoids a click.
        double offset = std::min(
            static_cast<double>(entropyHit_.offsetMs) * 0.001 * (sourceRate > 1.0 ? sourceRate : sampleRate),
            static_cast<double>(endFrame - startFrame) / 8.0);
        if (sourceRate == sampleRate) // keep a unity-rate read on whole frames (cheap direct read)
            offset = std::floor(offset);
        if (offset > 0.0) {
            position_ += offset;
            fadeLeft_ = kEntropyFadeFrames;
        }
    }
    const float gain = sms::dsp::sampleGain(mixer);
    const float pan = std::clamp(mixer.pan + (globalMixer ? global.pan : 0.0f), -1.0f, 1.0f);
    const double tuneRatio = std::exp2(
        static_cast<double>(mixer.tuneSemitones + (globalMixer ? global.tuneSemitones : 0.0f)) / 12.0);
    applyEntropyGains(gain, pan);
    dirty_ = mixer.dirty >= 0.5f || (globalMixer && global.dirty >= 0.5f);
    padFilters_.reset();
    globalFilters_.reset();
    padFilters_.configure(entropyFilters(mixer), sampleRate);
    globalFilters_.configure(entropyFilters({0.0f, 0.0f, 0.0f,
        globalMixer ? global.lowpass : 0.0f,
        globalMixer ? global.highpass : 0.0f, global.filterSlope}), sampleRate);
    step_ = (sourceRate / sampleRate) * tuneRatio;
    // Pitch and wow only where the read is already resampled: on a unity-rate read they would
    // force the full sinc kernel for a fraction of a cent (Docs/AI/ENTROPY.md).
    wowActive_ = entropy_ > 0.0f && step_ != 1.0;
    if (wowActive_)
        step_ *= entropyPitch_;
    resampler_.configure(step_);
    const float regionSeconds = static_cast<float>(endFrame - startFrame) /
        static_cast<float>((sourceRate > 1.0 ? sourceRate : sampleRate) *
                           tuneRatio);
    playback.releaseSeconds = std::min(playback.releaseSeconds, regionSeconds * 0.5f);
    envelope_.configure(sampleRate, playback);
    envelope_.noteOn();
    configureVintage(mixer.vintage, sampleRate, fresh);
    configureGsp(parameters, true);
    vintage_.trigger();
    playing_ = true;
    order_ = order;
}

bool PlaybackVoice::refresh(const Parameters& parameters) noexcept {
    const auto& global = parameters.global;
    const auto sampleRate = parameters.sampleRate;
    const auto frames = parameters.frames;
    const auto& mixer = parameters.mixer;
    const bool globalMixer = mixer.globalMixer >= 0.5f;
    auto playback = parameters.playback;
    if (globalMixer && global.reverse) playback = sms::dsp::mirroredRegion(playback);
    const bool looping = this->looping();
    if (looping) {
        // Loop turns and seam interpolation must use the latest Start, too.
        // One-shot voices keep their trigger-time Start while End stays live.
        startFrame_ = std::min(frames - 1U, static_cast<std::uint32_t>(
            std::floor(static_cast<double>(playback.start) * frames)));
    }
    endFrame_ = std::clamp(static_cast<std::uint32_t>(
        std::ceil(static_cast<double>(playback.end) * frames)),
        std::min(startFrame_ + 1U, frames), frames);
    if (position_ >= static_cast<double>(endFrame_) ||
        (looping && position_ < static_cast<double>(startFrame_))) {
        if (!looping) {
            return false;
        }
        const double length = static_cast<double>(endFrame_ - startFrame_);
        double phase = std::fmod(position_ - startFrame_, length);
        if (phase < 0.0) phase += length;
        position_ = startFrame_ + phase;
    }

    const float gain = sms::dsp::sampleGain(mixer);
    const float pan = std::clamp(mixer.pan + (globalMixer ? global.pan : 0.0f), -1.0f, 1.0f);
    const double tuneRatio = std::exp2(
        static_cast<double>(mixer.tuneSemitones + (globalMixer ? global.tuneSemitones : 0.0f)) / 12.0);
    applyEntropyGains(gain, pan);
    dirty_ = mixer.dirty >= 0.5f || (globalMixer && global.dirty >= 0.5f);
    padFilters_.configure(entropyFilters(mixer), sampleRate);
    globalFilters_.configure(entropyFilters({0.0f, 0.0f, 0.0f,
        globalMixer ? global.lowpass : 0.0f,
        globalMixer ? global.highpass : 0.0f, global.filterSlope}), sampleRate);
    const double sourceRate = parameters.sourceSampleRate;
    step_ = (sourceRate / sampleRate) * tuneRatio;
    // Pitch and wow only where the read is already resampled: on a unity-rate read they would
    // force the full sinc kernel for a fraction of a cent (Docs/AI/ENTROPY.md).
    wowActive_ = entropy_ > 0.0f && step_ != 1.0;
    if (wowActive_)
        step_ *= entropyPitch_;
    resampler_.configure(step_);
    const float regionSeconds = static_cast<float>(endFrame_ - startFrame_) /
        static_cast<float>((sourceRate > 1.0 ? sourceRate : sampleRate) *
                           tuneRatio);
    if (!noteReleased_)
        playback.releaseSeconds = std::min(playback.releaseSeconds, regionSeconds * 0.5f);
    envelope_.updateSettings(playback);
    configureVintage(mixer.vintage, sampleRate, false);
    configureGsp(parameters, false);

    const double remainingOutputFrames =
        (static_cast<double>(endFrame_) - position_) / step_;
    if (releaseFromEnd_ &&
        remainingOutputFrames > static_cast<double>(envelope_.releaseFrames())) {
        envelope_.resumeAfterAutomaticRelease();
        releaseFromEnd_ = false;
    }
    return true;
}

void PlaybackVoice::applyEntropyGains(float gain, float pan) noexcept {
    if (entropy_ > 0.0f) {
        gain *= entropyGain_;
        pan = std::clamp(pan + entropyHit_.pan, -1.0f, 1.0f);
    }
    gainLeft_ = gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
    gainRight_ = gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
}

sms::dsp::SampleMixerSettings PlaybackVoice::entropyFilters(
    const sms::dsp::SampleMixerSettings& mixer) const noexcept {
    if (entropy_ <= 0.0f || entropyHit_.tone == 0.0f)
        return mixer;
    // Only an active filter moves (a few percent of its cutoff); an open one stays open.
    auto shifted = mixer;
    if (shifted.lowpass > 0.0f)
        shifted.lowpass = std::clamp(shifted.lowpass + entropyHit_.tone, 1.0e-4f, 1.0f);
    if (shifted.highpass > 0.0f)
        shifted.highpass = std::clamp(shifted.highpass + entropyHit_.tone, 1.0e-4f, 1.0f);
    return shifted;
}

void PlaybackVoice::configureVintage(const sms::dsp::VintageSettings& settings,
                                     const double sampleRate, bool fresh) noexcept {
    if (vintageRate_ != sampleRate) {
        vintageRate_ = sampleRate;
        vintage_.prepare(sampleRate, false);
        readStep_ = static_cast<float>(1.0 / std::max(1.0, 0.01 * sampleRate));
        fresh = true;
    }
    vintage_.setTarget(settings, fresh);
    readTarget_ = sms::dsp::vintageColoursRead(settings) ? 1.0f : 0.0f; // PRE keeps the clean read
    if (fresh)
        readBlend_ = readTarget_;
}

void PlaybackVoice::configureGsp(const Parameters& parameters, const bool fresh) noexcept {
    // The drop/repeat ratio is the playback position's own speed, so both TUNE knobs drive it.
    hostRate_ = parameters.sampleRate > 1.0 ? parameters.sampleRate : 48000.0;
    if (fresh)
        gspDac_.reset();
    gspSourceRate_ = parameters.sourceSampleRate > 1.0 ? parameters.sourceSampleRate
                                                       : parameters.sampleRate;
    const bool flag = parameters.mixer.gsp >= 0.5f || parameters.global.gsp;
    const auto& vintage = parameters.mixer.vintage;
    const bool drum = sms::dsp::vintageAudible(vintage) &&
        sms::dsp::vintageModel(vintage) == sms::dsp::VintageModel::drum12;
    gspTarget_ = flag || drum ? 1.0f : 0.0f;
    // Keep the last quantiser choice while the read fades out, so switching off does not step.
    if (gspTarget_ > 0.0f || fresh)
        gspQuantize_ = flag;
    if (fresh)
        gspBlend_ = gspTarget_;
}

bool PlaybackVoice::release(const sms::dsp::SamplePlaybackSettings& playback) noexcept {
    if (noteReleased_)
        return false;
    releaseFromEnd_ = false;
    noteReleased_ = true;
    // Hold mode's note-off release is independent of its per-pass end fade.
    envelope_.updateSettings(playback);
    envelope_.noteOff(true);
    if (!envelope_.active()) {
        playing_ = false;
        return true;
    }
    return false;
}

void PlaybackVoice::reset() noexcept {
    playing_ = false;
    chokeLeft_ = 0U;
    order_ = 0;
    envelope_.reset();
}

void PlaybackVoice::hardStop() noexcept {
    playing_ = false;
    chokeLeft_ = 0U;
    triggerNote_ = -1;
    order_ = 0;
    releaseFromEnd_ = false;
    envelope_.reset();
}

void PlaybackVoice::redirect(const std::uint32_t frames, const bool reverse) noexcept {
    if (!playing_ || reverse_ == reverse)
        return;
    if (frames == 0U) return;
    const auto start = frames - endFrame_;
    const auto end = frames - startFrame_;
    double position = static_cast<double>(frames) - 1.0 - position_;
    if (mode_ == Mode::OneShot) {
        position = std::clamp(position, static_cast<double>(start),
                             static_cast<double>(end - 1U));
    } else {
        const double length = static_cast<double>(end - start);
        double phase = std::fmod(position - start, length);
        if (phase < 0.0) phase += length;
        position = start + phase;
    }
    startFrame_ = start;
    endFrame_ = end;
    position_ = position;
    reverse_ = reverse;
    // Continue the current envelope, including an existing release. A turn is
    // neither a new note nor a reason to resume a completed automatic fade.
    releaseFromEnd_ = false;
}

bool PlaybackVoice::render(const SampleStoragePool& pool,
    const SampleStoragePool::Storage* storage, const std::uint32_t frameCount,
    const double sourceSampleRate, float& outL, float& outR) noexcept {
    const auto n = std::min(frameCount, endFrame_);
    const bool looping = this->looping();
    if (n == 0 || (!envelope_.active() && (!looping || noteReleased_))) {
        playing_ = false;
        return false;
    }
    if (delayLeft_ != 0U) { // ENTROPY trigger delay: silent, nothing advances
        if (chokeLeft_ != 0U) {
            hardStop();
            return false;
        }
        --delayLeft_;
        return true;
    }
    bool chokeFinished = false;
    const auto pos = position_;
    // The cursor, cut points and envelope use left-to-right playback
    // coordinates. Reverse virtually flips the full source before trimming.
    const auto i = static_cast<std::uint32_t>(pos);
    if (i >= n) { playing_ = false; return false; }
    const auto j = (i + 1U < n) ? i + 1U : looping ? startFrame_ : i;
    const auto frac = static_cast<float>(pos - static_cast<double>(i));
    const auto sourceFrame = [&](const std::uint32_t index) noexcept {
        return reverse_ ? frameCount - 1U - index : index;
    };
    const double step = step_;
    const double remainingOutputFrames = (static_cast<double>(n) - pos) / step;
    if (!noteReleased_ && !envelope_.releasing() && envelope_.releaseFrames() > 0U &&
        remainingOutputFrames <= static_cast<double>(envelope_.releaseFrames())) {
        envelope_.noteOff();
        releaseFromEnd_ = true;
    }
    const float envelopeGain = envelope_.next();
    float voiceGain = velocityGain_ * envelopeGain;
    if (chokeLeft_ != 0U) {
        voiceGain *= static_cast<float>(chokeLeft_) / static_cast<float>(chokeTotal_);
        if (--chokeLeft_ == 0U)
            chokeFinished = true;
    }
    if (fadeLeft_ != 0U) {
        voiceGain *= 1.0f - static_cast<float>(fadeLeft_) / static_cast<float>(kEntropyFadeFrames + 1U);
        --fadeLeft_;
    }
    float sampleL = 0.0f, sampleR = 0.0f;
    const bool gspRead = gspBlend_ > 0.0f || gspTarget_ > 0.0f;
    const bool normalRead = gspBlend_ < 1.0f || gspTarget_ < 1.0f;
    if (!normalRead) {
        readBlend_ = readTarget_; // the vintage read fade has nothing to fade while GSP owns the read
    } else if (dirty_) {
        const auto sourceRate = sourceSampleRate;
        const auto sourceI = sourceFrame(sms::dsp::dirtySourceFrame(i, sourceRate));
        const auto sourceJ = sourceFrame(sms::dsp::dirtySourceFrame(j, sourceRate));
        const float first = sms::dsp::dirtyMono(
            pool.sample(storage, sourceI, 0U), pool.sample(storage, sourceI, 1U));
        const float second = sms::dsp::dirtyMono(
            pool.sample(storage, sourceJ, 0U), pool.sample(storage, sourceJ, 1U));
        sampleL = sampleR = first * (1.0f - frac) + second * frac;
    } else {
        SampleStoragePool::StereoReader reader{pool, storage};
        const bool linear = readBlend_ > 0.0f || readTarget_ > 0.0f;
        const bool sinc = readBlend_ < 1.0f || readTarget_ < 1.0f;
        sampleL = sampleR = 0.0f;
        if (sinc) {
            const auto sample = resampler_.read(pos, startFrame_, n, looping,
                [&](const std::uint32_t index) noexcept {
                    const auto raw = sourceFrame(index);
                    const auto stereo = reader(raw);
                    return sms::dsp::StereoFrame{stereo[0], stereo[1]};
                });
            sampleL = sample.left;
            sampleR = sample.right;
        }
        if (linear) {
            // Vintage read: 2-tap linear, so pitched playback keeps its aliasing.
            const auto first = reader(sourceFrame(i));
            const auto second = reader(sourceFrame(j));
            const float linearL = first[0] + (second[0] - first[0]) * frac;
            const float linearR = first[1] + (second[1] - first[1]) * frac;
            if (!sinc) {
                sampleL = linearL;
                sampleR = linearR;
            } else {
                sampleL += readBlend_ * (linearL - sampleL);
                sampleR += readBlend_ * (linearR - sampleR);
            }
            if (readBlend_ != readTarget_)
                readBlend_ = readTarget_ > readBlend_ ? std::min(readBlend_ + readStep_, 1.0f)
                                                      : std::max(readBlend_ - readStep_, 0.0f);
        }
    }
    if (gspRead) {
        // Positions are in playback coordinates (reverse is already folded in) and the stored
        // sample grid starts at the region start, afresh on every loop pass.
        SampleStoragePool::StereoReader reader{pool, storage};
        const auto first = static_cast<long long>(startFrame_);
        const auto length = static_cast<long long>(n) - first;
        const auto read = [&](long long index) noexcept {
            if (looping && length > 0) // the input filter sees the loop as continuous
                index = first + ((index - first) % length + length) % length;
            else
                index = std::clamp(index, first, static_cast<long long>(n) - 1);
            const auto stereo = reader(sourceFrame(static_cast<std::uint32_t>(index)));
            return sms::dsp::GspFrame{stereo[0], stereo[1]};
        };
        const double perMachine = gspSourceRate_ / sms::dsp::kGspMachineRateHz;
        const auto held = gspDac_.process(hostRate_, [&](const double age) noexcept {
            double elapsed = pos - static_cast<double>(first) - age * step;
            if (elapsed < 0.0)
                elapsed = looping ? elapsed + static_cast<double>(length) : 0.0;
            // Drop/repeat: the last stored sample at or before the playback position.
            const double stored = std::floor(std::max(elapsed, 0.0) / perMachine + 1.0e-6);
            auto frame = sms::dsp::gspSample(static_cast<double>(first) + stored * perMachine,
                                             gspSourceRate_, read);
            if (gspQuantize_)
                frame = {sms::dsp::gspQuantize(frame.left), sms::dsp::gspQuantize(frame.right)};
            return frame;
        });
        float gspL = held.left;
        float gspR = held.right;
        if (dirty_)
            gspL = gspR = sms::dsp::dirtyMono(gspL, gspR); // DIRTY keeps its mono fold
        if (!normalRead) {
            sampleL = gspL;
            sampleR = gspR;
        } else {
            sampleL += gspBlend_ * (gspL - sampleL);
            sampleR += gspBlend_ * (gspR - sampleR);
        }
        if (gspBlend_ != gspTarget_)
            gspBlend_ = gspTarget_ > gspBlend_ ? std::min(gspBlend_ + readStep_, 1.0f)
                                               : std::max(gspBlend_ - readStep_, 0.0f);
    } else {
        gspDac_.reset();
    }
    vintage_.process(sampleL, sampleR); // first on the pad; exact bypass when Off
    padFilters_.process(sampleL, sampleR);
    globalFilters_.process(sampleL, sampleR);
    if (noiseAmp_ != 0.0f) { // ENTROPY noise floor, gated by the envelope through voiceGain
        sampleL += sms::dsp::entropyNoise(noiseState_) * noiseAmp_;
        sampleR += sms::dsp::entropyNoise(noiseState_) * noiseAmp_;
    }
    outL += sampleL * voiceGain * gainLeft_;
    outR += sampleR * voiceGain * gainRight_;
    if (wowActive_) {
        position_ += step * wowFactor_;
        if (++wowCounter_ >= sms::dsp::kEntropyControlFrames) {
            wowCounter_ = 0U;
            wowPhase_ += wowIncrement_;
            if (wowPhase_ >= 1.0f) wowPhase_ -= 1.0f;
            wowFactor_ = 1.0 + static_cast<double>(wowDepth_ * sms::dsp::entropyLfoShape(wowPhase_));
        }
    } else {
        position_ += step;
    }
    const bool reachedEnd = position_ >= n;
    if (looping && reachedEnd) {
        position_ = startFrame_ + std::fmod(
            position_ - startFrame_,
            static_cast<double>(n - startFrame_));
        if (!noteReleased_) {
            envelope_.noteOn();
            releaseFromEnd_ = false;
        }
    }
    if ((!looping && reachedEnd) || (!envelope_.active() && (!looping || noteReleased_))) {
        playing_ = false;
    }
    if (chokeFinished) {
        hardStop();
        return false;
    }
    return playing_;
}

} // namespace midichopper
