#pragma once

#include "Audio/WaveformSummary.hpp"
#include "Configuration.hpp"
#include "ChopEditor.hpp"
#include "ContextMenu.hpp"
#include "DSP/SampleMixerSettings.hpp"
#include "Interaction.hpp"
#include "MidichopperLayout.hpp"
#include "VintagePanel.hpp"
#include "GlobalControlMenu.hpp"
#include "PadLayout.hpp"
#include "../plugin/Parameters.hpp"
#include "../plugin/GlobalValueMode.hpp"
#include "WaveformEditor.hpp"
#include "WaveformViewport.hpp"
#include "../plugin/MainSampleProtocol.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace midichopper::ui {

enum class InteractiveType : int {
    menuButton = 0,
    menuLayout,
    menuMidiBankMode,
    menuLink,
    padContextItem,
    padColorItem,
    closeEditor,
    bank,
    pad,
    regionHandle,
    envelopeNode,
    envelopeSlider,
    waveformZoom,
    waveformScroll,
    mixerKnob,
    globalMixerKnob,
    mixerValueLabel,
    globalMixerValueLabel,
    levelFader,
    levelValueLabel,
    playOnSelect,
    playStop,
    openEditor,
    chopBoundary,
    chopPadPreview,
    chopAction,
    chopPrevious,
    chopExit,
    chopNext,
    modeToggle,
    sequentialMode,
    fixedMode,
    fixedLength,
    oneShotMode,
    holdMode,
    voiceLimit,
    preRoll,
    monitor,
    finalizeAction,
    undoAction,
    clearAction,
    menuPadLayouts,
    menuBankModes,
    menuSkins,
    skinItem,
    skinGetMore,
    padDirection,
    globalDirection,
    padGlobalMixer,
    padChoke,
    padLoop,
    padOutput,
    menuReset,
    valueModeItem,
    globalSettingsGroup,
    globalRangeEntry,
    globalRangeReset,
    mainSampleOpen,
    mainSampleClose,
    mainSampleWaveform,
    mainSampleMarker,
    midiBankHint,
    mainSampleBadge, // index = slice; press and drag moves the whole region
    mainSampleSliceDelete, // the "Delete" item of a number box right-click menu
    mainSampleOverview,
    mainSamplePad,
    mainSampleLoad,
    mainSampleClear,
    mainSampleConfirm,
    mainSampleAutoChop,
    mainSampleTransport,
    mainSampleAction,
    mainSampleEdit,
    menuMainSample,
    historyUndo,
    historyRedo,
    dropdownItem,
    mainSampleModeItem,
    overviewWaveform,
    mainSampleRangeHandle, // index 0 = range start, 1 = range end
    analysisToggle,
    tuneButton,
    tuneDropdown,
    tuneNoteItem, // index = pitch class, 0 = C
    globalGsp,    // GLOBAL MIXER: the global flag
    topGsp,       // header: the detection/TUNE target pad's own GSP flag
    padGsp,       // Sample Editor: the pad's own GSP flag
    globalVintage,
    padVintage,
    vintagePanel, // inert popup background
    vintageClose,
    vintageModel,  // tab: index = model value (0 OFF, 1 GSP1200, 2 GS950, 3 PRE)
    vintageToggle, // checkbox inside a module tab, index = model value
    vintageVoicing,
    vintageKnob,
    vintageValueLabel,
    donateButton, // header, right of the menu button
};

class PadPressTracker {
public:
    [[nodiscard]] constexpr int pad() const noexcept { return pad_; }

    /** Record a new press and return the MIDI note that must be released first. */
    [[nodiscard]] constexpr int press(const int pad, const int midiNote) noexcept
    {
        const int previousMidiNote = midiNote_;
        pad_ = pad;
        midiNote_ = midiNote;
        return previousMidiNote;
    }

    /** Clear the active press and return its MIDI note for note-off. */
    [[nodiscard]] constexpr int release() noexcept
    {
        const int releasedMidiNote = midiNote_;
        pad_ = -1;
        midiNote_ = -1;
        return releasedMidiNote;
    }

private:
    int pad_ = -1;
    int midiNote_ = -1;
};

enum class SpaceAction { none, playStop, chop };

/** One action per physical press; the caller consumes both press and release. */
class SpaceKeyTracker {
public:
    [[nodiscard]] SpaceAction update(const bool press, const bool blocked,
                                    const bool armed) noexcept
    {
        if (!press) {
            held_ = false;
            return SpaceAction::none;
        }
        if (held_)
            return SpaceAction::none;
        held_ = true;
        return blocked ? SpaceAction::none
                       : armed ? SpaceAction::chop : SpaceAction::playStop;
    }

    void reset() noexcept { held_ = false; }

private:
    bool held_ = false;
};

[[nodiscard]] inline float mainSliderValueAtX(const float x,
    const sms::ui::Rect bounds, const plugin::ParameterRange range,
    const bool integral = false) noexcept
{
    const float t = std::clamp((x - bounds.x) / bounds.width, 0.0f, 1.0f);
    const float value = range.minimum + t * (range.maximum - range.minimum);
    return integral ? std::round(value) : value;
}

[[nodiscard]] inline float levelFaderValueAtY(const float y, const sms::ui::Rect bounds,
                                             const plugin::ParameterRange range) noexcept
{
    const auto track = layout::levelFaderTrack(bounds);
    const float normalized = std::clamp((track.y + track.height - y) / track.height,
                                        0.0f, 1.0f);
    return range.minimum + normalized * (range.maximum - range.minimum);
}

class DoubleClickTracker {
public:
    [[nodiscard]] bool press(const sms::ui::InteractiveTarget target,
                             const sms::ui::Point point,
                             const std::uint64_t milliseconds) noexcept
    {
        const float dx = point.x - point_.x;
        const float dy = point.y - point_.y;
        const bool matched = target.valid() && target == target_ &&
            milliseconds >= milliseconds_ && milliseconds - milliseconds_ <= 350U &&
            dx * dx + dy * dy <= 36.0f;
        target_ = matched ? sms::ui::kNoInteractiveTarget : target;
        point_ = point;
        milliseconds_ = milliseconds;
        armed_ = false;
        return matched;
    }

