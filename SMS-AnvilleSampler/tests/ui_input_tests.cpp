#include "SamplerInputController.hpp"
#include "EditorSnapshotProtocol.hpp"
#include "PadQuickEditCodec.hpp"
#include "StateKeys.hpp"
#include "State/VintageSettingsCodec.hpp"
#include "VintagePanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace midichopper;
using namespace midichopper::plugin;
using namespace midichopper::ui;

void check(const bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(EXIT_FAILURE); }
}

sms::ui::Point center(const sms::ui::Rect rect)
{ return {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f}; }

struct Fixture final : SamplerUiHost, MixerInteractionHost, ApplicationMenuHost, SamplerInputHost {
    std::vector<std::pair<std::string, std::string>> states;
    std::vector<std::pair<int, int>> notes;
    std::vector<std::pair<std::uint32_t, bool>> gestures;
    std::vector<std::pair<std::uint32_t, float>> parameters;
    bool ignoringRepeat = false;
    SamplerUiSession session{*this};
    MixerInteractionController mixer{*this};
    ApplicationMenuController menu{*this, "main"};
    SamplerInputController input{*this, session, mixer, menu, 9};

    void sendUiParameter(std::uint32_t parameter, float value) override { parameters.emplace_back(parameter, value); }
    void sendUiState(const char* key, const std::string& value) override { states.emplace_back(key, value); }
    void sendUiNote(std::uint8_t note, std::uint8_t velocity) override { notes.emplace_back(note, velocity); }
    void repaintUi() override {}
    bool showUiPadFileBrowser(bool, const char*) override { return true; }
    void invalidateUiInteraction(UiInteractionInvalidation reason) override { input.invalidate(reason); }
    void editMixerParameter(std::uint32_t p, bool begin) override { gestures.emplace_back(p, begin); }
    void setMixerParameter(std::uint32_t p, float value) override { session.setControlValue(p, value); }
    void commitPadMixer(int pad, const sms::dsp::SampleMixerSettings& settings) override
    { check(pad == session.state().selectedPad, "mixer commits only the current pad"); session.commitMixerSettings(settings); }
    void resetPadMixer(int pad, const sms::dsp::SampleMixerSettings& settings) override
    { check(pad == session.state().selectedPad, "mixer resets only the current pad"); session.commitMixerSettings(settings, true); }
    void saveGlobalMixerSettings(std::uint32_t, const GlobalValueSettings&) override {}
    void setMixerStatus(const char* text) override { session.setLocalStatus(text); }
    void repaintMixer() override {}
    void focusMixer() override {}
    void clearMixerHover() noexcept override { input.clearHover(); }
    void chooseLayout(int layout) override { session.selectLayout(layout); }
    void chooseMidiBankMode(int mode) override { session.selectMidiBankMode(mode); }
    bool chooseSkin(std::size_t) override { return true; }
    void clearAllPads() override { session.clearAllPadContents(); }
    void setStatus(const char* text) override { session.setLocalStatus(text); }
    void repaintApplicationMenu() override {}
    void clearHover() noexcept override { input.clearHover(); }
    std::vector<std::string> links; // injected: tests never open a browser
    bool openLink(const char* url) override { links.emplace_back(url); return true; }
    void openMainSample() override { session.openMainSample(); }
    void focusSamplerInput() override {}
    void ignoreSamplerKeyRepeat(bool ignore) override { ignoringRepeat = ignore; }
    void editSamplerParameter(std::uint32_t p, bool begin) override { gestures.emplace_back(p, begin); }
    void repaintSamplerInput() override {}
    ApplicationMenuContext applicationMenuContext() const override { return {true, 4, 0}; }

    void click(const sms::ui::Point p, const InputButton button = InputButton::left)
    { check(input.mouse(p, button, true), "press was handled"); input.mouse(p, button, false); }
    void readyEditor()
    {
        session.acceptState("pad_mask", "1111111111111111");
        session.openSampleEditor(0);
        const auto request = std::find_if(states.rbegin(), states.rend(), [](const auto& state) {
            return state.first == "waveform_request";
        });
        check(request != states.rend(), "opening editor requests its snapshot");
        EditorSnapshotReply reply;
        check(decodeEditorSnapshotRequest(request->second, reply.request), "snapshot request decodes");
        reply.waveform.pad = 0;
        reply.waveform.frames = 48000;
        reply.waveform.sampleRate = 48000;
        reply.playback.start = 0.1f;
        reply.playback.end = 0.8f;
        check(session.acceptState("waveform_data", encodeEditorSnapshotReply(reply).c_str()), "snapshot accepted");
    }
};

void padOwnershipAndSpace()
{
    Fixture f;
    const auto pad = center(f.session.padLayout().grid(layout::mainPadBounds, 10.0f).cell(
        f.session.padLayout().visualIndex(0)));
    check(f.input.mouse(pad, InputButton::left, true), "pad press handled");
    check(f.notes == std::vector<std::pair<int, int>>{{36, 127}}, "pad sends mapped note-on");
    f.session.acceptParameter(kParameterActiveBank, 2.0f);
    check(f.input.mouse({0, 0}, InputButton::left, false), "release captured across bank change");
    check(f.notes.back() == std::pair<int, int>{36, 0}, "release uses original MIDI note");

    f.session.acceptParameter(kParameterMode, 1.0f);
    f.notes.clear();
    f.input.keyboard(InputKey::space, true);
    f.input.keyboard(InputKey::space, true);
    check(f.ignoringRepeat && f.notes.size() == 2 && f.notes[0].second == 127 && f.notes[1].second == 0,
          "Space capture sends one balanced pair and suppresses repeat");
    f.input.focus(false);
    check(!f.ignoringRepeat, "focus loss restores repeat handling");
    f.input.keyboard(InputKey::space, true);
    check(f.notes.size() == 4, "Space can be pressed again after focus loss");
    f.input.keyboard(InputKey::space, false);
    f.session.acceptParameter(kParameterMode, 0.0f);

    f.click(center(layout::menuButton));
    const auto count = f.states.size();
    f.input.keyboard(InputKey::space, true);
    f.input.keyboard(InputKey::space, false);
    check(f.menu.open() && f.states.size() == count, "open application menu blocks Space");
    check(f.input.keyboard(InputKey::escape, true) && !f.menu.open(), "Escape closes application menu");
}

