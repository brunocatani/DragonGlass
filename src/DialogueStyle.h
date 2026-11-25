#pragma once
#include <RPS_UI_Framework/Framework.h>
#include <imgui.h>

namespace dg::ui {
// The panel's faces and text size come from the player's RPS UI theme; its colours are
// DragonGlass's own (DialogueTheme.h). bindTheme makes the theme of the running setup or
// draw callback current on the render thread; theme() gives RPS UI's built-in theme outside
// a callback.
void bindTheme(const rpsui::api::framework::Theme* value) noexcept;
const rpsui::api::framework::Theme& theme() noexcept;
// The dialogue's layout on top of the theme's style.
void applyStyle();
// Text size: the dialogue's design size scaled by the theme's body size.
float textSize(float designSize) noexcept;
inline ImVec4 color(const rpsui::api::framework::ThemeColor& value,float alpha=1.f) {return {value.r,value.g,value.b,value.a*alpha};}
inline ImU32 packed(ImVec4 value) {return ImGui::ColorConvertFloat4ToU32(value);}
}
