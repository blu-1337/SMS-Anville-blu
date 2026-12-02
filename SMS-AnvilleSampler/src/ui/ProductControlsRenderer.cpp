#include "ProductControlsRenderer.hpp"
#include "ViewRenderers.hpp"
#include "DPF/AnalogMaterials.hpp"
#include "DPF/Controls.hpp"
#include "DPF/LevelMeter.hpp"
#include "Parameters.hpp"
#include "DSP/Preamp.hpp"

#include <cstring>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace midichopper::ui::rendering {

namespace uiLayout = layout;

namespace {

void drawLevelFader(const ViewRenderContext& ctx, const int index, const sms::ui::Rect bounds,
                    const std::array<float, 2>& levels, const float gainDb, const char* const label)
{
    const auto& colors = sms::ui::dpf::theme();
    sms::ui::dpf::drawStereoLedMeter(ctx.canvas, bounds, levels[0], levels[1], label, 18.0f);
    const auto track = uiLayout::levelFaderTrack(bounds);
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(track.x, bounds.y + 2.0f, track.width, bounds.height - 4.0f, 3.0f);
    ctx.canvas.fillColor(colors.recessEdge);
    ctx.canvas.fill();
    const auto range = index == 1
                           ? ctx.state.globalValueSettings[0]
                           : plugin::defaultGlobalValueSettings(plugin::kParameterOutputGainDb);
    for (int tick = 0; tick <= 12; ++tick) {
        const float y = track.y + track.height * static_cast<float>(tick) / 12.0f;
        const float cx = bounds.x + bounds.width * 0.5f;
        ctx.canvas.beginPath();
        ctx.canvas.moveTo(cx - 9.0f, y);
        ctx.canvas.lineTo(cx - 5.0f, y);
        ctx.canvas.moveTo(cx + 5.0f, y);
        ctx.canvas.lineTo(cx + 9.0f, y);
        ctx.canvas.strokeColor(colors.contentSecondary.withAlpha(tick == 4 ? 0.95f : 0.45f));
        ctx.canvas.strokeWidth(tick == 4 ? 1.5f : 1.0f);
        ctx.canvas.stroke();
    }
    const float normalized =
        std::clamp((gainDb - range.minimum) / (range.maximum - range.minimum), 0.0f, 1.0f);
    const float capY = track.y + (1.0f - normalized) * track.height;
    sms::ui::dpf::drawFaderCap(
        ctx.canvas, {bounds.x + bounds.width * 0.5f - 9.0f, capY - 17.0f, 18.0f, 34.0f}, true,
        colors.controlAccent, hovered(ctx, InteractiveType::levelFader, index));
    const auto valueBounds = uiLayout::levelValueLabel(index);
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(9.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
    char value[24];
    std::snprintf(value, sizeof(value), sms::ui::dpf::themeFormat("%+.1f dB"), gainDb);
    const bool entering =
        isTarget(ctx.state.mixerValueEntryTarget, InteractiveType::levelValueLabel, index);
    if (entering || hovered(ctx, InteractiveType::levelValueLabel, index)) {
        ctx.canvas.beginPath();
        ctx.canvas.roundedRect(valueBounds.x + uiLayout::contentOffsetX, valueBounds.y,
                               valueBounds.width, valueBounds.height, 2.0f);
        ctx.canvas.fillColor(colors.controlAccent.withAlpha(0.18f));
        ctx.canvas.fill();
    }
    ctx.canvas.fillColor(entering ? colors.selection : colors.contentPrimary);
    text(ctx, bounds.x + bounds.width * 0.5f, valueBounds.y + valueBounds.height * 0.5f,
         entering ? ctx.state.mixerValueEntryText : value, nullptr);
}

void drawToggleFrame(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                     const InteractiveType type)
{
    const auto& colors = sms::ui::dpf::theme();
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(bounds.x, bounds.y, bounds.width, bounds.height, 5.0f);
    ctx.canvas.fillPaint(ctx.canvas.linearGradient(
        bounds.x, bounds.y, bounds.x, bounds.y + bounds.height, colors.shadow, colors.recess));
    ctx.canvas.fill();
    ctx.canvas.strokeColor(hovered(ctx, type) ? colors.controlAccent : colors.recessEdge);
    ctx.canvas.strokeWidth(1.5f);
    ctx.canvas.stroke();
}

} // namespace

void drawViewportControls(const ViewRenderContext& ctx, const sms::ui::Rect zoom,
                          const sms::ui::Rect scroll)
{
    const auto& colors = sms::ui::dpf::theme();
    const auto& viewport = ctx.state.waveformViewport;
    const float alpha = viewport.total != 0U ? 1.0f : colors.disabledAlpha;
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(zoom.x, zoom.y, zoom.width, zoom.height, 4.0f);
    ctx.canvas.roundedRect(scroll.x, scroll.y, scroll.width, scroll.height, 4.0f);
    ctx.canvas.fillColor(colors.recess.withAlpha(alpha));
    ctx.canvas.fill();
    ctx.canvas.strokeColor(colors.outline.withAlpha(alpha));
    ctx.canvas.strokeWidth(1.0f);
    ctx.canvas.stroke();

    const float centerY = zoom.y + (1.0f - viewport.zoomPosition()) * (zoom.height - 12.0f) + 6.0f;
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(zoom.x + 6.0f, zoom.y + 3.0f, 4.0f, zoom.height - 6.0f, 2.0f);
    ctx.canvas.fillColor(colors.recessEdge.withAlpha(alpha));
    ctx.canvas.fill();
    for (int tick = 0; tick <= 10; ++tick) {
        const float tickY =
            zoom.y + 6.0f + (zoom.height - 12.0f) * static_cast<float>(tick) / 10.0f;
        ctx.canvas.beginPath();
        ctx.canvas.moveTo(zoom.x + 1.0f, tickY);
        ctx.canvas.lineTo(zoom.x + 4.0f, tickY);
        ctx.canvas.moveTo(zoom.x + 12.0f, tickY);
        ctx.canvas.lineTo(zoom.x + 15.0f, tickY);
        ctx.canvas.strokeColor(colors.contentSecondary.withAlpha(0.5f * alpha));
        ctx.canvas.strokeWidth(1.0f);
        ctx.canvas.stroke();
    }
    sms::ui::dpf::drawFaderCap(
        ctx.canvas, {zoom.x + 1.0f, centerY - 6.0f, zoom.width - 2.0f, 12.0f}, true,
        colors.selection, hovered(ctx, InteractiveType::waveformZoom), viewport.total != 0U);

    const auto window = viewport.scrollThumb(scroll);
    sms::ui::dpf::drawFaderCap(
        ctx.canvas, {window.x, window.y + 1.0f, window.width, window.height - 2.0f}, false,
        colors.selection, hovered(ctx, InteractiveType::waveformScroll), viewport.total != 0U);
}

void drawMixerKnob(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                   const InteractiveType type, const int index, const char* const label,
                   const float value, const float minimum, const float maximum,
                   const char* const display)
{
    const auto& colors = sms::ui::dpf::theme();
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(9.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_TOP);
    ctx.canvas.fillColor(colors.contentSecondary);
    text(ctx, bounds.x + bounds.width * 0.5f, bounds.y, label, nullptr);
    const auto valueType = type == InteractiveType::mixerKnob
                               ? InteractiveType::mixerValueLabel
                               : InteractiveType::globalMixerValueLabel;
    const bool editing = isTarget(ctx.state.mixerValueEntryTarget, valueType, index);
    const auto valueBounds = type == InteractiveType::mixerKnob
                                 ? uiLayout::mixerValueLabel(index)
                                 : uiLayout::globalMixerValueLabel(index);
    if (editing) {
        ctx.canvas.beginPath();
        ctx.canvas.roundedRect(valueBounds.x + 2.0f, valueBounds.y, valueBounds.width - 4.0f,
                               valueBounds.height, 3.0f);
        ctx.canvas.fillColor(colors.recess);
        ctx.canvas.fill();
        ctx.canvas.strokeColor(colors.selection);
        ctx.canvas.strokeWidth(1.0f);
        ctx.canvas.stroke();
    }
    char entry[32];
    std::snprintf(entry, sizeof(entry), sms::ui::dpf::themeFormat("%s%s"),
                  editing ? ctx.state.mixerValueEntryText : display, editing ? "_" : "");
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_TOP);
    ctx.canvas.fillColor(colors.contentPrimary);
    text(ctx, bounds.x + bounds.width * 0.5f, bounds.y + 56.0f, entry, nullptr);
    float normalized = bipolarKnobPosition(value, minimum, maximum);
    // LOWPASS sweeps right to left: 100% (lowest cutoff) sits at the left end, so both
    // filter knobs read as a cutoff that rises from left to right. Stored values are unchanged.
    if (std::strcmp(label, "LOWPASS") == 0)
        normalized = 1.0f - normalized;
    sms::ui::dpf::drawKnob(ctx.canvas, bounds.x + bounds.width * 0.5f, bounds.y + 31.0f, 16.0f,
                           normalized, colors.controlAccent, hovered(ctx, type, index));
}

