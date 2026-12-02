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

    // Tabs (lit = shown) with a small ON/OFF switch under each module tab; OFF lights while nothing is on.
    const int selected = std::clamp(ctx.state.vintageModule, 0, sms::dsp::kVintageModuleCount - 1);
    for (int i = 0; i < uiLayout::vintageModelCount; ++i) {
        const int module = vintageModuleOfModel(i);
        const bool shown = module < 0 ? settings.enabled == 0U : module == selected;
        const char* const name = module < 0 && settings.enabled == 0U && settings.remembered != 0U
                                     ? "OFF (restore)" : vintageModelName(i);
        segment(ctx, uiLayout::vintageModel(i), name, shown, InteractiveType::vintageModel, i);
        if (module >= 0)
            segment(ctx, uiLayout::vintageToggle(i), sms::dsp::vintageModuleOn(settings, module) ? "ON" : "off",
                    sms::dsp::vintageModuleOn(settings, module), InteractiveType::vintageToggle, i);
    }
    const auto module = settings.module[static_cast<std::size_t>(selected)];
    const int model = static_cast<int>(module.model);
    if (!sms::dsp::vintageModuleOn(settings, selected))
        caption(box.x + 190.0f, uiLayout::vintageClose.y + 12.0f, "(this module is off)");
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
    constexpr const char* names[]{"BITS", "RATE", "DRIVE", "TONE", "MIX", "RESONANCE", "OUTPUT"};
    const bool preModule = model == 3;
    for (int knob = 0; knob < kVintageKnobCount; ++knob) {
        if (!vintageKnobShown(module, knob))
            continue;
        char value[24];
        vintageKnobText(value, sizeof(value), module, knob);
        const bool primary = preModule && knob == 2; // DRIVE: the large knob
        drawMixerKnob(ctx, uiLayout::vintageKnobFor(preModule, knob), InteractiveType::vintageKnob, knob,
                      names[knob], vintageKnobFraction(module, knob), 0.0f, 1.0f, value,
                      primary ? 26.0f : 16.0f, primary ? 46.0f : 31.0f, primary ? 84.0f : 56.0f);
    }
}

} // namespace midichopper::ui::rendering
