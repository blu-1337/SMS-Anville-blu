#include "VintagePanelController.hpp"

namespace midichopper::ui {

sms::dsp::VintageChain VintagePanelController::withModule(
    const int target, const sms::dsp::VintageSettings& module) const noexcept
{
    return vintageChainWithModule(fSession.vintageSettings(target), fSession.vintageModule(), module);
}

void VintagePanelController::commit(const int target, const sms::dsp::VintageChain& next)
{
    if (next != fSession.vintageSettings(target))
        fSession.commitVintage(target, next);
}

void VintagePanelController::press(const sms::ui::InteractiveTarget clicked,
    const sms::ui::Point position, const bool left, const bool middle,
    const KnobAdjustment adjustment, const Clock::time_point now)
{
    const int popup = fSession.vintagePopup();
    const auto milliseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
    const bool knob = isTarget(clicked, InteractiveType::vintageKnob) ||
                      isTarget(clicked, InteractiveType::vintageValueLabel);
    // Outside, the close button and a right-click dismiss without click-through.
    if (!clicked.valid() || isTarget(clicked, InteractiveType::vintageClose) || (!left && !middle)) {
        fSession.closeVintage();
        return;
    }
    if (!fSession.vintageReady(popup))
        return;
    const auto chain = fSession.vintageSettings(popup);
    const auto current = fSession.vintageModuleSettings(popup);
    if (knob && middle) {
        fDragKnob = -1;
        commit(popup, withModule(popup, vintageWithDefault(current, clicked.index)));
        return;
    }
    if (!left)
        return;
    if (knob) {
        fDoubleClick.knobPress(clicked, position, milliseconds);
        fDragKnob = clicked.index;
        fDragPopup = popup;
        fDragModule = fSession.vintageModule();
        fDragStartY = position.y;
        fDragStart = fDragValue = current;
        fDragAdjustment = adjustment;
    } else if (isTarget(clicked, InteractiveType::vintageModel)) {
        // A tab only shows its module; OFF is the memory bypass.
        const int module = vintageModuleOfModel(clicked.index);
        if (module >= 0)
            fSession.selectVintageModule(module);
        else
            commit(popup, vintageChainPress(chain, clicked.index));
    } else if (isTarget(clicked, InteractiveType::vintageToggle)) {
        // The switch under a tab: shows that module and toggles it (while OFF holds a set it
        // first restores the set, then toggles this module).
        fSession.selectVintageModule(vintageModuleOfModel(clicked.index));
        commit(popup, vintageChainPress(chain, clicked.index));
    } else if (isTarget(clicked, InteractiveType::vintageVoicing)) {
        auto next = current;
        next.voicing = static_cast<float>(clicked.index);
        commit(popup, withModule(popup, next));
    }
}

void VintagePanelController::motion(const sms::ui::Point position)
{
    if (fDragKnob < 0 || fSession.vintagePopup() != fDragPopup || !fDoubleClick.knobMotion(position))
        return;
    const float travel = fDragAdjustment == KnobAdjustment::fine ? 0.0012f : 0.006f;
    fDragValue = vintageWithKnob(fDragStart, fDragKnob,
        vintageKnobFraction(fDragStart, fDragKnob) + (fDragStartY - position.y) * travel);
    fSession.previewVintage(fDragPopup,
        vintageChainWithModule(fSession.vintageSettings(fDragPopup), fDragModule, fDragValue));
}

bool VintagePanelController::release()
{
    if (fDragKnob < 0)
        return false;
    const int knob = fDragKnob;
    fDragKnob = -1;
    if (fDoubleClick.knobRelease())
        commit(fDragPopup, vintageChainWithModule(fSession.vintageSettings(fDragPopup), fDragModule,
                                                  vintageWithDefault(fDragStart, knob)));
    else if (fDragValue != fDragStart)
        fSession.commitVintage(fDragPopup, vintageChainWithModule(
            fSession.vintageSettings(fDragPopup), fDragModule, fDragValue));
    return true;
}

void VintagePanelController::wheel(const sms::ui::InteractiveTarget hovered, const float delta,
                                   const KnobAdjustment adjustment)
{
    const int popup = fSession.vintagePopup();
    if (delta == 0.0f || !std::isfinite(delta) || !fSession.vintageReady(popup) ||
        !(isTarget(hovered, InteractiveType::vintageKnob) ||
          isTarget(hovered, InteractiveType::vintageValueLabel)))
        return;
    const auto current = fSession.vintageModuleSettings(popup);
    const auto next = vintageStepped(current, hovered.index, delta,
                                     adjustment == KnobAdjustment::fine);
    if (next != current)
        fSession.adjustVintage(popup, withModule(popup, next));
}

} // namespace midichopper::ui
