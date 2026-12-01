#include "SamplerEngine.hpp"
#include "PadFingerprint.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

namespace midichopper {
namespace {
constexpr float kSilence = 0.0f;
constexpr auto kSampleBlockFrames = SampleStoragePool::kBlockFrames;
constexpr std::uint32_t clampPad(std::uint32_t p) noexcept { return p < kPadCount ? p : kPadCount; }
constexpr std::uint32_t poolBlocks(const std::uint32_t captureFrames) noexcept {
    // Leave room for the partially filled final blocks created by splitting a
    // pool-length recording across all pads in one bank.
    return std::max(kPadCount, kPadsPerBank *
        ((captureFrames + kSampleBlockFrames - 1U) / kSampleBlockFrames) +
        kPadsPerBank);
}
/** Releases a pinned source after an unlocked scan; collection stays on the control mutex. */
struct SourceRelease {
    SampleStoragePool::Storage* storage;
    explicit SourceRelease(SampleStoragePool::Storage* pinned) noexcept : storage(pinned) {}
    SourceRelease(const SourceRelease&) = delete;
    SourceRelease& operator=(const SourceRelease&) = delete;
    ~SourceRelease() { storage->references.fetch_sub(1U, std::memory_order_release); }
};
}

SamplerEngine::SamplerEngine(double sampleRate, double maxRecordSeconds)
    : sample_rate_(std::isfinite(sampleRate) && sampleRate > 1.0 ? sampleRate : 48000.0),
      capture_rate_(std::min(sample_rate_, kMaximumStoredSampleRate)),
      max_record_seconds_(maxRecordSeconds > 0.0 ? maxRecordSeconds : 0.0),
      total_blocks_(max_record_seconds_ > 0.0 ? poolBlocks(static_cast<std::uint32_t>(
          std::max(1.0, std::ceil(capture_rate_ * max_record_seconds_)))) :
          std::numeric_limits<std::uint32_t>::max() / kSampleBlockFrames),
      max_frames_(max_record_seconds_ > 0.0 ? total_blocks_ * kSampleBlockFrames : kMaximumPadFrames),
      storagePool_(max_record_seconds_ > 0.0 ? total_blocks_ : 0U, capture_rate_),
      ringCapacityFrames_(static_cast<std::uint32_t>(std::max(1.0, std::ceil(sample_rate_ * 0.1)))),
      ring_(static_cast<std::size_t>(ringCapacityFrames_) * 2U, 0.0f),
      recordPeakHistory_(static_cast<std::size_t>(std::ceil(capture_rate_ * 0.1)) + 2U, 0.0f) {
    captureResampler_.configure(sample_rate_, capture_rate_);
    for (auto& p : pads_) p.sourceSampleRate = capture_rate_;
    setSettings(settings_);
    setGlobalVintage({});
    for (auto& bus : busVintage_) bus.prepare(sample_rate_, true);
    preamp_.prepare(sample_rate_);
}

void SamplerEngine::setSampleRate(double sampleRate) {
    const std::lock_guard lock(storageControlMutex_);
    if (!std::isfinite(sampleRate) || sampleRate <= 1.0 || sampleRate == sample_rate_) return;

    struct RestoreDispatcher {
        SamplerEngine& engine;
        decltype(controlDispatch_) previous;
        ~RestoreDispatcher() { engine.controlDispatch_ = previous; }
    } restore{*this, controlDispatch_};
    controlDispatch_ = nullptr;
    applyPendingState();
    stopChopPreview();
    stopSourcePreview();

    // A host may change rate while keeping the same plug-in instance. Preserve
    // completed pads and only grow the shared pool when the new rate needs
    // more room; shrinking it could truncate restored material.
    if (activePad_ >= 0) {
        finishRecord(static_cast<std::uint32_t>(activePad_));
        activePad_ = -1;
    }
    const double captureRate = std::min(sampleRate, kMaximumStoredSampleRate);
    if (max_record_seconds_ == 0.0)
        storagePool_.setCaptureSampleRate(captureRate);
    const auto requiredFrames = static_cast<std::uint32_t>(
        std::max(1.0, std::ceil(captureRate * max_record_seconds_)));
    const auto requiredBlocks = max_record_seconds_ > 0.0 ? poolBlocks(requiredFrames) : total_blocks_;
    if (requiredBlocks > total_blocks_) {
        std::array<PadData, kPadCount> snapshots;
        std::array<sms::dsp::SamplePlaybackSettings, kPadCount> playbackSettings;
        std::array<sms::dsp::SampleMixerSettings, kPadCount> mixerSettings;
        std::array<bool, kPadCount> occupied{};
        std::array<std::uint64_t, kPadCount> provenance{};
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
            occupied[pad] = pads_[pad].occupied.load(std::memory_order_acquire);
            if (occupied[pad]) {
                if (pads_[pad].storage)
                    provenance[pad] = pads_[pad].storage->provenance.load(std::memory_order_acquire);
                static_cast<void>(exportPad(pad, snapshots[pad]));
                playbackSettings[pad] = padPlaybackSettings(pad);
                mixerSettings[pad] = padMixerSettings(pad);
            }
        }

        total_blocks_ = requiredBlocks;
        max_frames_ = total_blocks_ * kSampleBlockFrames;
        for (auto& pad : pads_) {
            if (pad.storage)
                pad.storage->references.fetch_sub(1, std::memory_order_release);
            pad.storage = nullptr;
            pad.publishedStorage.store(nullptr, std::memory_order_release);
        }
        used_blocks_ = 0;
        collectImportedStorage();
        storagePool_.configure(total_blocks_);
        for (auto& pad : pads_) {
            pad.allocatedBlocks = 0;
            pad.recordedFrames = pad.recordPosition = 0;
            pad.publishedFrames.store(0, std::memory_order_release);
            pad.occupied.store(false, std::memory_order_release);
        }
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
            if (occupied[pad]) {
                static_cast<void>(importPad(pad, snapshots[pad], false));
                if (pads_[pad].storage) // a rebuilt pool keeps main-sample links
                    pads_[pad].storage->provenance.store(provenance[pad], std::memory_order_release);
                setPadPlaybackSettingsDirect(pad, playbackSettings[pad]);
                setPadMixerSettingsDirect(pad, mixerSettings[pad]);
            }
        }
    }

    sample_rate_ = sampleRate;
    capture_rate_ = captureRate;
    captureResampler_.configure(sample_rate_, capture_rate_);
    if (!storagePool_.captureAllocationFailed())
        captureStorageExhausted_.store(false, std::memory_order_release);
    ringCapacityFrames_ = static_cast<std::uint32_t>(std::max(1.0, std::ceil(sample_rate_ * 0.1)));
    ring_.assign(static_cast<std::size_t>(ringCapacityFrames_) * 2U, 0.0f);
    recordPeakHistory_.assign(static_cast<std::size_t>(std::ceil(capture_rate_ * 0.1)) + 2U, 0.0f);
    ringWritePosition_ = ringCount_ = 0;
    activePad_ = -1;
    auditionPad_ = kPadCount;
    previousArmed_ = false;
    for (auto& p : pads_) {
        p.recording = false;
        p.voice.suspend();
        p.publishedRecording.store(false, std::memory_order_release);
        p.publishedPlaying.store(false, std::memory_order_release);
    }
    resetCaptureTarget(settings_.armed);
    setSettings(settings_);
    for (auto& bus : busVintage_) bus.prepare(sample_rate_, true);
    preamp_.prepare(sample_rate_);
}

void SamplerEngine::reset() noexcept {
    applyPendingState();
    stopChopPreview();
    stopSourcePreview();
    captureStorageExhausted_.store(false, std::memory_order_release);
    chopMidiPreview_ = {};
    auditionPad_ = kPadCount;
    activePad_ = -1;
    lastCommittedPad_ = -1;
    previousArmed_ = settings_.armed;
    ringWritePosition_ = ringCount_ = 0;
    nextVoiceOrder_ = 1;
    lastPlaybackTrigger_ = {};
    lastEmptyPadTrigger_ = {};
    playbackPositionGeneration_ = 0;
    playbackPositionHoldFrames_ = 0;
    playbackPositionOutput_ = 0.0f;
    playbackPositionWasActive_ = false;
    for (auto& bus : busVintage_) bus.reset();
    for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
        auto& p = pads_[pad];
        const PadMutation publication(p);
        releasePadBlocks(pad);
        p.recording = p.held = false;
        p.voice.reset();
        p.publishedPlaying.store(false, std::memory_order_release);
        p.recordedFrames = p.recordPosition = 0;
        p.publishedFrames.store(0, std::memory_order_release);
        p.occupied.store(false, std::memory_order_release);
        p.publishedRecording.store(false, std::memory_order_release);
        p.generation.fetch_add(1U, std::memory_order_release);
    }
    resetCaptureTarget(settings_.armed);
}

void SamplerEngine::setSettings(const EngineSettings& s) noexcept {
    const EngineSettings previous = settings_;
    settings_ = s;
    if (settings_.activeBank >= kBankCount) settings_.activeBank = 0;
    settings_.baseNote = effectiveBaseMidiNote(settings_.baseNote, settings_.midiBankMode);
    settings_.padsPerBank = settings_.padsPerBank <= 8U ? 8U :
                            (settings_.padsPerBank <= 12U ? 12U : 16U);
    if (settings_.startPad >= settings_.padsPerBank) settings_.startPad = 0;
    if (settings_.preRollMilliseconds < 0.0f) settings_.preRollMilliseconds = 0.0f;
    if (settings_.preRollMilliseconds > 100.0f) settings_.preRollMilliseconds = 100.0f;
    settings_.gain = std::max(std::isfinite(settings_.gain) ? settings_.gain : 1.0f, 0.0f);
    settings_.monitorGain = std::max(
        std::isfinite(settings_.monitorGain) ? settings_.monitorGain : 1.0f, 0.0f);
    preamp_.configure(sms::dsp::preampTypeFromValue(settings_.preampType), settings_.monitorGain);
    settings_.pan = std::clamp(std::isfinite(settings_.pan) ? settings_.pan : 0.0f,
                               -1.0f, 1.0f);
    settings_.tuneSemitones = std::clamp(
        std::isfinite(settings_.tuneSemitones) ? settings_.tuneSemitones : 0.0f,
        -24.0f, 24.0f);
    const auto globalColor = sms::dsp::sanitize(sms::dsp::SampleMixerSettings{
        0.0f, 0.0f, 0.0f, settings_.lowpass, settings_.highpass,
        settings_.filterSlope, settings_.dirty});
    settings_.lowpass = globalColor.lowpass;
    settings_.highpass = globalColor.highpass;
    settings_.filterSlope = globalColor.filterSlope;
    settings_.dirty = globalColor.dirty;
    settings_.maxVoices = static_cast<std::uint8_t>(
        std::clamp<std::uint32_t>(settings_.maxVoices, 1U, kPadsPerBank));
    if (settings_.padsPerBank != previous.padsPerBank ||
        settings_.midiBankMode != previous.midiBankMode) {
        stopChopPreview();
        chopMidiPreview_ = {};
    }
    if (settings_.reverse != previous.reverse) {
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
            if (pads_[pad].mixerGlobalMixer.load(std::memory_order_acquire) >= 0.5f)
                redirectPadVoice(pad, !pads_[pad].voice.reverse());
    }
    if (settings_.armed) {
        stopChopPreview();
        stopSourcePreview();
        stopPadAudition();
        if (!previous.armed) {
            storagePool_.retryCaptureAllocation();
            captureStorageExhausted_.store(false, std::memory_order_release);
            // Capture ignores note-offs, so a held performance loop cannot
            // retain ownership across the transition into capture.
            for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
                if (pads_[pad].voice.mode() == VoiceMode::Hold)
                    hardStopVoice(pad);
        }
    }
    enforceVoiceLimit();
    preRollFrames_ = static_cast<std::uint32_t>(std::clamp(
        std::llround(static_cast<double>(settings_.preRollMilliseconds) * sample_rate_ / 1000.0),
        0LL, static_cast<long long>(ringCapacityFrames_)));

    if (settings_.armed && activePad_ < 0) {
        const bool automaticTargetChanged = !previous.armed ||
            settings_.activeBank != previous.activeBank ||
            settings_.padsPerBank != previous.padsPerBank ||
            settings_.midiBankMode != previous.midiBankMode;
        if (automaticTargetChanged)
            resetCaptureTarget(true);
        else if (settings_.startPad != previous.startPad)
            resetCaptureTarget(false);
    }
}

std::uint32_t SamplerEngine::noteToPad(std::uint8_t note) const noexcept {
    return padForMidiNote(note, settings_.baseNote, settings_.activeBank,
                          settings_.padsPerBank, settings_.midiBankMode);
}

std::uint32_t SamplerEngine::firstCapturePad() const noexcept {
    return static_cast<std::uint32_t>(settings_.activeBank) *
               bankStride(settings_.padsPerBank, settings_.midiBankMode) +
           settings_.startPad;
}

std::uint32_t SamplerEngine::firstAvailableCapturePad() const noexcept {
    const std::uint32_t first = static_cast<std::uint32_t>(settings_.activeBank) *
        bankStride(settings_.padsPerBank, settings_.midiBankMode);
    for (std::uint32_t localPad = 0; localPad < settings_.padsPerBank; ++localPad) {
        const std::uint32_t pad = first + localPad;
        if (pad < kPadCount && !pads_[pad].occupied.load(std::memory_order_acquire))
            return pad;
    }
    return first;
}

void SamplerEngine::resetCaptureTarget(const bool preferEmpty) noexcept {
    capturePadsPerBank_ = settings_.padsPerBank;
    captureMidiBankMode_ = settings_.midiBankMode;
    nextPad_ = preferEmpty ? firstAvailableCapturePad() : firstCapturePad();
    sessionComplete_ = false;
}

std::uint32_t SamplerEngine::captureTargetPad() const noexcept {
    if (!settings_.armed)
        return kPadCount;
    if (activePad_ >= 0)
        return static_cast<std::uint32_t>(activePad_);
    return !sessionComplete_ && nextPad_ < kPadCount ? nextPad_ : kPadCount;
}