void padQuickEditGestures()
{
    // Pure classification and value mapping.
    const sms::ui::Rect cell{100.0f, 200.0f, 80.0f, 60.0f};
    check(padQuickVolumeFromY(200.0f, cell) == 1.0f && padQuickVolumeFromY(260.0f, cell) == 0.0f &&
          std::fabs(padQuickVolumeFromY(230.0f, cell) - 0.5f) < 1.0e-6f &&
          padQuickVolumeFromY(100.0f, cell) == 1.0f && padQuickVolumeFromY(400.0f, cell) == 0.0f,
          "pad top is full volume, bottom is muted, outside clamps");
    check(padQuickGainDecibels(1.0f) == 0.0f && padQuickGainDecibels(0.0f) == sms::dsp::kMinimumSampleGainDecibels &&
          std::fabs(padQuickGainDecibels(0.5f) + 6.02f) < 0.05f, "volume maps to decibels");
    check(padQuickPanFromX(100.0f, cell) == -1.0f && padQuickPanFromX(180.0f, cell) == 1.0f &&
          padQuickPanFromX(140.0f, cell) == 0.0f && padQuickPanFromX(141.0f, cell) == 0.0f &&
          padQuickPanFromX(120.0f, cell) < -0.4f, "pan spans the pad width with a centre dead zone");
    PadQuickEdit gesture;
    gesture.begin(3, cell, {140.0f, 230.0f});
    check(gesture.pending() && !gesture.dragging() && !gesture.update({143.0f, 233.0f}) && !gesture.dragging(),
          "a small movement stays a click");
    check(gesture.update({141.0f, 245.0f}) && gesture.axis() == PadQuickAxis::volume &&
          gesture.volume() > 0.2f && gesture.volume() < 0.3f, "vertical drag locks volume");
    check(gesture.update({175.0f, 245.0f}) && gesture.axis() == PadQuickAxis::volume && gesture.pan() == 0.0f,
          "the axis stays locked for the rest of the drag");
    gesture.begin(3, cell, {140.0f, 230.0f});
    check(gesture.update({160.0f, 233.0f}) && gesture.axis() == PadQuickAxis::pan && gesture.pan() > 0.0f,
          "horizontal drag locks pan");
    const auto vol = encodePadQuickEdit(PadQuickAxis::volume, 0.5f, 0.0f);
    PadQuickEditDelta decoded;
    check(decodePadQuickEdit(vol.c_str(), decoded) && decoded.hasGain && !decoded.hasPan &&
          std::fabs(decoded.gainDecibels + 6.02f) < 0.01f, "volume delta round-trips");
    const auto panText = encodePadQuickEdit(PadQuickAxis::pan, 1.0f, -0.25f);
    check(decodePadQuickEdit(panText.c_str(), decoded) && !decoded.hasGain && decoded.hasPan && decoded.pan == -0.25f,
          "pan delta round-trips");
    for (const char* bad : {"", "QE1;", "QE1;-;-", "QE1;nan;-", "QE1;1;2;3", "QE2;1;-", "QE1;x;-", "QE1;-;inf"})
        check(!decodePadQuickEdit(bad, decoded), "malformed quick edit is refused");
    sms::dsp::SampleMixerSettings base;
    base.tuneSemitones = 3.0f;
    PadQuickEditDelta loud; loud.hasGain = true; loud.gainDecibels = 99.0f;
    const auto applied = applyPadQuickEdit(base, loud);
    check(applied.gainDecibels == sms::dsp::kMaximumSampleGainDecibels && applied.tuneSemitones == 3.0f,
          "a delta touches only its field and clamps");

    // Through the controller: a click still plays, a drag sends exactly one delta on release.
    Fixture f;
    const auto grid = f.session.padLayout().grid(layout::mainPadBounds, 10.0f);
    const auto padCell = grid.cell(f.session.padLayout().visualIndex(0));
    const auto start = center(padCell);
    const auto mixerKey = std::string(kPadMixerStateKeys[0]);
    const auto lastPhase = [&] {
        PadQuickEditDelta d;
        return decodePadQuickEdit(f.states.back().second.c_str(), d) ? d.phase : '?';
    };
    const auto quickWrites = [&] {
        std::size_t n = 0;
        for (const auto& [key, value] : f.states) if (key == mixerKey && isPadQuickEdit(value.c_str())) ++n;
        return n;
    };
    check(f.input.mouse(start, InputButton::left, true) && f.notes.size() == 1, "press still plays");
    f.input.motion({start.x + 2.0f, start.y + 2.0f});
    f.input.mouse({start.x + 2.0f, start.y + 2.0f}, InputButton::left, false);
    check(quickWrites() == 0 && f.notes.back().second == 0, "a click sends no mixer edit");
    check(f.input.mouse(start, InputButton::left, true), "press again");
    check(f.input.motion({start.x, start.y + 20.0f}) && f.input.quickEditPad() == 0 &&
          f.input.quickEditAxis() == 1, "vertical drag is tracked as volume");
    check(quickWrites() == 1 && lastPhase() == 'B', "the first move past the threshold begins a live gesture");
    f.input.motion({start.x, start.y + 25.0f});
    check(quickWrites() == 1, "updates are throttled (60 ms)");
    f.input.mouse({start.x, start.y + 25.0f}, InputButton::left, false);
    check(quickWrites() == 2 && lastPhase() == 'E' && f.input.quickEditPad() == -1, "release ends the gesture");
    check(f.input.mouse(start, InputButton::left, true), "press for pan");
    f.input.motion({start.x + 30.0f, start.y + 1.0f});
    f.input.mouse({start.x + 30.0f, start.y + 1.0f}, InputButton::left, false);
    check(quickWrites() == 4 && lastPhase() == 'E', "horizontal drag is a second gesture");

    // Upper third of the pad starts a swap; the lower two-thirds keep volume/pan.
    check(padSwapZone(padCell, padCell.y + padCell.height - 1.0f) &&
          padSwapZone(padCell, padCell.y + padCell.height * 2.0f / 3.0f + 1.0f) &&
          !padSwapZone(padCell, padCell.y + padCell.height * 2.0f / 3.0f - 1.0f) &&
          !padSwapZone(padCell, padCell.y + 1.0f) && !padSwapZone(padCell, padCell.y + padCell.height + 1.0f),
          "swap zone is the lower third");
    PadQuickEdit swapGesture;
    swapGesture.begin(4, padCell, {padCell.x + 20.0f, padCell.y + padCell.height - 5.0f}, true);
    check(!swapGesture.update({padCell.x + 22.0f, padCell.y + padCell.height - 6.0f}) || !swapGesture.swapping(), "below the threshold nothing starts");
    check(swapGesture.update({padCell.x + 60.0f, padCell.y + 40.0f}) && swapGesture.swapping() &&
          swapGesture.due(PadQuickEdit::Clock::now()) == 0 && swapGesture.finish() == 0,
          "a lower-third drag is a swap and sends no volume/pan");
    PadQuickEdit lowerGesture;
    lowerGesture.begin(4, padCell, {padCell.x + 20.0f, padCell.y + 5.0f}, true);
    check(lowerGesture.update({padCell.x + 20.0f, padCell.y + 25.0f}) && lowerGesture.axis() == PadQuickAxis::volume,
          "upper two-thirds keep the volume gesture");
    const auto swapMessages = [&] {
        std::size_t n = 0;
        for (const auto& [key, value] : f.states) if (key == "pad_structure_request" && value.starts_with("PS1;W;")) ++n;
        return n;
    };
    const auto padB = center(grid.cell(f.session.padLayout().visualIndex(1)));
    const sms::ui::Point top{padCell.x + padCell.width * 0.5f, padCell.y + padCell.height - 4.0f};
    check(f.input.mouse(top, InputButton::left, true), "press in the lower third");
    f.input.motion(padB);
    check(f.input.quickEditAxis() == 3 && f.input.swapTargetPad() == 1, "dragging over another pad targets it");
    f.input.mouse(padB, InputButton::left, false);
    check(swapMessages() == 1 && f.states.back().second == "PS1;W;0;1", "release over a pad sends one swap request");
    check(f.input.mouse(top, InputButton::left, true), "press again in the lower third");
    f.input.motion({top.x + 1.0f, top.y + 30.0f});
    f.input.motion({padCell.x + 5.0f, padCell.y + 20.0f});
    f.input.mouse({padCell.x + 5.0f, padCell.y + 20.0f}, InputButton::left, false);
    check(swapMessages() == 1, "release over the source pad sends nothing");

    // Hover a bank button during a swap drag: after the delay the bank switches; the drop uses global indices.
    const auto bankC = center(layout::mainBank(2));
    const auto hoverStart = SamplerInputController::Clock::now();
    check(f.input.mouse(top, InputButton::left, true), "press for a cross-bank swap");
    f.input.motion({top.x + 1.0f, top.y + 30.0f});
    f.input.motion(bankC);
    f.input.idle(hoverStart + std::chrono::milliseconds(100));
    check(f.session.state().bank == 0, "no bank switch before the hover delay");
    f.input.motion(padB);
    f.input.motion(bankC);
    f.input.idle(SamplerInputController::Clock::now() + std::chrono::milliseconds(100));
    check(f.session.state().bank == 0, "leaving and re-entering restarts the delay");
    f.input.idle(SamplerInputController::Clock::now() + SamplerInputController::kSwapBankDelay +
                 std::chrono::milliseconds(50));
    check(f.session.state().bank == 2 && f.input.quickEditAxis() == 3 && f.input.quickEditPad() == 0,
          "hovering a bank switches it while the swap drag (and its ghost) continues");
    const auto padInC = center(grid.cell(f.session.padLayout().visualIndex(3)));
    f.input.motion(padInC);
    check(f.input.swapTargetPad() == 2 * 16 + 3, "target is a global pad index in the new bank");
    f.input.mouse(padInC, InputButton::left, false);
    check(swapMessages() == 2 && f.states.back().second == "PS1;W;0;35", "drop sends a cross-bank swap");
    f.session.selectBank(0);

    // Ctrl+click resets volume and pan in one message and does not play the pad.
    const auto notesBefore = f.notes.size();
    f.input.mouse(start, InputButton::left, true, KnobAdjustment::stepped);
    f.input.mouse(start, InputButton::left, false, KnobAdjustment::stepped);
    PadQuickEditDelta reset;
    check(quickWrites() == 5 && f.notes.size() == notesBefore && decodePadQuickEdit(f.states.back().second.c_str(), reset) &&
          reset.hasGain && reset.hasPan && reset.gainDecibels == 0.0f && reset.pan == 0.0f && reset.phase == 'S',
          "Ctrl+click resets to 0 dB and centre as one single-step message");

    // Throttle: begin once, update only after 60 ms and a real change, then end.
    PadQuickEdit live;
    live.begin(1, cell, {140.0f, 230.0f});
    const auto t0 = PadQuickEdit::Clock::time_point{} + std::chrono::seconds(10);
    check(live.due(t0) == 0 && live.finish() == 0, "no send before the threshold");
    live.update({140.0f, 245.0f});
    check(live.due(t0) == 'B', "begin on the first drag");
    live.update({140.0f, 250.0f});
    check(live.due(t0 + std::chrono::milliseconds(30)) == 0, "no update within 60 ms");
    check(live.due(t0 + std::chrono::milliseconds(70)) == 'U', "update after 60 ms");
    check(live.due(t0 + std::chrono::milliseconds(200)) == 0, "no update without a change");
    check(live.finish() == 'E', "end after a begin");
    PadQuickEdit quick;
    quick.begin(1, cell, {140.0f, 230.0f});
    quick.update({140.0f, 245.0f});
    check(quick.finish() == 'S', "a gesture that never sent is a single step");

    // Value text.
    char a[24], b[24];
    padQuickValueText(PadQuickAxis::volume, 0.5f, 0.0f, a, sizeof(a), b, sizeof(b));
    check(std::string(a) == "VOL 50%" && std::string(b) == "-6.0 dB", "volume text");
    padQuickValueText(PadQuickAxis::volume, 0.0f, 0.0f, a, sizeof(a), b, sizeof(b));
    check(std::string(b) == "MUTE", "muted text");
    padQuickValueText(PadQuickAxis::pan, 0.0f, -0.5f, a, sizeof(a), b, sizeof(b));
    check(std::string(a) == "50% L" && b[0] == 0, "pan left text");
    padQuickValueText(PadQuickAxis::pan, 0.0f, 0.3f, a, sizeof(a), b, sizeof(b));
    check(std::string(a) == "30% R", "pan right text");
    padQuickValueText(PadQuickAxis::pan, 0.0f, 0.0f, a, sizeof(a), b, sizeof(b));
    check(std::string(a) == "C", "pan centre text");
    PadQuickEditDelta phased;
    const auto phasedText = encodePadQuickEdit(PadQuickAxis::volume, 0.5f, 0.0f, 'U');
    check(decodePadQuickEdit(phasedText.c_str(), phased) && phased.phase == 'U' &&
          !decodePadQuickEdit("QE1;-6;-;X", phased) && decodePadQuickEdit("QE1;-6;-", phased) && phased.phase == 'S',
          "phase suffix round-trips and rejects unknown phases");
}