    // Knob bodies: a double click resets on the second RELEASE, so a second press that
    // moves is still a drag. Shared by every knob family.
    void knobPress(const sms::ui::InteractiveTarget target, const sms::ui::Point point,
                   const std::uint64_t milliseconds) noexcept
    {
        const bool matched = press(target, point, milliseconds);
        armed_ = matched;
    }

    /** False while a pending double click is still within click slop: do not drag yet. */
    [[nodiscard]] bool knobMotion(const sms::ui::Point point) noexcept
    {
        const float dx = point.x - point_.x;
        const float dy = point.y - point_.y;
        if (dx * dx + dy * dy > 9.0f) { // a drag: neither this press nor the next resets
            armed_ = false;
            target_ = sms::ui::kNoInteractiveTarget;
        }
        return !armed_;
    }

    /** True when this release completes a double click. */
    [[nodiscard]] bool knobRelease() noexcept
    {
        const bool reset = armed_;
        armed_ = false;
        return reset;
    }

private:
    sms::ui::InteractiveTarget target_ = sms::ui::kNoInteractiveTarget;
    sms::ui::Point point_{};
    std::uint64_t milliseconds_ = 0U;
    bool armed_ = false;
};

[[nodiscard]] constexpr bool isResettableMixerControl(
    const sms::ui::InteractiveTarget candidate) noexcept
{
    return candidate.is(static_cast<int>(InteractiveType::mixerKnob)) ||
           candidate.is(static_cast<int>(InteractiveType::globalMixerKnob)) ||
           candidate.is(static_cast<int>(InteractiveType::levelFader)) ||
           candidate.is(static_cast<int>(InteractiveType::envelopeSlider));
}

[[nodiscard]] constexpr bool isMixerValueLabel(
    const sms::ui::InteractiveTarget candidate) noexcept
{
    return candidate.is(static_cast<int>(InteractiveType::mixerValueLabel)) ||
           candidate.is(static_cast<int>(InteractiveType::levelValueLabel)) ||
           candidate.is(static_cast<int>(InteractiveType::globalMixerValueLabel));
}

/** Parse a decimal value, scale it to internal units, and clamp it to its range. */
[[nodiscard]] inline std::optional<float> mixerValueFromText(
    const std::string_view text, const float displayScale,
    const float minimum, const float maximum) noexcept
{
    if (text.empty() || !std::isfinite(displayScale) || displayScale <= 0.0f ||
        !std::isfinite(minimum) || !std::isfinite(maximum) || minimum > maximum)
        return std::nullopt;

    std::size_t position = 0U;
    float sign = 1.0f;
    if (text[position] == '+' || text[position] == '-') {
        sign = text[position] == '-' ? -1.0f : 1.0f;
        if (++position == text.size())
            return std::nullopt;
    }

    double value = 0.0;
    double fraction = 0.1;
    bool hasDigit = false;
    bool hasDecimalPoint = false;
    for (; position < text.size(); ++position) {
        const char character = text[position];
        if (character >= '0' && character <= '9') {
            hasDigit = true;
            const double digit = static_cast<double>(character - '0');
            if (hasDecimalPoint) {
                value += digit * fraction;
                fraction *= 0.1;
            } else {
                value = value * 10.0 + digit;
            }
        } else if (character == '.' && !hasDecimalPoint) {
            hasDecimalPoint = true;
        } else {
            return std::nullopt;
        }
    }

    value *= static_cast<double>(sign * displayScale);
    if (!hasDigit || !std::isfinite(value))
        return std::nullopt;
    return std::clamp(static_cast<float>(value), minimum, maximum);
}

inline void resetMixerKnob(sms::dsp::SampleMixerSettings& settings,
                           const int knob) noexcept
{
    switch (knob) {
    case 0: settings.gainDecibels = 0.0f; break;
    case 1: settings.pan = 0.0f; break;
    case 2: settings.tuneSemitones = 0.0f; break;
    case 3: settings.lowpass = 0.0f; break;
    case 4: settings.highpass = 0.0f; break;
    case 5: settings.filterSlope = 0.0f; break;
    case 6: settings.dirty = 0.0f; break;
    case 7: settings.entropy = 0.0f; break;
    default: return;
    }
    settings = sms::dsp::sanitize(settings);
}

[[nodiscard]] inline float knobDragNormalized(const float startValue,
                                              const float startY,
                                              const float currentY) noexcept
{
    if (!std::isfinite(startValue) || !std::isfinite(startY) || !std::isfinite(currentY))
        return std::clamp(std::isfinite(startValue) ? startValue : 0.0f, 0.0f, 1.0f);
    return std::clamp(startValue + (startY - currentY) / 120.0f, 0.0f, 1.0f);
}

enum class KnobAdjustment : std::uint8_t {
    normal = 0,
    fine,
    stepped,
    alt, // Alt held: like normal everywhere except TUNE, where it means free cents
};

inline constexpr float kFineKnobScale = 0.1f;

/** TUNE snaps to whole semitones unless Ctrl, Alt or Shift asks for free cents. */
[[nodiscard]] constexpr KnobAdjustment tuneAdjustment(const KnobAdjustment adjustment) noexcept
{
    return adjustment == KnobAdjustment::normal ? KnobAdjustment::stepped : KnobAdjustment::fine;
}

/** Adjust a knob by dragging, with optional fine movement or value snapping. */
[[nodiscard]] inline float knobDraggedValue(const float startValue,
                                            const float startY,
                                            const float currentY,
                                            const float minimum,
                                            const float maximum,
                                            const float steppedIncrement,
                                            const KnobAdjustment adjustment) noexcept
{
    if (!std::isfinite(startValue) || !std::isfinite(startY) ||
        !std::isfinite(currentY) || !std::isfinite(minimum) ||
        !std::isfinite(maximum) || minimum > maximum)
        return std::clamp(std::isfinite(startValue) ? startValue : minimum,
                          minimum, maximum);

    const float scale = adjustment == KnobAdjustment::fine ? kFineKnobScale : 1.0f;
    const float requested = startValue +
        (startY - currentY) / 120.0f * (maximum - minimum) * scale;
    if (adjustment != KnobAdjustment::stepped || !std::isfinite(steppedIncrement) ||
        steppedIncrement <= 0.0f)
        return std::clamp(requested, minimum, maximum);

    return std::clamp(std::round(requested / steppedIncrement) * steppedIncrement,
                      minimum, maximum);
}