void drawDirtySwitch(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                     const InteractiveType type, const bool enabled)
{
    const auto& colors = sms::ui::dpf::theme();
    const float centerX = bounds.x + bounds.width * 0.5f;
    const float slotY = bounds.y + 20.0f;
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(9.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_TOP);
    ctx.canvas.fillColor(colors.contentSecondary);
    text(ctx, centerX, bounds.y, "DIRTY", nullptr);
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(centerX - 23.0f, slotY, 46.0f, 23.0f, 11.0f);
    ctx.canvas.fillPaint(ctx.canvas.linearGradient(centerX, slotY, centerX, slotY + 23.0f,
                                                   colors.shadow, colors.recess));
    ctx.canvas.fill();
    ctx.canvas.strokeColor(colors.recessEdge);
    ctx.canvas.strokeWidth(1.5f);
    ctx.canvas.stroke();
    const float leverX = centerX + (enabled ? 11.0f : -11.0f);
    ctx.canvas.beginPath();
    ctx.canvas.circle(leverX, slotY + 11.5f, 9.5f);
    ctx.canvas.fillPaint(
        ctx.canvas.radialGradient(leverX - 3.0f, slotY + 7.0f, 1.0f, 14.0f,
                                  enabled ? colors.controlAccent.plus(28) : colors.edgeHighlight,
                                  enabled ? colors.controlAccent.minus(45) : colors.controlBottom));
    ctx.canvas.fill();
    ctx.canvas.strokeColor(hovered(ctx, type, 6) ? colors.controlAccent : colors.outline);
    ctx.canvas.strokeWidth(1.3f);
    ctx.canvas.stroke();
    ctx.canvas.fillColor(enabled ? colors.controlAccent : colors.contentSecondary);
    text(ctx, centerX, bounds.y + 56.0f, enabled ? "ON" : "OFF", nullptr);
}