void overviewWaveformClicks()
{
    using namespace layout;
    const sms::ui::Point at{overviewWaveform.x + 40.0f, overviewWaveform.y + 20.0f};
    InteractionContext context;
    check(!isTarget(interactiveTargetAt(at, context), InteractiveType::overviewWaveform),
          "no target while no pad is displayed");
    context.overviewPadDisplayed = true;
    check(isTarget(interactiveTargetAt(at, context), InteractiveType::overviewWaveform), "block is a target");
    check(!isTarget(interactiveTargetAt({overviewWaveform.x - 4.0f, at.y}, context), InteractiveType::overviewWaveform),
          "outside the block is not");
    context.armed = true;
    check(!isTarget(interactiveTargetAt(at, context), InteractiveType::overviewWaveform), "not while armed");

    Fixture f;
    f.session.acceptState("pad_mask", "1111111111111111");
    f.input.mouse(at, InputButton::left, true);
    f.input.mouse(at, InputButton::left, false);
    check(!f.session.state().editorMode, "empty block: left click does nothing");
    f.input.mouse(at, InputButton::right, true);
    f.input.mouse(at, InputButton::right, false);
    check(!f.session.padActions().menuOpen(), "empty block: right click does nothing");
    f.session.selectMainPadForContextMenu(2);
    const auto request = std::find_if(f.states.rbegin(), f.states.rend(), [](const auto& st) {
        return st.first == "waveform_request";
    });
    check(request != f.states.rend(), "selecting requests the waveform");
    EditorSnapshotReply reply;
    check(decodeEditorSnapshotRequest(request->second, reply.request), "request decodes");
    reply.waveform.pad = 2;
    reply.waveform.frames = 48000;
    reply.waveform.sampleRate = 48000;
    check(f.session.acceptState("waveform_data", encodeEditorSnapshotReply(reply).c_str()), "reply accepted");
    check(f.session.overviewPadDisplayed(), "a selected pad with audio is displayed");
    f.click(at, InputButton::right);
    check(f.session.padActions().menuOpen() && f.session.padActions().target() == 2,
          "right click opens the displayed pad's menu");
    f.input.keyboard(InputKey::escape, true);
    f.click(at);
    check(f.session.state().editorMode && f.session.state().selectedPad == 2,
          "left click opens the editor for the displayed pad");
}

void overlaysAndFaderCapture()
{
    Fixture f;
    f.session.acceptState("pad_mask", "1000000000000000");
    const auto pad = center(f.session.padLayout().grid(layout::mainPadBounds, 10.0f).cell(
        f.session.padLayout().visualIndex(0)));
    f.click(pad, InputButton::right);
    check(f.session.padActions().menuOpen(), "right-click opens pad menu");
    const auto fader = center(layout::levelFader(0));
    f.click(fader);
    check(!f.session.padActions().menuOpen() && !f.mixer.faderDragging() && f.gestures.empty(),
          "pad overlay consumes outside click before underlying fader");
    check(f.input.mouse(fader, InputButton::left, true), "fader press handled after dismissal");
    check(f.mixer.faderDragging(), "fader captures the next press");
    f.input.motion({fader.x, fader.y + 20.0f});
    check(f.input.mouse({0, 0}, InputButton::left, false), "fader release captured outside its bounds");
    check(!f.mixer.faderDragging() && f.gestures.front() == std::pair<std::uint32_t, bool>{kParameterMonitorGainDb, true} &&
          f.gestures.back() == std::pair<std::uint32_t, bool>{kParameterMonitorGainDb, false},
          "fader host edit is balanced");
    f.click(pad, InputButton::right);
    check(f.input.keyboard(InputKey::escape, true) && !f.session.padActions().menuOpen(),
          "Escape closes the pad overlay");
}

