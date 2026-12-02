#pragma once

#include "Configuration.hpp"
#include "SampleStoragePool.hpp"
#include "PlaybackVoice.hpp"
#include "Audio/WaveformSummary.hpp"
#include "DSP/SampleMixerSettings.hpp"
#include "DSP/SamplePlaybackSettings.hpp"
#include "DSP/StreamingDownsampler.hpp"
#include "DSP/VintageChain.hpp"
#include "DSP/VintageProcessor.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace midichopper {

enum class CaptureMode : std::uint8_t { Sequential, FixedDuration };
// Kept as a source-compatible alias for early clients of the core.
using RecordMode = CaptureMode;
enum class PlaybackMode : std::uint8_t { OneShot, Hold };
enum class MidiEventType : std::uint8_t { NoteOff, NoteOn };

/** A timestamp is an offset into the current process block (zero based). */
struct MidiEvent {
    union { std::uint32_t frameOffset; std::uint32_t frame_offset; };
    std::uint8_t note = 0;
    std::uint8_t velocity = 0;
    MidiEventType type = MidiEventType::NoteOff;

    constexpr MidiEvent() noexcept : frameOffset(0) {}
    constexpr MidiEvent(std::uint32_t offset, std::uint8_t n,
                        std::uint8_t v, MidiEventType t) noexcept
        : frameOffset(offset), note(n), velocity(v), type(t) {}
    [[nodiscard]] constexpr bool isNoteOn() const noexcept { return type == MidiEventType::NoteOn && velocity != 0; }
};

/** Pull sorted events without imposing a fixed per-block event limit. */
struct MidiEventSource {
    void* context = nullptr;
    bool (*next)(void*, MidiEvent&) noexcept = nullptr;
};

struct EngineSettings {
    bool armed = false;
    CaptureMode captureMode = CaptureMode::Sequential;
    PlaybackMode playbackMode = PlaybackMode::OneShot;
    double fixedLengthSeconds = 1.0;
    bool monitorInput = true;
    std::uint8_t baseNote = kDefaultBaseMidiNote;
    std::uint8_t startPad = 0;
    std::uint8_t activeBank = 0;
    MidiBankMode midiBankMode = kDefaultMidiBankMode;
    std::uint8_t padsPerBank = static_cast<std::uint8_t>(kPadsPerBank);
    float preRollMilliseconds = 0.0f;
    float gain = 1.0f; // Pad playback and raw previews only.
    float monitorGain = 1.0f;
    float pan = 0.0f;
    float tuneSemitones = 0.0f;
    float lowpass = 0.0f;
    float highpass = 0.0f;
    float filterSlope = 0.0f;
    float dirty = 0.0f;
    std::uint8_t maxVoices = 1U;
    bool reverse = false; // master orientation combines with each pad's direction
};

struct PadMetadata {
    double sampleRate = 48000.0;
    std::uint32_t frames = 0;
    float peak = 0.0f;
    float rms = 0.0f;
    std::uint64_t generation = 0;
    bool occupied = false;
    bool recording = false;
    bool active = false;
};

struct PlaybackTrigger {
    std::uint32_t pad = kPadCount;
    std::uint64_t generation = 0;
};

struct ChopMidiPreview {
    bool active = false;
    std::uint32_t firstPad = 0;
    std::uint32_t sourcePadCount = 0;
    std::uint32_t previewPadCount = 0;
    std::array<std::uint64_t, 3> sourceFrames{};
    std::array<std::uint64_t, 3> sourceEndFrames{};
};

/** The Main Sample source; id 0 means there is none. */
struct SourceInfo {
    std::uint64_t id = 0U;
    std::uint32_t frames = 0U;
    double sampleRate = 48000.0;
    float peak = 0.0f;
    float rms = 0.0f;
};

/** One pad of an atomic importPads transaction. */
struct PadImport {
    std::uint32_t pad = kPadCount;
    const PadData* audio = nullptr; // nullptr clears the pad and resets its settings
    sms::dsp::SamplePlaybackSettings playback{};
    sms::dsp::SampleMixerSettings mixer{};
    std::uint64_t provenance = 0U; // main-sample link of the new audio
    std::optional<std::uint64_t> expectedGeneration{};
};

