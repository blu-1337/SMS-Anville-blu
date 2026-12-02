#pragma once

#include "ViewRenderContext.hpp"

namespace midichopper::ui::rendering {

// Product controls share layout and interaction identities, while generic DPF
// materials and widgets remain in Common-UI.
void drawViewportControls(const ViewRenderContext& ctx, const sms::ui::Rect zoom,
                          const sms::ui::Rect scroll);

void drawMixerKnob(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                   const InteractiveType type, const int index, const char* const label,
                   const float value, const float minimum, const float maximum,
                   const char* const display, const float knobRadius = 16.0f,
                   const float knobCenterY = 31.0f, const float valueY = 56.0f);

void drawDirtySwitch(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                     const InteractiveType type, const bool enabled);

void drawDirectionToggle(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                         const InteractiveType type, const bool reverse);

void drawGlobalMixerToggle(const ViewRenderContext& ctx);
void drawChokeSelector(const ViewRenderContext& ctx);
void drawLoopToggle(const ViewRenderContext& ctx);
/** GSP toggles: the pad's own (lit when effective) and the GLOBAL MIXER's global one. */
void drawPadGspToggle(const ViewRenderContext& ctx);
void drawGlobalGspToggle(const ViewRenderContext& ctx);
void drawOutputSelector(const ViewRenderContext& ctx);
/** The open CHOKE/OUT list, drawn last so it sits over the editor. */
void drawEditorDropdown(const ViewRenderContext& ctx);

void drawSlopeButton(const ViewRenderContext& ctx, const sms::ui::Rect bounds,
                     const InteractiveType type, const float slope);

void drawGlobalMixer(const ViewRenderContext& ctx);

void drawControlPanelBacking(const ViewRenderContext& ctx);

} // namespace midichopper::ui::rendering