void editorWheelAndPointerRoutes()
{
    Fixture f;
    f.readyEditor();
    const auto decay = center(layout::editorSlider(1));
    check(f.input.scroll(decay, 1.0f, false, false), "envelope wheel handled");
    check(f.session.state().editorSettings.decaySeconds == 0.01f, "wheel commits edited ADSR");
    f.click(decay, InputButton::middle);
    check(f.session.state().editorSettings.decaySeconds == 0.0f, "middle press resets envelope slider");

    check(f.session.state().playbackMode < 0.5f &&
          isTarget(f.input.targetAt(center(layout::padLoop)), InteractiveType::padLoop),
          "the Sample Editor LOOP toggle is reachable outside HOLD mode");
    const auto& waveform = layout::editorWaveform;
    const auto start = sms::ui::Point{waveform.x + waveform.width * 0.1f, waveform.y + 10.0f};
    check(isTarget(f.input.targetAt(start), InteractiveType::regionHandle), "start marker resolves correctly");
    check(f.input.mouse(start, InputButton::left, true), "region marker press handled");
    f.input.motion({waveform.x + waveform.width * 0.25f, start.y});
    f.input.mouse({0, 0}, InputButton::left, false);
    check(std::abs(f.session.state().editorSettings.start - 0.25f) < 1.0f / 48000.0f,
          "region pointer motion commits local sample coordinates");

    const auto knob = center(layout::mixerValueLabel(0));
    f.input.mouse(knob, InputButton::left, true);
    f.input.mouse(knob, InputButton::left, false);
    f.input.mouse(knob, InputButton::left, true);
    check(f.mixer.entry().target().valid(), "value double-click starts numeric entry");
    f.input.mouse(knob, InputButton::left, false);
    check(f.input.keyboard(InputKey::deleteText, true), "numeric Delete consumed");
    f.input.character('-'); f.input.character('6');
    check(f.input.keyboard(InputKey::commit, true), "numeric commit consumed");
    check(f.session.state().mixerSettings.gainDecibels == -6.0f && !f.mixer.entry().target().valid(),
          "numeric commit reaches session settings");
}
} // namespace

std::vector<MainSampleRequest> mainSampleRequests(const Fixture& f)
{
    std::vector<MainSampleRequest> result;
    for (const auto& [key, value] : f.states) {
        MainSampleRequest request;
        if (key == kMainSampleRequestKey && decodeMainSampleRequest(value, request))
            result.push_back(request);
    }
    return result;
}

std::size_t mainSampleVerbs(const Fixture& f, const MainSampleVerb verb)
{
    const auto requests = mainSampleRequests(f);
    return static_cast<std::size_t>(std::count_if(requests.begin(), requests.end(),
        [&](const MainSampleRequest& request) { return request.verb == verb; }));
}

void mainSampleViewRoutes()
{
    Fixture f;
    f.session.acceptState("pad_mask", "1111111111111111");
    check(!f.session.state().mainSampleMode, "the main view is the default");
    check(isTarget(f.input.targetAt(center(layout::openMainSample)),
                                InteractiveType::mainSampleOpen), "SAMPLE button is a target");
    f.click(center(layout::openMainSample));
    check(f.session.state().mainSampleMode, "SAMPLE opens the Main Sample view");
    check(mainSampleVerbs(f, MainSampleVerb::query) >= 1U, "opening queries the session");

    MainSampleStatus status;
    status.sequence = f.session.mainSample().lastSentSequence();
    status.state = MainSampleState::ready;
    status.sourceId = 0xABCU;
    status.frames = 1000U;
    status.sampleRate = 48000U;
    status.slices = {{1U, 0U, 400U}, {2U, 400U, 1000U}};
    status.text = "loop.wav";
    f.session.acceptState(kMainSampleStatusKey, encodeMainSampleStatus(status).c_str());
    check(f.session.mainSample().hasSource(), "status mirrors the source");

    const auto waveformPoint = sms::ui::Point{700.0f, 260.0f};
    check(isTarget(f.input.targetAt(waveformPoint), InteractiveType::mainSampleWaveform),
          "empty waveform is a target");
    check(isTarget(f.input.targetAt(center(layout::mainSampleOverview)),
                                InteractiveType::mainSampleOverview), "overview is a target");
    check(isTarget(f.input.targetAt(center(layout::mainSampleLoad)),
                                InteractiveType::mainSampleLoad), "Load is a target");
    const sms::ui::Point shared{layout::mainSampleWaveform.x + layout::mainSampleWaveform.width * 0.4f, 260.0f};
    const auto marker = f.input.targetAt(shared);
    check(isTarget(marker, InteractiveType::mainSampleMarker, 2),
          "a shared boundary is one marker, the later slice's start edge");

    // A click on empty waveform previews from there to the end of its slice.
    f.click(waveformPoint);
    check(std::any_of(f.states.begin(), f.states.end(),
          [](const auto& state) { return state.first == kMainPreviewRequestKey; }),
          "clicking empty waveform previews");

    // One marker drag sends exactly one S, on mouse-up.
    const auto edits = mainSampleVerbs(f, MainSampleVerb::edit);
    check(f.input.mouse(shared, InputButton::left, true), "marker press handled");
    for (float dx = 4.0f; dx <= 60.0f; dx += 4.0f)
        f.input.motion({shared.x + dx, shared.y});
    check(mainSampleVerbs(f, MainSampleVerb::edit) == edits + 1U, "the drag re-cuts live once (throttled)");
    f.input.mouse({shared.x + 60.0f, shared.y}, InputButton::left, false);
    check(mainSampleVerbs(f, MainSampleVerb::edit) == edits + 2U, "the release ends the gesture");
    check(f.session.mainSample().selectedSlice() == 2U, "the dragged marker selects its slice");

    // Delete removes the selected slice (the controller's mirror still has slice 2).
    check(f.input.keyboard(InputKey::deleteText, true), "Delete handled");
    check(mainSampleVerbs(f, MainSampleVerb::remove) == 1U, "Delete sends D");

    // Right-click on a slice's number box opens its menu; Delete there sends one D.
    auto& main = f.session.mainSample();
    const auto box = center(mainSampleBadgeRect(main.displaySlices(), main.viewport(), 0U));
    f.click(box, InputButton::right);
    check(main.sliceMenu() == 1U && mainSampleVerbs(f, MainSampleVerb::remove) == 1U,
          "right-click on a number box only opens the menu");
    f.click(waveformPoint, InputButton::right);
    check(main.sliceMenu() == 0U, "a right-click elsewhere closes it");
    f.click(waveformPoint, InputButton::right);
    check(main.sliceMenu() == 0U, "right-click away from a number box opens nothing");
    f.click(box, InputButton::right);
    f.click(center(mainSampleSliceDeleteRect(main.displaySlices(), main.viewport(), 0U)));
    check(mainSampleVerbs(f, MainSampleVerb::remove) == 2U && main.sliceMenu() == 0U &&
          mainSampleRequests(f).back().sliceId == 1U, "the menu's Delete removes that slice");
    f.click(box, InputButton::right);
    check(f.input.keyboard(InputKey::escape, true) && main.sliceMenu() == 0U, "Escape closes the menu");

    // A drag on the waveform selects; releasing over a pad assigns it.
    f.input.mouse({100.0f, 240.0f}, InputButton::left, true);
    f.input.motion({200.0f, 240.0f});
    f.input.motion({300.0f, 240.0f});
    check(f.session.mainSample().hasSelection(), "dragging selects");
    const auto pad = center(f.session.padLayout().grid(layout::mainSamplePads, 8.0f).cell(
        f.session.padLayout().visualIndex(2)));
    f.input.mouse(pad, InputButton::left, false);
    check(mainSampleVerbs(f, MainSampleVerb::assign) == 1U && !f.session.mainSample().hasSelection(),
          "releasing a selection over a pad assigns it");

    // Space toggles the source preview instead of the pad play/stop.
    f.states.clear();
    f.input.keyboard(InputKey::space, true);
    f.input.keyboard(InputKey::space, false);
    check(!f.states.empty() && f.states.back().first == kMainPreviewRequestKey, "Space previews");

    // Double-clicking a pad opens no editor or menu: each click just auditions the pad.
    f.click(pad);
    f.click(pad);
    check(!f.session.state().editorMode && !f.session.padActions().menuOpen(),
          "pad double-click opens neither the Sample Editor nor a menu");

    // The same volume/pan gestures as the main view; a click still just plays.
    const auto quick = [&] {
        std::size_t n = 0;
        for (const auto& [key, value] : f.states)
            if (key == std::string(kPadMixerStateKeys[2]) && isPadQuickEdit(value.c_str())) ++n;
        return n;
    };
    f.states.clear();
    f.click(pad);
    check(quick() == 0, "clicking a Main Sample pad sends no mixer edit");
    f.input.mouse(pad, InputButton::left, true);
    f.input.motion({pad.x, pad.y + 18.0f});
    check(f.input.quickEditPad() == 2 && f.input.quickEditAxis() == 1 && quick() == 1,
          "vertical drag on a Main Sample pad edits its volume live");
    f.input.mouse({pad.x, pad.y + 18.0f}, InputButton::left, false);
    check(quick() == 2, "release ends the gesture");
    f.input.mouse(pad, InputButton::left, true, KnobAdjustment::stepped);
    f.input.mouse(pad, InputButton::left, false, KnobAdjustment::stepped);
    PadQuickEditDelta reset;
    check(quick() == 3 && decodePadQuickEdit(f.states.back().second.c_str(), reset) &&
          reset.hasGain && reset.hasPan && reset.gainDecibels == 0.0f && reset.pan == 0.0f,
          "Ctrl+click resets volume and pan in the Main Sample view");

    // The auto-chop mode is a dropdown list, not a cycle.
    auto& mainSample = f.session.mainSample();
    check(!mainSample.modeMenuOpen() && mainSample.autoChopMode() == AutoChopMode::transient, "mode starts closed");
    f.click(center(layout::autoChopMode));
    check(mainSample.modeMenuOpen() && mainSample.autoChopMode() == AutoChopMode::transient,
          "clicking the mode opens the list without changing it");
    check(isTarget(f.input.targetAt(center(layout::autoChopModeItem(3))), InteractiveType::mainSampleModeItem, 3),
          "list rows are targets");
    f.click(center(layout::autoChopModeItem(3)));
    check(!mainSample.modeMenuOpen() && mainSample.autoChopMode() == AutoChopMode::equal,
          "choosing a row sets the mode and closes the list");
    f.click(center(layout::autoChopMode));
    f.click({10.0f, 10.0f});
    check(!mainSample.modeMenuOpen() && mainSample.autoChopMode() == AutoChopMode::equal,
          "an outside click closes the list and keeps the mode");
    f.click(center(layout::autoChopMode));
    check(f.input.keyboard(InputKey::escape, true) && !mainSample.modeMenuOpen() && f.session.state().mainSampleMode,
          "Escape closes the list and stays in the Main Sample view");
    f.click(center(layout::autoChopMode));
    f.click(center(layout::autoChopMode));
    check(!mainSample.modeMenuOpen(), "clicking the mode again closes the list");

    // Right-clicking a pad opens the same pad context menu as the main view.
    check(f.input.mouse(pad, InputButton::right, true), "right-click on a Main Sample pad is handled");
    f.input.mouse(pad, InputButton::right, false);
    check(f.session.padActions().menuOpen(), "right-click opens the pad context menu");
    f.input.keyboard(InputKey::escape, true);
    check(!f.session.padActions().menuOpen() && f.session.state().mainSampleMode,
          "Escape closes the menu and stays in the Main Sample");

    check(f.input.keyboard(InputKey::escape, true) && !f.session.state().mainSampleMode,
          "Escape leaves the Main Sample view");
    check(!isTarget(f.input.targetAt(waveformPoint), InteractiveType::mainSampleWaveform),
          "main view targets return");
}