/**
 * Allocation-free/lock-free audio engine. Configuration and pad state import
 * are control-thread operations. With an installed dispatcher, transfers may
 * overlap process(); configuration requires host quiescence. Events passed
 * to process() must be sorted by frameOffset.
 *
 * Audio is stereo, non-interleaved. MIDI notes either address the visible pads
 * in the active bank or a gapless sequence across all four visible bank pages,
 * starting at baseNote. Selected Bank retains fixed 16-slot storage banks;
 * All Banks groups sequential sample slots by the selected layout size.
 * When armed in Sequential mode, the first note-on starts a slice at startPad,
 * and each later note-on commits the current slice and advances one visible
 * pad, continuing into the next bank when needed.
 * finalizeRecording() commits the final slice. In FixedDuration mode each
 * note-on starts the next slice and it ends at the configured length. In either
 * mode exhausted prepared storage also ends recording. The default shared pool
 * starts with 30 seconds and refills by 60 seconds at <=15 seconds free. All
 * allocations and destruction happen outside process(). An explicit positive
 * maxRecordSeconds retains the legacy bounded pool for constrained core clients.
 */
/** A vintage chain as atomics (one per float, release/acquire like the other pad mixer fields). */
struct VintageChainAtomics {
    std::array<std::atomic<float>, sms::dsp::kVintageChainFloats> values{};

    VintageChainAtomics() noexcept { store(sms::dsp::VintageChain{}, std::memory_order_relaxed); }

    void store(const sms::dsp::VintageChain& chain, const std::memory_order order = std::memory_order_release) noexcept
    {
        float floats[sms::dsp::kVintageChainFloats];
        sms::dsp::vintageChainToFloats(chain, floats);
        for (std::size_t i = 0; i < values.size(); ++i)
            values[i].store(floats[i], order);
    }

    [[nodiscard]] sms::dsp::VintageChain load() const noexcept
    {
        float floats[sms::dsp::kVintageChainFloats];
        for (std::size_t i = 0; i < values.size(); ++i)
            floats[i] = values[i].load(std::memory_order_acquire);
        return sms::dsp::vintageChainFromFloats(floats);
    }
};

class SamplerEngine {
public:
    explicit SamplerEngine(double sampleRate = 48000.0,
                           double maxRecordSeconds = 0.0);
    ~SamplerEngine() = default;
    /** Install before processing; the adapter dispatches only bounded capture/commit work. */
    void setControlDispatcher(void* context,
        void (*dispatch)(void*, void (*)(void*) noexcept, void*)) noexcept
    { controlContext_ = context; controlDispatch_ = dispatch; }
    SamplerEngine(const SamplerEngine&) = delete;
    SamplerEngine& operator=(const SamplerEngine&) = delete;

    void setSampleRate(double sampleRate); // control thread, reallocates if needed
    [[nodiscard]] double sampleRate() const noexcept { return sample_rate_; }
    [[nodiscard]] double maxRecordSeconds() const noexcept { return max_record_seconds_; }
    /** Physical reserve/free counts use stored recording frames, not host frames. */
    [[nodiscard]] std::uint64_t captureCapacityFrames() const noexcept
    { return storagePool_.captureCapacityFrames(); }
    [[nodiscard]] std::uint64_t freeCaptureFrames() const noexcept
    { return storagePool_.freeCaptureFrames(); }
    [[nodiscard]] bool captureStorageExhausted() const noexcept
    { return captureStorageExhausted_.load(std::memory_order_acquire); }
    [[nodiscard]] bool captureAllocationFailed() const noexcept
    { return storagePool_.captureAllocationFailed(); }
    /** Audio owner: true only for a host-declared offline render. */
    void setOffline(bool offline) noexcept { storagePool_.setOffline(offline); }
    /** Audio owner: 2 * kAuxOutputCount host buffers (L,R per bus) valid for the next
     * process() calls, or nullptr to route every pad to the main output. */
    void setAuxOutputs(float* const* buffers) noexcept { auxOutputs_ = buffers; }
    void reset() noexcept;
    void setSettings(const EngineSettings& settings) noexcept;
    /** Global vintage FX: one processor per stereo bus (main + each auxiliary output) on the
     * summed bus after the voices, before raw previews and output gain. Any non-audio thread;
     * the audio thread adopts it at its next block. Not undoable, not a host parameter. */
    void setGlobalVintage(const sms::dsp::VintageChain& settings) noexcept;
    [[nodiscard]] sms::dsp::VintageChain globalVintage() const noexcept;
    /** Global GSP pitch mode: every pad reads GSP-style (effective = global OR pad). Any thread;
     * voices adopt it at the next block. Not undoable, not a host parameter. */
    void setGlobalGsp(bool enabled) noexcept { globalGsp_.store(enabled, std::memory_order_release); }
    [[nodiscard]] bool globalGsp() const noexcept { return globalGsp_.load(std::memory_order_acquire); }
    /** Global ENTROPY amount 0..1, added to each pad's own (clamped to 1); applies to every pad.
     * Any thread; read at each note-on. Not undoable, not a host parameter. */
    void setGlobalEntropy(const float amount) noexcept
    {
        globalEntropy_.store(std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f,
                             std::memory_order_release);
    }
    [[nodiscard]] float globalEntropy() const noexcept { return globalEntropy_.load(std::memory_order_acquire); }
    [[nodiscard]] EngineSettings settings() const noexcept { return settings_; }