/** Adjust a knob by one wheel event, using fine or quantized steps when requested. */
[[nodiscard]] inline float knobWheelAdjustedValue(
    const float current, const float verticalDelta, const float normalIncrement,
    const float steppedIncrement, const float minimum, const float maximum,
    const KnobAdjustment adjustment) noexcept
{
    if (adjustment != KnobAdjustment::stepped)
        return sms::ui::wheelAdjustedValue(
            current, verticalDelta,
            adjustment == KnobAdjustment::fine
                ? normalIncrement * kFineKnobScale : normalIncrement,
            minimum, maximum);

    if (!std::isfinite(current) || !std::isfinite(verticalDelta) ||
        !std::isfinite(steppedIncrement) || verticalDelta == 0.0f ||
        steppedIncrement <= 0.0f || minimum > maximum)
        return std::clamp(std::isfinite(current) ? current : minimum, minimum, maximum);

    const float scaled = current / steppedIncrement;
    const float adjusted = verticalDelta > 0.0f
        ? (std::floor(scaled + 1.0e-6f) + 1.0f) * steppedIncrement
        : (std::ceil(scaled - 1.0e-6f) - 1.0f) * steppedIncrement;
    return std::clamp(adjusted, minimum, maximum);
}

/** Map unipolar values over the full sweep and bipolar zero to twelve o'clock. */
[[nodiscard]] inline float bipolarKnobPosition(const float value,
                                              const float minimum,
                                              const float maximum) noexcept
{
    if (!std::isfinite(value) || !std::isfinite(minimum) || !std::isfinite(maximum) ||
        minimum >= maximum)
        return 0.5f;
    if (minimum >= 0.0f || maximum <= 0.0f)
        return std::clamp((value - minimum) / (maximum - minimum), 0.0f, 1.0f);
    return value < 0.0f
        ? 0.5f * std::clamp(value / -minimum + 1.0f, 0.0f, 1.0f)
        : 0.5f + 0.5f * std::clamp(value / maximum, 0.0f, 1.0f);
}

/** Editor data only needs reloading when the requested pad changes. */
[[nodiscard]] constexpr bool editorPadSelectionChanged(const int selectedPad,
                                                       const int requestedPad) noexcept
{
    return selectedPad != requestedPad;
}

/** Collect the independently delivered parts of one sample-editor response. */
[[nodiscard]] constexpr sms::ui::InteractiveTarget
target(const InteractiveType type, const int index = -1) noexcept
{
    return {static_cast<int>(type), index};
}

[[nodiscard]] constexpr bool isTarget(const sms::ui::InteractiveTarget candidate,
                                      const InteractiveType type,
                                      const int index = -1) noexcept
{
    return candidate.is(static_cast<int>(type), index);
}

/** Only the global continuous controls offer a persisted value mode. */
[[nodiscard]] inline std::uint32_t globalValueParameterForTarget(
    const sms::ui::InteractiveTarget candidate) noexcept
{
    using namespace midichopper::plugin;
    if (isTarget(candidate, InteractiveType::levelFader, 1) ||
        isTarget(candidate, InteractiveType::levelValueLabel, 1))
        return kParameterOutputGainDb;
    if (!isTarget(candidate, InteractiveType::globalMixerKnob) &&
        !isTarget(candidate, InteractiveType::globalMixerValueLabel))
        return kParameterCount;
    constexpr std::array<std::uint32_t, 5> parameters{
        kParameterOutputGainDb, kParameterGlobalPan, kParameterGlobalTuneSemitones,
        kParameterGlobalLowpass, kParameterGlobalHighpass};
    return candidate.index >= 0 && candidate.index < static_cast<int>(parameters.size())
        ? parameters[static_cast<std::size_t>(candidate.index)] : kParameterCount;
}

/** Wheel edits use audible units, then invert the mapping to preserve host identities. */
[[nodiscard]] inline float globalKnobWheelAdjustedValue(
    const std::uint32_t parameter, const float raw, const float delta,
    const float normalIncrement, const KnobAdjustment adjustment,
    const midichopper::plugin::GlobalValueSettings& settings) noexcept
{
    using namespace midichopper::plugin;
    const auto effectiveAdjustment = settings.mode == GlobalValueMode::quantized
        ? KnobAdjustment::stepped : adjustment;
    float current = effectiveGlobalValue(parameter, raw, settings);
    const float step = globalValueStep(parameter);
    float minimum = settings.minimum;
    float maximum = settings.maximum;
    if (effectiveAdjustment == KnobAdjustment::stepped && step > 0.0f) {
        const double firstGrid = globalGridMinimum(settings, step);
        const double lastGrid = globalGridMaximum(settings, step);
        if (firstGrid > lastGrid)
            return raw; // A continuous range can legitimately contain no grid point.
        minimum = static_cast<float>(firstGrid * step);
        maximum = static_cast<float>(lastGrid * step);
        // Inverting the range/snap mapping and a host's normalized float echo
        // can leave a grid point a few ULPs to either side. Stabilize that point
        // before directional floor/ceil so repeated events never stall or skip.
        const float grid = std::round(current / step) * step;
        const float tolerance = 8.0f * std::numeric_limits<float>::epsilon() *
            std::max({std::abs(settings.minimum), std::abs(settings.maximum),
                      settings.maximum - settings.minimum});
        if (std::abs(current - grid) <= tolerance)
            current = grid;
    }
    const float value = knobWheelAdjustedValue(current, delta,
        normalIncrement, step, minimum, maximum, effectiveAdjustment);
    return rawGlobalValue(parameter, value, settings);
}