void drawDirectionToggle(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                         const InteractiveType type, const bool reverse)
{
    const auto& colors = sms::ui::dpf::theme();
    drawToggleFrame(ctx, bounds, type);
    const float centerY = bounds.y + bounds.height * 0.5f;
    const float direction = reverse ? -1.0f : 1.0f;
    const float arrowWidth = bounds.width * 0.11f;
    const float arrowHeight = bounds.height * 0.18f;
    ctx.canvas.fillColor(reverse ? colors.controlAccent : colors.contentSecondary.withAlpha(0.5f));
    for (int arrow = 0; arrow < 2; ++arrow) {
        const float centerX = bounds.x + bounds.width * (arrow == 0 ? 0.37f : 0.63f);
        ctx.canvas.beginPath();
        ctx.canvas.moveTo(centerX + direction * arrowWidth, centerY);
        ctx.canvas.lineTo(centerX - direction * arrowWidth, centerY - arrowHeight);
        ctx.canvas.lineTo(centerX - direction * arrowWidth, centerY + arrowHeight);
        ctx.canvas.closePath();
        ctx.canvas.fill();
    }
}

void drawGlobalMixerToggle(const ViewRenderContext& ctx)
{
    const auto& colors = sms::ui::dpf::theme();
    const auto bounds = uiLayout::padGlobalMixer;
    const bool enabled = ctx.state.mixerSettings.globalMixer >= 0.5f;
    drawToggleFrame(ctx, bounds, InteractiveType::padGlobalMixer);
    const float centerX = bounds.x + bounds.width * 0.5f;
    const float centerY = bounds.y + bounds.height * 0.5f;
    ctx.canvas.strokeColor(enabled ? colors.controlAccent
                                   : colors.contentSecondary.withAlpha(0.5f));
    ctx.canvas.strokeWidth(2.4f);
    ctx.canvas.beginPath();
    ctx.canvas.arc(centerX, centerY, 9.0f, -0.7853982f, 3.9269908f, DGL_NAMESPACE::NanoVG::CW);
    ctx.canvas.stroke();
    ctx.canvas.beginPath();
    ctx.canvas.moveTo(centerX, centerY - 11.0f);
    ctx.canvas.lineTo(centerX, centerY);
    ctx.canvas.stroke();
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(9.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_TOP);
    ctx.canvas.fillColor(colors.contentSecondary);
    text(ctx, centerX, uiLayout::mixerKnob(4).y - 1.0f, "GLOBAL MIXER", nullptr);
}