void SamplerEngine::selectCaptureTarget(const std::uint32_t pad) noexcept {
    if (!settings_.armed || activePad_ >= 0 || pad >= kPadCount ||
        bankForPad(pad, settings_.padsPerBank, settings_.midiBankMode) != settings_.activeBank)
        return;
    const std::uint32_t localPad =
        localPadInBank(pad, settings_.padsPerBank, settings_.midiBankMode);
    if (localPad >= settings_.padsPerBank)
        return;
    settings_.startPad = static_cast<std::uint8_t>(localPad);
    resetCaptureTarget(false);
}

std::uint32_t SamplerEngine::followingCapturePad(const std::uint32_t pad) const noexcept {
    if (pad >= kPadCount) return kPadCount;
    if (captureMidiBankMode_ == MidiBankMode::AllBanks) {
        const std::uint32_t addressablePads =
            static_cast<std::uint32_t>(capturePadsPerBank_) * kBankCount;
        return pad + 1U < addressablePads ? pad + 1U : kPadCount;
    }
    const std::uint32_t bank = pad / kPadsPerBank;
    const std::uint32_t localPad = pad % kPadsPerBank;
    if (localPad + 1U < capturePadsPerBank_)
        return pad + 1U;
    return bank + 1U < kBankCount ? (bank + 1U) * kPadsPerBank : kPadCount;
}

void SamplerEngine::collectImportedStorage() {
    collectPendingState();
    storagePool_.collectImported();
}

void SamplerEngine::collectPendingState() {
    std::erase_if(pendingStateOwners_, [](const auto& state) {
        return state->consumed.load(std::memory_order_acquire);
    });
    if (latestPendingSource_ && latestPendingSource_->installed.load(std::memory_order_acquire))
        latestPendingSource_ = nullptr;
    std::erase_if(pendingSourceOwners_, [this](const auto& source) {
        return source.get() != latestPendingSource_ &&
               source->consumed.load(std::memory_order_acquire);
    });
}

std::unique_ptr<SamplerEngine::PendingState> SamplerEngine::preparePendingState() {
    return std::make_unique<PendingState>();
}

void SamplerEngine::enqueuePendingState(const std::uint32_t pad,
    std::unique_ptr<PendingState> state) {
    auto* update = state.get();
    const auto audio = update->replaceAudio;
    const auto playback = update->replacePlayback;
    const auto mixer = update->replaceMixer;
    const auto redirect = update->redirectActiveVoice;
    const auto activeReverse = update->activeReverse;
    Storage* const storage = update->storage;
    const auto playbackSettings = update->playback;
    const auto mixerSettings = update->mixer;
    pendingStateOwners_.push_back(std::move(state));
    for (;;) {
        auto* previous = pendingState_[pad].load(std::memory_order_acquire);
        update->replaceAudio = audio || (previous && previous->replaceAudio);
        update->replacePlayback = playback || (previous && previous->replacePlayback);
        update->replaceMixer = mixer || (previous && previous->replaceMixer);
        update->redirectActiveVoice = redirect || (previous && previous->redirectActiveVoice);
        update->activeReverse = redirect ? activeReverse : previous && previous->activeReverse;
        update->storage = audio ? storage : previous ? previous->storage : nullptr;
        update->playback = playback ? playbackSettings : previous ? previous->playback : sms::dsp::SamplePlaybackSettings{};
        update->mixer = mixer ? mixerSettings : previous ? previous->mixer : sms::dsp::SampleMixerSettings{};
        if (update->storage) update->storage->references.fetch_add(1U, std::memory_order_relaxed);
        if (pendingState_[pad].compare_exchange_weak(previous, update, std::memory_order_acq_rel)) {
            if (previous) {
                if (previous->storage) previous->storage->references.fetch_sub(1U, std::memory_order_release);
                previous->consumed.store(true, std::memory_order_release);
            }
            return;
        }
        if (update->storage) update->storage->references.fetch_sub(1U, std::memory_order_release);
        // The callback consumed the old update. Rebuild from the current mailbox,
        // rather than replaying old PCM alongside a later settings-only change.
    }
}

bool SamplerEngine::restorePad(const std::uint32_t pad, const PadData* audio,
                               const std::uint64_t provenance) {
    if (pad >= kPadCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    auto state = preparePendingState();
    state->storage = audio ? prepareStorage(*audio) : nullptr;
    if (audio && !state->storage) return false;
    // PendingState carries the prepared Storage*, so the tag travels with it.
    if (state->storage) state->storage->provenance.store(provenance, std::memory_order_relaxed);
    state->replaceAudio = true;
    if (!audio) {
        state->replacePlayback = state->replaceMixer = true;
        state->playback = {};
        state->mixer = {};
    }
    enqueuePendingState(pad, std::move(state));
    return true;
}

void SamplerEngine::restorePadPlaybackSettings(const std::uint32_t pad,
    const sms::dsp::SamplePlaybackSettings& settings) {
    if (pad >= kPadCount) return;
    const std::lock_guard lock(storageControlMutex_);
    auto state = preparePendingState();
    state->playback = sms::dsp::sanitize(settings);
    state->replacePlayback = true;
    enqueuePendingState(pad, std::move(state));
    collectImportedStorage();
}

void SamplerEngine::restorePadMixerSettings(const std::uint32_t pad,
    const sms::dsp::SampleMixerSettings& settings) {
    if (pad >= kPadCount) return;
    const std::lock_guard lock(storageControlMutex_);
    auto state = preparePendingState();
    state->mixer = sms::dsp::sanitize(settings);
    state->replaceMixer = true;
    enqueuePendingState(pad, std::move(state));
    collectImportedStorage();
}

void SamplerEngine::restorePadEditorSettings(const std::uint32_t pad,
    const sms::dsp::SamplePlaybackSettings& playback,
    const sms::dsp::SampleMixerSettings& mixer) {
    if (pad >= kPadCount) return;
    const std::lock_guard lock(storageControlMutex_);
    auto state = preparePendingState();
    state->playback = sms::dsp::sanitize(playback);
    state->mixer = sms::dsp::sanitize(mixer);
    state->replacePlayback = state->replaceMixer = true;
    state->redirectActiveVoice = true;
    state->activeReverse = state->mixer.reverse >= 0.5f;
    enqueuePendingState(pad, std::move(state));
    collectImportedStorage();
}

void SamplerEngine::redirectPadVoice(const std::uint32_t pad, const bool reverse) noexcept {
    auto& p = pads_[pad];
    if (!p.voice.playing() || p.voice.reverse() == reverse)
        return;
    p.voice.redirect(p.publishedFrames.load(std::memory_order_acquire), reverse);
}

void SamplerEngine::applyPendingState() noexcept {
    applyPendingSource();
    std::array<PendingState*, kPadCount> updates{};
    std::uint64_t required = used_blocks_;
    bool changed = false;
    for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
        auto* update = pendingState_[pad].exchange(nullptr, std::memory_order_acq_rel);
        updates[pad] = update;
        if (!update) continue;
        changed = true;
        if (update->replaceAudio) {
            required -= pads_[pad].allocatedBlocks;
            if (update->storage)
                required += (update->storage->frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
        }
    }
    if (!changed) return;
    const bool valid = required <= total_blocks_;
    stateRestoreFailed_.store(!valid, std::memory_order_release);
    if (valid) {
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
            if (!updates[pad]) continue;
            PadMutation::begin(pads_[pad]);
            if (updates[pad]->replaceAudio) releasePadBlocks(pad);
        }
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
            const auto* update = updates[pad];
            if (!update) continue;
            if (update->replaceAudio) publishStorage(pad, update->storage, false);
            if (update->replacePlayback) setPadPlaybackSettingsDirect(pad, update->playback);
            // A paired editor action applies the final direction once, avoiding
            // transient turns/clamping when local and master changes cancel.
            if (update->replaceMixer)
                setPadMixerSettingsDirect(pad, update->mixer, !update->redirectActiveVoice);
            if (update->redirectActiveVoice)
                redirectPadVoice(pad, update->activeReverse !=
                    (settings_.reverse && update->mixer.globalMixer >= 0.5f));
        }
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
            if (updates[pad]) PadMutation::finish(pads_[pad]);
    }
    for (auto* update : updates) {
        if (!update) continue;
        if (update->storage) update->storage->references.fetch_sub(1U, std::memory_order_release);
        update->consumed.store(true, std::memory_order_release);
    }
}

void SamplerEngine::overlayPendingState(const std::uint32_t pad, Snapshot& snapshot) const noexcept {
    const auto* update = pendingState_[pad].load(std::memory_order_acquire);
    if (!update) return;
    if (update->replaceAudio) {
        if (snapshot.storage) snapshot.storage->references.fetch_sub(1U, std::memory_order_release);
        snapshot.storage = update->storage;
        auto& metadata = snapshot.metadata;
        metadata.frames = update->storage ? update->storage->frames : 0U;
        metadata.sampleRate = update->storage ? update->storage->sampleRate : metadata.sampleRate;
        metadata.peak = update->storage ? update->storage->peak : 0.0f;
        metadata.rms = update->storage ? update->storage->rms : 0.0f;
        metadata.occupied = metadata.frames != 0U;
        metadata.recording = metadata.active = false;
        if (snapshot.storage) snapshot.storage->references.fetch_add(1U, std::memory_order_relaxed);
    }
    if (update->replacePlayback) snapshot.playback = update->playback;
    if (update->replaceMixer) snapshot.mixer = update->mixer;
}

bool SamplerEngine::ensurePadBlock(const std::uint32_t pad,
                                   const std::uint32_t block) noexcept {
    if (pad >= kPadCount || block >= total_blocks_) return false;
    auto& p = pads_[pad];
    if (!p.storage) p.storage = storagePool_.acquireCapture();
    if (!p.storage || !p.storage->isCapture()) return false;
    if (storagePool_.hasCaptureBlock(*p.storage, block)) return true;
    if (used_blocks_ == total_blocks_ || !storagePool_.ensureCaptureBlock(*p.storage, block)) return false;
    ++used_blocks_;
    p.allocatedBlocks = p.storage->allocatedBlocks;
    return true;
}

void SamplerEngine::releasePadBlocks(const std::uint32_t pad) noexcept {
    if (pad >= kPadCount) return;
    auto& p = pads_[pad];
    used_blocks_ -= p.allocatedBlocks;
    p.allocatedBlocks = 0;
    if (p.storage) {
        p.storage->references.fetch_sub(1, std::memory_order_release);
        p.storage = nullptr;
    }
}