void applicationMenuOpensMainSample()
{
    Fixture f;
    f.click(center(layout::menuButton));
    check(isTarget(f.input.targetAt(center(layout::mainSampleMenuButton(true))),
                                InteractiveType::menuMainSample), "menu offers Main Sample");
    f.click(center(layout::mainSampleMenuButton(true)));
    check(f.session.state().mainSampleMode && !f.menu.open(), "menu item opens the view and closes the menu");
}

void undoRedoButtonsAndKeys()
{
    Fixture f;
    namespace L = midichopper::ui::layout;
    check(L::historyUndo.x + L::historyUndo.width <= L::historyRedo.x &&
          L::historyRedo.x + L::historyRedo.width == L::mainSampleWaveform.x + L::mainSampleWaveform.width &&
          L::historyUndo.y == L::mainSampleTransport[0].y && L::historyRedo.y == L::mainSampleTransport[0].y &&
          L::historyUndo.height == L::mainSampleTransport[0].height &&
          L::historyRedo.height == L::mainSampleTransport[0].height &&
          L::historyUndo.x >= L::mainSampleTransport[5].x + L::mainSampleTransport[5].width,
          "undo/redo sit in the header button row, same size row, right-aligned to the waveform's right edge");
    check(!isTarget(f.input.targetAt(center(L::historyUndo)), InteractiveType::historyUndo),
          "no undo button outside the Main Sample view");
    f.session.openMainSample();
    f.states.clear();
    check(!f.session.canUndo() && !f.session.canRedo(), "buttons start disabled");
    f.click(center(L::historyUndo));
    check(f.states.empty(), "disabled undo button sends nothing");
    f.session.acceptState("undo_status", "UD1;1;2;1;0102000000000000000000000000000000000000000000000000000000000000");
    check(f.session.canUndo() && f.session.canRedo() && f.session.state().padColors[3] == 2,
          "UD1 status enables the buttons and applies colours");
    f.click(center(L::historyUndo));
    check(!f.states.empty() && f.states.back().first == "undo_request" && f.states.back().second == "undo",
          "UNDO button sends the undo request");
    check(!f.input.keyboard(InputKey::other, true), "other keys are not consumed");
    f.states.clear();
    check(f.input.keyboard(InputKey::undo, true) && f.states.back().second == "undo", "Ctrl+Z sends undo and is handled");
    f.states.clear();
    check(f.input.keyboard(InputKey::undo, false) && f.states.empty(), "its key-up is handled but sends nothing");
    check(f.input.keyboard(InputKey::redo, true) && f.states.back().second == "redo", "Ctrl+Shift+Z / Ctrl+Y send redo");
    // While a value is being typed the shortcut belongs to the text field.
    f.session.acceptState("undo_status", "UD1;5;2;1;0102000000000000000000000000000000000000000000000000000000000000");
    f.states.clear();
    { const auto t = std::chrono::steady_clock::now(); f.session.mainSample().clickCountField(t); f.session.mainSample().clickCountField(t + std::chrono::milliseconds(100)); }
    check(f.session.mainSample().countEditing(), "the count field is being typed");
    check(f.input.keyboard(InputKey::undo, true) && f.states.empty(), "undo does not fire while typing a count");
    f.click(center(L::historyRedo));
    check(f.states.back().second == "redo", "REDO button sends the redo request");
    f.session.acceptState("undo_status", "UD1;2;0;0;0000000000000000000000000000000000000000000000000000000000000000");
    check(!f.session.canUndo() && !f.session.canRedo(), "empty history disables the buttons again");
}

void analysisToggleRouting()
{
    namespace L = midichopper::ui::layout;
    Fixture f;
    const auto toggle = center(L::analysisToggle);
    f.click(toggle);
    check(f.session.analysis().on && f.states.empty(), "the header toggle turns detection on");
    f.session.openMainSample();
    f.click(toggle);
    check(!f.session.analysis().on, "it works in the Main Sample view");
    f.session.closeMainSample();
    f.readyEditor();
    f.session.toggleDropdown(1);
    f.click(toggle);
    check(f.session.analysis().on, "it works in the Sample Editor with a list open");
    f.states.clear();
    f.input.mouse(center(L::tuneButton), InputButton::left, true);
    f.input.mouse(center(L::tuneDropdown), InputButton::left, true);
    check(f.states.empty(), "TUNE does nothing without a result");
}