void drawChokeSelector(const ViewRenderContext& ctx)
{
    const auto& colors = sms::ui::dpf::theme();
    const auto bounds = uiLayout::padChoke;
    const int group = static_cast<int>(ctx.state.mixerSettings.chokeGroup + 0.5f);
    drawToggleFrame(ctx, bounds, InteractiveType::padChoke);
    char label[16];
    if (group > 0)
        std::snprintf(label, sizeof(label), "CHOKE: %d", group);
    else
        std::snprintf(label, sizeof(label), "CHOKE: OFF");
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(11.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
    ctx.canvas.fillColor(group > 0 ? colors.controlAccent : colors.contentSecondary.withAlpha(0.5f));
    text(ctx, bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f, label, nullptr);
}

void drawLoopToggle(const ViewRenderContext& ctx)
{
    // Always shown; the setting is stored per pad and only plays in HOLD mode, so it is
    // dimmed while the playback mode is not HOLD.
    const bool applies = ctx.state.playbackMode >= 0.5f;
    const auto& colors = sms::ui::dpf::theme();
    const auto bounds = uiLayout::padLoop;
    const bool on = ctx.state.mixerSettings.holdLoop >= 0.5f;
    drawToggleFrame(ctx, bounds, InteractiveType::padLoop);
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(12.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
    const auto base = on ? colors.controlAccent : colors.contentSecondary.withAlpha(0.5f);
    ctx.canvas.fillColor(applies ? base : base.withAlpha(0.3f));
    text(ctx, bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f,
         on ? "LOOP" : "ONCE", nullptr);
}

void drawPadGspToggle(const ViewRenderContext& ctx)
{
    // Lit when GSP is effective for this pad: its own flag, or the global flag.
    const bool on = ctx.state.globalGsp || ctx.state.mixerSettings.gsp >= 0.5f;
    sms::ui::dpf::drawSegment(ctx.canvas, uiLayout::padGsp, "GSP", on,
                              sms::ui::dpf::theme().controlAccent,
                              hovered(ctx, InteractiveType::padGsp));
}

void drawGlobalGspToggle(const ViewRenderContext& ctx)
{
    sms::ui::dpf::drawSegment(ctx.canvas, uiLayout::globalMixerGsp, "GSP", ctx.state.globalGsp,
                              sms::ui::dpf::theme().controlAccent,
                              hovered(ctx, InteractiveType::globalGsp));
}

void drawOutputSelector(const ViewRenderContext& ctx)
{
    const auto& colors = sms::ui::dpf::theme();
    const auto bounds = uiLayout::padOutput;
    const int bus = static_cast<int>(ctx.state.mixerSettings.outputBus + 0.5f);
    drawToggleFrame(ctx, bounds, InteractiveType::padOutput);
    char label[16];
    if (bus > 0)
        std::snprintf(label, sizeof(label), "OUT: %d", bus);
    else
        std::snprintf(label, sizeof(label), "OUT: MAIN");
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(11.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
    ctx.canvas.fillColor(bus > 0 ? colors.controlAccent : colors.contentSecondary.withAlpha(0.5f));
    text(ctx, bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f, label, nullptr);
}

void drawEditorDropdown(const ViewRenderContext& ctx)
{
    const int kind = ctx.state.editorDropdown;
    if (kind != 1 && kind != 2)
        return;
    const auto& colors = sms::ui::dpf::theme();
    const auto box = uiLayout::dropdownBox(kind);
    const int current = static_cast<int>((kind == 1 ? ctx.state.mixerSettings.chokeGroup
                                                    : ctx.state.mixerSettings.outputBus) + 0.5f);
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(box.x, box.y, box.width, box.height, 5.0f);
    ctx.canvas.fillColor(colors.recess);
    ctx.canvas.fill();
    ctx.canvas.strokeColor(colors.controlAccent);
    ctx.canvas.strokeWidth(1.5f);
    ctx.canvas.stroke();
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(11.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
    for (int item = 0; item < uiLayout::dropdownCount(kind); ++item) {
        const auto cell = uiLayout::dropdownItem(kind, item);
        const bool selected = item == current;
        const bool hot = ctx.state.hoveredTarget.is(static_cast<int>(InteractiveType::dropdownItem)) &&
                         ctx.state.hoveredTarget.index == item;
        if (selected || hot) {
            ctx.canvas.beginPath();
            ctx.canvas.roundedRect(cell.x + 1.0f, cell.y + 1.0f, cell.width - 2.0f, cell.height - 2.0f, 4.0f);
            ctx.canvas.fillColor(colors.controlAccent.withAlpha(selected ? 0.35f : 0.18f));
            ctx.canvas.fill();
        }
        char label[8];
        if (item == 0)
            std::snprintf(label, sizeof(label), kind == 1 ? "OFF" : "MAIN");
        else
            std::snprintf(label, sizeof(label), "%d", item);
        ctx.canvas.fillColor(selected ? colors.controlAccent : colors.contentPrimary);
        text(ctx, cell.x + cell.width * 0.5f, cell.y + cell.height * 0.5f, label, nullptr);
    }
}

void drawSlopeButton(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                     const InteractiveType type, const float slope)
{
    const int index = std::clamp(static_cast<int>(std::lround(slope)), 0, 2);
    const char* label = index == 0 ? "SLOPE 6 dB" : index == 1 ? "SLOPE 12 dB" : "SLOPE 24 dB";
    sms::ui::dpf::drawSegment(ctx.canvas, bounds, label, false, sms::ui::dpf::theme().controlAccent,
                              hovered(ctx, type, 5));
}

void drawGlobalMixer(const ViewRenderContext& ctx)
{
    if (ctx.state.armed)
        return;
    const auto& colors = sms::ui::dpf::theme();
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(11.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_LEFT | DGL_NAMESPACE::NanoVG::ALIGN_TOP);
    ctx.canvas.fillColor(colors.contentSecondary);
    text(ctx, 994.0f, uiLayout::globalMixerLabelY, "GLOBAL MIXER", nullptr);
    drawDirectionToggle(ctx, uiLayout::globalDirection, InteractiveType::globalDirection,
                        ctx.state.globalReverse);
    char pan[24];
    char tune[24];
    char low[16];
    char high[16];
    if (std::abs(ctx.state.globalPan) < 0.005f)
        std::snprintf(pan, sizeof(pan), sms::ui::dpf::themeFormat("%s"),
                      sms::ui::dpf::themeText("CENTER"));
    else
        std::snprintf(pan, sizeof(pan), sms::ui::dpf::themeFormat("%c%d"),
                      ctx.state.globalPan < 0.0f ? 'L' : 'R',
                      static_cast<int>(std::lround(std::abs(ctx.state.globalPan) * 100.0f)));
    std::snprintf(tune, sizeof(tune), sms::ui::dpf::themeFormat("%+.2f st"),
                  ctx.state.globalTuneSemitones);
    std::snprintf(low, sizeof(low), sms::ui::dpf::themeFormat("%.0f%%"),
                  ctx.state.globalLowpass * 100.0f);
    std::snprintf(high, sizeof(high), sms::ui::dpf::themeFormat("%.0f%%"),
                  ctx.state.globalHighpass * 100.0f);
    drawMixerKnob(ctx, uiLayout::globalMixerKnob(1), InteractiveType::globalMixerKnob, 1, "PAN",
                  ctx.state.globalPan, ctx.state.globalValueSettings[1].minimum,
                  ctx.state.globalValueSettings[1].maximum, pan);
    drawDirtySwitch(ctx, uiLayout::globalMixerKnob(6), InteractiveType::globalMixerKnob,
                    ctx.state.globalDirty >= 0.5f);
    drawMixerKnob(ctx, uiLayout::globalMixerKnob(2), InteractiveType::globalMixerKnob, 2, "TUNE",
                  ctx.state.globalTuneSemitones, ctx.state.globalValueSettings[2].minimum,
                  ctx.state.globalValueSettings[2].maximum, tune);
    drawMixerKnob(ctx, uiLayout::globalMixerKnob(3), InteractiveType::globalMixerKnob, 3, "LOWPASS",
                  ctx.state.globalLowpass, ctx.state.globalValueSettings[3].minimum,
                  ctx.state.globalValueSettings[3].maximum, low);
    drawMixerKnob(ctx, uiLayout::globalMixerKnob(4), InteractiveType::globalMixerKnob, 4,
                  "HIGHPASS", ctx.state.globalHighpass, ctx.state.globalValueSettings[4].minimum,
                  ctx.state.globalValueSettings[4].maximum, high);
    drawSlopeButton(ctx, uiLayout::globalMixerKnob(5), InteractiveType::globalMixerKnob,
                    ctx.state.globalFilterSlope);
    drawGlobalGspToggle(ctx);
    drawVintageButton(ctx, false);
    char entropy[16];
    std::snprintf(entropy, sizeof(entropy), sms::ui::dpf::themeFormat("%.0f%%"),
                  ctx.state.globalEntropy * 100.0f);
    drawMixerKnob(ctx, uiLayout::globalMixerKnob(7), InteractiveType::globalMixerKnob, 7, "ENTROPY",
                  ctx.state.globalEntropy, 0.0f, 1.0f, entropy);
}

void drawControlPanelBacking(const ViewRenderContext& ctx)
{
    const sms::ui::dpf::ScopedCanvasState panelState(ctx.canvas);
    ctx.canvas.globalAlpha(sms::ui::dpf::theme().controlPanelAlpha);
    sms::ui::dpf::drawPanel(ctx.canvas, uiLayout::sidePanel);
}

void drawLevelFaders(const ViewRenderContext& ctx)
{
    drawLevelFader(ctx, 0, uiLayout::inputMeter, ctx.state.inputLevels, ctx.state.monitorGainDb,
                   "IN");
    drawLevelFader(ctx, 1, uiLayout::outputMeter, ctx.state.outputLevels, ctx.state.outputGainDb,
                   "OUT");
    const auto pre = uiLayout::preampButton();
    const int type = std::clamp(static_cast<int>(std::lround(ctx.state.preampType)), 0,
                                sms::dsp::kPreampTypeCount - 1);
    sms::ui::dpf::drawSegment(
        ctx.canvas, {pre.x + uiLayout::contentOffsetX, pre.y, pre.width, pre.height},
        type == 0 ? "PRE" : sms::dsp::kPreampLabels[static_cast<std::size_t>(type)], type != 0,
        sms::ui::dpf::theme().controlAccent, hovered(ctx, InteractiveType::preampButton));
}

void drawPreampMenu(const ViewRenderContext& ctx)
{
    if (!ctx.state.preampMenu)
        return;
    const auto& colors = sms::ui::dpf::theme();
    const auto box = uiLayout::preampMenuBox();
    const int current = std::clamp(static_cast<int>(std::lround(ctx.state.preampType)), 0,
                                   sms::dsp::kPreampTypeCount - 1);
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(box.x, box.y, box.width, box.height, 5.0f);
    ctx.canvas.fillColor(colors.recess);
    ctx.canvas.fill();
    ctx.canvas.strokeColor(colors.controlAccent);
    ctx.canvas.strokeWidth(1.5f);
    ctx.canvas.stroke();
    ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
    ctx.canvas.fontSize(11.0f);
    ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
    for (int slot = 0; slot < uiLayout::preampItemCount; ++slot) {
        const int item = uiLayout::preampSlotValue[static_cast<std::size_t>(slot)];
        const auto cell = uiLayout::preampItem(slot);
        const bool selected = item == current;
        const bool hot = ctx.state.hoveredTarget.is(static_cast<int>(InteractiveType::preampItem)) &&
                         ctx.state.hoveredTarget.index == item;
        if (selected || hot) {
            ctx.canvas.beginPath();
            ctx.canvas.roundedRect(cell.x + 1.0f, cell.y + 1.0f, cell.width - 2.0f, cell.height - 2.0f, 4.0f);
            ctx.canvas.fillColor(colors.controlAccent.withAlpha(selected ? 0.35f : 0.18f));
            ctx.canvas.fill();
        }
        ctx.canvas.fillColor(selected ? colors.controlAccent : colors.contentPrimary);
        text(ctx, cell.x + cell.width * 0.5f, cell.y + cell.height * 0.5f,
             sms::dsp::kPreampLabels[static_cast<std::size_t>(item)], nullptr);
    }
}

} // namespace midichopper::ui::rendering
