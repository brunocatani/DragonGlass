#include "DialogueStyle.h"
#include <RPS_UI_Framework/ThemeDefaults.h>

thread_local ImGuiContext* dgImGuiContext{};
namespace dg::ui {
namespace {
// Render thread only: the callbacks that bind it run there.
const rpsui::api::framework::Theme*& bound() {
    static const rpsui::api::framework::Theme* value{};
    return value;
}
}
void bindTheme(const rpsui::api::framework::Theme* value) noexcept {bound()=value;}
const rpsui::api::framework::Theme& theme() noexcept {
    static const auto builtIn=rpsui::theme_defaults::defaultTheme();
    return bound() ? *bound() : builtIn;
}
// The theme's body size is 20 in RobCo; the dialogue was designed larger.
float textSize(float designSize) noexcept {return designSize*theme().fontSize/20.f;}
void applyStyle() {
    auto& style=ImGui::GetStyle();
    style.WindowPadding={28,24};style.FramePadding={12,9};
    style.ItemSpacing={10,10};style.CellPadding={10,8};
    style.WindowBorderSize=1;style.ChildBorderSize=0;
    style.ScrollbarSize=16;style.GrabMinSize=22;
}
}