// Detection ON with an F#2 -23c result for the selected pad of a ready editor.
void analysed(Fixture& f)
{
    using namespace midichopper::plugin;
    f.readyEditor();
    f.session.toggleAnalysis();
    const auto start = SamplerUiSession::Clock::now() + std::chrono::seconds(1);
    f.session.idle(start, 0.0f);
    f.session.idle(start + std::chrono::milliseconds(200), 0.0f);
    const auto sent = std::find_if(f.states.rbegin(), f.states.rend(), [](const auto& state) {
        return state.first == "pad_analysis_request";
    });
    check(sent != f.states.rend(), "analysis is requested");
    PadAnalysisRequest request;
    check(decodePadAnalysisRequest(sent->second, request) && request.pad == 0U, "for the editor pad");
    PadAnalysisStatus status;
    status.sequence = request.sequence;
    status.pad = request.pad;
    status.state = PadAnalysisState::ready;
    status.result.note.valid = true;
    status.result.note.midi = 41.77;
    status.result.note.confidence = 0.9F;
    f.session.acceptState("pad_analysis_status", encodePadAnalysisStatus(status).c_str());
    f.states.clear();
}

void tuneRouting()
{
    namespace L = midichopper::ui::layout;
    {
        Fixture f;
        analysed(f);
        f.click(center(L::tuneButton));
        check(f.states.size() == 1U && f.states[0].first == "pad_mix_01" &&
              f.states[0].second.rfind("TN1;0.2", 0) == 0, "TUNE sends exactly one pad_mix write");
        check(std::abs(f.session.state().mixerSettings.tuneSemitones - 0.23F) < 1.0e-4F,
              "the Sample Editor TUNE knob follows");
        check(midichopper::ui::analysisReadout(f.session.analysis(), 0) == "F#2 +0c",
              "the sounding note is shown");
    }
    Fixture f;
    analysed(f);
    f.click(center(L::tuneDropdown));
    check(f.session.analysis().tuneMenu && f.states.empty(), "the caret opens the note list");
    // Outside clicks (left or right) only close the list.
    for (const auto button : {InputButton::left, InputButton::right}) {
        if (!f.session.analysis().tuneMenu) f.click(center(L::tuneDropdown));
        f.click(center(L::editorBank(1)), button);
        check(!f.session.analysis().tuneMenu && f.session.state().editorMode && f.states.empty() &&
              f.session.state().bank == 0 &&
              !f.session.padActions().menuOpen(), "an outside click closes the list and goes no further");
    }
    f.click(center(L::tuneDropdown));
    f.click(center(L::analysisToggle));
    check(f.session.analysis().on && !f.session.analysis().tuneMenu, "even on the detection toggle");
    f.click(center(L::tuneDropdown));
    check(f.input.keyboard(InputKey::escape, true) && !f.session.analysis().tuneMenu &&
          f.session.state().editorMode, "Escape closes the list only");
    f.click(center(L::tuneDropdown));
    f.click(center(L::tuneDropdown));
    check(!f.session.analysis().tuneMenu, "the caret closes the list again");
    f.session.toggleDropdown(1);
    f.click(center(L::tuneDropdown));
    check(!f.session.analysis().tuneMenu && f.session.dropdown() == 0,
          "an open editor list swallows the click");
    f.states.clear();
    f.click(center(L::tuneDropdown));
    f.click(center(L::tuneNoteItem(9)));
    check(f.states.size() == 1U && f.states[0].first == "pad_mix_01" &&
          f.states[0].second.rfind("TN1;3.2", 0) == 0 && !f.session.analysis().tuneMenu,
          "a note pick sends one write and closes the list");
    check(midichopper::ui::analysisReadout(f.session.analysis(), 0) == "A2 +0c", "the picked note sounds");
}

// GSP: GLOBAL MIXER sets the global flag; the header and Sample Editor buttons flip one pad's own
// flag (GS1, never the other mixer settings) and only explain while the global flag is on.
void gspLinkage()
{
    using midichopper::plugin::kPadGspQuery;
    using midichopper::plugin::kPadGspToggle;
    const auto top = center(layout::topGsp);
    const auto tick = [](Fixture& f) {
        f.session.idle(SamplerUiSession::Clock::now() + std::chrono::seconds(1), 0.0f);
    };
    const auto sentTo = [](const Fixture& f, const std::size_t pad, const char* value) {
        return std::count_if(f.states.begin(), f.states.end(), [&](const auto& state) {
            return state.first == kPadMixerStateKeys[pad] && state.second == value;
        });
    };
    Fixture f;
    check(isTarget(f.input.targetAt(top), InteractiveType::topGsp) &&
          isTarget(f.input.targetAt(center(layout::globalMixerGsp)), InteractiveType::globalGsp),
          "the header and GLOBAL MIXER toggles are reachable in the main view");
    check(!f.session.targetGspEnabled(), "no target pad: the header button is disabled");
    f.click(top);
    check(f.states.empty(), "and a click does nothing");

    Fixture e;
    e.readyEditor();
    e.session.acceptParameter(kFirstPadStatusParameter, 1.0f);
    e.session.acceptParameter(kFirstPadStatusParameter + 1U, 1.0f);
    tick(e);
    check(!e.session.analysis().on && sentTo(e, 0U, kPadGspQuery) == 1 && e.session.targetGspEnabled(),
          "with detection OFF the target's flag is still asked for");
    // Pad 2 plays while pad 1's settings are loaded (pad 2's are not): the button follows.
    e.session.closeSampleEditor();
    e.session.acceptParameter(kParameterPlaybackPadEvent, playbackPadEventValue(1, false));
    check(e.session.state().lastPlayedPad == 1, "pad 2 is the target");
    e.states.clear();
    tick(e);
    check(sentTo(e, 1U, kPadGspQuery) == 1, "the new target is asked for");
    check(e.session.acceptState(kPadMixerStateKeys[1].c_str(), "GS1;1") && e.session.targetGspOn(),
          "the button shows the target's flag");
    e.states.clear();
    e.click(top);
    check(sentTo(e, 1U, kPadGspToggle) == 1 && sentTo(e, 0U, kPadGspToggle) == 0 && !e.session.targetGspOn() &&
          !e.session.state().globalGsp, "a click flips only the target's flag, never global_gsp");

    Fixture s;
    s.readyEditor();
    s.session.acceptParameter(kFirstPadStatusParameter, 1.0f);
    check(isTarget(s.input.targetAt(center(layout::padGsp)), InteractiveType::padGsp),
          "the Sample Editor GSP toggle is reachable");
    s.states.clear();
    s.click(center(layout::padGsp));
    check(s.states.size() == 1U && sentTo(s, 0U, kPadGspToggle) == 1 &&
          s.session.state().mixerSettings.gsp == 1.0f && s.session.targetGspOn(),
          "the editor toggle flips the same flag and both buttons light");
    s.click(top);
    check(s.session.state().mixerSettings.gsp == 0.0f && sentTo(s, 0U, kPadGspToggle) == 2,
          "the header button flips it back");
    s.session.closeSampleEditor();
    s.session.acceptParameter(kParameterPlaybackPadEvent, playbackPadEventValue(0, false));
    s.states.clear();
    s.click(center(layout::globalMixerGsp));
    check(s.session.state().globalGsp && s.states.size() == 1U && s.states.back().first == "global_gsp" &&
          s.session.state().mixerSettings.gsp == 0.0f && !s.session.state().padGsp[0] && s.session.targetGspOn(),
          "the global switch leaves pad flags alone and lights the pad button");
    s.states.clear();
    s.click(top);
    check(s.states.empty() && std::string(s.session.state().status).find("GSP is on globally") !=
          std::string::npos, "while global GSP is on, a pad button only says why");
}

