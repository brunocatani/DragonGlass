#include "DialoguePanel.h"
#include "DialogueStyle.h"
#include "DialogueTheme.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <RPS_UI_Framework/ImGuiBuild.h>
#include <cmath>
#include <algorithm>
#include <array>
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
    int highlight{-1};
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
        graphics.contextGeneration=setup->contextGeneration;
    } catch (...) {self.failed_.store(true);}
}

namespace {
ImU32 packed(const ui::Rgba& value) {return ImGui::ColorConvertFloat4ToU32({value.r,value.g,value.b,value.a});}
ImVec4 vector(const ui::Rgba& value) {return {value.r,value.g,value.b,value.a};}
// One surface: its fill from top to bottom, outline, text and corners.
struct Surface {
    ImU32 top{},bottom{},outline{},ink{},sheen{};
    float rounding{},outlineWidth{},chamfer{};
};
// A choice or the Skip button. Minimal is flat in every theme: translucent rows, the chosen
// one a solid fill. Pip-Boy rows take the theme's surfaces, its finish and its soft highlight.
Surface rowLook(PanelStyle style,const ui::Palette& palette,bool chosen,bool enabled) {
    if (style==PanelStyle::Minimal) {
        const auto fill=packed(chosen?palette.flatChosen:palette.flatRow);
        return {fill,fill,0,packed(chosen?palette.onFlatChosen:enabled?palette.text:palette.disabled)};
    }
    if (chosen) return {packed(palette.chosenTop),packed(palette.chosenBottom),packed(palette.chosenBorder),
        packed(palette.name),packed(palette.sheen),palette.rounding,palette.chosenBorderWidth,palette.chamfer};
    return {packed(palette.rowTop),packed(palette.rowBottom),packed(palette.rowBorder),
        packed(enabled?palette.text:palette.disabled),packed(palette.sheen),palette.rounding,palette.borderWidth,palette.chamfer};
}
// Knapped corners: the top-left and bottom-right cut by the whole chamfer, the others by less.
std::array<ImVec2,8> facets(ImVec2 min,ImVec2 max,float chamfer) {
    const float large=std::min(chamfer,std::min(max.x-min.x,max.y-min.y)*.4f),small=large*.4f;
    return {{{min.x+large,min.y},{max.x-small,min.y},{max.x,min.y+small},{max.x,max.y-large},
        {max.x-large,max.y},{min.x+small,max.y},{min.x,max.y-small},{min.x,min.y+large}}};
}
// fade scales each colour's opacity with the panel's.
template<class Fade>
void drawSurface(ImDrawList* draw,ImVec2 min,ImVec2 max,const Surface& look,const Fade& fade) {
    const int first=draw->VtxBuffer.Size;
    std::array<ImVec2,8> outline{};
    if (look.chamfer>0) {outline=facets(min,max,look.chamfer);draw->AddConvexPolyFilled(outline.data(),8,fade(look.top));}
    else draw->AddRectFilled(min,max,fade(look.top),look.rounding);
    // Keeps each vertex's opacity, so the fill's edges stay smooth.
    if (look.bottom!=look.top) ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw,first,draw->VtxBuffer.Size,min,{min.x,max.y},look.top,look.bottom);
    if ((look.sheen>>IM_COL32_A_SHIFT)&0xff) {
        // A gloss over the upper face, fading out downward, and the light along the top edge.
        const float inset=look.chamfer>0?std::min(look.chamfer,std::min(max.x-min.x,max.y-min.y)*.4f):look.rounding;
        const float left=min.x+inset,right=max.x-(look.chamfer>0?inset*.4f:inset);
        const ImU32 gloss=fade(look.sheen),clear=gloss&~IM_COL32_A_MASK;
        draw->AddRectFilledMultiColor({left,min.y+1.f},{right,min.y+(max.y-min.y)*.42f},gloss,gloss,clear,clear);
        const auto alpha=std::min<ImU32>(255,((gloss>>IM_COL32_A_SHIFT)&0xff)*2);
        draw->AddLine({left,min.y+.5f},{right,min.y+.5f},(gloss&~IM_COL32_A_MASK)|(alpha<<IM_COL32_A_SHIFT),1.f);
    }
    if (look.outlineWidth>0 && ((look.outline>>IM_COL32_A_SHIFT)&0xff)) {
        if (look.chamfer>0) draw->AddPolyline(outline.data(),8,fade(look.outline),look.outlineWidth,ImDrawFlags_Closed);
        else draw->AddRect(min,max,fade(look.outline),look.rounding,look.outlineWidth);
    }
}
}

