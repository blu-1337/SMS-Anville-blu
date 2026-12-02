#pragma once

#include "PadQuickEdit.hpp"

#include "SamplerUiState.hpp"
#include "ChopEditorController.hpp"
#include "EditorSnapshotSession.hpp"
#include "MainSampleController.hpp"
#include "MidichopperInteraction.hpp"
#include "PadAnalysisSession.hpp"
#include "PadActionController.hpp"
#include "PlaybackIndicator.hpp"
#include "WaveformDetailSession.hpp"
#include "PadLayout.hpp"
#include "../plugin/PlaybackRequest.hpp"

#include <chrono>
#include <optional>
#include <string>

namespace midichopper::ui
{

enum class UiInteractionInvalidation {
    armChanged,
    armEntered,
    globalDirectionChanged,
    clearPads,
    clearPadsInputs,
    sampleEditorClosed,
    sampleGlobalMixerChanged,
    padActionHover,
};

/** Effects supplied by the format/UI adapter, with no framework-owned objects. */
class SamplerUiHost
{
  public:
    virtual ~SamplerUiHost() = default;
    virtual void sendUiParameter(std::uint32_t parameter, float value) = 0;
    virtual void sendUiState(const char *key, const std::string &value) = 0;
    virtual void sendUiNote(std::uint8_t note, std::uint8_t velocity) = 0;
    virtual void repaintUi() = 0;
    virtual bool showUiPadFileBrowser(bool saving, const char *defaultName) = 0;
    virtual void invalidateUiInteraction(UiInteractionInvalidation reason) = 0;
    /** Remembers header sound detection ON/OFF as a UI preference. */
    virtual void saveUiAnalysisPreference(bool on) { static_cast<void>(on); }
};

struct SamplerUiCapabilities {
    bool stateTransport = true;
    bool midiInput = true;
    bool fileBrowser = true;
    int colorCount = 8;
};

/** Sampler selection, audition and editor synchronization, independent of DPF. */
class SamplerUiSession final : private ChopEditorHost, private PadActionHost,
                               private MainSampleHost
{
  public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    explicit SamplerUiSession(SamplerUiHost &host,
                              SamplerUiCapabilities capabilities = {}) noexcept;

    [[nodiscard]] const SamplerUiState &state() const noexcept { return fState; }
    [[nodiscard]] const PadPressTracker &padPress() const noexcept { return fPadPress; }
    [[nodiscard]] WaveformDetailSession &detail() noexcept { return fWaveformDetail; }
    [[nodiscard]] const WaveformDetailSession &detail() const noexcept { return fWaveformDetail; }
    [[nodiscard]] const PlaybackIndicator &playbackIndicator() const noexcept
    {
        return fPlaybackIndicator;
    }
    [[nodiscard]] PadActionController &padActions() noexcept { return fPadActions; }
    /** Header sound detection of the last played, else selected, pad. */
    [[nodiscard]] const PadAnalysisView &analysis() const noexcept { return fAnalysis.view(); }
    /** Restores the remembered preference without saving it again. */
    void setAnalysisEnabled(bool on);
    void toggleAnalysis();
    void requestAnalysisIfNeeded(Time now);
    /** The detection/TUNE target: last played, else selected; -1 none. */
    [[nodiscard]] int targetPad() const noexcept;
    void requestTargetGsp();
    [[nodiscard]] bool padGspFlag(int pad) const noexcept;
    void sendPadGspToggle(int pad);
    /** TUNE acts on the analysed pad, and only on a current, firm enough note. */
    [[nodiscard]] bool tuneAvailable() const noexcept;
    /** The analysis view for drawing, with `tunable` filled in. */
    [[nodiscard]] PadAnalysisView analysisView() const noexcept;
    void tuneNearest();
    void toggleTuneMenu();
    void closeTuneMenu();
    /** Tunes to a pitch class (0 = C) in the nearest octave and closes the list. */
    void chooseTuneNote(int pitchClass);
    /** Main Sample AUTO COLOR / CLEAR COLORS: slice zones and pad colours together. */
    void autoColorPads();
    [[nodiscard]] bool isFavoritePad(int pad) const noexcept;
    void setPadFavorite(int pad, bool favorite);
    void sendPadColorValue(std::size_t index);
    void clearPadColors();
    [[nodiscard]] const PadActionController &padActions() const noexcept { return fPadActions; }
    [[nodiscard]] ChopEditorController &chopEditor() noexcept { return fChopEditor; }
    [[nodiscard]] const ChopEditorController &chopEditor() const noexcept { return fChopEditor; }
    [[nodiscard]] bool canUndo() const noexcept { return fState.undoDepth > 0; }
    [[nodiscard]] bool canRedo() const noexcept { return fState.redoDepth > 0; }
    /** Asks the plugin to undo/redo; false (nothing sent) when that history is empty. */
    bool requestHistory(bool undo);
    [[nodiscard]] MainSampleController &mainSample() noexcept { return fMainSample; }
    [[nodiscard]] const MainSampleController &mainSample() const noexcept { return fMainSample; }
    [[nodiscard]] PadActionContext padActionContext() const noexcept;

    void acceptParameter(std::uint32_t index, float value, Time now = Clock::now());
    bool acceptState(const char *key, const char *value);
    void idle(Time now, float effectiveGlobalTune);
    void rendered(Time now) noexcept;
    void missedReplies();
    void setControlValue(std::uint32_t parameter, float value);
    void setLocalStatus(const char *status);

    [[nodiscard]] int visiblePadCount() const noexcept;
    [[nodiscard]] int globalPad(int localPad) const noexcept;
    [[nodiscard]] MidiBankMode midiBankMode() const noexcept;
    [[nodiscard]] int bankForGlobalPad(int pad) const noexcept;
    [[nodiscard]] int localPadForGlobalPad(int pad) const noexcept;
    [[nodiscard]] int mappedMidiNote(int pad) const noexcept;
    [[nodiscard]] int localPadFromVisualIndex(int index) const noexcept;
    [[nodiscard]] sms::ui::BankedPadLayout padLayout() const noexcept;
    [[nodiscard]] bool hasSelectedPad() const noexcept;
    /** The pads-view waveform block shows a selected pad that holds audio. */
    [[nodiscard]] bool overviewPadDisplayed() const noexcept;
    [[nodiscard]] bool selectedPadOccupied() const noexcept;
    [[nodiscard]] bool resetEnabled() const noexcept;
    [[nodiscard]] bool effectiveGlobalReverse() const noexcept;
    [[nodiscard]] bool effectiveSampleReverse() const noexcept;
    [[nodiscard]] sms::dsp::SamplePlaybackSettings displayEditorSettings() const noexcept;

    void selectBank(int bank);
    void selectLayout(int layout);
    void selectMidiBankMode(int mode);
    void selectMainPadForContextMenu(int pad);
    void selectCaptureTarget(int localPad);
    void selectEditorPad(int pad, bool stopAudition = true);
    void openSampleEditor(int pad);
    void closeSampleEditor();
    // The Sample Editor and Cut Point Editor draw above it, so closing them returns here.
    void openMainSample();
    [[nodiscard]] bool canOpenMainSample() const noexcept { return fCapabilities.stateTransport; }
    void closeMainSample();
    /** Opens the file browser for Load; the pick goes to the Main Sample, not a pad. */
    bool browseMainSample();
    [[nodiscard]] bool mainSampleBrowsing() const noexcept { return fMainSampleBrowsing; }
    void fileBrowserSelected(const char *filename);
    void pressPlaybackPad(int localPad);
    void releasePlaybackPad();
    /** Main-view pad drag: sends one gain or pan delta (one undo step) for that pad. */
    void sendPadQuickEdit(int pad, PadQuickAxis axis, float volume, float pan, char phase = 'S');
    /** Ctrl+click: volume 0 dB and pan centre as one undo step. */
    void sendPadReset(int pad);
    void sendPadSwap(int firstPad, int secondPad);
    void captureSpace();
    void captureAction(const char *action);
    void stopEditorAudition();
    void auditionSelectedEditorPad();
    void cycleEditorAuditionMode();
    void togglePlayStop();
    void clearAllPadContents();

    void requestWaveform();
    void requestWaveformDetail();
    void commitPlaybackSettings(const sms::dsp::SamplePlaybackSettings &settings);
    void commitMixerSettings(const sms::dsp::SampleMixerSettings &settings, bool knobReset = false);
    void flipSampleDirection();
    void toggleSampleGlobalMixer();
    /** Sample Editor drop-down lists: kind 1 = CHOKE (Off, 1..8), 2 = OUT (Main, 1..16). */
    [[nodiscard]] int dropdown() const noexcept { return fState.editorMode ? fDropdown : 0; }
    void toggleDropdown(int kind);
    void closeDropdown();
    /** Applies list item `index` to the selected pad and closes the list. */
    void chooseDropdown(int index);
    void toggleSampleHoldLoop();
    /** GSP: the global flag (GLOBAL MIXER), the selected pad's own flag (Sample Editor) and the
     * detection/TUNE target's own flag (header). */
    void toggleGlobalGsp();
    /** Global ENTROPY knob (GLOBAL MIXER): durable state only, not undoable. */
    void setGlobalEntropy(float amount);
    void toggleSampleGsp();
    void toggleTargetGsp();
    [[nodiscard]] bool targetGspEnabled() const noexcept;
    [[nodiscard]] bool targetGspOn() const noexcept; // effective: global or the target's flag
    /** Vintage FX popup; -1 once its pad, view or ARMED state no longer allows it. */
    [[nodiscard]] int vintagePopup() const noexcept;
    /** Forgets a popup that is no longer allowed, so it does not reappear later. */
    void reconcileVintagePopup() noexcept;
    void openVintage(int target);
    void closeVintage();
    [[nodiscard]] bool vintageReady(int target) const noexcept;
    /** The popup shows one module at a time: the one clicked last (UI only, not saved). */
    [[nodiscard]] int vintageModule() const noexcept { return fState.vintageModule; }
    void selectVintageModule(int module) noexcept;
    [[nodiscard]] sms::dsp::VintageSettings vintageModuleSettings(int target) const noexcept;
    [[nodiscard]] sms::dsp::VintageChain vintageSettings(int target) const noexcept;
    /** Knob drag: the global value is audible at once; a pad value is only shown. */
    void previewVintage(int target, const sms::dsp::VintageChain& settings);
    /** Click or finished gesture: one write (one undo step for a pad). */
    void commitVintage(int target, const sms::dsp::VintageChain& settings);
    /** Wheel notch: a pad edit that coalesces like other knob edits. */
    void adjustVintage(int target, const sms::dsp::VintageChain& settings);

  private:
    [[nodiscard]] static int clampPad(float value);
    [[nodiscard]] int clampLocalPad(float value) const;
    [[nodiscard]] static int clampBaseNote(float value);
    [[nodiscard]] int firstEmptyLocalPad() const noexcept;
    void selectAutomaticArmTarget();
    void restoreLastPlayedSelection();
    void normalizeSelectionForContext();
    void sendPlaybackRequest(plugin::PlaybackAction action, int pad = -1);
    void startLocalPlayhead(int pad, std::optional<bool> loop = std::nullopt);
    void stopLocalPlayhead(bool holdFinal);
    void updateLocalPlayhead(Time now, float effectiveGlobalTune);
    void sendEditorSnapshotRequest(Time now);
    void applyTune(float semitones);
    void commitEditorSnapshotIfReady();
    void refreshPendingEditorSnapshot() noexcept;
    bool parseEditorState(const char *key, const char *value);
    bool parseMixerState(const char *key, const char *value);
    bool parsePadColorState(const char *key, const char *value);

    void sendChopState(const char *key, const std::string &value) override;
    void selectChopPad(int pad) override;
    void leaveChopEditor() override;
    void resetChopViewport(std::uint64_t frames) override;
    void setChopStatus(const char *message) override;
    void setChopStructureBusy(bool busy) override;
    void repaintChopEditor() override;
    void sendPadActionState(const char *key, const std::string &value) override;
    bool showPadFileBrowser(bool saving, const char *defaultName) override;
    void setPadActionStatus(const char *message) override;
    void repaintPadActions() override;
    void clearPadActionHover() noexcept override;
    void beginPadSampleEditor(int pad) override;
    void refreshPadWaveform() override;
    void setPadColor(int pad, int color) override;
    void sendMainSampleState(const char *key, const std::string &value) override;
    void repaintMainSample() override;

    SamplerUiHost &fHost;
    const SamplerUiCapabilities fCapabilities;
    SamplerUiState fState;
    PadPressTracker fPadPress;
    int fEditorAuditionPad = -1;
    int fFollowBank = -1;
    Time fFollowBankDeadline{};
    int fDropdown = 0;
    bool fEditorAuditionLoop = false;
    bool fCaptureTargetRequestAlternateHalf = false;
    plugin::PlaybackPadEventTracker fPlaybackPadEvents;
    EditorSnapshotSession fEditorSnapshot;
    Time fEditorSnapshotRetryDeadline{};
    WaveformDetailSession fWaveformDetail;
    PlaybackIndicator fPlaybackIndicator;
    PadAnalysisSession fAnalysis;
    ChopEditorController fChopEditor;
    PadActionController fPadActions;
    MainSampleController fMainSample{*this};
    bool fMainSampleBrowsing = false;
    bool fMeterRepaintPending = false;
    int fGspQueried = -1; // target whose flag was asked for; -1 asks again
    bool fColorBatchPending = false; // a batched colour request awaits its UD1 echo
    Time fColorBatchDeadline{};
    [[nodiscard]] std::string encodedPadColors() const;
    void sendPadColorBatch();
    bool fCaptureStorageExhausted = false;
    Time fNextMeterRepaint{};
};

} // namespace midichopper::ui