/** Drag keeps continuous range-mapped input; snapping is applied when displayed/heard. */
[[nodiscard]] inline float globalKnobDraggedValue(
    const std::uint32_t parameter, const float rawStart, const float startY,
    const float y, const float steppedIncrement, const KnobAdjustment adjustment,
    const midichopper::plugin::GlobalValueSettings& settings) noexcept
{
    using namespace midichopper::plugin;
    const float mapped = knobDraggedValue(mappedGlobalValue(parameter, rawStart, settings),
        startY, y, settings.minimum, settings.maximum, steppedIncrement,
        settings.mode == GlobalValueMode::quantized ? KnobAdjustment::normal : adjustment);
    auto linear = settings;
    linear.mode = GlobalValueMode::normal;
    return rawGlobalValue(parameter, mapped, linear);
}

/** Grabbing a snapped fader cap must retain its continuous input position. */
[[nodiscard]] inline float globalLevelFaderGrabY(
    const std::uint32_t parameter, const float raw, const float pointerY,
    const sms::ui::Rect bounds, const plugin::GlobalValueSettings& settings) noexcept
{
    const auto track = layout::levelFaderTrack(bounds);
    const auto capY = [&](const float value) {
        return track.y + track.height *
            (1.0f - (value - settings.minimum) / (settings.maximum - settings.minimum));
    };
    return std::abs(pointerY - capY(plugin::effectiveGlobalValue(parameter, raw, settings))) <= 17.0f
        ? pointerY - capY(plugin::mappedGlobalValue(parameter, raw, settings)) : 0.0f;
}

struct InteractionContext {
    bool editorMode = false;
    bool chopEditorMode = false;
    bool chopSplitMode = false;
    bool mainSampleMode = false;
    bool mainSampleHasSource = false;
    bool perBankMidi = false; // MIDI bank mode is "selected bank" (not continuous)
    bool holdPlayback = false; // global playback mode is HOLD (per-pad LOOP toggle visible)
    bool mainSampleConfirm = false;
    bool mainSampleModeMenu = false; // auto-chop mode list is open
    int mainSampleSliceMenu = -1;    // slice index whose number-box menu is open
    int dropdown = 0; // open Sample Editor list: 0 none, 1 CHOKE, 2 OUT
    bool tuneEnabled = false; // header TUNE and its caret have a note to work with
    bool tuneMenu = false;    // the note list under TUNE is open
    int vintagePopup = -1;    // open vintage FX popup target, -1 closed
    sms::dsp::VintageSettings vintageSettings{}; // the popup target's settings
    std::span<const plugin::MainSampleSlice> mainSampleSlices;
    sms::ui::waveform::Viewport mainSampleViewport;
    std::uint32_t mainSampleRangeStart = 0U; // source range, same frames as the slices
    std::uint32_t mainSampleRangeEnd = 0U;
    bool menuOpen = false;
    bool skinsAvailable = false;
    bool resetEnabled = true;
    layout::MenuSubmenu menuSubmenu = layout::MenuSubmenu::none;
    sms::ui::ContextMenuGeometry skinMenu;
    int skinMenuItemCount = 0;
    GlobalControlMenu globalControlMenu;
    midichopper::plugin::GlobalValueSettings globalControlSettings;
    bool padContextMenuOpen = false;
    bool overviewPadDisplayed = false; // the pads-view waveform block shows a non-empty pad
    bool padColorMenuOpen = false;
    bool armed = false;
    bool fixedCapture = false;
    bool captureActive = false;
    bool chopReady = false;
    bool chopApplying = false;
    bool chopActionEnabled = false;
    bool chopPreviousEnabled = false;
    bool chopExitEnabled = true;
    bool chopNextEnabled = false;
    int padLayout = 0;
    sms::ui::ContextMenuGeometry padContextMenu;
    sms::ui::ContextMenuGeometry padColorMenu;
    int padColorMenuItemCount = 0;
    std::span<const bool> padContextMenuEnabled;
    const sms::dsp::SamplePlaybackSettings* editorSettings = nullptr;
    const sms::ui::waveform::EnvelopeGeometry* envelope = nullptr;
    std::span<const sms::audio::WaveformSummary> chopWaveforms;
    std::span<const std::int64_t> chopOffsets;
    sms::ui::waveform::Viewport waveformViewport;
};

/**
 * Slice-number badge of slice `index`: a small tab at the left edge of the part of the region that is
 * visible, so every slice in view has exactly one (even when its start is scrolled off or its
 * neighbours are crowded). Regions too narrow for the badge stagger over three rows.
 * Returns a zero-size rect when the region is not in view.
 */
[[nodiscard]] inline sms::ui::Rect mainSampleBadgeRect(
    const std::span<const plugin::MainSampleSlice> slices,
    const sms::ui::waveform::Viewport& viewport, const std::size_t index) noexcept
{
    const auto bounds = layout::mainSampleWaveform;
    if (index >= slices.size() || viewport.total == 0U)
        return {};
    const auto& slice = slices[index];
    const float x0 = std::max(bounds.x, viewport.xForFrame(static_cast<double>(slice.start), bounds));
    const float x1 = std::min(bounds.x + bounds.width,
                              viewport.xForFrame(static_cast<double>(slice.end), bounds));
    if (x1 <= x0)
        return {};
    const float width = layout::sliceBadgeWideWidth; // labels are pad numbers up to 64
    const bool narrow = x1 - x0 < width + 2.0f;
    const float row = narrow ? static_cast<float>(index % 3U) : 0.0f;
    const float left = std::min(x0 + 1.0f, bounds.x + bounds.width - width);
    return {left, bounds.y + 3.0f + row * (layout::sliceBadgeHeight + 1.0f), width, layout::sliceBadgeHeight};
}

/** The "Delete" item under a slice's number box, kept inside the waveform; zero-size when the box is hidden. */
[[nodiscard]] inline sms::ui::Rect mainSampleSliceDeleteRect(
    const std::span<const plugin::MainSampleSlice> slices,
    const sms::ui::waveform::Viewport& viewport, const std::size_t index) noexcept
{
    const auto badge = mainSampleBadgeRect(slices, viewport, index);
    if (badge.width <= 0.0f)
        return {};
    const auto bounds = layout::mainSampleWaveform;
    constexpr float width = 72.0f;
    constexpr float height = 24.0f;
    return {std::min(badge.x, bounds.x + bounds.width - width), badge.y + badge.height + 2.0f, width, height};
}

