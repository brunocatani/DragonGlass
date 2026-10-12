#pragma once
#include <imgui.h>
#include <memory>
#include <vector>

namespace dg::ui {
// Initialized before panel registration. Render callbacks only read these
// immutable font bytes; each atlas retains its own shared lifetime.
void prepareFonts();
std::shared_ptr<const std::vector<char>> installFont(float pixels);
void applyStyle();
inline ImVec4 green(float alpha=1.f) {return {124/255.f,240/255.f,108/255.f,alpha};}
inline ImVec4 ink(float alpha=1.f) {return {5/255.f,16/255.f,7/255.f,alpha};}
inline ImVec4 muted(float alpha=1.f) {return green(.65f*alpha);}
inline ImU32 color(ImVec4 value) {return ImGui::ColorConvertFloat4ToU32(value);}
}