void SamplerEngine::trimPadBlocks(const std::uint32_t pad,
                                  const std::uint32_t frames) noexcept {
    if (pad >= kPadCount) return;
    auto& p = pads_[pad];
    const std::uint32_t keep = frames == 0U ? 0U :
        (frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
    if (p.storage) {
        used_blocks_ -= storagePool_.trimCapture(*p.storage, keep);
        p.allocatedBlocks = p.storage->allocatedBlocks;
    }
}

float SamplerEngine::sampleAt(const std::uint32_t pad, const std::uint32_t frame,
                              const std::uint32_t channel) const noexcept {
    if (pad >= kPadCount || frame >= max_frames_ || channel >= 2U) return 0.0f;
    return storagePool_.sample(pads_[pad].storage, frame, channel);
}

bool SamplerEngine::storeSample(const std::uint32_t pad, const std::uint32_t frame,
                                const float left, const float right) noexcept {
    if (pad >= kPadCount || frame >= max_frames_ ||
        !ensurePadBlock(pad, frame / kSampleBlockFrames)) return false;
    storagePool_.writeCapture(*pads_[pad].storage, frame, left, right);
    return true;
}

void SamplerEngine::beginRecord(std::uint32_t pad) noexcept {
    if (pad >= kPadCount) return;
    if (isFavorite(pad)) { // favorites are never overwritten by recording
        activePad_ = -1;
        sessionComplete_ = true;
        return;
    }
    storagePool_.serviceCapture(true);
    if (storagePool_.freeCaptureFrames() == 0U) {
        captureStorageExhausted_.store(true, std::memory_order_release);
        activePad_ = -1;
        sessionComplete_ = true;
        return;
    }
    captureStorageExhausted_.store(false, std::memory_order_release);
    auto& p = pads_[pad];
    const PadMutation publication(p);
    releasePadBlocks(pad);
    p.voice.reset();
    p.publishedPlaying.store(false, std::memory_order_release);
    p.recording = true;
    p.recordPosition = 0;
    p.recordedFrames = 0;
    p.recordPeak = 0.0f;
    p.recordSumSquares = 0.0;
    p.sourceSampleRate = capture_rate_;
    p.publishedFrames.store(0, std::memory_order_release);
    p.occupied.store(false, std::memory_order_release);
    p.publishedRecording.store(true, std::memory_order_release);
    p.generation.fetch_add(1U, std::memory_order_release);
    setPadPlaybackSettingsDirect(pad, {});
    setPadMixerSettingsDirect(pad, {});
    // The ring contains exactly the audio immediately preceding the trigger.
    captureResampler_.reset();
    recordInputFrames_ = 0U;
    const auto copyCount = std::min({preRollFrames_, ringCount_, max_frames_});
    const auto start = (ringWritePosition_ + ringCapacityFrames_ - copyCount) % ringCapacityFrames_;
    for (std::uint32_t i = 0; i < copyCount && i < max_frames_; ++i) {
        const auto ri = (start + i) % ringCapacityFrames_;
        const auto l = ring_[static_cast<std::size_t>(ri) * 2U];
        const auto r = ring_[static_cast<std::size_t>(ri) * 2U + 1U];
        ++recordInputFrames_;
        const bool kept = sample_rate_ > capture_rate_
            ? captureResampler_.push({l, r}, [&](const sms::dsp::StereoFrame sample) noexcept {
                  return appendRecordFrame(pad, sample.left, sample.right);
              })
            : appendRecordFrame(pad, l, r);
        if (!kept) break;
    }
    activePad_ = static_cast<std::int32_t>(pad);
}

void SamplerEngine::finishRecord(std::uint32_t pad, std::uint32_t trimFrames) noexcept {
    if (pad >= kPadCount) return;
    auto& p = pads_[pad];
    if (!p.recording) return;
    const PadMutation publication(p);
    if (sample_rate_ > capture_rate_) {
        // Complete only this recording's output centers. Right-edge extension
        // avoids a latency tail or a dependency on the next callback/slice.
        static_cast<void>(captureResampler_.finish([&](const sms::dsp::StereoFrame sample) noexcept {
            return appendRecordFrame(pad, sample.left, sample.right);
        }));
        const auto retainedInput = recordInputFrames_ - std::min<std::uint64_t>(trimFrames, recordInputFrames_);
        const auto retained = captureResampler_.framesForInput(retainedInput);
        trimFrames = p.recordedFrames - std::min(p.recordedFrames, retained);
    }
    if (trimFrames > p.recordedFrames) trimFrames = p.recordedFrames;
    for (std::uint32_t frame = p.recordedFrames - trimFrames; frame < p.recordedFrames; ++frame) {
        const auto left = sampleAt(pad, frame, 0U);
        const auto right = sampleAt(pad, frame, 1U);
        p.recordSumSquares -= static_cast<double>(left) * left + static_cast<double>(right) * right;
    }
    p.recordedFrames -= trimFrames;
    // Trims are at most the pre-roll ring capacity. The extra history entry
    // retains the peak immediately before even a maximum-length trimmed tail.
    p.recordPeak = p.recordedFrames == 0U ? 0.0f :
        recordPeakHistory_[(p.recordedFrames - 1U) % recordPeakHistory_.size()];
    p.recordPosition = p.recordedFrames;
    trimPadBlocks(pad, p.recordedFrames);
    p.recordSumSquares = std::max(0.0, p.recordSumSquares);
    p.recording = false;
    p.publishedRecording.store(false, std::memory_order_release);
    p.sourceSampleRate = capture_rate_;
    const auto n = p.recordedFrames;
    p.publishedPeak.store(n ? p.recordPeak : 0.0f, std::memory_order_relaxed);
    p.publishedRms.store(n ? static_cast<float>(std::sqrt(p.recordSumSquares / (2.0 * n))) : 0.0f,
                         std::memory_order_relaxed);
    p.publishedFrames.store(n, std::memory_order_release);
    if (p.storage) {
        p.storage->frames = n;
        p.storage->sampleRate = capture_rate_;
        p.storage->peak = p.publishedPeak.load(std::memory_order_relaxed);
        p.storage->rms = p.publishedRms.load(std::memory_order_relaxed);
    }
    p.occupied.store(n != 0, std::memory_order_release);
    p.generation.fetch_add(1, std::memory_order_release);
    if (n != 0U)
        lastCommittedPad_ = static_cast<std::int32_t>(pad);
}

bool SamplerEngine::appendRecordFrame(const std::uint32_t pad, const float left, const float right) noexcept {
    auto& p = pads_[pad];
    if (p.recordPosition >= max_frames_ || !storeSample(pad, p.recordPosition, left, right)) return false;
    p.recordPeak = std::max(p.recordPeak, std::max(std::abs(left), std::abs(right)));
    recordPeakHistory_[p.recordPosition % recordPeakHistory_.size()] = p.recordPeak;
    p.recordSumSquares += static_cast<double>(left) * left + static_cast<double>(right) * right;
    p.recordedFrames = ++p.recordPosition;
    return true;
}

void SamplerEngine::writeRecordFrame(std::uint32_t, const float left, const float right) noexcept {
    if (activePad_ < 0 || activePad_ >= static_cast<std::int32_t>(kPadCount)) return;
    const auto pad = static_cast<std::uint32_t>(activePad_);
    auto& p = pads_[pad];
    if (!p.recording) return;
    ++recordInputFrames_;
    const bool kept = sample_rate_ > capture_rate_
        ? captureResampler_.push({left, right}, [&](const sms::dsp::StereoFrame sample) noexcept {
              return appendRecordFrame(pad, sample.left, sample.right);
          })
        : appendRecordFrame(pad, left, right);
    if (!kept) {
        captureStorageExhausted_.store(true, std::memory_order_release);
        finishRecord(static_cast<std::uint32_t>(activePad_));
        activePad_ = -1;
        sessionComplete_ = true;
        return;
    }
    const double maximumInputs = max_frames_ * (sample_rate_ / capture_rate_);
    const auto fixed = settings_.captureMode == CaptureMode::FixedDuration
        ? static_cast<std::uint64_t>(std::clamp(std::round(settings_.fixedLengthSeconds * sample_rate_), 1.0, maximumInputs))
        : static_cast<std::uint64_t>(maximumInputs);
    if (recordInputFrames_ >= fixed) {
        finishRecord(static_cast<std::uint32_t>(activePad_));
        activePad_ = -1;
        if (nextPad_ >= kPadCount) sessionComplete_ = true;
    }
}

PlaybackVoice::Parameters SamplerEngine::voiceParameters(const std::uint32_t pad,
    const std::uint32_t frames) const noexcept {
    PlaybackVoice::Parameters parameters;
    parameters.frames = frames;
    parameters.mixer = padMixerSettings(pad);
    parameters.playback = padPlaybackSettings(pad);
    parameters.sourceSampleRate = pads_[pad].sourceSampleRate.load(std::memory_order_relaxed);
    parameters.sampleRate = sample_rate_;
    parameters.global = {settings_.pan, settings_.tuneSemitones, settings_.lowpass,
        settings_.highpass, settings_.filterSlope, settings_.dirty, settings_.reverse,
        globalGsp_.load(std::memory_order_acquire), globalEntropy_.load(std::memory_order_acquire)};
    return parameters;
}

void SamplerEngine::startVoice(std::uint32_t pad, std::uint8_t velocity,
                               const VoiceMode mode, const std::int16_t triggerNote) noexcept {
    if (pad >= kPadCount || !pads_[pad].occupied.load(std::memory_order_acquire)) return;
    auto& p = pads_[pad];
    if (auditionPad_ == pad)
        auditionPad_ = kPadCount;
    chokeGroupMembers(pad);
    if (!p.voice.playing())
        enforceVoiceLimit(pad);
    const auto frames = p.publishedFrames.load(std::memory_order_acquire);
    p.voice.start(voiceParameters(pad, frames), velocity, mode, triggerNote, nextVoiceOrder_);
    ++nextVoiceOrder_;
    lastPlaybackTrigger_.pad = pad;
    ++lastPlaybackTrigger_.generation;
    p.publishedPlaying.store(true, std::memory_order_release);
}

void SamplerEngine::chokeGroupMembers(const std::uint32_t pad) noexcept {
    const float group = pads_[pad].mixerChokeGroup.load(std::memory_order_acquire);
    if (group < 0.5f) return;
    const auto fadeFrames = std::max<std::uint32_t>(
        1U, static_cast<std::uint32_t>(sample_rate_ * kChokeFadeSeconds));
    for (std::uint32_t other = 0; other < kPadCount; ++other) {
        if (other == pad || !pads_[other].voice.playing() ||
            pads_[other].mixerChokeGroup.load(std::memory_order_acquire) != group)
            continue;
        pads_[other].held = false;
        pads_[other].voice.choke(fadeFrames);
    }
}

void SamplerEngine::stopVoice(std::uint32_t pad) noexcept {
    if (pad < kPadCount && pads_[pad].voice.release(padPlaybackSettings(pad)))
        pads_[pad].publishedPlaying.store(false, std::memory_order_release);
}

void SamplerEngine::hardStopVoice(const std::uint32_t pad) noexcept {
    if (pad >= kPadCount) return;
    if (auditionPad_ == pad)
        auditionPad_ = kPadCount;
    auto& p = pads_[pad];
    p.voice.hardStop();
    p.held = false;
    p.publishedPlaying.store(false, std::memory_order_release);
}

void SamplerEngine::stopAllPlayback() noexcept {
    for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
        hardStopVoice(pad);
    stopChopPreview();
    stopSourcePreview();
    playbackPositionOutput_ = 0.0f;
    playbackPositionHoldFrames_ = 0U;
    playbackPositionWasActive_ = false;
}

bool SamplerEngine::anyPlaybackActive() const noexcept {
    if (chopPreviewActive_ || sourcePreviewActive_)
        return true;
    for (const auto& pad : pads_)
        if (pad.voice.playing())
            return true;
    return false;
}

void SamplerEngine::togglePlayback(const std::uint32_t selectedPad, const bool loop) noexcept {
    if (anyPlaybackActive()) {
        stopAllPlayback();
    } else if (!settings_.armed && selectedPad < kPadCount) {
        auditionPad(selectedPad, loop);
    }
}

void SamplerEngine::auditionPad(const std::uint32_t pad, const bool loop) noexcept {
    stopPadAudition();
    if (settings_.armed || chopMidiPreview_.active || pad >= kPadCount)
        return;
    startVoice(pad, 127U, loop ? VoiceMode::Loop : VoiceMode::OneShot);
    if (pads_[pad].voice.playing())
        auditionPad_ = pad;
}

void SamplerEngine::stopPadAudition() noexcept {
    hardStopVoice(auditionPad_);
}

void SamplerEngine::refreshActiveVoiceSettings(const std::uint32_t pad) noexcept {
    if (pad >= kPadCount || !pads_[pad].voice.playing())
        return;
    const auto frames = pads_[pad].publishedFrames.load(std::memory_order_acquire);
    if (frames == 0U || !pads_[pad].voice.refresh(voiceParameters(pad, frames)))
        hardStopVoice(pad);
}

void SamplerEngine::enforceVoiceLimit(const std::uint32_t excludedPad) noexcept {
    std::uint32_t activeVoices = 0;
    for (const auto& pad : pads_)
        activeVoices += pad.voice.playing() && !pad.voice.choking() ? 1U : 0U;

    const std::uint32_t allowedVoices = settings_.maxVoices -
        ((excludedPad < kPadCount && !pads_[excludedPad].voice.playing()) ? 1U : 0U);
    while (activeVoices > allowedVoices) {
        std::uint32_t oldestPad = kPadCount;
        std::uint64_t oldestOrder = ~std::uint64_t{0};
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
            if (pad == excludedPad || !pads_[pad].voice.playing() || pads_[pad].voice.choking())
                continue;
            if (pads_[pad].voice.order() < oldestOrder) {
                oldestOrder = pads_[pad].voice.order();
                oldestPad = pad;
            }
        }
        if (oldestPad >= kPadCount)
            break;
        hardStopVoice(oldestPad);
        --activeVoices;
    }
}

void SamplerEngine::handleEvent(const MidiEvent& event) noexcept {
    const bool on = event.isNoteOn();
    if (!on && event.type != MidiEventType::NoteOff) return;
    if (settings_.armed) {
        if (on && settings_.captureMode == CaptureMode::FixedDuration && !sessionComplete_) {
            if (activePad_ >= 0) finishRecord(static_cast<std::uint32_t>(activePad_));
            if (nextPad_ < kPadCount) {
                const auto pad = nextPad_;
                nextPad_ = followingCapturePad(pad);
                beginRecord(pad);
            }
            else { activePad_ = -1; sessionComplete_ = true; }
        } else if (on && settings_.captureMode == CaptureMode::Sequential && activePad_ < 0 && !sessionComplete_) {
            if (nextPad_ < kPadCount) {
                const auto pad = nextPad_;
                nextPad_ = followingCapturePad(pad);
                beginRecord(pad);
            }
            else sessionComplete_ = true;
        } else if (on && settings_.captureMode == CaptureMode::Sequential && activePad_ >= 0) {
            const auto trim = static_cast<std::uint32_t>(std::min<std::uint64_t>(preRollFrames_, recordInputFrames_));
            finishRecord(static_cast<std::uint32_t>(activePad_), trim);
            if (nextPad_ < kPadCount) {
                const auto pad = nextPad_;
                nextPad_ = followingCapturePad(pad);
                beginRecord(pad);
            }
            else { activePad_ = -1; sessionComplete_ = true; }
        }
        return; // note identity and note-off do not affect sequential capture
    }
    if (!on) {
        if (chopMidiPreview_.active)
            return;
        // Selected Bank reuses notes: release their original voices rather
        // than resolving the note against the currently visible bank.
        for (std::uint32_t pad = 0U; pad < kPadCount; ++pad) {
            const auto& voice = pads_[pad].voice;
            if (voice.playing() && voice.mode() == VoiceMode::Hold &&
                voice.triggerNote() == event.note)
                stopVoice(pad);
        }
        return;
    }
    if (chopMidiPreview_.active) {
        for (std::uint32_t i = 0; i < chopMidiPreview_.previewPadCount; ++i) {
            const auto sourcePad = advanceVisiblePad(chopMidiPreview_.firstPad, i,
                settings_.padsPerBank, settings_.midiBankMode);
            if (event.note != midiNoteForPad(sourcePad, settings_.baseNote, settings_.midiBankMode))
                continue;
            const auto sourceFrame = chopMidiPreview_.sourceFrames[i];
            const auto sourceEndFrame = chopMidiPreview_.sourceEndFrames[i];
            if (sourceEndFrame > sourceFrame)
                startChopPreview(chopMidiPreview_.firstPad, chopMidiPreview_.sourcePadCount,
                                 sourceFrame, sourceEndFrame);
            return;
        }
        return;
    }
    const auto pad = noteToPad(event.note);
    if (pad >= kPadCount) return;
    if (!pads_[pad].occupied.load(std::memory_order_acquire)) {
        lastEmptyPadTrigger_.pad = pad; // plain stores, no allocation; observed by the plugin
        ++lastEmptyPadTrigger_.generation;
        return;
    }
    startVoice(pad, event.velocity, settings_.playbackMode == PlaybackMode::Hold
        ? VoiceMode::Hold : VoiceMode::OneShot, event.note);
}