/**
 * Range handle: a small square on the bottom edge, the start one to the right of its line and the end
 * one to the left. Zero-size when the edge is outside the viewport. It never reaches the badge rows
 * at the top of the waveform.
 */
[[nodiscard]] inline sms::ui::Rect mainSampleRangeHandleRect(
    const sms::ui::waveform::Viewport& viewport, const std::uint32_t frame, const bool endHandle) noexcept
{
    const auto bounds = layout::mainSampleWaveform;
    if (viewport.total == 0U || frame < viewport.start || frame > viewport.end)
        return {};
    const float size = layout::rangeHandleSize;
    const float x = std::clamp(viewport.xForFrame(static_cast<double>(frame), bounds), bounds.x,
                               bounds.x + bounds.width);
    const float left = endHandle ? std::max(bounds.x, x - size) : std::min(x, bounds.x + bounds.width - size);
    return {left, bounds.y + bounds.height - size - 1.0f, size, size};
}

/** Marker index = slice * 2 + (end edge ? 1 : 0). The ONE hit-test behind both hover and press, so the
 * highlighted edge is always the edge a click grabs. The nearest edge within 6 px wins; at equal distance
 * (and for a boundary shared by two slices) the pointer's side decides: left of the line is the slice's
 * END, right of it (or on it) the next slice's START. Returns -1 when no marker is within 6 px. */
[[nodiscard]] inline int mainSampleMarkerAt(const float x, const InteractionContext& context) noexcept
{
    const auto bounds = layout::mainSampleWaveform;
    constexpr float kReach = 6.5f;
    struct Candidate { int id; float edgeX; bool end; };
    std::array<Candidate, 128> found{};
    std::size_t total = 0U;
    const std::size_t count = std::min<std::size_t>(context.mainSampleSlices.size(), 64U);
    for (std::size_t index = 0; index < count; ++index) {
        const auto& slice = context.mainSampleSlices[index];
        for (int edge = 0; edge < 2; ++edge) {
            const auto frame = edge == 0 ? slice.start : slice.end;
            if (frame < context.mainSampleViewport.start || frame > context.mainSampleViewport.end)
                continue;
            const float edgeX = context.mainSampleViewport.xForFrame(static_cast<double>(frame), bounds);
            if (std::abs(edgeX - x) <= kReach)
                found[total++] = {static_cast<int>(index) * 2 + edge, edgeX, edge == 1};
        }
    }
    if (total == 0U)
        return -1;
    // The pointer left of every candidate is inside the slice that ends there: grab its END. Right of every
    // candidate it is inside the next slice: grab its START. Between candidates (or with no such edge) the
    // nearest wins, and an exact tie goes to the side the pointer is on.
    bool left = true;
    bool right = true;
    for (std::size_t i = 0; i < total; ++i) {
        left = left && x < found[i].edgeX;
        right = right && x >= found[i].edgeX;
    }
    int best = -1;
    float bestDistance = 1.0e9f;
    bool bestSideMatch = false;
    for (std::size_t i = 0; i < total; ++i) {
        const auto& candidate = found[i];
        if ((left && !candidate.end && std::any_of(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(total),
                [](const Candidate& other) { return other.end; })) ||
            (right && candidate.end && std::any_of(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(total),
                [](const Candidate& other) { return !other.end; })))
            continue;
        const float distance = std::abs(candidate.edgeX - x);
        const bool sideMatch = (x < candidate.edgeX) == candidate.end;
        if (distance < bestDistance || (distance == bestDistance && sideMatch && !bestSideMatch)) {
            bestDistance = distance;
            bestSideMatch = sideMatch;
            best = candidate.id;
        }
    }
    return best;
}

