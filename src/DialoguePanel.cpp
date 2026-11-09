#include "DialoguePanel.h"
#include "DialogueStyle.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <RPS_UI_Framework/ImGuiBuild.h>
#include <cmath>
#include <algorithm>
#include <utility>
#include <cstdio>

namespace dg {
// Render-thread state across frames. RPS UI owns the ImGui context; the font
// installed into it lives as long as the context generation it was added to.
struct DialoguePanel::Graphics {
    std::uint64_t contextGeneration{};
    std::uint32_t scene{},action{};
    SessionId session{};
    std::int32_t phase{-1};
};
DialoguePanel::DialoguePanel():graphics_(std::make_unique<Graphics>()) {}
DialoguePanel::~DialoguePanel()=default;
void DialoguePanel::publish(std::shared_ptr<const DialogueSnapshot> value) noexcept {
    snapshot_.store(std::move(value),std::memory_order_release);
}
std::optional<Selection> DialoguePanel::takeSelection() noexcept {
    std::unique_lock lock(commandMutex_,std::try_to_lock);
    if (!lock.owns_lock()) return {};
    return std::exchange(selection_,{});
}
std::optional<SkipRequest> DialoguePanel::takeSkip() noexcept {
    std::unique_lock lock(commandMutex_,std::try_to_lock);
    if (!lock.owns_lock()) return {};
    return std::exchange(skip_,{});
}
void DialoguePanel::describe(rpsui::api::framework::PanelRegistration& registration) noexcept {
    registration.layoutWidth=panelLayoutWidth;registration.layoutHeight=panelLayoutHeight;
    registration.imgui=RPSUI_IMGUI_BUILD();
    registration.setupCallback=&DialoguePanel::setup;registration.drawCallback=&DialoguePanel::draw;
    registration.userData=this;
}
void RPSUI_CALL DialoguePanel::setup(const rpsui::api::framework::PanelSetup* setup,void* data) noexcept {
    if (!setup || !data || setup->size<sizeof(*setup)) return;
    auto& self=*static_cast<DialoguePanel*>(data);
    struct ClearCurrentContext {~ClearCurrentContext(){ImGui::SetCurrentContext(nullptr);ui::bindTheme(nullptr);}} clearContext;
    try {
        RPSUI_IMGUI_BIND(setup->imgui);
        ui::bindTheme(setup->theme);
        auto& graphics=*self.graphics_;
        // Dialogue reads as prose, in the theme's reading face.
        if (auto* prose=static_cast<ImFont*>(setup->fonts[static_cast<std::size_t>(rpsui::api::framework::FontRole::Prose)]))
            ImGui::GetIO().FontDefault=prose;
        ui::applyStyle();
        auto& style=ImGui::GetStyle();
        style.FontSizeBase=ui::textSize(36);
        style.WindowPadding={0,0};style.ItemSpacing={0,4};style.WindowBorderSize=0;
        style.ScrollbarSize=4;style.ScrollbarRounding=0;
        style.Colors[ImGuiCol_ScrollbarBg]=ui::color(ui::theme().scrim,.45f);
        style.Colors[ImGuiCol_ScrollbarGrab]=ui::color(ui::theme().textMuted,.7f);
        graphics.contextGeneration=setup->contextGeneration;
    } catch (...) {self.failed_.store(true);}
}
void RPSUI_CALL DialoguePanel::draw(const rpsui::api::framework::PanelDrawFrame* frame,void* data) noexcept {
    if (!frame || !data || frame->size<sizeof(*frame)) return;
    auto& self=*static_cast<DialoguePanel*>(data);
    struct ClearCurrentContext {~ClearCurrentContext(){ImGui::SetCurrentContext(nullptr);ui::bindTheme(nullptr);}} clearContext;
    try {
        RPSUI_IMGUI_BIND(frame->imgui);
        ui::bindTheme(frame->theme);
        const auto& theme=ui::theme();
        // A row is a translucent body; under the pointer it inverts to an accent fill.
        const ImU32 rowIdle=ui::packed(ui::color(theme.background,.6f)), rowHovered=ui::packed(ui::color(theme.accent,.96f));
        const ImU32 textHovered=ui::packed(ui::color(theme.onAccent));
        const auto value=self.snapshot_.load(std::memory_order_acquire);
        const float opacity=std::clamp(self.opacity_.load(std::memory_order_acquire),0.f,1.f);
        auto& graphics=*self.graphics_;
        auto& io=ImGui::GetIO();
        io.MouseDrawCursor=false;
        if (!value || opacity<=0.f || graphics.contextGeneration!=frame->contextGeneration) return;
        ImGui::GetStyle().Alpha=opacity;
        const auto fade=[opacity](ImU32 color) {
            const auto alpha=static_cast<ImU32>(((color>>IM_COL32_A_SHIFT)&0xff)*opacity+.5f);
            return (color&~IM_COL32_A_MASK)|(alpha<<IM_COL32_A_SHIFT);
        };
        const bool opaque=opacity>=1.f;
        const bool inside=frame->pointerValid && frame->pointerX>=0 && frame->pointerY>=0 &&
            frame->pointerX<frame->layoutWidth && frame->pointerY<frame->layoutHeight;
        io.MouseDrawCursor=inside;
        // Apply the selected controller's vertical axis directly to the list
        // below. ImGui's hover-based wheel routing ignores input over the name
        // and other panel areas; panel focus is the intended routing boundary.
        ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Dialogue",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoBackground);
        const auto& conversation=value->conversation;
        const bool waiting=conversation.stage==Stage::Waiting && opaque;
        const bool showSkip=conversation.stage==Stage::Speaking && value->speechKey;
        if (!value->name.empty()) {
            ImGui::SetCursorPosX(8);
            ImGui::PushFont(nullptr,ui::textSize(28));ImGui::PushTextWrapPos(io.DisplaySize.x-(showSkip?130.f:8.f));
            ImGui::TextUnformatted(value->name.c_str());ImGui::PopTextWrapPos();ImGui::PopFont();
        }
        if (showSkip) {
            if (!value->name.empty()) ImGui::SameLine();
            ImGui::SetCursorPosX(io.DisplaySize.x-122.f);
            ImGui::PushID(static_cast<int>(value->speechKey>>32));
            ImGui::PushID(static_cast<int>(value->speechKey));
            const auto p=ImGui::GetCursorScreenPos();
            const bool clicked=ImGui::InvisibleButton("Skip",{114.f,34.f});
            const bool hovered=inside && ImGui::IsItemHovered();
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddRectFilled(p,{p.x+114.f,p.y+34.f},fade(hovered?rowHovered:rowIdle));
            draw->AddText(ImGui::GetFont(),28.f,{p.x+28.f,p.y+1.f},fade(hovered?textHovered:ui::packed(ui::color(theme.text))),"Skip");
            if (clicked && inside && opaque) {
                std::unique_lock lock(self.commandMutex_,std::try_to_lock);
                if (lock.owns_lock() && !self.skip_) self.skip_=SkipRequest{conversation.id,conversation.revision,value->speechKey};
            }
            ImGui::PopID();ImGui::PopID();
        }
        ImGui::BeginChild("Responses",{0,0},false,ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollWithMouse);
        if (graphics.session!=conversation.id || graphics.scene!=conversation.sceneId || graphics.action!=conversation.actionId || graphics.phase!=conversation.phase) {
            ImGui::SetScrollY(0);graphics.session=conversation.id;graphics.scene=conversation.sceneId;graphics.action=conversation.actionId;graphics.phase=conversation.phase;
        } else if (inside && std::isfinite(frame->scrollAxisY)) {
            const float delta=std::clamp(frame->scrollAxisY,-1.f,1.f)*900.f*io.DeltaTime;
            if (delta!=0) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY()-delta,0.f,ImGui::GetScrollMaxY()));
        }
        for (std::size_t i=0;i<value->choices.size();++i) {
            const auto& option=value->choices[i];
            ImGui::PushID(static_cast<int>(i));
            const float width=ImGui::GetContentRegionAvail().x;
            const float wrap=std::max(80.f,width-16.f);
            const ImVec2 size=ImGui::CalcTextSize(option.text.c_str(),nullptr,false,wrap);
            const float height=std::max(46.f,size.y+12.f);
            const ImVec2 position=ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(!waiting || !option.enabled);
            const bool clicked=ImGui::InvisibleButton("Response",{width,height});
            const bool hovered=inside && ImGui::IsItemHovered();
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddRectFilled(position,{position.x+width,position.y+height},fade(hovered?rowHovered:rowIdle));
            const ImU32 textColor=fade(hovered?textHovered:ui::packed(ui::color(option.enabled?theme.text:theme.textDisabled)));
            draw->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{position.x+8,position.y+6},textColor,
                option.text.c_str(),nullptr,wrap);
            ImGui::EndDisabled();
            if (clicked && waiting && inside) {
                std::unique_lock lock(self.commandMutex_,std::try_to_lock);
                if (lock.owns_lock() && !self.selection_) self.selection_=Selection{conversation.id,conversation.revision,static_cast<std::uint32_t>(i)};
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::End();
    } catch (...) {self.failed_.store(true);}
}
}
