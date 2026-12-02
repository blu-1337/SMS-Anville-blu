#include "ProductControlsRenderer.hpp"
#include "DPF/Controls.hpp"
#include "ViewRenderContext.hpp"
#include "ViewRenderers.hpp"
#include "VintagePanel.hpp"

namespace midichopper::ui::rendering {

namespace uiLayout = layout;

namespace {

void segment(const ViewRenderContext& ctx, const sms::ui::Rect bounds, const char* const label,
             const bool on, const InteractiveType type, const int index)
{
    sms::ui::dpf::drawSegment(ctx.canvas, bounds, label, on,
                              sms::ui::dpf::theme().controlAccent, hovered(ctx, type, index));
}

} // namespace

void drawVintageButton(const ViewRenderContext& ctx, const bool pad)
{
    const auto& settings = pad ? ctx.state.mixerSettings.vintage : ctx.state.globalVintage;
    char label[48];
    vintageButtonText(label, sizeof(label), settings, pad);
    segment(ctx, pad ? uiLayout::padVintage : uiLayout::globalVintage, label,
            settings.enabled != 0U,
            pad ? InteractiveType::padVintage : InteractiveType::globalVintage, 0);
}

void drawVintagePanel(const ViewRenderContext& ctx)
{
    const int popup = ctx.state.vintagePopup;
    if (popup < 0)
        return;
    const bool global = popup == kVintageGlobalTarget;
    const auto& settings = global ? ctx.state.globalVintage : ctx.state.mixerSettings.vintage;
    const auto& colors = sms::ui::dpf::theme();
    const auto box = uiLayout::vintagePanel;
    ctx.canvas.beginPath();
    ctx.canvas.roundedRect(box.x, box.y, box.width, box.height, 7.0f);
    ctx.canvas.fillColor(colors.recess);
    ctx.canvas.fill();
    ctx.canvas.strokeColor(colors.controlAccent);
    ctx.canvas.strokeWidth(1.5f);
    ctx.canvas.stroke();

    char title[32];
    if (global)
        std::snprintf(title, sizeof(title), "VINTAGE FX: GLOBAL");
    else
        std::snprintf(title, sizeof(title), "VINTAGE FX: PAD %d", popup % 16 + 1);
    const auto caption = [&](const float x, const float y, const char* const label) {
        ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
        ctx.canvas.fontSize(12.0f);
        ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_LEFT |
                             DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
        ctx.canvas.fillColor(colors.contentSecondary);
        text(ctx, x, y, label, nullptr);
    };
    caption(box.x + 16.0f, uiLayout::vintageClose.y + 12.0f, title);
    segment(ctx, uiLayout::vintageClose, "X", false, InteractiveType::vintageClose, 0);

    // Tabs (lit = shown). Each module tab carries an on/off checkbox at its right end; OFF lights
    // while nothing is on.
    const int selected = std::clamp(ctx.state.vintageModule, 0, sms::dsp::kVintageModuleCount - 1);
    for (int i = 0; i < uiLayout::vintageModelCount; ++i) {
        const int module = vintageModuleOfModel(i);
        const bool shown = module < 0 ? settings.enabled == 0U : module == selected;
        const char* const name = module < 0 && settings.enabled == 0U && settings.remembered != 0U
                                     ? "OFF (restore)" : vintageTabName(i);
        const auto tab = uiLayout::vintageModel(i);
        segment(ctx, tab, "", shown, InteractiveType::vintageModel, i);
        const bool tabHover = hovered(ctx, InteractiveType::vintageModel, i);
        ctx.canvas.fontFace(NANOVG_DEJAVU_SANS_TTF);
        ctx.canvas.fontSize(11.0f);
        ctx.canvas.textAlign(DGL_NAMESPACE::NanoVG::ALIGN_CENTER | DGL_NAMESPACE::NanoVG::ALIGN_MIDDLE);
        ctx.canvas.fillColor(tabHover ? colors.controlAccent
                                      : shown ? colors.controlActiveContent : colors.contentSecondary);
        const float labelWidth = module < 0 ? tab.width : tab.width - uiLayout::vintageToggle(i).width;
        text(ctx, tab.x + labelWidth * 0.5f, tab.y + tab.height * 0.5f, name, nullptr);
        if (module < 0)
            continue;
        const bool on = sms::dsp::vintageModuleOn(settings, module);
        const auto hit = uiLayout::vintageToggle(i);
        const float cx = hit.x + hit.width * 0.5f, cy = hit.y + hit.height * 0.5f;
        const bool boxHover = hovered(ctx, InteractiveType::vintageToggle, i);
        ctx.canvas.beginPath();
        ctx.canvas.roundedRect(cx - 7.0f, cy - 7.0f, 14.0f, 14.0f, 3.0f);
        ctx.canvas.fillColor(on ? colors.controlAccent : colors.recess);
        ctx.canvas.fill();
        ctx.canvas.strokeColor(boxHover || on ? colors.controlAccent : colors.contentSecondary);
        ctx.canvas.strokeWidth(boxHover ? 2.0f : 1.5f);
        ctx.canvas.stroke();
        if (on) {
            ctx.canvas.beginPath();
            ctx.canvas.moveTo(cx - 3.5f, cy);
            ctx.canvas.lineTo(cx - 1.0f, cy + 3.0f);
            ctx.canvas.lineTo(cx + 4.0f, cy - 3.5f);
            ctx.canvas.strokeColor(colors.controlActiveContent);
            ctx.canvas.strokeWidth(2.0f);
            ctx.canvas.stroke();
        }
    }
    const auto module = settings.module[static_cast<std::size_t>(selected)];
    const int model = static_cast<int>(module.model);
    if (!sms::dsp::vintageModuleOn(settings, selected))
        caption(box.x + 190.0f, uiLayout::vintageClose.y + 12.0f, "(this module is off)");
    // An off module's controls are dimmed: they edit its stored settings but are not heard.
    const bool moduleOn = sms::dsp::vintageModuleOn(settings, selected);
    ctx.canvas.globalAlpha(moduleOn ? 1.0f : 0.45f);
    if (model == 1) {
        constexpr const char* voicings[]{"SWEEP", "DARK", "MID", "OPEN", "BRIGHT", "RAW"};
        for (int i = 0; i < sms::dsp::kVintageVoicingCount; ++i)
            segment(ctx, uiLayout::vintageVoicing(i), voicings[i],
                    static_cast<int>(module.voicing) == i, InteractiveType::vintageVoicing, i);
    }
    if (model == 3) {
        for (int slot = 0; slot < static_cast<int>(uiLayout::vintagePreSlotType.size()); ++slot) {
            const int type = uiLayout::vintagePreSlotType[static_cast<std::size_t>(slot)];
            segment(ctx, uiLayout::vintagePreType(slot),
                    sms::dsp::kPreampLabels[static_cast<std::size_t>(type)],
                    static_cast<int>(module.voicing) == type, InteractiveType::vintageVoicing, type);
        }
    }
    constexpr const char* names[]{"BITS", "RATE", "DRIVE", "TONE", "MIX", "RESONANCE", "OUTPUT", "INPUT"};
    for (int knob = 0; knob < kVintageKnobCount; ++knob) {
        if (!vintageKnobShown(module, knob))
            continue;
        char value[24];
        vintageKnobText(value, sizeof(value), module, knob);
        const bool primary = knob == 2; // DRIVE: the large primary knob on every module
        drawMixerKnob(ctx, uiLayout::vintageKnobFor(model, knob), InteractiveType::vintageKnob, knob,
                      names[knob], vintageKnobFraction(module, knob), 0.0f, 1.0f, value,
                      uiLayout::vintageKnobRadius(knob), uiLayout::vintageKnobCenterY,
                      uiLayout::vintageValueY);
    }
    ctx.canvas.globalAlpha(1.0f);
}

} // namespace midichopper::ui::rendering