void SamplerEngine::process(const float* inputLeft, const float* inputRight,
                            float* outputLeft, float* outputRight,
                            std::uint32_t frames, const MidiEvent* events,
                            std::uint32_t eventCount) noexcept {
    struct Cursor {
        const MidiEvent* events;
        std::uint32_t count;
        std::uint32_t index = 0;
    } cursor{events, eventCount};
    process(inputLeft, inputRight, outputLeft, outputRight, frames,
        MidiEventSource{&cursor, [](void* const opaque, MidiEvent& event) noexcept {
            auto& source = *static_cast<Cursor*>(opaque);
            if (source.events == nullptr || source.index >= source.count)
                return false;
            event = source.events[source.index++];
            return true;
        }});
}

void SamplerEngine::process(const float* inputLeft, const float* inputRight,
                            float* outputLeft, float* outputRight,
                            std::uint32_t frames, MidiEventSource events) noexcept {
    if (!outputLeft || !outputRight) return;
    storagePool_.serviceCapture(activePad_ >= 0);
    applyPendingState();
    storagePool_.reclaimCapture(1024U);
    if (settings_.armed != previousArmed_) {
        if (settings_.armed) {
            // setSettings() already prepared either the automatic empty target
            // or a later explicit idle retarget before this audio block.
            activePad_ = -1;
        } else if (activePad_ >= 0) {
            finishRecord(static_cast<std::uint32_t>(activePad_));
            activePad_ = -1;
        }
        previousArmed_ = settings_.armed;
    }
    if (finalizeRequested_.exchange(false, std::memory_order_acq_rel) && activePad_ >= 0) {
        finishRecord(static_cast<std::uint32_t>(activePad_)); activePad_ = -1;
    }
    if (undoRequested_.exchange(false, std::memory_order_acq_rel) &&
        (activePad_ >= 0 || lastCommittedPad_ >= 0)) {
        if (activePad_ >= 0) {
            const auto active = static_cast<std::uint32_t>(activePad_);
            clearPad(active);
            nextPad_ = active;
            activePad_ = -1;
        } else {
            clearPad(static_cast<std::uint32_t>(lastCommittedPad_));
            nextPad_ = static_cast<std::uint32_t>(lastCommittedPad_);
            lastCommittedPad_ = -1;
        }
        sessionComplete_ = false;
    }
    for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
        refreshActiveVoiceSettings(pad);
    applyGlobalVintage();
    MidiEvent nextEvent{};
    bool hasEvent = events.next != nullptr && events.next(events.context, nextEvent);
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        while (hasEvent && nextEvent.frameOffset <= frame) {
            handleEvent(nextEvent);
            hasEvent = events.next(events.context, nextEvent);
        }
        const float inL = inputLeft ? inputLeft[frame] : kSilence;
        const float inR = inputRight ? inputRight[frame] : kSilence;
        if (activePad_ >= 0) writeRecordFrame(frame, inL, inR);
        float outL = 0.0f;
        float outR = 0.0f;
        float auxL[kAuxOutputCount]{};
        float auxR[kAuxOutputCount]{};
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
            auto& p = pads_[pad];
            if (!p.voice.playing()) continue;
            const auto frameCount = p.publishedFrames.load(std::memory_order_acquire);
            const auto sourceRate = p.sourceSampleRate.load(std::memory_order_relaxed);
            // A pad routed to Out N renders into that bus instead of the main mix.
            // Without auxiliary buffers (tests, other hosts) it falls back to main.
            const auto bus = auxOutputs_ != nullptr
                ? static_cast<std::uint32_t>(p.mixerOutputBus.load(std::memory_order_relaxed)) : 0U;
            float& destL = bus > 0U && bus <= kAuxOutputCount ? auxL[bus - 1U] : outL;
            float& destR = bus > 0U && bus <= kAuxOutputCount ? auxR[bus - 1U] : outR;
            if (!p.voice.render(storagePool_, p.storage, frameCount, sourceRate, destL, destR))
                p.publishedPlaying.store(false, std::memory_order_release);
        }
        if (busVintageActive_) {
            // Global vintage on each summed bus; Off is an exact bypass after its fade.
            busVintage_[0].process(outL, outR);
            if (auxOutputs_ != nullptr)
                for (std::uint32_t bus = 0; bus < kAuxOutputCount; ++bus)
                    busVintage_[bus + 1U].process(auxL[bus], auxR[bus]);
        }
        if (auxOutputs_ != nullptr) {
            for (std::uint32_t bus = 0; bus < kAuxOutputCount; ++bus) {
                auxOutputs_[bus * 2U][frame] = auxL[bus] * settings_.gain;
                auxOutputs_[bus * 2U + 1U][frame] = auxR[bus] * settings_.gain;
            }
        }
        mixChopPreview(outL, outR);
        mixSourcePreview(outL, outR);
        float monitorL = 0.0f;
        float monitorR = 0.0f;
        if (settings_.monitorInput) {
            if (preamp_.active()) {
                preamp_.process(inL, inR, monitorL, monitorR);
            } else {
                monitorL = inL * settings_.monitorGain;
                monitorR = inR * settings_.monitorGain;
            }
        }
        outputLeft[frame] = outL * settings_.gain + monitorL;
        outputRight[frame] = outR * settings_.gain + monitorR;
        if (ringCapacityFrames_) {
            const auto ri = static_cast<std::size_t>(ringWritePosition_) * 2U;
            ring_[ri] = inL; ring_[ri + 1U] = inR;
            ringWritePosition_ = (ringWritePosition_ + 1U) % ringCapacityFrames_;
            ringCount_ = std::min(ringCount_ + 1U, ringCapacityFrames_);
        }
    }
    updatePlaybackPositionOutput(frames);
}

void SamplerEngine::setGlobalVintage(const sms::dsp::VintageSettings& requested) noexcept {
    const auto settings = sms::dsp::sanitize(requested);
    const float values[8]{settings.model, settings.voicing, settings.bits, settings.rateHz,
                          settings.driveDb, settings.toneOctaves, settings.mix, settings.resonance};
    const std::lock_guard lock(globalVintageMutex_);
    globalVintageSequence_.fetch_add(1U, std::memory_order_acq_rel); // odd: writing
    for (std::size_t index = 0; index < globalVintageValues_.size(); ++index)
        globalVintageValues_[index].store(values[index], std::memory_order_relaxed);
    globalVintageSequence_.fetch_add(1U, std::memory_order_release); // even: complete
}

sms::dsp::VintageSettings SamplerEngine::globalVintage() const noexcept {
    const std::lock_guard lock(globalVintageMutex_);
    const auto value = [&](const std::size_t index) noexcept {
        return globalVintageValues_[index].load(std::memory_order_relaxed);
    };
    return sms::dsp::VintageSettings{value(0), value(1), value(2), value(3),
                                     value(4), value(5), value(6), value(7)};
}

void SamplerEngine::applyGlobalVintage() noexcept {
    const auto first = globalVintageSequence_.load(std::memory_order_acquire);
    if (first != appliedGlobalVintageSequence_ && (first & 1U) == 0U) {
        float values[8];
        for (std::size_t index = 0; index < 8U; ++index)
            values[index] = globalVintageValues_[index].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (globalVintageSequence_.load(std::memory_order_relaxed) == first) {
            appliedGlobalVintageSequence_ = first; // a torn read retries next block
            const sms::dsp::VintageSettings settings{values[0], values[1], values[2], values[3],
                                                     values[4], values[5], values[6], values[7]};
            for (auto& bus : busVintage_)
                bus.setTarget(settings);
        }
    }
    busVintageActive_ = false;
    for (const auto& bus : busVintage_)
        busVintageActive_ = busVintageActive_ || !bus.bypassed();
}

float SamplerEngine::playbackPosition() const noexcept {
    return playbackPositionOutput_;
}

void SamplerEngine::updatePlaybackPositionOutput(const std::uint32_t processedFrames) noexcept {
    const auto pad = lastPlaybackTrigger_.pad;
    const bool valid = pad < kPadCount;
    const bool active = valid && pads_[pad].voice.playing();
    const bool newlyTriggered =
        lastPlaybackTrigger_.generation != playbackPositionGeneration_;
    if (valid && (active || newlyTriggered || playbackPositionWasActive_)) {
        const auto frames = pads_[pad].publishedFrames.load(std::memory_order_acquire);
        if (frames != 0U) {
            const float fraction = std::clamp(
                static_cast<float>(pads_[pad].voice.position() / static_cast<double>(frames)),
                0.0f, active ? 0.999999f : 0.985f);
            playbackPositionOutput_ = static_cast<float>(pad + 1U) + fraction;
            playbackPositionHoldFrames_ = static_cast<std::uint32_t>(std::clamp(
                std::llround(sample_rate_ * 0.1), 1LL,
                static_cast<long long>(0xffffffffU)));
        }
        playbackPositionGeneration_ = lastPlaybackTrigger_.generation;
        playbackPositionWasActive_ = active;
        return;
    }
    if (playbackPositionHoldFrames_ > processedFrames) {
        playbackPositionHoldFrames_ -= processedFrames;
    } else {
        playbackPositionHoldFrames_ = 0U;
        playbackPositionOutput_ = 0.0f;
    }
}

void SamplerEngine::process(const float* inputLeft, const float* inputRight,
                            float* outputLeft, float* outputRight,
                            std::uint32_t frames,
                            std::span<const MidiEvent> events) noexcept {
    process(inputLeft, inputRight, outputLeft, outputRight,
            frames, events.data(),
            static_cast<std::uint32_t>(events.size()));
}

PadMetadata SamplerEngine::padMetadata(std::uint32_t pad) const noexcept {
    PadMetadata m;
    if (pad >= kPadCount) return m;
    const auto& p = pads_[pad];
    m.sampleRate = p.sourceSampleRate.load(std::memory_order_acquire);
    m.frames = p.publishedFrames.load(std::memory_order_acquire);
    m.peak = p.publishedPeak.load(std::memory_order_relaxed);
    m.rms = p.publishedRms.load(std::memory_order_relaxed);
    m.generation = p.generation.load(std::memory_order_acquire);
    m.occupied = p.occupied.load(std::memory_order_acquire);
    m.recording = p.publishedRecording.load(std::memory_order_acquire);
    m.active = p.publishedPlaying.load(std::memory_order_acquire);
    return m;
}

void SamplerEngine::captureSnapshot(const std::uint32_t pad, Snapshot& result) const noexcept {
    result.metadata = padMetadata(pad);
    result.playback = padPlaybackSettings(pad);
    result.mixer = padMixerSettings(pad);
    // A live recording has no published PCM; never pin its mutable descriptor.
    if (result.metadata.frames != 0U && !result.metadata.recording) {
        result.storage = pads_[pad].storage;
        if (result.storage) result.storage->references.fetch_add(1, std::memory_order_relaxed);
    }
}

float SamplerEngine::snapshotSample(const Snapshot& snapshot, const std::uint32_t frame,
                                    const std::uint32_t channel) const noexcept {
    if (frame >= snapshot.metadata.frames) return 0.0f;
    return storagePool_.sample(snapshot.storage, frame, channel);
}

bool SamplerEngine::summarizePadRange(const std::uint32_t firstPad,
    const std::uint32_t padCount, const std::uint64_t start, const std::uint64_t end,
    sms::audio::WaveformSummary& result) const {
    if (padCount == 0U || padCount > 3U || firstPad >= kPadCount ||
        padCount > kPadCount - firstPad || start >= end) return false;
    const std::lock_guard lock(storageControlMutex_);
    std::array<Snapshot, 3> snapshots;
    bool valid = false;
    dispatchControl([&]() noexcept {
        valid = advanceVisiblePad(firstPad, padCount - 1U, settings_.padsPerBank,
                                  settings_.midiBankMode) < kPadCount;
        if (valid) for (std::uint32_t i = 0; i < padCount; ++i)
            captureSnapshot(advanceVisiblePad(firstPad, i, settings_.padsPerBank,
                                             settings_.midiBankMode), snapshots[i]);
    });
    if (!valid) return false;
    std::array<std::uint64_t, 4> edges{};
    double rate = 0.0;
    for (std::uint32_t i = 0; i < padCount; ++i) {
        const auto& metadata = snapshots[i].metadata;
        edges[i + 1U] = edges[i] + metadata.frames;
        if (metadata.frames != 0U) {
            if (rate != 0.0 && std::abs(rate - metadata.sampleRate) > 0.5) return false;
            rate = metadata.sampleRate;
        }
    }
    if (end > edges[padCount] || end - start > UINT32_MAX) return false;
    result = {};
    result.pad = firstPad;
    result.frames = static_cast<std::uint32_t>(end - start);
    result.sampleRate = rate > 1.0 ? rate : 48000.0;
    for (std::size_t bin = 0; bin < sms::audio::kWaveformBins; ++bin) {
        const auto first = start + (end - start) * bin / sms::audio::kWaveformBins;
        const auto last = start + (end - start) * (bin + 1U) / sms::audio::kWaveformBins;
        float low = 1.0f, high = -1.0f;
        for (auto frame = first; frame < std::max(first + 1U, last) && frame < end; ++frame) {
            std::uint32_t local = 0;
            while (local + 1U < padCount && frame >= edges[local + 1U]) ++local;
            const auto offset = static_cast<std::uint32_t>(frame - edges[local]);
            low = std::min({low, snapshotSample(snapshots[local], offset, 0), snapshotSample(snapshots[local], offset, 1)});
            high = std::max({high, snapshotSample(snapshots[local], offset, 0), snapshotSample(snapshots[local], offset, 1)});
        }
        result.minimum[bin] = low <= high ? low : 0.0f;
        result.maximum[bin] = low <= high ? high : 0.0f;
    }
    return true;
}