/** Resolve exactly one enabled interactive target using the same overlay priority as clicks. */
[[nodiscard]] inline sms::ui::InteractiveTarget
interactiveTargetAt(const sms::ui::Point point, const InteractionContext& context) noexcept
{
    namespace uiLayout = layout;

    if (context.tuneMenu) { // modal: everything else only closes it
        for (int item = 0; item < 12; ++item)
            if (uiLayout::tuneNoteItem(item).contains(point))
                return target(InteractiveType::tuneNoteItem, item);
        if (uiLayout::tuneDropdown.contains(point))
            return target(InteractiveType::tuneDropdown);
        return sms::ui::kNoInteractiveTarget;
    }

    if (context.vintagePopup >= 0) { // modal: outside it there is no target
        if (!uiLayout::vintagePanel.contains(point)) {
            // The IN/OUT faders stay usable behind the popup: a click on one does not close it.
            for (int level = 0; level < 2; ++level)
                if (uiLayout::levelFader(level).contains(point))
                    return target(InteractiveType::levelFader, level);
            return sms::ui::kNoInteractiveTarget;
        }
        if (uiLayout::vintageClose.contains(point))
            return target(InteractiveType::vintageClose);
        for (int i = 1; i < uiLayout::vintageModelCount; ++i) // the checkbox sits inside its tab: first
            if (uiLayout::vintageToggle(i).contains(point))
                return target(InteractiveType::vintageToggle, i);
        for (int i = 0; i < uiLayout::vintageModelCount; ++i)
            if (uiLayout::vintageModel(i).contains(point))
                return target(InteractiveType::vintageModel, i);
        const bool pre = static_cast<int>(context.vintageSettings.model) == 3;
        if (pre)
            for (int slot = 0; slot < static_cast<int>(uiLayout::vintagePreSlotType.size()); ++slot)
                if (uiLayout::vintagePreType(slot).contains(point))
                    return target(InteractiveType::vintageVoicing,
                                  uiLayout::vintagePreSlotType[static_cast<std::size_t>(slot)]);
        if (static_cast<int>(context.vintageSettings.model) == 1)
            for (int i = 0; i < sms::dsp::kVintageVoicingCount; ++i)
                if (uiLayout::vintageVoicing(i).contains(point))
                    return target(InteractiveType::vintageVoicing, i);
        for (int i = 0; i < kVintageKnobCount; ++i) {
            if (!vintageKnobShown(context.vintageSettings, i))
                continue;
            if (uiLayout::vintageValueFor(static_cast<int>(context.vintageSettings.model), i).contains(point))
                return target(InteractiveType::vintageValueLabel, i);
            if (uiLayout::vintageKnobFor(static_cast<int>(context.vintageSettings.model), i).contains(point))
                return target(InteractiveType::vintageKnob, i);
        }
        return target(InteractiveType::vintagePanel);
    }

    if (context.globalControlMenu.active()) {
        const auto& menu = context.globalControlMenu;
        const int row = menu.submenu.hit(point);
        if (menu.group == GlobalSettingsSubmenu::valueMode && row >= 0) {
            auto settings = context.globalControlSettings;
            settings.mode = static_cast<plugin::GlobalValueMode>(row);
            return plugin::validGlobalValueSettings(menu.parameter, settings)
                ? target(InteractiveType::valueModeItem, row) : sms::ui::kNoInteractiveTarget;
        }
        if (menu.group == GlobalSettingsSubmenu::range) {
            if (row == 0 || row == 1)
                return target(InteractiveType::globalRangeEntry, row);
            if (row == 3 && menu.rangeResetEnabled(context.globalControlSettings))
                return target(InteractiveType::globalRangeReset);
        }
        if (menu.group != GlobalSettingsSubmenu::none && menu.submenu.bounds().contains(point))
            return sms::ui::kNoInteractiveTarget;
        const int parent = menu.menu.hit(point);
        if (parent == 1 || parent == 2)
            return target(InteractiveType::globalSettingsGroup, parent);
        return sms::ui::kNoInteractiveTarget;
    }

    if (context.padContextMenuOpen) {
        if (context.padColorMenuOpen) {
            const int colorItem = context.padColorMenu.hit(point);
            if (colorItem >= 0 && colorItem < context.padColorMenuItemCount)
                return target(InteractiveType::padColorItem, colorItem);
        }
        const int item = context.padContextMenu.hit(point);
        if (item >= 0 && item < static_cast<int>(context.padContextMenuEnabled.size()) &&
            context.padContextMenuEnabled[static_cast<std::size_t>(item)])
            return target(InteractiveType::padContextItem, item);
        return sms::ui::kNoInteractiveTarget;
    }

    if (uiLayout::menuButton.contains(point))
        return target(InteractiveType::menuButton);

    if (context.menuOpen) {
        if (context.menuSubmenu == uiLayout::MenuSubmenu::skin) {
            const int row = context.skinMenu.hit(point);
            if (row >= 0 && row < context.skinMenuItemCount)
                return target(InteractiveType::skinItem, row);
            if (row == context.skinMenuItemCount + 1)
                return target(InteractiveType::skinGetMore);
            // The submenu's padding must also block controls beneath it.
            if (context.skinMenu.bounds().contains(point))
                return sms::ui::kNoInteractiveTarget;
        }
        if (context.skinsAvailable && uiLayout::skinMenuButton.contains(point))
            return target(InteractiveType::menuSkins);
        if (context.menuSubmenu == uiLayout::MenuSubmenu::padLayout ||
            context.menuSubmenu == uiLayout::MenuSubmenu::bankMode) {
            const bool padLayout = context.menuSubmenu == uiLayout::MenuSubmenu::padLayout;
            const auto menu = padLayout ? uiLayout::layoutMenuGeometry()
                                        : uiLayout::bankModeMenuGeometry();
            const int row = menu.hit(point);
            if (row >= 0 && (!padLayout || !context.captureActive))
                return target(padLayout ? InteractiveType::menuLayout
                                         : InteractiveType::menuMidiBankMode, row);
            if (menu.bounds().contains(point))
                return sms::ui::kNoInteractiveTarget;
        }
        if (uiLayout::layoutMenuButton.contains(point))
            return target(InteractiveType::menuPadLayouts);
        if (uiLayout::bankModeMenuButton.contains(point))
            return target(InteractiveType::menuBankModes);
        if (!context.armed && uiLayout::mainSampleMenuButton(context.skinsAvailable).contains(point))
            return target(InteractiveType::menuMainSample);
        if (context.resetEnabled && uiLayout::resetMenuButton(context.skinsAvailable).contains(point))
            return target(InteractiveType::menuReset);
        for (int index = 0; index < 2; ++index) {
            if (uiLayout::menuLinkOption(index, context.skinsAvailable).contains(point))
                return target(InteractiveType::menuLink, index);
        }
        return sms::ui::kNoInteractiveTarget;
    }

    if (uiLayout::donateButton.contains(point))
        return target(InteractiveType::donateButton);
    if (uiLayout::topGsp.contains(point))
        return target(InteractiveType::topGsp);
    if (uiLayout::analysisToggle.contains(point))
        return target(InteractiveType::analysisToggle); // the header is shared by every view
    if (context.tuneEnabled && uiLayout::tuneButton.contains(point))
        return target(InteractiveType::tuneButton);
    if (context.tuneEnabled && uiLayout::tuneDropdown.contains(point))
        return target(InteractiveType::tuneDropdown);

    for (int level = 0; level < 2; ++level) {
        if (uiLayout::levelValueLabel(level).contains(point))
            return target(InteractiveType::levelValueLabel, level);
        if (uiLayout::levelFader(level).contains(point))
            return target(InteractiveType::levelFader, level);
    }

    const sms::ui::BankedPadLayout pads(context.padLayout);
    if (context.chopEditorMode) {
        if (context.chopActionEnabled && uiLayout::chopAction.contains(point))
            return target(InteractiveType::chopAction);
        if (context.chopPreviousEnabled && uiLayout::chopPrevious.contains(point))
            return target(InteractiveType::chopPrevious);
        if (context.chopExitEnabled && uiLayout::chopExitContains(point))
            return target(InteractiveType::chopExit);
        if (context.chopNextEnabled && uiLayout::chopNext.contains(point))
            return target(InteractiveType::chopNext);
        if (context.chopApplying)
            return sms::ui::kNoInteractiveTarget;
        if (context.chopReady && context.waveformViewport.total != 0U) {
            if (uiLayout::chopZoom.contains(point))
                return target(InteractiveType::waveformZoom);
            if (uiLayout::chopScroll.contains(point))
                return target(InteractiveType::waveformScroll);
        }
        const int boundary = chop::boundaryAt(
            point, uiLayout::chopWaveform, context.chopWaveforms,
            context.chopOffsets, context.waveformViewport);
        if (boundary >= 0 && (!context.chopSplitMode || boundary == 0))
            return target(InteractiveType::chopBoundary, boundary);
        const int previewPads = context.chopSplitMode ? 2 : static_cast<int>(chop::kPadCount);
        for (int pad = 0; context.chopReady && pad < previewPads; ++pad) {
            if (chop::adjustedFrames(context.chopWaveforms, context.chopOffsets, pad) != 0U &&
                uiLayout::chopPadButton(pad).contains(point))
                return target(InteractiveType::chopPadPreview, pad);
        }
        return sms::ui::kNoInteractiveTarget;
    }
    if (context.editorMode) {
        if (context.dropdown != 0) {
            for (int item = 0; item < uiLayout::dropdownCount(context.dropdown); ++item)
                if (uiLayout::dropdownItem(context.dropdown, item).contains(point))
                    return target(InteractiveType::dropdownItem, item);
        }
        if (uiLayout::closeEditor.contains(point))
            return target(InteractiveType::closeEditor);
        if (context.waveformViewport.total != 0U) {
            if (uiLayout::editorZoom.contains(point))
                return target(InteractiveType::waveformZoom);
            if (uiLayout::editorScroll.contains(point))
                return target(InteractiveType::waveformScroll);
        }
        if (!context.captureActive) {
            for (int bank = 0; bank < static_cast<int>(kBankCount); ++bank) {
                if (uiLayout::editorBank(bank).contains(point))
                    return target(InteractiveType::bank, bank);
            }
        }
        const int visualPad = pads.grid(uiLayout::editorPadBounds, 6.0f).hit(point);
        const int localPad = pads.localIndex(visualPad);
        if (localPad >= 0)
            return target(InteractiveType::pad, localPad);
        if (uiLayout::editorWaveform.contains(point) && context.editorSettings != nullptr) {
            return target(InteractiveType::regionHandle, static_cast<int>(
                sms::ui::waveform::nearestRegionHandle(
                    point.x, uiLayout::editorWaveform, *context.editorSettings,
                    context.waveformViewport)));
        }
        if (uiLayout::envelopeGraph.contains(point) && context.envelope != nullptr) {
            const auto editTarget = sms::ui::waveform::hitEnvelopeHandle(point, *context.envelope);
            if (editTarget != sms::ui::waveform::EditTarget::none)
                return target(InteractiveType::envelopeNode, static_cast<int>(editTarget));
        }
        for (int slider = 0; slider < 4; ++slider) {
            if (uiLayout::editorSlider(slider).contains(point))
                return target(InteractiveType::envelopeSlider, slider);
        }
        if (uiLayout::padDirection.contains(point))
            return target(InteractiveType::padDirection);
        if (uiLayout::padGlobalMixer.contains(point))
            return target(InteractiveType::padGlobalMixer);
        if (uiLayout::padLoop.contains(point))
            return target(InteractiveType::padLoop);
        if (!context.armed && uiLayout::padVintage.contains(point))
            return target(InteractiveType::padVintage);
        if (uiLayout::padGsp.contains(point))
            return target(InteractiveType::padGsp);
        if (uiLayout::padChoke.contains(point))
            return target(InteractiveType::padChoke);
        if (uiLayout::padOutput.contains(point))
            return target(InteractiveType::padOutput);
        for (int slider = 0; slider < 8; ++slider) {
            if (slider != 5 && uiLayout::mixerValueLabel(slider).contains(point))
                return target(InteractiveType::mixerValueLabel, slider);
            if (uiLayout::mixerKnob(slider).contains(point))
                return target(InteractiveType::mixerKnob, slider);
        }
        if (uiLayout::playOnSelect.contains(point))
            return target(InteractiveType::playOnSelect);
        if (uiLayout::editorPlayStop.contains(point))
            return target(InteractiveType::playStop);
        return sms::ui::kNoInteractiveTarget;
    }

    if (context.mainSampleMode) {
        if (context.mainSampleConfirm) {
            if (uiLayout::mainSampleConfirm.contains(point))
                return target(InteractiveType::mainSampleConfirm, 0);
            if (uiLayout::mainSampleCancel.contains(point))
                return target(InteractiveType::mainSampleConfirm, 1);
            return sms::ui::kNoInteractiveTarget;
        }
        if (context.mainSampleSliceMenu >= 0 &&
            mainSampleSliceDeleteRect(context.mainSampleSlices, context.mainSampleViewport,
                static_cast<std::size_t>(context.mainSampleSliceMenu)).contains(point))
            return target(InteractiveType::mainSampleSliceDelete, context.mainSampleSliceMenu);
        if (context.mainSampleModeMenu) {
            for (int item = 0; item < uiLayout::kAutoChopModeCount; ++item)
                if (uiLayout::autoChopModeItem(item).contains(point))
                    return target(InteractiveType::mainSampleModeItem, item);
        }
        if (uiLayout::historyUndo.contains(point))
            return target(InteractiveType::historyUndo);
        if (uiLayout::historyRedo.contains(point))
            return target(InteractiveType::historyRedo);
        if (uiLayout::mainSampleClose.contains(point))
            return target(InteractiveType::mainSampleClose);
        if (uiLayout::mainSampleLoad.contains(point))
            return target(InteractiveType::mainSampleLoad);
        if (context.mainSampleHasSource && uiLayout::mainSampleClear.contains(point))
            return target(InteractiveType::mainSampleClear);
        if (context.mainSampleHasSource) {
            for (int index = 0; index < 7; ++index) {
                if (uiLayout::mainSampleTransport[static_cast<std::size_t>(index)].contains(point))
                    return target(InteractiveType::mainSampleTransport, index);
            }
            for (int index = 0; index < uiLayout::kMainSampleActionCount; ++index) {
                if (uiLayout::mainSampleAction(index).contains(point))
                    return target(InteractiveType::mainSampleAction, index);
            }
            for (int index = 0; index < 3; ++index) {
                if (uiLayout::mainSampleEdit[static_cast<std::size_t>(index)].contains(point))
                    return target(InteractiveType::mainSampleEdit, index);
            }
            const sms::ui::Rect autoChopRects[] = {
                uiLayout::autoChopMode, uiLayout::autoChopCountMinus, uiLayout::autoChopCountPlus,
                uiLayout::autoChopPadMinus, uiLayout::autoChopPadPlus, uiLayout::autoChopApply, uiLayout::autoChopCountField};
            for (int index = 0; index < 7; ++index) {
                if (autoChopRects[index].contains(point))
                    return target(InteractiveType::mainSampleAutoChop, index);
            }
            for (int preset = 0; preset < uiLayout::kAutoChopPresetCount; ++preset) {
                if (uiLayout::autoChopPreset(preset).contains(point))
                    return target(InteractiveType::mainSampleAutoChop, 7 + preset);
            }
        }
        for (int bank = 0; bank < static_cast<int>(kBankCount); ++bank) {
            if (uiLayout::mainSampleBank(bank).contains(point))
                return target(InteractiveType::bank, bank);
        }
        const int visualPad = pads.grid(uiLayout::mainSamplePads, 8.0f).hit(point);
        const int localPad = pads.localIndex(visualPad);
        if (localPad >= 0)
            return target(InteractiveType::mainSamplePad, localPad);
        if (context.mainSampleHasSource && context.mainSampleViewport.total != 0U) {
            if (uiLayout::mainSampleOverview.contains(point))
                return target(InteractiveType::mainSampleOverview);
            if (uiLayout::mainSampleWaveform.contains(point)) {
                for (int handle = 1; handle >= 0; --handle) {
                    if (mainSampleRangeHandleRect(context.mainSampleViewport,
                            handle == 0 ? context.mainSampleRangeStart : context.mainSampleRangeEnd,
                            handle == 1).contains(point))
                        return target(InteractiveType::mainSampleRangeHandle, handle);
                }
                for (std::size_t index = std::min<std::size_t>(context.mainSampleSlices.size(), 64U); index-- > 0U;) {
                    if (mainSampleBadgeRect(context.mainSampleSlices, context.mainSampleViewport, index).contains(point))
                        return target(InteractiveType::mainSampleBadge, static_cast<int>(index));
                }
                const int marker = mainSampleMarkerAt(point.x, context);
                return marker >= 0 ? target(InteractiveType::mainSampleMarker, marker)
                                   : target(InteractiveType::mainSampleWaveform);
            }
        }
        return sms::ui::kNoInteractiveTarget;
    }

    if (!context.armed && uiLayout::openEditor.contains(point))
        return target(InteractiveType::openEditor);
    if (!context.armed && uiLayout::openMainSample.contains(point))
        return target(InteractiveType::mainSampleOpen);
    if (!context.captureActive) {
        for (int bank = 0; bank < static_cast<int>(kBankCount); ++bank) {
            if (uiLayout::mainBank(bank).contains(point))
                return target(InteractiveType::bank, bank);
        }
    }
    if (!context.captureActive && !context.armed) {
        if (uiLayout::mainUndo.contains(point))
            return target(InteractiveType::historyUndo);
        if (uiLayout::mainRedo.contains(point))
            return target(InteractiveType::historyRedo);
    }
    if (!context.captureActive && !context.armed && context.overviewPadDisplayed &&
        uiLayout::overviewWaveform.contains(point))
        return target(InteractiveType::overviewWaveform);
    if (!context.captureActive && !context.armed && context.perBankMidi &&
        uiLayout::midiBankHint.contains(point))
        return target(InteractiveType::midiBankHint);
    if (!context.captureActive) {
        const int visualPad = pads.grid(uiLayout::mainPadBounds, 10.0f).hit(point);
        const int localPad = pads.localIndex(visualPad);
        if (localPad >= 0)
            return target(InteractiveType::pad, localPad);
    }

    if (uiLayout::modeToggle.contains(point))
        return target(InteractiveType::modeToggle);
    if (context.armed) {
        if (uiLayout::sequentialMode.contains(point))
            return target(InteractiveType::sequentialMode);
        if (uiLayout::fixedMode.contains(point))
            return target(InteractiveType::fixedMode);
        if (context.fixedCapture && uiLayout::fixedLength.contains(point))
            return target(InteractiveType::fixedLength);
        if (uiLayout::preRoll(context.fixedCapture).contains(point))
            return target(InteractiveType::preRoll);
    } else {
        if (uiLayout::oneShotMode.contains(point))
            return target(InteractiveType::oneShotMode);
        if (uiLayout::holdMode.contains(point))
            return target(InteractiveType::holdMode);
        if (uiLayout::voiceLimit.contains(point))
            return target(InteractiveType::voiceLimit);
        if (uiLayout::mainPlayStop.contains(point))
            return target(InteractiveType::playStop);
    }
    if (uiLayout::monitor.contains(point))
        return target(InteractiveType::monitor);
    if (!context.armed && uiLayout::globalDirection.contains(point))
        return target(InteractiveType::globalDirection);
    if (!context.armed && uiLayout::globalVintage.contains(point))
        return target(InteractiveType::globalVintage);
    if (!context.armed && uiLayout::globalMixerGsp.contains(point))
        return target(InteractiveType::globalGsp);
    for (int knob = 1; !context.armed && knob < 8; ++knob) {
        if (knob != 5 && uiLayout::globalMixerValueLabel(knob).contains(point))
            return target(InteractiveType::globalMixerValueLabel, knob);
        if (uiLayout::globalMixerKnob(knob).contains(point))
            return target(InteractiveType::globalMixerKnob, knob);
    }
    if (context.armed) {
        if (uiLayout::finalizeAction.contains(point))
            return target(InteractiveType::finalizeAction);
        if (uiLayout::undoAction.contains(point))
            return target(InteractiveType::undoAction);
        if (uiLayout::clearAction.contains(point))
            return target(InteractiveType::clearAction);
    }
    return sms::ui::kNoInteractiveTarget;
}

} // namespace midichopper::ui