// The vintage chain lives in one popup: OFF, PRE, GSP1200 and GS950 buttons (module buttons are
// independent toggles), 13 PRE types, and per-module knobs with an OUTPUT knob.
void vintagePre()
{
    const auto decoded = [](const std::string& value) {
        sms::dsp::VintageChain v;
        check(sms::state::decodeVintageChain(value.c_str(), v), "VC1 payload decodes");
        return v;
    };
    for (const bool global : {false, true}) {
        Fixture e;
        if (global)
            e.session.openVintage(64);
        else {
            e.readyEditor();
            e.click(center(layout::padVintage));
        }
        e.states.clear();
        e.click(center(layout::vintageToggle(3)));
        check(e.states.size() == 1U && decoded(e.states.back().second).enabled == 1U &&
                  decoded(e.states.back().second).module[0].voicing == 1.0f &&
                  decoded(e.states.back().second).module[0].driveDb == 9.0f,
              "the PRE button switches PRE on, starting on N-73 with some drive");
        e.click(center(layout::vintagePreType(6))); // slot 6 = WARM (type 11)
        check(e.states.size() == 2U && decoded(e.states.back().second).module[0].voicing == 11.0f,
              "a PRE type click sends one write with the type");
        check(!isTarget(e.input.targetAt(center(layout::vintageKnobFor(1, 0))), InteractiveType::vintageKnob, 0),
              "PRE has no BITS knob");
        e.click(center(layout::vintageToggle(1)));
        check(decoded(e.states.back().second).enabled == 3U &&
                  decoded(e.states.back().second).module[0].voicing == 11.0f,
              "the GSP button adds GSP1200 and keeps PRE and its type");
        const auto before = e.states.size();
        e.click(center(layout::vintageModel(2))); // the tab body selects without switching anything
        check(e.states.size() == before && e.session.vintageModule() == 2,
              "clicking a tab outside its checkbox only shows that module");
        const auto box = layout::vintageToggle(2);
        e.click({box.x + 3.0f, box.y + 2.0f}); // the strip's corner still counts as the checkbox
        check(decoded(e.states.back().second).enabled == 7U, "the whole checkbox strip toggles the module");
    }
}

// OFF is a master bypass with memory; module buttons are independent toggles (global popup).
void vintageChainButtons()
{
    const auto decoded = [](const std::string& value) {
        sms::dsp::VintageChain v;
        check(sms::state::decodeVintageChain(value.c_str(), v), "VC1 payload decodes");
        return v;
    };
    Fixture g;
    g.session.openVintage(64);
    g.states.clear();
    g.click(center(layout::vintageModel(0)));
    g.click(center(layout::vintageModel(0)));
    check(g.states.empty(), "OFF with nothing on does nothing, however often it is pressed");
    g.click(center(layout::vintageToggle(3)));
    g.click(center(layout::vintageToggle(2)));
    check(decoded(g.states.back().second).enabled == 5U, "PRE and GS950 on together (any combination)");
    g.click(center(layout::vintageModel(0)));
    auto chain = decoded(g.states.back().second);
    check(chain.enabled == 0U && chain.remembered == 5U, "OFF disables everything and remembers the set");
    g.click(center(layout::vintageModel(0)));
    chain = decoded(g.states.back().second);
    check(chain.enabled == 5U && chain.remembered == 0U, "OFF again restores exactly that set");
    g.click(center(layout::vintageModel(0)));
    g.click(center(layout::vintageToggle(1)));
    chain = decoded(g.states.back().second);
    check(chain.enabled == 7U && chain.remembered == 0U,
          "a module button while bypassed restores the set, then toggles that module (GSP joins)");
    g.click(center(layout::vintageModel(0)));
    g.click(center(layout::vintageToggle(3)));
    chain = decoded(g.states.back().second);
    check(chain.enabled == 6U, "pressing a remembered module while bypassed leaves it off");
    g.click(center(layout::vintageToggle(3)));
    g.click(center(layout::vintageToggle(1)));
    g.click(center(layout::vintageToggle(2)));
    g.click(center(layout::vintageModel(0)));
    check(decoded(g.states.back().second).enabled == 0U, "OFF after switching the last module off still does nothing");
    // A module keeps its own knobs while switched off.
    g.click(center(layout::vintageToggle(1)));
    const auto drive = center(layout::vintageKnobFor(1, 2));
    g.input.mouse(drive, InputButton::left, true);
    g.input.motion({drive.x, drive.y - 30.0f});
    g.input.mouse({drive.x, drive.y - 30.0f}, InputButton::left, false);
    const auto tuned = decoded(g.states.back().second);
    check(tuned.module[1].driveDb > 0.0f && tuned.module[0].driveDb == 9.0f && tuned.module[2].driveDb == 0.0f,
          "each module has its own DRIVE");
    g.click(center(layout::vintageToggle(1)));
    const auto enabledBefore = decoded(g.states.back().second).enabled;
    const auto writes = g.states.size();
    g.click(center(layout::vintageModel(2)));
    check(g.session.vintageModule() == 2 && g.states.size() == writes,
          "a tab only shows its module: it never switches it on or off");
    g.click(center(layout::vintageModel(1)));
    g.click(center(layout::vintageModel(3)));
    check(g.session.vintageModule() == 0 && g.states.size() == writes && enabledBefore == decoded(g.states.back().second).enabled,
          "tabs change the shown controls without any write");
    g.click(center(layout::vintageModel(2)));
    const auto out = center(layout::vintageKnobFor(2, 6));
    g.input.mouse(out, InputButton::left, true);
    g.input.motion({out.x, out.y - 20.0f});
    g.input.mouse({out.x, out.y - 20.0f}, InputButton::left, false);
    const auto louder = decoded(g.states.back().second);
    check(louder.module[2].outputDb > 0.0f && louder.module[1].outputDb == 0.0f, "OUTPUT is per module");
    const auto before = g.states.size();
    g.input.mouse(out, InputButton::left, true);
    g.input.mouse(out, InputButton::left, false);
    g.input.mouse(out, InputButton::left, true);
    g.input.mouse(out, InputButton::left, false);
    check(g.states.size() == before + 1U && decoded(g.states.back().second).module[2].outputDb == 0.0f,
          "double-clicking OUTPUT resets it to 0 dB with one write");
}