bool SamplerEngine::getChopSnapshot(const std::uint32_t firstPad,
    const std::uint32_t padCount, std::span<sms::audio::WaveformSummary> summaries,
    std::span<std::uint64_t> generations) const {
    if (padCount != 3U || firstPad >= kPadCount || padCount > kPadCount - firstPad ||
        summaries.size() != padCount || generations.size() != padCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    std::array<Snapshot, 3> snapshots;
    std::array<std::uint32_t, 3> slots{};
    bool valid = false;
    dispatchControl([&]() noexcept {
        valid = !settings_.armed && advanceVisiblePad(firstPad, padCount - 1U,
            settings_.padsPerBank, settings_.midiBankMode) < kPadCount;
        if (valid) for (std::uint32_t i = 0; i < padCount; ++i) {
            slots[i] = advanceVisiblePad(firstPad, i, settings_.padsPerBank, settings_.midiBankMode);
            captureSnapshot(slots[i], snapshots[i]);
        }
    });
    if (!valid) return false;
    for (std::uint32_t i = 0; i < padCount; ++i) {
        const auto& snapshot = snapshots[i];
        if (snapshot.metadata.recording) return false;
        generations[i] = snapshot.metadata.generation;
        auto& result = summaries[i];
        result = {};
        result.pad = slots[i];
        result.frames = snapshot.metadata.frames;
        result.sampleRate = snapshot.metadata.sampleRate;
        for (std::size_t bin = 0; bin < sms::audio::kWaveformBins; ++bin) {
            const auto first = static_cast<std::uint32_t>(static_cast<std::uint64_t>(result.frames) * bin / sms::audio::kWaveformBins);
            const auto last = static_cast<std::uint32_t>(static_cast<std::uint64_t>(result.frames) * (bin + 1U) / sms::audio::kWaveformBins);
            float low = 1.0f, high = -1.0f;
            for (auto frame = first; frame < std::max(first + 1U, last) && frame < result.frames; ++frame) {
                low = std::min({low, snapshotSample(snapshot, frame, 0), snapshotSample(snapshot, frame, 1)});
                high = std::max({high, snapshotSample(snapshot, frame, 0), snapshotSample(snapshot, frame, 1)});
            }
            result.minimum[bin] = low <= high ? low : 0.0f;
            result.maximum[bin] = low <= high ? high : 0.0f;
        }
    }
    return true;
}

bool SamplerEngine::exportPad(const std::uint32_t pad, PadData& destination,
    sms::dsp::SamplePlaybackSettings* playback, sms::dsp::SampleMixerSettings* mixer) const {
    if (pad >= kPadCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    Snapshot snapshot;
    dispatchControl([&]() noexcept { captureSnapshot(pad, snapshot); });
    copySnapshot(snapshot, destination, playback, mixer);
    return true;
}

void SamplerEngine::capturePublishedSnapshot(const std::uint32_t pad, Snapshot& result) const {
    const auto& p = pads_[pad];
    for (;;) {
        const auto before = p.publicationSequence.load(std::memory_order_acquire);
        if ((before & 1U) != 0U) { std::this_thread::yield(); continue; }
        result.metadata = padMetadata(pad);
        result.playback = padPlaybackSettings(pad);
        result.mixer = padMixerSettings(pad);
        Storage* storage = p.publishedStorage.load(std::memory_order_acquire);
        if (result.metadata.frames == 0U || result.metadata.recording) storage = nullptr;
        // Imported allocations cannot be deleted while storageControlMutex_ is held.
        // Capture descriptors are permanent. CAS acquisition prevents their reuse
        // while this reference is being validated against the publication sequence.
        if (storage) {
            auto references = storage->references.load(std::memory_order_acquire);
            while (references != 0U && !storage->references.compare_exchange_weak(
                references, references + 1U, std::memory_order_acq_rel)) {}
            if (references == 0U) continue; // retired descriptors must never be resurrected
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (p.publicationSequence.load(std::memory_order_acquire) == before) {
            result.storage = storage;
            return;
        }
        if (storage) storage->references.fetch_sub(1U, std::memory_order_release);
    }
}

void SamplerEngine::captureNewestSnapshot(const std::uint32_t pad, Snapshot& snapshot) const {
    capturePublishedSnapshot(pad, snapshot);
    overlayPendingState(pad, snapshot);
}

std::uint64_t SamplerEngine::snapshotFingerprint(const Snapshot& snapshot) const {
    SampleStoragePool::StereoReader read(storagePool_, snapshot.storage);
    return fingerprintAudio(snapshot.storage ? snapshot.metadata.frames : 0U,
        snapshot.metadata.sampleRate, [&read](const std::uint32_t frame) { return read(frame); });
}

void SamplerEngine::padProvenance(const std::span<std::uint64_t, kPadCount> provenance,
    const std::span<std::uint64_t> generations) const {
    const std::lock_guard lock(storageControlMutex_);
    for (std::uint32_t pad = 0; pad < kPadCount; ++pad) {
        Snapshot snapshot;
        captureNewestSnapshot(pad, snapshot);
        provenance[pad] = snapshot.storage
            ? snapshot.storage->provenance.load(std::memory_order_acquire) : 0U;
        if (generations.size() == kPadCount) generations[pad] = snapshot.metadata.generation;
    }
}

std::uint64_t SamplerEngine::padAudioFingerprint(const std::uint32_t pad,
                                                 std::uint32_t* const frames) const {
    if (frames) *frames = 0U;
    if (pad >= kPadCount) return 0U;
    const std::lock_guard lock(storageControlMutex_);
    Snapshot snapshot;
    captureNewestSnapshot(pad, snapshot);
    if (frames && snapshot.storage) *frames = snapshot.metadata.frames;
    return snapshotFingerprint(snapshot);
}

bool SamplerEngine::setPadProvenance(const std::uint32_t pad, const std::uint64_t provenance,
                                     const std::uint64_t expectedFingerprint) {
    if (pad >= kPadCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    Snapshot snapshot;
    captureNewestSnapshot(pad, snapshot);
    // The snapshot reference pins the descriptor, so a capture cannot be reused
    // (and reset) while it is tagged. A later replacement simply drops the tag.
    if (!snapshot.storage || snapshotFingerprint(snapshot) != expectedFingerprint) return false;
    snapshot.storage->provenance.store(provenance, std::memory_order_release);
    return true;
}

bool SamplerEngine::exportPublishedPad(const std::uint32_t pad, PadData& destination,
    sms::dsp::SamplePlaybackSettings* playback, sms::dsp::SampleMixerSettings* mixer) const {
    if (pad >= kPadCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    Snapshot snapshot;
    capturePublishedSnapshot(pad, snapshot);
    overlayPendingState(pad, snapshot);
    copySnapshot(snapshot, destination, playback, mixer);
    return true;
}

void SamplerEngine::snapshotPadSettings(const std::uint32_t pad,
    sms::dsp::SamplePlaybackSettings& playback, sms::dsp::SampleMixerSettings& mixer) const {
    if (pad >= kPadCount) { playback = {}; mixer = {}; return; }
    const std::lock_guard lock(storageControlMutex_);
    Snapshot snapshot;
    capturePublishedSnapshot(pad, snapshot);
    overlayPendingState(pad, snapshot);
    playback = snapshot.playback;
    mixer = snapshot.mixer;
}

void SamplerEngine::copySnapshot(const Snapshot& snapshot, PadData& destination,
    sms::dsp::SamplePlaybackSettings* playback, sms::dsp::SampleMixerSettings* mixer) const {
    destination.sampleRate = snapshot.metadata.sampleRate;
    destination.frames = snapshot.metadata.frames;
    destination.peak = snapshot.metadata.peak;
    destination.rms = snapshot.metadata.rms;
    destination.generation = snapshot.metadata.generation;
    if (playback) *playback = snapshot.playback;
    if (mixer) *mixer = snapshot.mixer;
    destination.stereo.resize(static_cast<std::size_t>(destination.frames) * 2U);
    storagePool_.copySamples(snapshot.storage, destination.stereo);
}

SamplerEngine::Storage* SamplerEngine::prepareStorage(const PadData& source) {
    return storagePool_.prepareImport(source, sample_rate_, max_frames_);
}

void SamplerEngine::publishStorage(const std::uint32_t pad, Storage* storage,
                                   const bool resetSettings) noexcept {
    if (!storage) { clearPad(pad); return; }
    auto& p = pads_[pad];
    const PadMutation publication(p);
    stopChopPreview();
    if (activePad_ == static_cast<std::int32_t>(pad)) {
        activePad_ = -1; nextPad_ = pad; sessionComplete_ = false;
    }
    hardStopVoice(pad);
    p.recording = p.held = false;
    p.publishedRecording.store(false, std::memory_order_release);
    releasePadBlocks(pad);
    storage->references.fetch_add(1, std::memory_order_relaxed);
    p.storage = storage;
    p.allocatedBlocks = (storage->frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
    used_blocks_ += p.allocatedBlocks;
    p.sourceSampleRate.store(storage->sampleRate, std::memory_order_release);
    p.recordedFrames = p.recordPosition = storage->frames;
    p.publishedFrames.store(storage->frames, std::memory_order_release);
    p.publishedPeak.store(storage->peak, std::memory_order_relaxed);
    p.publishedRms.store(storage->rms, std::memory_order_relaxed);
    p.occupied.store(true, std::memory_order_release);
    if (resetSettings) { setPadPlaybackSettingsDirect(pad, {}); setPadMixerSettingsDirect(pad, {}); }
    p.generation.fetch_add(1, std::memory_order_release);
}

bool SamplerEngine::importPad(const std::uint32_t pad, const PadData& source,
                              const bool resetEditorSettings,
    const sms::dsp::SamplePlaybackSettings* playback,
    const sms::dsp::SampleMixerSettings* mixer,
    const std::optional<std::uint64_t> expectedGeneration) {
    if (pad >= kPadCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    std::uint64_t baseline = 0;
    bool recording = false;
    dispatchControl([&]() noexcept { const auto m = padMetadata(pad); baseline = m.generation; recording = m.recording; });
    if (recording || (expectedGeneration && *expectedGeneration != baseline)) return false;
    auto* storage = prepareStorage(source);
    if (!storage) return false;
    bool imported = false;
    dispatchControl([&]() noexcept {
        const auto required = (storage->frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
        if (pads_[pad].generation.load(std::memory_order_acquire) != baseline ||
            pads_[pad].recording || required > total_blocks_ - used_blocks_ + pads_[pad].allocatedBlocks) return;
        const PadMutation publication(pads_[pad]);
        publishStorage(pad, storage, resetEditorSettings);
        if (playback) setPadPlaybackSettingsDirect(pad, *playback);
        if (mixer) setPadMixerSettingsDirect(pad, *mixer);
        imported = true;
    });
    collectImportedStorage();
    return imported;
}

bool SamplerEngine::rechopPads(const std::uint32_t firstPad, const std::uint32_t padCount,
    const std::span<const std::int64_t> boundaryOffsets,
    const std::span<const std::uint64_t> expectedGenerations,
    const EngineSettings* expectedSettings) {
    if (padCount < 2U || padCount > kPadsPerBank || firstPad >= kPadCount ||
        padCount > kPadCount - firstPad || boundaryOffsets.size() != padCount - 1U ||
        (!expectedGenerations.empty() && expectedGenerations.size() != padCount)) return false;
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    std::array<Snapshot, kPadsPerBank> snapshots;
    std::array<std::uint32_t, kPadsPerBank> slots{};
    EngineSettings baselineSettings;
    bool valid = false;
    dispatchControl([&]() noexcept {
        baselineSettings = settings_;
        valid = !settings_.armed && (!expectedSettings ||
            (settings_.padsPerBank == expectedSettings->padsPerBank &&
             settings_.midiBankMode == expectedSettings->midiBankMode)) &&
            advanceVisiblePad(firstPad, padCount - 1U,
            settings_.padsPerBank, settings_.midiBankMode) < kPadCount;
        if (valid) for (std::uint32_t i = 0; i < padCount; ++i) {
            slots[i] = advanceVisiblePad(firstPad, i, settings_.padsPerBank, settings_.midiBankMode);
            captureSnapshot(slots[i], snapshots[i]);
        }
    });
    if (!valid) return false;
    std::array<std::uint64_t, kPadsPerBank + 1U> edges{}, moved{};
    double rate = 0.0;
    for (std::uint32_t i = 0; i < padCount; ++i) {
        const auto& m = snapshots[i].metadata;
        if (m.recording || (!expectedGenerations.empty() && expectedGenerations[i] != m.generation)) return false;
        if (m.frames) {
            if (rate != 0.0 && std::abs(rate - m.sampleRate) > 0.5) return false;
            rate = m.sampleRate;
        }
        edges[i + 1U] = edges[i] + m.frames;
    }
    if (rate == 0.0) return false;
    for (std::uint32_t i = 1; i < padCount; ++i) {
        const auto boundary = static_cast<std::int64_t>(edges[i]) + boundaryOffsets[i - 1U];
        if (boundary < 0 || static_cast<std::uint64_t>(boundary) < moved[i - 1U]) return false;
        moved[i] = static_cast<std::uint64_t>(boundary);
    }
    moved[padCount] = edges[padCount];
    std::array<Storage*, kPadsPerBank> replacements{};
    std::array<sms::dsp::SamplePlaybackSettings, kPadsPerBank> playback{};
    std::uint32_t required = 0;
    for (std::uint32_t i = 0; i < padCount; ++i) {
        if (moved[i + 1U] < moved[i] || moved[i + 1U] - moved[i] > max_frames_) return false;
        PadData staged;
        staged.sampleRate = rate;
        staged.frames = static_cast<std::uint32_t>(moved[i + 1U] - moved[i]);
        required += (staged.frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
        if (!staged.frames) continue;
        const bool changed = moved[i] != edges[i] || moved[i + 1U] != edges[i + 1U];
        if (!changed) {
            playback[i] = snapshots[i].playback;
        } else if (snapshots[i].metadata.frames) {
            // Stored markers follow local playback direction. Rebase in raw
            // source coordinates; global Reverse does not change stored markers.
            const bool reverse = snapshots[i].mixer.reverse >= 0.5f;
            const auto original = reverse ? sms::dsp::mirroredRegion(snapshots[i].playback)
                                          : snapshots[i].playback;
            const double oldFrames = snapshots[i].metadata.frames;
            const double start = (static_cast<double>(edges[i]) + original.start * oldFrames -
                                  static_cast<double>(moved[i])) / staged.frames;
            const double end = (static_cast<double>(edges[i]) + original.end * oldFrames -
                                static_cast<double>(moved[i])) / staged.frames;
            // Edge markers follow the new edge. Interior markers keep their
            // source positions while inside the new slice, otherwise reset only
            // that marker. ADSR retains the changed-pad default/reset policy.
            if (original.start != 0.0f && start >= 0.0 && start < 1.0)
                playback[i].start = static_cast<float>(start);
            if (original.end != 1.0f && end > 0.0 && end <= 1.0)
                playback[i].end = static_cast<float>(end);
            playback[i] = sms::dsp::sanitize(playback[i]);
            if (reverse) playback[i] = sms::dsp::mirroredRegion(playback[i]);
        }
        staged.stereo.resize(static_cast<std::size_t>(staged.frames) * 2U);
        double squares = 0;
        std::uint32_t sourcePad = 0;
        for (std::uint32_t frame = 0; frame < staged.frames; ++frame) {
            const auto sourceFrame = moved[i] + frame;
            while (sourcePad + 1U < padCount && sourceFrame >= edges[sourcePad + 1U]) ++sourcePad;
            for (std::uint32_t channel = 0; channel < 2U; ++channel) {
                const float sample = snapshotSample(snapshots[sourcePad], static_cast<std::uint32_t>(sourceFrame - edges[sourcePad]), channel);
                staged.stereo[static_cast<std::size_t>(frame) * 2U + channel] = sample;
                staged.peak = std::max(staged.peak, std::abs(sample));
                squares += static_cast<double>(sample) * sample;
            }
        }
        staged.rms = static_cast<float>(std::sqrt(squares / (static_cast<double>(staged.frames) * 2.0)));
        replacements[i] = prepareStorage(staged);
        if (!replacements[i]) return false;
    }
    bool applied = false;
    dispatchControl([&]() noexcept {
        if (settings_.armed || settings_.padsPerBank != baselineSettings.padsPerBank ||
            settings_.midiBankMode != baselineSettings.midiBankMode) return;
        std::uint32_t oldBlocks = 0;
        for (std::uint32_t i = 0; i < padCount; ++i) {
            if (pads_[slots[i]].generation.load(std::memory_order_acquire) != snapshots[i].metadata.generation) return;
            oldBlocks += pads_[slots[i]].allocatedBlocks;
        }
        if (required > total_blocks_ - used_blocks_ + oldBlocks) return;
        // Release the whole transaction's capacity before publishing any replacement.
        for (std::uint32_t i = 0; i < padCount; ++i) PadMutation::begin(pads_[slots[i]]);
        for (std::uint32_t i = 0; i < padCount; ++i) releasePadBlocks(slots[i]);
        for (std::uint32_t i = 0; i < padCount; ++i) {
            publishStorage(slots[i], replacements[i], false);
            setPadPlaybackSettingsDirect(slots[i], playback[i]);
            if (replacements[i]) setPadMixerSettingsDirect(slots[i], snapshots[i].mixer);
        }
        for (std::uint32_t i = 0; i < padCount; ++i) PadMutation::finish(pads_[slots[i]]);
        applied = true;
    });
    collectImportedStorage();
    return applied;
}

bool SamplerEngine::importPads(const std::span<const PadImport> imports,
                               const EngineSettings* const expectedSettings) {
    if (imports.empty() || imports.size() > kPadCount) return false;
    std::array<bool, kPadCount> seen{};
    for (const auto& import : imports) {
        if (import.pad >= kPadCount || seen[import.pad]) return false;
        seen[import.pad] = true;
    }
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    std::array<Storage*, kPadCount> prepared{};
    std::uint64_t required = 0;
    for (std::size_t i = 0; i < imports.size(); ++i) {
        if (!imports[i].audio) continue;
        prepared[i] = prepareStorage(*imports[i].audio);
        if (!prepared[i]) { collectImportedStorage(); return false; }
        prepared[i]->provenance.store(imports[i].provenance, std::memory_order_relaxed);
        required += (prepared[i]->frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
    }
    bool applied = false;
    dispatchControl([&]() noexcept {
        if (settings_.armed || (expectedSettings &&
            (settings_.padsPerBank != expectedSettings->padsPerBank ||
             settings_.midiBankMode != expectedSettings->midiBankMode))) return;
        std::uint64_t oldBlocks = 0;
        for (const auto& import : imports) {
            const auto& p = pads_[import.pad];
            if (p.recording || (import.expectedGeneration &&
                p.generation.load(std::memory_order_acquire) != *import.expectedGeneration)) return;
            oldBlocks += p.allocatedBlocks;
        }
        if (required > static_cast<std::uint64_t>(total_blocks_) - used_blocks_ + oldBlocks) return;
        // Release the whole transaction's capacity before publishing any replacement.
        for (const auto& import : imports) PadMutation::begin(pads_[import.pad]);
        for (const auto& import : imports) releasePadBlocks(import.pad);
        for (std::size_t i = 0; i < imports.size(); ++i) {
            const auto pad = imports[i].pad;
            publishStorage(pad, prepared[i], false); // nullptr clears and resets settings
            if (!prepared[i]) continue;
            setPadPlaybackSettingsDirect(pad, imports[i].playback);
            setPadMixerSettingsDirect(pad, imports[i].mixer);
        }
        for (const auto& import : imports) PadMutation::finish(pads_[import.pad]);
        applied = true;
    });
    collectImportedStorage();
    return applied;
}

bool SamplerEngine::setSource(const PadData* const audio, const std::uint64_t sourceId) {
    if (audio && sourceId == 0U) return false;
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    Storage* replacement = nullptr;
    if (audio) {
        replacement = storagePool_.prepareImport(*audio, sample_rate_, kMaximumPadFrames);
        if (!replacement) { collectImportedStorage(); return false; }
        replacement->references.fetch_add(1U, std::memory_order_relaxed); // engine reference
    }
    Storage* previous = nullptr;
    // The dispatch first installs any queued restoreSource, so this one is newest.
    dispatchControl([&]() noexcept {
        stopSourcePreview(); // it reads source_, so stop before the swap
        previous = source_.load(std::memory_order_relaxed);
        source_.store(replacement, std::memory_order_relaxed);
        sourceId_.store(replacement ? sourceId : 0U, std::memory_order_relaxed);
    });
    latestPendingSource_ = nullptr;
    if (previous) previous->references.fetch_sub(1U, std::memory_order_release);
    collectImportedStorage();
    return true;
}

bool SamplerEngine::restoreSource(const PadData* const audio, const std::uint64_t sourceId) {
    if (audio && sourceId == 0U) return false;
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    auto pending = std::make_unique<PendingSource>();
    if (audio) {
        pending->storage = storagePool_.prepareImport(*audio, sample_rate_, kMaximumPadFrames);
        if (!pending->storage) { collectImportedStorage(); return false; }
        pending->storage->references.fetch_add(1U, std::memory_order_relaxed); // pending reference
        pending->id = sourceId;
    }
    auto* update = pending.get();
    pendingSourceOwners_.push_back(std::move(pending));
    latestPendingSource_ = update;
    // Whoever exchanges an update out owns its reference: the audio owner
    // installs it; here an uninstalled older restore is superseded.
    if (auto* previous = pendingSource_.exchange(update, std::memory_order_acq_rel)) {
        if (previous->storage) previous->storage->references.fetch_sub(1U, std::memory_order_release);
        previous->consumed.store(true, std::memory_order_release);
    }
    return true;
}

void SamplerEngine::applyPendingSource() noexcept {
    auto* update = pendingSource_.exchange(nullptr, std::memory_order_acq_rel);
    if (!update) return;
    stopSourcePreview();
    auto* previous = source_.load(std::memory_order_relaxed);
    source_.store(update->storage, std::memory_order_relaxed);
    sourceId_.store(update->storage ? update->id : 0U, std::memory_order_relaxed);
    if (previous) previous->references.fetch_sub(1U, std::memory_order_release);
    update->installed.store(true, std::memory_order_release); // after the stores above
    update->consumed.store(true, std::memory_order_release);
}

SamplerEngine::Storage* SamplerEngine::newestSource(std::uint64_t& id) const noexcept {
    // A queued source is newest until the audio owner marks it installed; after
    // that no store can race this reader, which holds the mutex every writer needs.
    if (const auto* pending = latestPendingSource_;
        pending && !pending->installed.load(std::memory_order_acquire)) {
        id = pending->storage ? pending->id : 0U;
        return pending->storage;
    }
    id = sourceId_.load(std::memory_order_acquire);
    return source_.load(std::memory_order_acquire);
}

SamplerEngine::Storage* SamplerEngine::pinSource(const std::uint64_t expectedId,
                                                 SourceInfo& info) const {
    const std::lock_guard lock(storageControlMutex_);
    std::uint64_t id = 0U;
    auto* source = newestSource(id);
    if (!source || (expectedId != 0U && expectedId != id)) return nullptr;
    source->references.fetch_add(1U, std::memory_order_relaxed);
    info = {id, source->frames, source->sampleRate, source->peak, source->rms};
    return source;
}

SourceInfo SamplerEngine::sourceInfo() const {
    const std::lock_guard lock(storageControlMutex_);
    std::uint64_t id = 0U;
    const auto* source = newestSource(id);
    if (!source) return {};
    return {id, source->frames, source->sampleRate, source->peak, source->rms};
}

bool SamplerEngine::exportSource(PadData& destination, std::uint64_t* const sourceId) const {
    SourceInfo info;
    auto* source = pinSource(0U, info);
    if (!source) return false;
    const SourceRelease release{source};
    destination.sampleRate = info.sampleRate;
    destination.frames = info.frames;
    destination.peak = info.peak;
    destination.rms = info.rms;
    destination.generation = 0U;
    destination.stereo.resize(static_cast<std::size_t>(info.frames) * 2U);
    storagePool_.copySamples(*source, 0U, destination.stereo);
    if (sourceId) *sourceId = info.id;
    return true;
}

bool SamplerEngine::copySourceRange(const std::uint64_t sourceId, const std::uint32_t first,
    const std::uint32_t count, PadData& destination) const {
    if (sourceId == 0U || count == 0U) return false;
    SourceInfo info;
    auto* source = pinSource(sourceId, info);
    if (!source) return false;
    const SourceRelease release{source};
    if (first >= info.frames || count > info.frames - first) return false;
    destination.sampleRate = info.sampleRate;
    destination.frames = count;
    destination.generation = 0U;
    destination.stereo.resize(static_cast<std::size_t>(count) * 2U);
    storagePool_.copySamples(*source, first, destination.stereo);
    float peak = 0.0f;
    double squares = 0.0;
    for (const float sample : destination.stereo) {
        peak = std::max(peak, std::abs(sample));
        squares += static_cast<double>(sample) * sample;
    }
    destination.peak = peak;
    destination.rms = static_cast<float>(std::sqrt(squares / (static_cast<double>(count) * 2.0)));
    return true;
}

bool SamplerEngine::summarizeSourceRange(const std::uint64_t sourceId, const std::uint32_t start,
    const std::uint32_t end, const std::span<sms::audio::WaveformSummary> tiles) const {
    if (sourceId == 0U || start >= end || tiles.empty() ||
        tiles.size() > kMaximumSourceSummaryTiles) return false;
    SourceInfo info;
    auto* source = pinSource(sourceId, info);
    if (!source) return false;
    const SourceRelease release{source};
    if (end > info.frames) return false;
    // Scan without the control mutex: a long source must not stall pad workflows.
    SampleStoragePool::StereoReader read(storagePool_, source);
    const std::uint64_t length = end - start;
    for (std::size_t tile = 0; tile < tiles.size(); ++tile) {
        const auto first = start + static_cast<std::uint32_t>(length * tile / tiles.size());
        const auto last = start + static_cast<std::uint32_t>(length * (tile + 1U) / tiles.size());
        auto& summary = tiles[tile];
        summary = {};
        summary.frames = last - first;
        summary.sampleRate = info.sampleRate;
        const std::uint64_t frames = summary.frames;
        for (std::size_t bin = 0; frames != 0U && bin < sms::audio::kWaveformBins; ++bin) {
            const auto binFirst = static_cast<std::uint32_t>(bin * frames / sms::audio::kWaveformBins);
            const auto binLast = std::max(binFirst + 1U, static_cast<std::uint32_t>(
                (bin + 1U) * frames / sms::audio::kWaveformBins));
            float low = 1.0f;
            float high = -1.0f;
            for (std::uint32_t frame = binFirst; frame < std::min<std::uint64_t>(binLast, frames); ++frame) {
                const auto sample = read(first + frame);
                low = std::min({low, sample[0], sample[1]});
                high = std::max({high, sample[0], sample[1]});
            }
            summary.minimum[bin] = std::clamp(low, -1.0f, 1.0f);
            summary.maximum[bin] = std::clamp(high, -1.0f, 1.0f);
        }
    }
    return true;
}

void SamplerEngine::movePadContents(const std::uint32_t source,
                                    const std::uint32_t destination) noexcept {
    auto& from = pads_[source];
    auto& to = pads_[destination];
    const PadMutation sourcePublication(from), destinationPublication(to);
    const auto playback = padPlaybackSettings(source);
    const auto mixer = padMixerSettings(source);

    hardStopVoice(source);
    hardStopVoice(destination);
    to.recording = false;
    from.recording = false;
    to.publishedRecording.store(false, std::memory_order_release);
    from.publishedRecording.store(false, std::memory_order_release);
    releasePadBlocks(destination);
    to.storage = from.storage;
    from.storage = nullptr;

    to.recordedFrames = from.recordedFrames;
    to.recordPosition = from.recordPosition;
    to.allocatedBlocks = from.allocatedBlocks;
    to.recordPeak = from.recordPeak;
    to.recordSumSquares = from.recordSumSquares;
    to.sourceSampleRate.store(
        from.sourceSampleRate.load(std::memory_order_acquire), std::memory_order_release);
    to.publishedFrames.store(
        from.publishedFrames.load(std::memory_order_acquire), std::memory_order_release);
    to.publishedPeak.store(
        from.publishedPeak.load(std::memory_order_relaxed), std::memory_order_relaxed);
    to.publishedRms.store(
        from.publishedRms.load(std::memory_order_relaxed), std::memory_order_relaxed);
    to.occupied.store(true, std::memory_order_release);
    setPadPlaybackSettingsDirect(destination, playback);
    setPadMixerSettingsDirect(destination, mixer);

    from.recordedFrames = 0U;
    from.recordPosition = 0U;
    from.allocatedBlocks = 0U;
    from.recordPeak = 0.0f;
    from.recordSumSquares = 0.0;
    from.sourceSampleRate.store(capture_rate_, std::memory_order_release);
    from.publishedFrames.store(0U, std::memory_order_release);
    from.publishedPeak.store(0.0f, std::memory_order_relaxed);
    from.publishedRms.store(0.0f, std::memory_order_relaxed);
    from.occupied.store(false, std::memory_order_release);
    setPadPlaybackSettingsDirect(source, {});
    setPadMixerSettingsDirect(source, {});
    from.generation.fetch_add(1U, std::memory_order_release);
    to.generation.fetch_add(1U, std::memory_order_release);
}

SamplerEngine::CollapseGapPlan SamplerEngine::planCollapsePadGap(
    const std::uint32_t firstPad, const std::uint32_t padCount,
    const std::uint32_t targetPad) const noexcept {
    const std::uint32_t visibleFirst = static_cast<std::uint32_t>(settings_.activeBank) *
        bankStride(settings_.padsPerBank, settings_.midiBankMode);
    if (settings_.armed || activePad_ >= 0 || firstPad != visibleFirst ||
        padCount != settings_.padsPerBank || padCount == 0U || padCount > kPadsPerBank ||
        firstPad >= kPadCount || padCount > kPadCount - firstPad ||
        targetPad < firstPad || targetPad >= firstPad + padCount ||
        pads_[targetPad].occupied.load(std::memory_order_acquire))
        return {};

    const auto first = visiblePadIndex(firstPad, settings_.padsPerBank, settings_.midiBankMode);
    const auto target = first + (targetPad - firstPad);
    auto occupied = [&](const std::uint32_t index) noexcept {
        return pads_[padForVisibleIndex(index, settings_.padsPerBank,
            settings_.midiBankMode)].occupied.load(std::memory_order_acquire);
    };
    CollapseGapPlan plan;
    plan.gapStart = target;
    while (plan.gapStart > first && !occupied(plan.gapStart - 1U))
        --plan.gapStart;
    auto end = first + padCount;
    if (targetPad == firstPad + padCount - 1U && settings_.activeBank + 1U < kBankCount)
        end += padCount;
    plan.runStart = target + 1U;
    while (plan.runStart < end && !occupied(plan.runStart))
        ++plan.runStart;
    plan.runEnd = plan.runStart;
    while (plan.runEnd < end && occupied(plan.runEnd))
        ++plan.runEnd;
    return plan;
}

std::uint32_t SamplerEngine::collapsePadGapShiftCount(const std::uint32_t firstPad,
    const std::uint32_t padCount, const std::uint32_t targetPad) const noexcept {
    const auto plan = planCollapsePadGap(firstPad, padCount, targetPad);
    return plan.runEnd - plan.runStart;
}

bool SamplerEngine::collapsePadGap(const std::uint32_t firstPad,
    const std::uint32_t padCount, const std::uint32_t targetPad,
    std::uint32_t* const affectedPadCount) {
    const std::lock_guard lock(storageControlMutex_);
    bool result = false;
    dispatchControl([&]() noexcept {
        const auto plan = planCollapsePadGap(firstPad, padCount, targetPad);
        if (plan.runStart == plan.runEnd)
            return;
        stopChopPreview();
        const auto gapSize = plan.runStart - plan.gapStart;
        for (auto source = plan.runStart; source < plan.runEnd; ++source)
            movePadContents(padForVisibleIndex(source, settings_.padsPerBank, settings_.midiBankMode),
                padForVisibleIndex(source - gapSize, settings_.padsPerBank, settings_.midiBankMode));
        if (affectedPadCount)
            *affectedPadCount = padForVisibleIndex(plan.runEnd - 1U,
                settings_.padsPerBank, settings_.midiBankMode) - firstPad + 1U;
        lastCommittedPad_ = -1;
        playbackPositionOutput_ = 0.0f;
        playbackPositionHoldFrames_ = 0U;
        playbackPositionWasActive_ = false;
        result = true;
    });
    return result;
}

bool SamplerEngine::splitPadAndShiftRight(const std::uint32_t firstPad,
    const std::uint32_t emptyPad, const std::uint32_t splitFrame,
    const std::span<const std::uint64_t> expectedGenerations,
    const EngineSettings* expectedSettings) {
    if (firstPad >= kPadCount || emptyPad <= firstPad || emptyPad >= kPadCount ||
        expectedGenerations.size() < 2U || expectedGenerations.size() > kPadCount) return false;
    const std::lock_guard lock(storageControlMutex_);
    collectImportedStorage();
    Snapshot snapshot;
    EngineSettings baselineSettings;
    std::array<std::uint32_t, kPadCount> slots{};
    std::uint32_t count = 0;
    bool valid = false;
    auto validate = [&]() noexcept {
        if (expectedSettings && (settings_.activeBank != expectedSettings->activeBank ||
            settings_.padsPerBank != expectedSettings->padsPerBank ||
            settings_.midiBankMode != expectedSettings->midiBankMode)) return false;
        const auto first = visiblePadIndex(firstPad, settings_.padsPerBank, settings_.midiBankMode);
        const auto last = visiblePadIndex(emptyPad, settings_.padsPerBank, settings_.midiBankMode);
        if (settings_.armed || activePad_ >= 0 || first >= kPadCount || last >= kPadCount ||
            last <= first || expectedGenerations.size() != last - first + 1U) return false;
        count = last - first + 1U;
        for (std::uint32_t i = 0; i < count; ++i) {
            slots[i] = padForVisibleIndex(first + i, settings_.padsPerBank, settings_.midiBankMode);
            const auto& p = pads_[slots[i]];
            if (p.generation.load(std::memory_order_acquire) != expectedGenerations[i] ||
                p.occupied.load(std::memory_order_acquire) != (i + 1U < count)) return false;
        }
        return true;
    };
    dispatchControl([&]() noexcept { valid = validate(); baselineSettings = settings_; if (valid) captureSnapshot(firstPad, snapshot); });
    if (!valid || splitFrame == 0U || splitFrame >= snapshot.metadata.frames) return false;
    std::array<Storage*, 2> halves{};
    std::uint32_t required = 0;
    for (std::uint32_t half = 0; half < 2U; ++half) {
        PadData staged;
        staged.sampleRate = snapshot.metadata.sampleRate;
        const auto start = half == 0U ? 0U : splitFrame;
        staged.frames = half == 0U ? splitFrame : snapshot.metadata.frames - splitFrame;
        required += (staged.frames + kSampleBlockFrames - 1U) / kSampleBlockFrames;
        staged.stereo.resize(static_cast<std::size_t>(staged.frames) * 2U);
        double squares = 0;
        for (std::uint32_t frame = 0; frame < staged.frames; ++frame) {
            for (std::uint32_t channel = 0; channel < 2U; ++channel) {
                const auto sample = snapshotSample(snapshot, start + frame, channel);
                staged.stereo[static_cast<std::size_t>(frame) * 2U + channel] = sample;
                staged.peak = std::max(staged.peak, std::abs(sample));
                squares += static_cast<double>(sample) * sample;
            }
        }
        staged.rms = static_cast<float>(std::sqrt(squares / (static_cast<double>(staged.frames) * 2.0)));
        halves[half] = prepareStorage(staged);
    }
    bool applied = false;
    dispatchControl([&]() noexcept {
        if (settings_.activeBank != baselineSettings.activeBank ||
            settings_.padsPerBank != baselineSettings.padsPerBank ||
            settings_.midiBankMode != baselineSettings.midiBankMode ||
            !validate() || required > total_blocks_ - used_blocks_ + pads_[firstPad].allocatedBlocks) return;
        for (std::uint32_t i = 0; i < count; ++i) PadMutation::begin(pads_[slots[i]]);
        stopChopPreview();
        for (std::uint32_t i = count - 1U; i > 1U; --i) movePadContents(slots[i - 1U], slots[i]);
        releasePadBlocks(firstPad);
        publishStorage(firstPad, halves[0], true);
        publishStorage(slots[1], halves[1], true);
        setPadMixerSettingsDirect(firstPad, snapshot.mixer);
        setPadMixerSettingsDirect(slots[1], snapshot.mixer);
        for (std::uint32_t i = 0; i < count; ++i) PadMutation::finish(pads_[slots[i]]);
        lastCommittedPad_ = -1;
        playbackPositionOutput_ = 0.0f;
        playbackPositionHoldFrames_ = 0U;
        playbackPositionWasActive_ = false;
        applied = true;
    });
    collectImportedStorage();
    return applied;
}

void SamplerEngine::startChopPreview(const std::uint32_t firstPad,
                                     const std::uint32_t padCount,
                                     const std::uint64_t sourceFrame,
                                     const std::uint64_t sourceEndFrame) noexcept {
    stopChopPreview();
    if (settings_.armed || padCount == 0U ||
        advanceVisiblePad(firstPad, padCount - 1U, settings_.padsPerBank,
                          settings_.midiBankMode) >= kPadCount || sourceEndFrame <= sourceFrame)
        return;
    for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
        hardStopVoice(pad);
    std::uint64_t remaining = sourceFrame;
    for (std::uint32_t index = 0; index < padCount; ++index) {
        const auto pad = advanceVisiblePad(firstPad, index, settings_.padsPerBank, settings_.midiBankMode);
        const auto frames = pads_[pad].publishedFrames.load(std::memory_order_acquire);
        if (frames == 0U)
            continue;
        if (remaining < frames) {
            chopPreviewFirstPad_ = firstPad;
            chopPreviewPadCount_ = padCount;
            chopPreviewPad_ = pad;
            chopPreviewFrame_ = static_cast<double>(remaining);
            chopPreviewRemainingFrames_ = static_cast<double>(sourceEndFrame - sourceFrame);
            chopPreviewActive_ = true;
            stopSourcePreview(); // the two raw previews are mutually exclusive
            return;
        }
        remaining -= frames;
    }
}

void SamplerEngine::stopChopPreview() noexcept {
    chopPreviewActive_ = false;
    chopPreviewPadCount_ = 0U;
    chopPreviewFrame_ = 0.0;
    chopPreviewRemainingFrames_ = 0.0;
}

void SamplerEngine::setChopMidiPreview(const ChopMidiPreview& preview) noexcept {
    const bool valid = preview.active && preview.firstPad < kPadCount &&
        preview.sourcePadCount > 0U && preview.sourcePadCount <= 3U &&
        preview.previewPadCount <= 3U &&
        advanceVisiblePad(preview.firstPad, preview.sourcePadCount - 1U,
            settings_.padsPerBank, settings_.midiBankMode) < kPadCount &&
        (preview.previewPadCount == 0U ||
         advanceVisiblePad(preview.firstPad, preview.previewPadCount - 1U,
            settings_.padsPerBank, settings_.midiBankMode) < kPadCount);
    if (!valid) {
        chopMidiPreview_ = {};
        stopChopPreview();
        return;
    }
    if (!chopMidiPreview_.active) {
        stopChopPreview();
        for (std::uint32_t pad = 0; pad < kPadCount; ++pad)
            hardStopVoice(pad);
    }
    chopMidiPreview_ = preview;
}

float SamplerEngine::chopPreviewPosition() const noexcept {
    if (!chopPreviewActive_ || chopPreviewRemainingFrames_ <= 0.0 ||
        chopPreviewPad_ >= kPadCount)
        return 0.0f;
    const auto frames = pads_[chopPreviewPad_].publishedFrames.load(std::memory_order_acquire);
    if (frames == 0U ||
        (chopPreviewPad_ == advanceVisiblePad(chopPreviewFirstPad_, chopPreviewPadCount_ - 1U,
            settings_.padsPerBank, settings_.midiBankMode) && chopPreviewFrame_ >= frames))
        return 0.0f;
    return static_cast<float>(chopPreviewPad_ + 1U) +
           static_cast<float>(std::clamp(chopPreviewFrame_ / frames, 0.0, 0.999999));
}

void SamplerEngine::mixChopPreview(float& left, float& right) noexcept {
    if (!chopPreviewActive_ || chopPreviewRemainingFrames_ <= 0.0) {
        stopChopPreview();
        return;
    }
    const auto lastPad = advanceVisiblePad(chopPreviewFirstPad_, chopPreviewPadCount_ - 1U,
        settings_.padsPerBank, settings_.midiBankMode);
    while (chopPreviewPad_ <= lastPad && chopPreviewPad_ < kPadCount) {
        const auto frames = pads_[chopPreviewPad_].publishedFrames.load(std::memory_order_acquire);
        if (frames == 0U) {
            chopPreviewPad_ = advanceVisiblePad(chopPreviewPad_, 1U, settings_.padsPerBank, settings_.midiBankMode);
            continue;
        }
        if (chopPreviewFrame_ < frames)
            break;
        chopPreviewFrame_ -= frames;
        chopPreviewPad_ = advanceVisiblePad(chopPreviewPad_, 1U, settings_.padsPerBank, settings_.midiBankMode);
    }
    if (chopPreviewPad_ > lastPad || chopPreviewPad_ >= kPadCount) {
        stopChopPreview();
        return;
    }

    const auto frames = pads_[chopPreviewPad_].publishedFrames.load(std::memory_order_acquire);
    const auto first = static_cast<std::uint32_t>(chopPreviewFrame_);
    const auto second = std::min(first + 1U, frames - 1U);
    mixInterpolated(pads_[chopPreviewPad_].storage, first, second,
                    static_cast<float>(chopPreviewFrame_ - first), left, right);
    const double sourceRate =
        pads_[chopPreviewPad_].sourceSampleRate.load(std::memory_order_relaxed);
    const double advance = sourceRate / sample_rate_;
    chopPreviewFrame_ += advance;
    chopPreviewRemainingFrames_ -= advance;
    if (chopPreviewRemainingFrames_ <= 0.0)
        stopChopPreview();
}

void SamplerEngine::mixInterpolated(const Storage* const storage, const std::uint32_t first,
    const std::uint32_t second, const float fraction, float& left, float& right) const noexcept {
    SampleStoragePool::StereoReader read(storagePool_, storage);
    const auto a = read(first);
    const auto b = read(second);
    left += a[0] * (1.0f - fraction) + b[0] * fraction;
    right += a[1] * (1.0f - fraction) + b[1] * fraction;
}

void SamplerEngine::startSourcePreview(const std::uint64_t sourceId, const std::uint32_t start,
    const std::uint32_t end, const bool loop) noexcept {
    stopSourcePreview();
    const auto* source = source_.load(std::memory_order_relaxed);
    if (settings_.armed || !source || sourceId == 0U ||
        sourceId != sourceId_.load(std::memory_order_relaxed) ||
        start >= end || end > source->frames)
        return;
    stopChopPreview();
    sourcePreviewStart_ = start;
    sourcePreviewEnd_ = end;
    sourcePreviewLoop_ = loop;
    sourcePreviewFrame_ = static_cast<double>(start);
    sourcePreviewActive_ = true;
}

bool SamplerEngine::updateSourcePreview(const std::uint64_t sourceId, const std::uint32_t start,
    const std::uint32_t end, const bool loop) noexcept {
    const auto* source = source_.load(std::memory_order_relaxed);
    if (!sourcePreviewActive_ || settings_.armed || !source ||
        sourceId != sourceId_.load(std::memory_order_relaxed) || start >= end || end > source->frames)
        return false;
    sourcePreviewStart_ = start;
    sourcePreviewEnd_ = end;
    sourcePreviewLoop_ = loop;
    // Inside the new range the voice keeps going and wraps at the new end; outside it jumps to the start.
    if (sourcePreviewFrame_ < static_cast<double>(start) || sourcePreviewFrame_ >= static_cast<double>(end))
        sourcePreviewFrame_ = static_cast<double>(start);
    return true;
}

void SamplerEngine::stopSourcePreview() noexcept {
    sourcePreviewActive_ = false;
    sourcePreviewFrame_ = 0.0;
}

double SamplerEngine::sourcePreviewPosition() const noexcept {
    const auto* source = source_.load(std::memory_order_relaxed);
    if (!sourcePreviewActive_ || !source || source->frames == 0U) return 0.0;
    return 1.0 + sourcePreviewFrame_ / static_cast<double>(source->frames);
}

void SamplerEngine::mixSourcePreview(float& left, float& right) noexcept {
    if (!sourcePreviewActive_) return;
    const auto first = static_cast<std::uint32_t>(sourcePreviewFrame_);
    // A loop interpolates its last frame toward the loop start, so the seam is continuous.
    const auto second = first + 1U < sourcePreviewEnd_ ? first + 1U :
        (sourcePreviewLoop_ ? sourcePreviewStart_ : first);
    const auto* source = source_.load(std::memory_order_relaxed);
    mixInterpolated(source, first, second, static_cast<float>(sourcePreviewFrame_ - first),
                    left, right);
    sourcePreviewFrame_ += source->sampleRate / sample_rate_;
    if (sourcePreviewFrame_ < static_cast<double>(sourcePreviewEnd_)) return;
    if (!sourcePreviewLoop_) {
        stopSourcePreview();
        return;
    }
    const double length = static_cast<double>(sourcePreviewEnd_ - sourcePreviewStart_);
    sourcePreviewFrame_ = static_cast<double>(sourcePreviewStart_) +
        std::fmod(sourcePreviewFrame_ - static_cast<double>(sourcePreviewEnd_), length);
}

void SamplerEngine::setPadPlaybackSettings(const std::uint32_t pad,
    const sms::dsp::SamplePlaybackSettings& settings) {
    dispatchControl([&]() noexcept { setPadPlaybackSettingsDirect(pad, settings); });
}

void SamplerEngine::setPadMixerSettings(const std::uint32_t pad,
    const sms::dsp::SampleMixerSettings& settings) {
    dispatchControl([&]() noexcept { setPadMixerSettingsDirect(pad, settings); });
}

sms::dsp::SamplePlaybackSettings SamplerEngine::padPlaybackSettings(const std::uint32_t pad) const noexcept {
    if (pad >= kPadCount) return {};
    const auto& p = pads_[pad];
    return sms::dsp::sanitize(sms::dsp::SamplePlaybackSettings{
        p.regionStart.load(std::memory_order_acquire),
        p.regionEnd.load(std::memory_order_acquire),
        p.attackSeconds.load(std::memory_order_acquire),
        p.decaySeconds.load(std::memory_order_acquire),
        p.sustainLevel.load(std::memory_order_acquire),
        p.releaseSeconds.load(std::memory_order_acquire),
    });
}

void SamplerEngine::setPadPlaybackSettingsDirect(
    const std::uint32_t pad, const sms::dsp::SamplePlaybackSettings& requested) noexcept {
    if (pad >= kPadCount) return;
    const auto settings = sms::dsp::sanitize(requested);
    auto& p = pads_[pad];
    const PadMutation publication(p);
    const bool changed =
        p.regionStart.load(std::memory_order_acquire) != settings.start ||
        p.regionEnd.load(std::memory_order_acquire) != settings.end ||
        p.attackSeconds.load(std::memory_order_acquire) != settings.attackSeconds ||
        p.decaySeconds.load(std::memory_order_acquire) != settings.decaySeconds ||
        p.sustainLevel.load(std::memory_order_acquire) != settings.sustainLevel ||
        p.releaseSeconds.load(std::memory_order_acquire) != settings.releaseSeconds;
    p.regionStart.store(settings.start, std::memory_order_release);
    p.regionEnd.store(settings.end, std::memory_order_release);
    p.attackSeconds.store(settings.attackSeconds, std::memory_order_release);
    p.decaySeconds.store(settings.decaySeconds, std::memory_order_release);
    p.sustainLevel.store(settings.sustainLevel, std::memory_order_release);
    p.releaseSeconds.store(settings.releaseSeconds, std::memory_order_release);
    if (changed)
        p.generation.fetch_add(1U, std::memory_order_release);
}

sms::dsp::SampleMixerSettings SamplerEngine::padMixerSettings(
    const std::uint32_t pad) const noexcept
{
    if (pad >= kPadCount) return {};
    const auto& p = pads_[pad];
    return sms::dsp::sanitize(sms::dsp::SampleMixerSettings{
        p.mixerGainDecibels.load(std::memory_order_acquire),
        p.mixerPan.load(std::memory_order_acquire),
        p.mixerTuneSemitones.load(std::memory_order_acquire),
        p.mixerLowpass.load(std::memory_order_acquire),
        p.mixerHighpass.load(std::memory_order_acquire),
        p.mixerFilterSlope.load(std::memory_order_acquire),
        p.mixerDirty.load(std::memory_order_acquire),
        p.mixerReverse.load(std::memory_order_acquire),
        p.mixerGlobalMixer.load(std::memory_order_acquire),
        p.mixerChokeGroup.load(std::memory_order_acquire),
        p.mixerOutputBus.load(std::memory_order_acquire),
        p.mixerHoldLoop.load(std::memory_order_acquire),
        sms::dsp::VintageSettings{
            p.mixerVintageModel.load(std::memory_order_acquire),
            p.mixerVintageVoicing.load(std::memory_order_acquire),
            p.mixerVintageBits.load(std::memory_order_acquire),
            p.mixerVintageRateHz.load(std::memory_order_acquire),
            p.mixerVintageDriveDb.load(std::memory_order_acquire),
            p.mixerVintageToneOctaves.load(std::memory_order_acquire),
            p.mixerVintageMix.load(std::memory_order_acquire),
            p.mixerVintageResonance.load(std::memory_order_acquire)},
        p.mixerGsp.load(std::memory_order_acquire),
        p.mixerEntropy.load(std::memory_order_acquire),
    });
}

void SamplerEngine::setPadMixerSettingsDirect(
    const std::uint32_t pad, const sms::dsp::SampleMixerSettings& requested,
    const bool redirectGlobal) noexcept
{
    if (pad >= kPadCount) return;
    const auto settings = sms::dsp::sanitize(requested);
    auto& p = pads_[pad];
    const PadMutation publication(p);
    const bool changed =
        p.mixerGainDecibels.load(std::memory_order_acquire) != settings.gainDecibels ||
        p.mixerPan.load(std::memory_order_acquire) != settings.pan ||
        p.mixerTuneSemitones.load(std::memory_order_acquire) != settings.tuneSemitones ||
        p.mixerLowpass.load(std::memory_order_acquire) != settings.lowpass ||
        p.mixerHighpass.load(std::memory_order_acquire) != settings.highpass ||
        p.mixerFilterSlope.load(std::memory_order_acquire) != settings.filterSlope ||
        p.mixerDirty.load(std::memory_order_acquire) != settings.dirty ||
        p.mixerReverse.load(std::memory_order_acquire) != settings.reverse ||
        p.mixerGlobalMixer.load(std::memory_order_acquire) != settings.globalMixer ||
        p.mixerChokeGroup.load(std::memory_order_acquire) != settings.chokeGroup ||
        p.mixerOutputBus.load(std::memory_order_acquire) != settings.outputBus ||
        p.mixerHoldLoop.load(std::memory_order_acquire) != settings.holdLoop ||
        p.mixerVintageModel.load(std::memory_order_acquire) != settings.vintage.model ||
        p.mixerVintageVoicing.load(std::memory_order_acquire) != settings.vintage.voicing ||
        p.mixerVintageBits.load(std::memory_order_acquire) != settings.vintage.bits ||
        p.mixerVintageRateHz.load(std::memory_order_acquire) != settings.vintage.rateHz ||
        p.mixerVintageDriveDb.load(std::memory_order_acquire) != settings.vintage.driveDb ||
        p.mixerVintageToneOctaves.load(std::memory_order_acquire) != settings.vintage.toneOctaves ||
        p.mixerVintageMix.load(std::memory_order_acquire) != settings.vintage.mix ||
        p.mixerVintageResonance.load(std::memory_order_acquire) != settings.vintage.resonance ||
        p.mixerGsp.load(std::memory_order_acquire) != settings.gsp ||
        p.mixerEntropy.load(std::memory_order_acquire) != settings.entropy;
    // Bypassing the master changes only its contribution to direction. Keep
    // the latched local direction, current source position, and envelope.
    if (redirectGlobal && settings_.reverse &&
        p.mixerGlobalMixer.load(std::memory_order_acquire) != settings.globalMixer)
        redirectPadVoice(pad, !p.voice.reverse());
    p.mixerGainDecibels.store(settings.gainDecibels, std::memory_order_release);
    p.mixerPan.store(settings.pan, std::memory_order_release);
    p.mixerTuneSemitones.store(settings.tuneSemitones, std::memory_order_release);
    p.mixerLowpass.store(settings.lowpass, std::memory_order_release);
    p.mixerHighpass.store(settings.highpass, std::memory_order_release);
    p.mixerFilterSlope.store(settings.filterSlope, std::memory_order_release);
    p.mixerDirty.store(settings.dirty, std::memory_order_release);
    p.mixerReverse.store(settings.reverse, std::memory_order_release);
    p.mixerGlobalMixer.store(settings.globalMixer, std::memory_order_release);
    p.mixerChokeGroup.store(settings.chokeGroup, std::memory_order_release);
    p.mixerOutputBus.store(settings.outputBus, std::memory_order_release);
    p.mixerHoldLoop.store(settings.holdLoop, std::memory_order_release);
    p.mixerVintageModel.store(settings.vintage.model, std::memory_order_release);
    p.mixerVintageVoicing.store(settings.vintage.voicing, std::memory_order_release);
    p.mixerVintageBits.store(settings.vintage.bits, std::memory_order_release);
    p.mixerVintageRateHz.store(settings.vintage.rateHz, std::memory_order_release);
    p.mixerVintageDriveDb.store(settings.vintage.driveDb, std::memory_order_release);
    p.mixerVintageToneOctaves.store(settings.vintage.toneOctaves, std::memory_order_release);
    p.mixerVintageMix.store(settings.vintage.mix, std::memory_order_release);
    p.mixerVintageResonance.store(settings.vintage.resonance, std::memory_order_release);
    p.mixerGsp.store(settings.gsp, std::memory_order_release);
    p.mixerEntropy.store(settings.entropy, std::memory_order_release);
    if (changed)
        p.generation.fetch_add(1U, std::memory_order_release);
}

void SamplerEngine::clearPad(std::uint32_t pad) noexcept {
    if (pad >= kPadCount) return;
    stopChopPreview();
    auto& p = pads_[pad];
    const PadMutation publication(p);
    if (activePad_ == static_cast<std::int32_t>(pad)) {
        activePad_ = -1;
        nextPad_ = pad;
        sessionComplete_ = false;
    }
    p.recording = p.held = false;
    p.voice.reset();
    p.publishedPlaying.store(false, std::memory_order_release);
    p.publishedRecording.store(false, std::memory_order_release);
    releasePadBlocks(pad);
    p.publishedFrames.store(0, std::memory_order_release);
    p.occupied.store(false, std::memory_order_release);
    p.publishedPeak.store(0.0f, std::memory_order_relaxed);
    p.publishedRms.store(0.0f, std::memory_order_relaxed);
    setPadPlaybackSettingsDirect(pad, {});
    setPadMixerSettingsDirect(pad, {});
    p.generation.fetch_add(1, std::memory_order_release);
}

void SamplerEngine::clearAllPads() noexcept {
    for (std::uint32_t i = 0; i < kPadCount; ++i) clearPad(i);
    activePad_ = -1; lastCommittedPad_ = -1;
    resetCaptureTarget(settings_.armed);
}

void SamplerEngine::finalizeRecording() noexcept { finalizeRequested_.store(true, std::memory_order_release); }
void SamplerEngine::undoLastSlice() noexcept { undoRequested_.store(true, std::memory_order_release); }

} // namespace midichopper
