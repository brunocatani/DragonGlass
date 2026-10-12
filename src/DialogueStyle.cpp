#include "DialogueStyle.h"
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>

thread_local ImGuiContext* dgImGuiContext{};
namespace dg::ui {
namespace {
std::shared_ptr<const std::vector<char>>& preparedFont() {
    static std::shared_ptr<const std::vector<char>> bytes;
    return bytes;
}
}
void prepareFonts() {
    if (preparedFont()) return;
    wchar_t windows[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windows,MAX_PATH)) throw std::runtime_error("Windows font directory unavailable");
    std::ifstream input(std::filesystem::path(windows)/L"Fonts"/L"segoeui.ttf",std::ios::binary|std::ios::ate);
    if (!input) throw std::runtime_error("Segoe UI font unavailable");
    const auto length=input.tellg();
    if (length<=0 || length>16*1024*1024) throw std::runtime_error("Invalid Segoe UI font size");
    auto bytes=std::make_shared<std::vector<char>>(static_cast<std::size_t>(length));
    input.seekg(0);
    if (!input.read(bytes->data(),static_cast<std::streamsize>(length))) throw std::runtime_error("Segoe UI font read failed");
    preparedFont()=std::move(bytes);
}
std::shared_ptr<const std::vector<char>> installFont(float pixels) {
    const auto bytes=preparedFont();
    if (!bytes) throw std::runtime_error("Dialogue fonts must be prepared before rendering");
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
    ImFontConfig config;config.FontDataOwnedByAtlas=false;
    io.FontDefault=io.Fonts->AddFontFromMemoryTTF(const_cast<char*>(bytes->data()),
        static_cast<int>(bytes->size()),pixels,&config);
    if (!io.FontDefault) throw std::runtime_error("Dialogue font atlas creation failed");
    return bytes;
}
void applyStyle() {
    auto& style=ImGui::GetStyle();
    style.WindowPadding={28,24};style.FramePadding={12,9};
    style.ItemSpacing={10,10};style.CellPadding={10,8};
    style.WindowRounding=style.ChildRounding=style.FrameRounding=style.ScrollbarRounding=style.GrabRounding=0;
    style.WindowBorderSize=1;style.ChildBorderSize=0;style.FrameBorderSize=1;
    style.ScrollbarSize=16;style.GrabMinSize=22;
    auto* c=style.Colors;
    c[ImGuiCol_Text]=green();c[ImGuiCol_TextDisabled]=muted();
    c[ImGuiCol_WindowBg]=ink();c[ImGuiCol_ChildBg]={0,0,0,0};c[ImGuiCol_PopupBg]=ink();
    c[ImGuiCol_Border]=green(.33f);c[ImGuiCol_BorderShadow]={0,0,0,0};
    c[ImGuiCol_FrameBg]=ink();c[ImGuiCol_FrameBgHovered]=green(.12f);c[ImGuiCol_FrameBgActive]=green(.18f);
    c[ImGuiCol_Button]=ink();c[ImGuiCol_ButtonHovered]=green(.2f);c[ImGuiCol_ButtonActive]=green(.3f);
    c[ImGuiCol_CheckMark]=green();c[ImGuiCol_SliderGrab]=green(.6f);c[ImGuiCol_SliderGrabActive]=green();
    c[ImGuiCol_Separator]=green(.33f);c[ImGuiCol_ScrollbarBg]=ink();
    c[ImGuiCol_ScrollbarGrab]=green(.4f);c[ImGuiCol_ScrollbarGrabHovered]=green(.75f);c[ImGuiCol_ScrollbarGrabActive]=green();
    c[ImGuiCol_TextSelectedBg]=green(.2f);c[ImGuiCol_NavHighlight]=green();
}
}