    void process(const float* inputLeft, const float* inputRight,
                 float* outputLeft, float* outputRight,
                 std::uint32_t frames,
                 const MidiEvent* events = nullptr,
                 std::uint32_t eventCount = 0) noexcept;
    void process(const float* inputLeft, const float* inputRight,
                 float* outputLeft, float* outputRight,
                 std::uint32_t frames,
                 std::span<const MidiEvent> events) noexcept;
    void process(const float* inputLeft, const float* inputRight,
                 float* outputLeft, float* outputRight,
                 std::uint32_t frames, MidiEventSource events) noexcept;

    [[nodiscard]] PadMetadata padMetadata(std::uint32_t pad) const noexcept;
    /** Most recent successful MIDI playback trigger; read from the audio thread. */
    [[nodiscard]] PlaybackTrigger lastPlaybackTrigger() const noexcept
    {
        return lastPlaybackTrigger_;
    }
    /** Most recent MIDI note that addressed an empty pad (audio thread; no voice starts). */
    [[nodiscard]] PlaybackTrigger lastEmptyPadTrigger() const noexcept
    {
        return lastEmptyPadTrigger_;
    }
    /**
     * Current recording pad, or the next destination while armed and idle.
     * This is an audio-thread observation; kPadCount means there is no target.
     */
    [[nodiscard]] std::uint32_t captureTargetPad() const noexcept;
    /** Explicitly choose an idle armed capture destination in the active bank. */
    void selectCaptureTarget(std::uint32_t pad) noexcept;
    /** Favorite pads are protected: recording skips them and workflows refuse to change them. */
    void setFavoriteMask(std::uint64_t mask) noexcept { favoriteMask_.store(mask, std::memory_order_release); }
    [[nodiscard]] std::uint64_t favoriteMask() const noexcept { return favoriteMask_.load(std::memory_order_acquire); }
    [[nodiscard]] bool isFavorite(std::uint32_t pad) const noexcept
    { return pad < 64U && ((favoriteMask() >> pad) & 1U) != 0U; }
    /** Copy a stable, already-published pad snapshot on the control/UI thread. */
    [[nodiscard]] bool exportPad(std::uint32_t pad, PadData& destination,
        sms::dsp::SamplePlaybackSettings* playback = nullptr,
        sms::dsp::SampleMixerSettings* mixer = nullptr) const;
    /** Host state reads use published revisions and do not require host processing. */
    [[nodiscard]] bool exportPublishedPad(std::uint32_t pad, PadData& destination,
        sms::dsp::SamplePlaybackSettings* playback = nullptr,
        sms::dsp::SampleMixerSettings* mixer = nullptr) const;
    void snapshotPadSettings(std::uint32_t pad, sms::dsp::SamplePlaybackSettings& playback,
        sms::dsp::SampleMixerSettings& mixer) const;
    /** Summarize retained consecutive visible-pad storage on the control thread while audio continues. */
    [[nodiscard]] bool summarizePadRange(std::uint32_t firstPad, std::uint32_t padCount,
                                         std::uint64_t start, std::uint64_t end,
                                         sms::audio::WaveformSummary& result) const;
    /** Capture a coherent ordinary-editor baseline and summarize retained PCM off-thread. */
    [[nodiscard]] bool getChopSnapshot(std::uint32_t firstPad, std::uint32_t padCount,
        std::span<sms::audio::WaveformSummary> summaries,
        std::span<std::uint64_t> generations) const;
    /** Import/replaces a pad; state restoration may opt out of the normal editor reset. */
    [[nodiscard]] bool importPad(std::uint32_t pad, const PadData& source,
                                 bool resetEditorSettings = true,
        const sms::dsp::SamplePlaybackSettings* playback = nullptr,
        const sms::dsp::SampleMixerSettings* mixer = nullptr,
        std::optional<std::uint64_t> expectedGeneration = {});
    /** Durable state may arrive while an active host has suspended callbacks.
     * A nonzero provenance restores a main-sample link with the audio. */
    [[nodiscard]] bool restorePad(std::uint32_t pad, const PadData* audio,
                                  std::uint64_t provenance = 0U);
    /** Link tags of the newest pad audio, pending restores first; 0 = unlinked
     * or empty. Optional generations (kPadCount entries) come from the same
     * published snapshot, for a later expectedGeneration check. Control thread. */
    void padProvenance(std::span<std::uint64_t, kPadCount> provenance,
                       std::span<std::uint64_t> generations = {}) const;
    /** fingerprint() of the newest pad audio (PadFingerprint.hpp); frames
     * (optional) receives its length, 0 when empty. Control thread. */
    [[nodiscard]] std::uint64_t padAudioFingerprint(std::uint32_t pad,
                                                    std::uint32_t* frames = nullptr) const;
    /** Tag the newest pad audio if its fingerprint matches; 0 unlinks. Control thread. */
    [[nodiscard]] bool setPadProvenance(std::uint32_t pad, std::uint64_t provenance,
                                        std::uint64_t expectedFingerprint);
    void restorePadPlaybackSettings(std::uint32_t pad,
        const sms::dsp::SamplePlaybackSettings& settings);
    void restorePadMixerSettings(std::uint32_t pad,
        const sms::dsp::SampleMixerSettings& settings);
    /** Sample Editor direction action: publish both settings and turn an active
     * voice at its current source position, without retriggering its envelope. */
    void restorePadEditorSettings(std::uint32_t pad,
        const sms::dsp::SamplePlaybackSettings& playback,
        const sms::dsp::SampleMixerSettings& mixer);
    /** Audio-owner: publish staged durable state at the next block; no allocation/free. */
    void applyPendingState() noexcept;
    [[nodiscard]] bool stateRestoreFailed() const noexcept
    { return stateRestoreFailed_.load(std::memory_order_acquire); }
    /**
     * Repartition raw audio across consecutive visible pad slots, across bank boundaries. Empty slots may
     * receive audio, and a zero-length result clears that pad. Boundary offsets
     * are frame deltas from the original boundaries. Optional expectedSettings
     * checks the baseline layout and MIDI mapping before preparing audio.
     * Control thread only.
     */
    [[nodiscard]] bool rechopPads(std::uint32_t firstPad, std::uint32_t padCount,
                                  std::span<const std::int64_t> boundaryOffsets,
                                  std::span<const std::uint64_t> expectedGenerations = {},
                                  const EngineSettings* expectedSettings = nullptr);
    /**
     * Replace or clear up to kPadCount distinct pads in one all-or-nothing
     * transaction, mirroring rechopPads: storage is prepared here, then one
     * dispatch re-checks Arm, recording, every expected generation, capacity
     * and the optional layout/MIDI mapping before publishing all pads. Each
     * imported pad takes the supplied settings. Publication hard-stops a
     * sounding pad. On failure nothing changes. Control thread only.
     */
    [[nodiscard]] bool importPads(std::span<const PadImport> imports,
                                  const EngineSettings* expectedSettings = nullptr);
    static constexpr std::size_t kMaximumSourceSummaryTiles = 4U;
    /**
     * Install, or with nullptr clear, the Main Sample source. Storage is
     * prepared with the pad frame cap (rates above 96 kHz are downsampled);
     * one dispatch swaps it, then the old source is released and collected.
     * The engine holds its own reference, so collection never frees the
     * current source. The source is not a pad and does not use pad capacity.
     * Audio needs a nonzero sourceId. Control thread only.
     */
    [[nodiscard]] bool setSource(const PadData* audio, std::uint64_t sourceId);
    /** Durable-state variant of setSource: like restorePad it queues the swap
     * for the next block (or dispatch), so a host may restore while callbacks
     * are suspended. Control readers see the queued source at once. */
    [[nodiscard]] bool restoreSource(const PadData* audio, std::uint64_t sourceId);
    [[nodiscard]] SourceInfo sourceInfo() const;
    /** Copy the whole source; sourceId (optional) receives its identifier. */
    [[nodiscard]] bool exportSource(PadData& destination, std::uint64_t* sourceId = nullptr) const;
    /** Copy [first, first + count) of the source; false if sourceId is no longer current. */
    [[nodiscard]] bool copySourceRange(std::uint64_t sourceId, std::uint32_t first,
                                       std::uint32_t count, PadData& destination) const;
    /** Split [start, end) into tiles.size() (1..4) equal summaries binned like summarizeStereo. */
    [[nodiscard]] bool summarizeSourceRange(std::uint64_t sourceId, std::uint32_t start,
        std::uint32_t end, std::span<sms::audio::WaveformSummary> tiles) const;
    /**
     * Close the empty run containing targetPad by moving the immediately
     * following occupied run left. Complete pad contents and settings move
     * together. The supplied range is one visible bank/page. Only a target at
     * its last slot extends the search through the immediately following bank,
     * skipping hidden slots. Control thread only; no changes on failure.
     * affectedPadCount receives the physical notification span from firstPad
     * (including unchanged hidden slots) on success.
     */
    [[nodiscard]] bool collapsePadGap(std::uint32_t firstPad,
                                      std::uint32_t padCount,
                                      std::uint32_t targetPad,
                                      std::uint32_t* affectedPadCount = nullptr);
    /** Audio-owner only: read-only count for the same validated collapse plan. */
    [[nodiscard]] std::uint32_t collapsePadGapShiftCount(std::uint32_t firstPad,
        std::uint32_t padCount, std::uint32_t targetPad) const noexcept;
    /**
     * Split firstPad at splitFrame and insert the suffix into the next visible pad.
     * Occupied visible pads through emptyPad shift right by one, preserving their
     * complete contents and settings. expectedGenerations covers the inclusive
     * visible sequence [firstPad, emptyPad], skipping hidden slots, and rejects
     * stale UI plans. Optional expectedSettings checks the plan's bank, layout,
     * and mapping before preparing audio. Control thread only.
     */
    [[nodiscard]] bool splitPadAndShiftRight(
        std::uint32_t firstPad, std::uint32_t emptyPad,
        std::uint32_t splitFrame,
        std::span<const std::uint64_t> expectedGenerations,
        const EngineSettings* expectedSettings = nullptr);
    /** Allocation-free raw preview used by the Cut Point Editor. Audio thread only. */
    void startChopPreview(std::uint32_t firstPad, std::uint32_t padCount,
                          std::uint64_t sourceFrame, std::uint64_t sourceEndFrame) noexcept;
    void stopChopPreview() noexcept;
    /** Route MIDI for the visible Cut Point Editor pads to proposed raw slices. */
    void setChopMidiPreview(const ChopMidiPreview& preview) noexcept;
    [[nodiscard]] bool chopMidiPreviewActive() const noexcept
    {
        return chopMidiPreview_.active;
    }
    /** Zero when stopped; otherwise global pad + 1 plus normalized position. */
    [[nodiscard]] float chopPreviewPosition() const noexcept;
    /**
     * Allocation-free, frame-exact raw preview of source frames [start, end),
     * optionally looping. It plays over pad voices and stops the chop preview
     * (starting the chop preview stops it). A stale id, Arm, or a bad range
     * starts nothing. Audio thread only.
     */
    void startSourcePreview(std::uint64_t sourceId, std::uint32_t start, std::uint32_t end,
                            bool loop) noexcept;
    void stopSourcePreview() noexcept;
    /** Retargets a running preview of the same source without a restart; false when idle. */
    bool updateSourcePreview(std::uint64_t sourceId, std::uint32_t start, std::uint32_t end,
                             bool loop) noexcept;
    [[nodiscard]] bool sourcePreviewActive() const noexcept { return sourcePreviewActive_; }
    /** Zero when stopped; otherwise 1 plus the playing frame / source frames. */
    [[nodiscard]] double sourcePreviewPosition() const noexcept;
    /** Zero when stopped; otherwise latest triggered pad + 1 plus source position. */
    [[nodiscard]] float playbackPosition() const noexcept;
    /** Hard-cut every pad voice and raw preview at the next audio block boundary. */
    void stopAllPlayback() noexcept;
    [[nodiscard]] bool anyPlaybackActive() const noexcept;
    /** UI transport action: cut active voices, otherwise audition this pad. */
    void togglePlayback(std::uint32_t selectedPad, bool loop = false) noexcept;
    /** Audio-owner editor audition, independent of the performance playback mode. */
    void auditionPad(std::uint32_t pad, bool loop) noexcept;
    void stopPadAudition() noexcept;
    [[nodiscard]] sms::dsp::SamplePlaybackSettings padPlaybackSettings(std::uint32_t pad) const noexcept;
    void setPadPlaybackSettings(std::uint32_t pad,
                                const sms::dsp::SamplePlaybackSettings& settings);
    [[nodiscard]] sms::dsp::SampleMixerSettings padMixerSettings(std::uint32_t pad) const noexcept;
    void setPadMixerSettings(std::uint32_t pad,
                             const sms::dsp::SampleMixerSettings& settings);
    /** Audio-owner operations; control callers must dispatch or quiesce processing. */
    void clearPad(std::uint32_t pad) noexcept;
    void clearAllPads() noexcept;
    void finalizeRecording() noexcept;
    void undoLastSlice() noexcept;

private:
    using Storage = SampleStoragePool::Storage;
    static_assert(std::atomic<bool>::is_always_lock_free);
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<Storage*>::is_always_lock_free);
    struct Snapshot {
        Storage* storage = nullptr;
        PadMetadata metadata;
        sms::dsp::SamplePlaybackSettings playback;
        sms::dsp::SampleMixerSettings mixer;
        Snapshot() = default;
        Snapshot(const Snapshot&) = delete;
        Snapshot& operator=(const Snapshot&) = delete;
        ~Snapshot() { if (storage) storage->references.fetch_sub(1, std::memory_order_release); }
    };
    template<class Callback> void dispatchControl(Callback&& callback) const
    {
        static_assert(std::is_nothrow_invocable_v<Callback&>);
        auto bounded = [&]() noexcept {
            const_cast<SamplerEngine*>(this)->applyPendingState();
            callback();
        };
        if (controlDispatch_)
            controlDispatch_(controlContext_, [](void* opaque) noexcept {
                (*static_cast<decltype(bounded)*>(opaque))();
            }, &bounded);
        else
            bounded();
    }
    struct PendingState {
        std::atomic<bool> consumed{false};
        Storage* storage = nullptr;
        bool replaceAudio = false;
        bool replacePlayback = false;
        bool replaceMixer = false;
        bool redirectActiveVoice = false;
        bool activeReverse = false; // editor action's target, independent of later durable mixer edits
        sms::dsp::SamplePlaybackSettings playback{};
        sms::dsp::SampleMixerSettings mixer{};
    };
    std::unique_ptr<PendingState> preparePendingState();
    void enqueuePendingState(std::uint32_t pad, std::unique_ptr<PendingState> state);
    void collectPendingState();
    void overlayPendingState(std::uint32_t pad, Snapshot& snapshot) const noexcept;
    void captureSnapshot(std::uint32_t pad, Snapshot& snapshot) const noexcept;
    [[nodiscard]] float snapshotSample(const Snapshot& snapshot, std::uint32_t frame,
                                       std::uint32_t channel) const noexcept;
    void collectImportedStorage();
    /** Pin the current source (any id when expectedId is 0) under the control
     * mutex and return it unlocked; the caller scans, then releases one reference. */
    [[nodiscard]] Storage* pinSource(std::uint64_t expectedId, SourceInfo& info) const;
    [[nodiscard]] Storage* prepareStorage(const PadData& source);
    void publishStorage(std::uint32_t pad, Storage* storage, bool resetSettings) noexcept;
    void setPadPlaybackSettingsDirect(std::uint32_t pad,
        const sms::dsp::SamplePlaybackSettings& settings) noexcept;
    void setPadMixerSettingsDirect(std::uint32_t pad,
        const sms::dsp::SampleMixerSettings& settings, bool redirectGlobal = true) noexcept;
    void redirectPadVoice(std::uint32_t pad, bool reverse) noexcept;
    using VoiceMode = PlaybackVoice::Mode;
    [[nodiscard]] PlaybackVoice::Parameters voiceParameters(std::uint32_t pad,
        std::uint32_t frames) const noexcept;
    std::uint32_t auditionPad_ = kPadCount;
    struct Pad {
        Storage* storage = nullptr;
        std::atomic<Storage*> publishedStorage{nullptr};
        std::atomic<std::uint64_t> publicationSequence{0};
        std::uint32_t publicationDepth = 0; // only the state owner writes this
        std::uint32_t recordedFrames = 0;
        std::uint32_t recordPosition = 0;
        std::uint32_t allocatedBlocks = 0;
        bool recording = false;
        bool held = false;
        PlaybackVoice voice;
        float recordPeak = 0.0f;
        double recordSumSquares = 0.0;
        std::atomic<double> sourceSampleRate{48000.0};
        std::atomic<std::uint32_t> publishedFrames{0};
        std::atomic<float> publishedPeak{0.0f};
        std::atomic<float> publishedRms{0.0f};
        std::atomic<std::uint64_t> generation{0};
        std::atomic<bool> occupied{false};
        std::atomic<bool> publishedRecording{false};
        std::atomic<bool> publishedPlaying{false};
        std::atomic<float> regionStart{0.0f};
        std::atomic<float> regionEnd{1.0f};
        std::atomic<float> attackSeconds{0.0f};
        std::atomic<float> decaySeconds{0.0f};
        std::atomic<float> sustainLevel{1.0f};
        std::atomic<float> releaseSeconds{0.0f};
        std::atomic<float> mixerGainDecibels{0.0f};
        std::atomic<float> mixerPan{0.0f};
        std::atomic<float> mixerTuneSemitones{0.0f};
        std::atomic<float> mixerLowpass{0.0f};
        std::atomic<float> mixerHighpass{0.0f};
        std::atomic<float> mixerFilterSlope{0.0f};
        std::atomic<float> mixerDirty{0.0f};
        std::atomic<float> mixerReverse{0.0f};
        std::atomic<float> mixerGlobalMixer{1.0f};
        std::atomic<float> mixerChokeGroup{0.0f};
        std::atomic<float> mixerOutputBus{0.0f};
        std::atomic<float> mixerHoldLoop{0.0f};
        VintageChainAtomics mixerVintage; // the pad vintage chain (26 floats)
        std::atomic<float> mixerGsp{0.0f};
        std::atomic<float> mixerEntropy{0.0f};
        Pad() = default;
        Pad(const Pad&) = delete;
        Pad& operator=(const Pad&) = delete;
    };
    struct PadMutation {
        Pad& pad;
        explicit PadMutation(Pad& value) noexcept : pad(value) {
            if (pad.publicationDepth++ == 0U)
                pad.publicationSequence.fetch_add(1U, std::memory_order_acq_rel);
        }
        ~PadMutation() { finish(pad); }
        static void finish(Pad& pad) noexcept {
            if (--pad.publicationDepth == 0U) {
                pad.publishedStorage.store(pad.storage, std::memory_order_release);
                pad.publicationSequence.fetch_add(1U, std::memory_order_release);
            }
        }
        static void begin(Pad& pad) noexcept {
            if (pad.publicationDepth++ == 0U)
                pad.publicationSequence.fetch_add(1U, std::memory_order_acq_rel);
        }
    };
    void capturePublishedSnapshot(std::uint32_t pad, Snapshot& snapshot) const;
    /** Published snapshot with pending restores applied; caller holds storageControlMutex_. */
    void captureNewestSnapshot(std::uint32_t pad, Snapshot& snapshot) const;
    [[nodiscard]] std::uint64_t snapshotFingerprint(const Snapshot& snapshot) const;
    void copySnapshot(const Snapshot& snapshot, PadData& destination,
        sms::dsp::SamplePlaybackSettings* playback,
        sms::dsp::SampleMixerSettings* mixer) const;
    std::uint32_t noteToPad(std::uint8_t note) const noexcept;
    [[nodiscard]] std::uint32_t firstCapturePad() const noexcept;
    [[nodiscard]] std::uint32_t firstAvailableCapturePad() const noexcept;
    [[nodiscard]] std::uint32_t followingCapturePad(std::uint32_t pad) const noexcept;
    void resetCaptureTarget(bool preferEmpty) noexcept;
    [[nodiscard]] bool ensurePadBlock(std::uint32_t pad, std::uint32_t block) noexcept;
    void releasePadBlocks(std::uint32_t pad) noexcept;
    void trimPadBlocks(std::uint32_t pad, std::uint32_t frames) noexcept;
    [[nodiscard]] float sampleAt(std::uint32_t pad, std::uint32_t frame,
                                 std::uint32_t channel) const noexcept;
    [[nodiscard]] bool storeSample(std::uint32_t pad, std::uint32_t frame,
                                   float left, float right) noexcept;
    struct CollapseGapPlan {
        std::uint32_t gapStart = 0U;
        std::uint32_t runStart = 0U;
        std::uint32_t runEnd = 0U;
    };
    [[nodiscard]] CollapseGapPlan planCollapsePadGap(std::uint32_t firstPad,
        std::uint32_t padCount, std::uint32_t targetPad) const noexcept;
    void movePadContents(std::uint32_t source, std::uint32_t destination) noexcept;
    void beginRecord(std::uint32_t pad) noexcept;
    void finishRecord(std::uint32_t pad, std::uint32_t trimFrames = 0) noexcept;
    void handleEvent(const MidiEvent& event) noexcept;
    void writeRecordFrame(std::uint32_t frame, float left, float right) noexcept;
    [[nodiscard]] bool appendRecordFrame(std::uint32_t pad, float left, float right) noexcept;
    void startVoice(std::uint32_t pad, std::uint8_t velocity,
                    VoiceMode mode = VoiceMode::OneShot,
                    std::int16_t triggerNote = -1) noexcept;
    void stopVoice(std::uint32_t pad) noexcept;
    void chokeGroupMembers(std::uint32_t pad) noexcept;
    float* const* auxOutputs_ = nullptr;
    void hardStopVoice(std::uint32_t pad) noexcept;
    void refreshActiveVoiceSettings(std::uint32_t pad) noexcept;
    void updatePlaybackPositionOutput(std::uint32_t processedFrames) noexcept;
    void enforceVoiceLimit(std::uint32_t excludedPad = kPadCount) noexcept;
    void applyGlobalVintage() noexcept;
    void mixChopPreview(float& left, float& right) noexcept;
    void mixSourcePreview(float& left, float& right) noexcept;
    /** Linear interpolation shared by both raw previews; exact at whole frames. */
    void mixInterpolated(const Storage* storage, std::uint32_t first, std::uint32_t second,
                         float fraction, float& left, float& right) const noexcept;

    double sample_rate_;
    double capture_rate_;
    double max_record_seconds_;
    std::uint32_t total_blocks_;
    std::uint32_t max_frames_;
    EngineSettings settings_{};
    SampleStoragePool storagePool_;
    std::array<std::atomic<PendingState*>, kPadCount> pendingState_{};
    std::vector<std::unique_ptr<PendingState>> pendingStateOwners_;
    std::atomic<bool> stateRestoreFailed_{false};
    std::atomic<bool> captureStorageExhausted_{false};
    std::atomic<std::uint64_t> favoriteMask_{0U};
    mutable std::recursive_mutex storageControlMutex_;
    void* controlContext_ = nullptr;
    void (*controlDispatch_)(void*, void (*)(void*) noexcept, void*) = nullptr;
    std::uint32_t used_blocks_ = 0; // active pad capacity; retained readers use reserve blocks
    // Main Sample source: written by the audio owner (a dispatch issued under
    // storageControlMutex_, or applyPendingState for a queued restoreSource).
    // Control readers hold the mutex and prefer an uninstalled queued source.
    std::atomic<Storage*> source_{nullptr}; // holds one engine reference
    std::atomic<std::uint64_t> sourceId_{0U};
    struct PendingSource {
        std::atomic<bool> consumed{false};  // installed or superseded; owner may free it
        std::atomic<bool> installed{false}; // source_ now holds it (set after the stores)
        Storage* storage = nullptr;         // holds one reference until installed or superseded
        std::uint64_t id = 0U;
    };
    std::atomic<PendingSource*> pendingSource_{nullptr};
    PendingSource* latestPendingSource_ = nullptr; // newest queued; guarded by storageControlMutex_
    std::vector<std::unique_ptr<PendingSource>> pendingSourceOwners_;
    void applyPendingSource() noexcept;
    /** Newest source (queued first) under storageControlMutex_. */
    [[nodiscard]] Storage* newestSource(std::uint64_t& id) const noexcept;
    std::array<Pad, kPadCount> pads_{};
    std::uint32_t ringCapacityFrames_ = 0;
    std::vector<float> ring_;
    // One active capture: cumulative peaks for every possible stored pre-roll
    // trim, with extra entries for rate-conversion rounding. Control allocation.
    std::vector<float> recordPeakHistory_;
    sms::dsp::StreamingDownsampler captureResampler_;
    std::uint64_t recordInputFrames_ = 0U;
    std::uint32_t ringWritePosition_ = 0;
    std::uint32_t ringCount_ = 0;
    std::uint32_t preRollFrames_ = 0;
    std::int32_t activePad_ = -1;
    std::int32_t lastCommittedPad_ = -1;
    std::uint32_t nextPad_ = 0;
    std::uint8_t capturePadsPerBank_ = static_cast<std::uint8_t>(kPadsPerBank);
    MidiBankMode captureMidiBankMode_ = kDefaultMidiBankMode;
    std::uint64_t nextVoiceOrder_ = 1;
    PlaybackTrigger lastPlaybackTrigger_{};
    PlaybackTrigger lastEmptyPadTrigger_{};
    std::uint64_t playbackPositionGeneration_ = 0;
    std::uint32_t playbackPositionHoldFrames_ = 0;
    float playbackPositionOutput_ = 0.0f;
    bool playbackPositionWasActive_ = false;
    bool previousArmed_ = false;
    bool sessionComplete_ = false;
    ChopMidiPreview chopMidiPreview_{};
    std::atomic<bool> finalizeRequested_{false};
    std::atomic<bool> undoRequested_{false};
    bool chopPreviewActive_ = false;
    std::uint32_t chopPreviewFirstPad_ = 0;
    std::uint32_t chopPreviewPadCount_ = 0;
    std::uint32_t chopPreviewPad_ = 0;
    double chopPreviewFrame_ = 0.0;
    double chopPreviewRemainingFrames_ = 0.0;
    // Source preview state is audio-owned; it reads source_, which only a
    // dispatch swaps, and that dispatch stops the preview first.
    bool sourcePreviewActive_ = false;
    bool sourcePreviewLoop_ = false;
    std::uint32_t sourcePreviewStart_ = 0;
    std::uint32_t sourcePreviewEnd_ = 0;
    double sourcePreviewFrame_ = 0.0;
    // Global vintage: a seqlock of 8 floats (VintageSettings order); writers hold the mutex.
    std::array<sms::dsp::VintageChainProcessor, 1U + sms::dsp::kAuxOutputCount> busVintage_{};
    std::array<std::atomic<float>, sms::dsp::kVintageChainFloats> globalVintageValues_{};
    std::atomic<std::uint32_t> globalVintageSequence_{0U};
    mutable std::mutex globalVintageMutex_;
    std::uint32_t appliedGlobalVintageSequence_ = 0U; // audio owner
    bool busVintageActive_ = false;                    // audio owner, per block
    std::atomic<bool> globalGsp_{false};
    std::atomic<float> globalEntropy_{0.0f};
};

} // namespace midichopper