void RPSUI_CALL DialoguePanel::draw(const rpsui::api::framework::PanelDrawFrame* frame,void* data) noexcept {
    if (!frame || !data || frame->size<sizeof(*frame)) return;
    auto& self=*static_cast<DialoguePanel*>(data);
    struct ClearCurrentContext {~ClearCurrentContext(){ImGui::SetCurrentContext(nullptr);ui::bindTheme(nullptr);}} clearContext;
    try {
        RPSUI_IMGUI_BIND(frame->imgui);
        ui::bindTheme(frame->theme);
        const auto& palette=ui::palette(self.theme_.load(std::memory_order_acquire));
        const auto style=self.style_.load(std::memory_order_acquire);
        const bool pipBoy=style==PanelStyle::PipBoy;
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
        const auto box=[&](ImDrawList* draw,ImVec2 min,ImVec2 max,const Surface& look) {drawSurface(draw,min,max,look,fade);};
        auto& colors=ImGui::GetStyle().Colors;
        colors[ImGuiCol_ScrollbarBg]=vector(palette.scrollTrack);colors[ImGuiCol_ScrollbarGrab]=vector(palette.scrollGrab);
        const bool opaque=opacity>=1.f;
        const bool inside=frame->pointerValid && frame->pointerX>=0 && frame->pointerY>=0 &&
            frame->pointerX<frame->layoutWidth && frame->pointerY<frame->layoutHeight;
        io.MouseDrawCursor=inside;
        // Gaze control's highlight shows only while the pointer is off the panel. While the
        // NPC speaks the trigger skips, so Skip is the highlighted target, not a choice.
        const int gazeHighlight=inside?-1:self.highlight_.load(std::memory_order_acquire);
        auto* strong=static_cast<ImFont*>(frame->fonts[static_cast<std::size_t>(rpsui::api::framework::FontRole::Strong)]);
        // Apply the selected controller's vertical axis directly to the list
        // below. ImGui's hover-based wheel routing ignores input over the name
        // and other panel areas; panel focus is the intended routing boundary.
        ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Dialogue",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoBackground);
        const auto& conversation=value->conversation;
        const bool waiting=conversation.stage==Stage::Waiting && opaque;
        const bool showSkip=conversation.stage==Stage::Speaking && value->speechKey;
        const bool showLine=pipBoy && !value->spokenText.empty();
        const int highlight=waiting?gazeHighlight:-1;
        const bool skipHighlighted=showSkip && gazeHighlight>=0;
        auto* draw=ImGui::GetWindowDrawList();
        constexpr float skipWidth=114.f,skipHeight=34.f;
        // Pip-Boy: the name and the NPC's line sit on one rounded plate so they read over any world.
        if (pipBoy && (!value->name.empty() || showLine)) {
            draw->ChannelsSplit(2);draw->ChannelsSetCurrent(1);
        }
        const float headerTop=ImGui::GetCursorScreenPos().y;
        const float textInset=pipBoy?14.f:8.f;
        if (!value->name.empty()) {
            ImGui::SetCursorPos({textInset,pipBoy?6.f:0.f});
            ImGui::PushFont(pipBoy && strong?strong:nullptr,ui::textSize(28));
            ImGui::PushTextWrapPos(io.DisplaySize.x-(showSkip?skipWidth+16.f:8.f));
            ImGui::PushStyleColor(ImGuiCol_Text,vector(pipBoy?palette.name:palette.text));
            ImGui::TextUnformatted(value->name.c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();ImGui::PopFont();
        }
        if (showSkip) {
            if (!value->name.empty()) ImGui::SameLine();
            ImGui::SetCursorPos({io.DisplaySize.x-skipWidth-8.f,pipBoy?6.f:0.f});
            ImGui::PushID(static_cast<int>(value->speechKey>>32));
            ImGui::PushID(static_cast<int>(value->speechKey));
            const auto p=ImGui::GetCursorScreenPos();
            const bool clicked=ImGui::InvisibleButton("Skip",{skipWidth,skipHeight});
            const bool hovered=inside && ImGui::IsItemHovered();
            const auto look=rowLook(style,palette,hovered || skipHighlighted,true);
            box(draw,p,{p.x+skipWidth,p.y+skipHeight},look);
            const auto extent=ImGui::GetFont()->CalcTextSizeA(28.f,FLT_MAX,0,"Skip");
            draw->AddText(ImGui::GetFont(),28.f,{p.x+(skipWidth-extent.x)*.5f,p.y+(skipHeight-extent.y)*.5f},fade(look.ink),"Skip");
            if (clicked && inside && opaque) {
                std::unique_lock lock(self.commandMutex_,std::try_to_lock);
                if (lock.owns_lock() && !self.skip_) self.skip_=SkipRequest{conversation.id,conversation.revision,value->speechKey};
            }
            ImGui::PopID();ImGui::PopID();
        }
        if (showLine) {
            ImGui::SetCursorPosX(textInset);
            ImGui::PushFont(nullptr,ui::textSize(30));
            ImGui::PushTextWrapPos(io.DisplaySize.x-textInset);
            ImGui::PushStyleColor(ImGuiCol_Text,vector(palette.muted));
            ImGui::TextUnformatted(value->spokenText.c_str());
            ImGui::PopStyleColor();ImGui::PopTextWrapPos();ImGui::PopFont();
        }
        if (pipBoy && (!value->name.empty() || showLine)) {
            const float bottom=ImGui::GetCursorScreenPos().y+4.f;
            draw->ChannelsSetCurrent(0);
            box(draw,{0,headerTop},{io.DisplaySize.x,bottom},{packed(palette.plateTop),packed(palette.plateBottom),packed(palette.plateBorder),
                0,packed(palette.sheen),palette.rounding,palette.borderWidth,palette.chamfer});
            draw->ChannelsMerge();
            ImGui::SetCursorScreenPos({0,bottom+8.f});
        }
        ImGui::BeginChild("Responses",{0,0},false,ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollWithMouse);
        if (graphics.session!=conversation.id || graphics.scene!=conversation.sceneId || graphics.action!=conversation.actionId || graphics.phase!=conversation.phase) {
            ImGui::SetScrollY(0);graphics.session=conversation.id;graphics.scene=conversation.sceneId;graphics.action=conversation.actionId;graphics.phase=conversation.phase;
        } else if (inside && std::isfinite(frame->scrollAxisY)) {
            const float delta=std::clamp(frame->scrollAxisY,-1.f,1.f)*900.f*io.DeltaTime;
            if (delta!=0) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY()-delta,0.f,ImGui::GetScrollMaxY()));
        }
        const float rowGap=pipBoy?6.f:0.f;
        for (std::size_t i=0;i<value->choices.size();++i) {
            const auto& option=value->choices[i];
            ImGui::PushID(static_cast<int>(i));
            const float width=ImGui::GetContentRegionAvail().x;
            const float wrap=std::max(80.f,width-2*textInset);
            const ImVec2 size=ImGui::CalcTextSize(option.text.c_str(),nullptr,false,wrap);
            const float height=std::max(46.f,size.y+12.f);
            const ImVec2 position=ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(!waiting || !option.enabled);
            const bool clicked=ImGui::InvisibleButton("Response",{width,height});
            const bool hovered=inside && ImGui::IsItemHovered();
            const bool highlighted=static_cast<int>(i)==highlight;
            // Keep the row gaze control moved to in view.
            if (highlighted && graphics.highlight!=highlight) ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
            auto* rows=ImGui::GetWindowDrawList();
            const auto look=rowLook(style,palette,hovered || highlighted,option.enabled);
            box(rows,position,{position.x+width,position.y+height},look);
            rows->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{position.x+textInset,position.y+6},fade(look.ink),
                option.text.c_str(),nullptr,wrap);
            ImGui::EndDisabled();
            if (clicked && waiting && inside) {
                std::unique_lock lock(self.commandMutex_,std::try_to_lock);
                if (lock.owns_lock() && !self.selection_) self.selection_=Selection{conversation.id,conversation.revision,static_cast<std::uint32_t>(i)};
            }
            if (rowGap>0) ImGui::Dummy({0,rowGap});
            ImGui::PopID();
        }
        graphics.highlight=highlight;
        ImGui::EndChild();
        ImGui::End();
    } catch (...) {self.failed_.store(true);}
}
}