// Vintage FX popup: one at a time, modal; button clicks and knob gestures send one VC1 write each
// (one undo step in the plug-in); global edits persist as global_vintage.
void vintagePopup()
{
    const auto decoded = [](const std::string& value) {
        sms::dsp::VintageChain v;
        check(sms::state::decodeVintageChain(value.c_str(), v), "VC1 payload decodes");
        return v;
    };
    const auto gsp = [&](const std::string& value) { return decoded(value).module[1]; };
    Fixture e;
    e.readyEditor();
    e.states.clear();
    e.click(center(layout::padVintage));
    check(e.session.vintagePopup() == 0 && e.states.empty(), "pad button opens the popup");
    e.click(center(layout::vintageToggle(2)));
    check(e.states.size() == 1U && e.states.back().first == kPadMixerStateKeys[0] &&
          decoded(e.states.back().second).enabled == 4U &&
          decoded(e.states.back().second).module[2].rateHz == 40000.0f &&
          e.session.state().mixerSettings.vintage.enabled == 4U, "a module click sends one write");
    e.click(center(layout::vintageToggle(2)));
    check(e.states.size() == 2U && decoded(e.states.back().second).enabled == 0U,
          "re-clicking a module toggles it off");
    e.click(center(layout::vintageVoicing(1)));
    check(e.states.size() == 2U, "voicing is not offered for the GS950 Unit");
    e.click(center(layout::vintageToggle(1)));
    e.click(center(layout::vintageVoicing(1)));
    check(e.states.size() == 4U && gsp(e.states.back().second).voicing == 1.0f &&
          gsp(e.states.back().second).rateHz == sms::dsp::kVintageDrumRateHz, "voicing click");
    const auto drive = center(layout::vintageKnobFor(1, 2));
    check(e.input.mouse(drive, InputButton::left, true), "knob press");
    e.input.motion({drive.x, drive.y - 20.0f});
    e.input.motion({drive.x, drive.y - 40.0f});
    check(e.states.size() == 4U && e.session.state().mixerSettings.vintage.module[1].driveDb > 0.0f,
          "a pad knob drag shows the value without writing yet");
    e.input.mouse({drive.x, drive.y - 40.0f}, InputButton::left, false);
    check(e.states.size() == 5U && gsp(e.states.back().second).driveDb > 0.0f,
          "release sends one write for the gesture");
    e.click(drive, InputButton::middle);
    check(e.states.size() == 6U && gsp(e.states.back().second).driveDb == 0.0f, "middle click resets");
    e.click(drive);
    check(e.input.mouse(drive, InputButton::left, true), "quick re-press");
    e.input.motion({drive.x, drive.y - 40.0f});
    e.input.mouse({drive.x, drive.y - 40.0f}, InputButton::left, false);
    check(e.states.size() == 7U && gsp(e.states.back().second).driveDb > 0.0f,
          "a re-drag inside the double-click window still drags");
    e.click(drive);
    check(e.states.size() == 7U, "one click after a drag does not reset");
    check(e.input.mouse(drive, InputButton::left, true) && e.states.size() == 7U, "reset waits for release");
    e.input.mouse(drive, InputButton::left, false);
    check(e.states.size() == 8U && gsp(e.states.back().second).driveDb == 0.0f,
          "double click resets a vintage knob with one write");
    e.states.resize(6U);
    e.input.scroll(drive, 1.0f, false, false, KnobAdjustment::normal);
    check(e.states.size() == 7U && e.states.back().second.rfind("MX12;", 0U) == 0U &&
          e.session.state().mixerSettings.vintage.module[1].driveDb > 0.0f,
          "wheel writes a coalescing mixer edit");
    {
        const auto tone = center(layout::vintageKnobFor(1, 3));
        e.input.mouse(tone, InputButton::left, true);
        e.input.motion({tone.x, tone.y - 20.0f});
        e.input.mouse({tone.x, tone.y - 20.0f}, InputButton::left, false);
        check(gsp(e.states.back().second).toneOctaves > 0.0f &&
                  e.session.state().mixerSettings.vintage.module[1].toneOctaves > 0.0f,
              "dragging the GSP1200 TONE knob changes TONE");
    }

    // Outside click and Escape close without click-through.
    e.states.clear();
    e.click(center(layout::padGsp));
    check(e.session.vintagePopup() < 0 && e.states.empty() && e.session.state().mixerSettings.gsp == 0.0f,
          "an outside click only closes the popup");
    e.click(center(layout::padVintage));
    check(e.input.keyboard(InputKey::escape, true) && e.session.vintagePopup() < 0 &&
          e.session.state().editorMode, "Escape closes the popup only");
    e.click(center(layout::padVintage));
    e.click(center(layout::vintageClose));
    check(e.session.vintagePopup() < 0, "the close button closes it");
    e.session.toggleDropdown(1);
    e.click(center(layout::padVintage));
    check(e.session.vintagePopup() < 0 && e.session.dropdown() == 0, "an open list swallows the click");
    e.click(center(layout::padVintage));
    e.session.selectEditorPad(1);
    e.input.idle(std::chrono::steady_clock::now());
    e.session.selectEditorPad(0);
    check(e.session.vintagePopup() < 0, "selecting another pad closes the popup for good");

    Fixture g;
    check(g.session.acceptState("global_vintage",
              sms::state::encodeVintageChain(
                  sms::dsp::vintageChainFromLegacy({2.0f, 3.0f, 8.0f, 30000.0f, 0.0f, 0.0f, 1.0f, 0.4f})).c_str()) &&
          g.session.state().globalVintage.enabled == 4U && g.session.state().globalVintage.module[2].bits == 8.0f,
          "a restored global_vintage shows in the UI");
    check(g.session.acceptState("global_vintage",
              sms::state::encodeVintageSettings({2.0f, 3.0f, 8.0f, 30000.0f, 0.0f, 0.0f, 1.0f, 0.4f}).c_str()) &&
          g.session.state().globalVintage.enabled == 4U,
          "a project saved with the single-model VF1 migrates to that module on");
    g.states.clear();
    g.click(center(layout::globalVintage));
    check(g.session.vintagePopup() == kVintageGlobalTarget, "global button opens the global popup");
    g.click(center(layout::vintageToggle(1)));
    check(g.states.size() == 1U && g.states.back().first == "global_vintage" &&
          decoded(g.states.back().second).enabled == 6U, "global module click persists");
    const auto bits = center(layout::vintageKnobFor(1, 0));
    check(g.input.mouse(bits, InputButton::left, true), "global knob press");
    g.input.motion({bits.x, bits.y - 40.0f});
    g.input.mouse({bits.x, bits.y - 40.0f}, InputButton::left, false);
    check(g.states.back().first == "global_vintage" && gsp(g.states.back().second).bits > 12.0f,
          "global knob drag writes global_vintage");
    g.click(center(layout::levelFader(1)));
    check(g.session.vintagePopup() == kVintageGlobalTarget, "a click on the OUT fader does not close the popup");
    g.click(center(layout::levelFader(0)));
    check(g.session.vintagePopup() == kVintageGlobalTarget, "a click on the IN fader does not close the popup");
    const auto before = g.states.size();
    g.click(center(layout::topGsp));
    check(g.session.vintagePopup() < 0 && g.states.size() == before, "no click-through to header GSP");
    g.click(center(layout::globalVintage));
    g.session.acceptParameter(kParameterMode, 1.0f);
    check(g.session.vintagePopup() < 0, "ARMED closes the popup");
    check(!isTarget(g.input.targetAt(center(layout::globalVintage)), InteractiveType::globalVintage),
          "no global vintage button while ARMED");
}

void donateClicks()
{
    const std::vector<std::string> once{
        "https://www.paypal.com/donate/?hosted_button_id=PVBAWTWCD2VRN"};
    const auto donate = center(layout::donateButton);
    const sms::ui::Point away{600.0f, 300.0f};
    Fixture f;
    f.input.mouse(donate, InputButton::left, true);
    check(f.links.empty(), "press alone opens nothing");
    f.input.mouse(donate, InputButton::left, false);
    check(f.links == once, "one click opens the donate page once");
    f.input.mouse(donate, InputButton::left, false);
    f.input.mouse(donate, InputButton::right, true);
    f.input.mouse(donate, InputButton::right, false);
    check(f.links == once, "stray release and right click open nothing");

    f.links.clear();
    f.input.mouse(away, InputButton::left, true);
    f.input.motion(donate);
    f.input.mouse(donate, InputButton::left, false);
    f.input.mouse(donate, InputButton::left, true);
    f.input.motion(away);
    f.input.motion(donate);
    f.input.mouse(donate, InputButton::left, false);
    f.input.mouse(donate, InputButton::left, true);
    f.input.mouse(away, InputButton::left, false);
    f.input.mouse(donate, InputButton::left, true);
    f.input.focus(false);
    f.input.mouse(donate, InputButton::left, false);
    check(f.links.empty(), "drags and lost focus open nothing");

    f.click(center(layout::menuButton));
    f.click(donate);
    check(!f.menu.open() && f.links.empty(), "the click that closes the menu opens nothing");
    f.click(donate);
    check(f.links == once, "the next click opens it");

    f.links.clear();
    f.readyEditor();
    f.session.toggleDropdown(1);
    f.click(donate);
    check(f.session.dropdown() == 0 && f.links.empty(), "the click that closes a list opens nothing");
}

int main()
{
    vintagePre();
    vintageChainButtons();
    donateClicks();
    gspLinkage();
    vintagePopup();
    analysisToggleRouting();
    tuneRouting();
    padOwnershipAndSpace();
    padQuickEditGestures();
    undoRedoButtonsAndKeys();
    overviewWaveformClicks();
    overlaysAndFaderCapture();
    editorWheelAndPointerRoutes();
    mainSampleViewRoutes();
    applicationMenuOpensMainSample();
    std::cout << "UI input routing tests passed\n";
}
