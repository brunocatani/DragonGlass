#include "DialoguePanel.h"
#include "DialogueStyle.h"
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cfloat>
#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <utility>
#include <cstdio>

namespace dg {
struct DialoguePanel::Graphics {
    ImGuiContext* context{};
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    std::shared_ptr<const std::vector<char>> font;
    bool backend{};
    std::uint32_t scene{},action{};
    SessionId session{};
    std::int32_t phase{-1};
    ~Graphics() {reset();}
    void reset() noexcept {
        if (context) {
            ImGui::SetCurrentContext(context);
            if (backend) ImGui_ImplDX11_Shutdown();
            ImGui::DestroyContext(context);
        }
        context=nullptr;backend=false;device.Reset();font.reset();scene=0;action=0;phase=-1;session=0;
    }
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
void RPSUI_CALL DialoguePanel::render(const rpsui::api::framework::PanelRenderFrame* frame,void* data) noexcept {
    if (!frame || !data || frame->size<sizeof(*frame)) return;
    auto& self=*static_cast<DialoguePanel*>(data);
    struct ClearCurrentContext {~ClearCurrentContext(){ImGui::SetCurrentContext(nullptr);}} clearContext;
    try {
        const auto value=self.snapshot_.load(std::memory_order_acquire);
        const float opacity=std::clamp(self.opacity_.load(std::memory_order_acquire),0.f,1.f);
        if (!value || opacity<=0.f || !frame->d3dDevice || !frame->d3dContext || !frame->renderTargetView) return;
        auto& graphics=*self.graphics_;
        auto* device=static_cast<ID3D11Device*>(frame->d3dDevice);
        auto* context=static_cast<ID3D11DeviceContext*>(frame->d3dContext);
        if (!graphics.context || graphics.device.Get()!=device) {
            graphics.reset();graphics.context=ImGui::CreateContext();graphics.device=device;
            if (!graphics.context) throw std::runtime_error("dialogue context allocation failed");
            ImGui::SetCurrentContext(graphics.context);
            auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
            io.ConfigInputTrickleEventQueue=false;
            graphics.font=ui::installFont(36);
            ui::applyStyle();
            auto& style=ImGui::GetStyle();
            style.WindowPadding={0,0};style.ItemSpacing={0,4};style.WindowBorderSize=0;
            style.ScrollbarSize=4;style.ScrollbarRounding=0;
            style.Colors[ImGuiCol_ScrollbarBg]={0,0,0,.35f};
            style.Colors[ImGuiCol_ScrollbarGrab]={.72f,.72f,.72f,.7f};
            if (!ImGui_ImplDX11_Init(device,context)) throw std::runtime_error("dialogue DX11 initialization failed");
            graphics.backend=true;
        }
        ImGui::SetCurrentContext(graphics.context);
        auto& io=ImGui::GetIO();
        if (!frame->pixelWidth || !frame->pixelHeight) return;
        io.DisplaySize={static_cast<float>(panelLayoutWidth),static_cast<float>(panelLayoutHeight)};
        io.DisplayFramebufferScale={frame->pixelWidth/io.DisplaySize.x,frame->pixelHeight/io.DisplaySize.y};
        io.DeltaTime=std::clamp(frame->deltaSeconds,1.f/240.f,0.1f);
        ImGui::GetStyle().Alpha=opacity;
        const auto fade=[opacity](ImU32 color) {
            const auto alpha=static_cast<ImU32>(((color>>IM_COL32_A_SHIFT)&0xff)*opacity+.5f);
            return (color&~IM_COL32_A_MASK)|(alpha<<IM_COL32_A_SHIFT);
        };
        const bool opaque=opacity>=1.f;
        const bool inside=frame->pointerValid && frame->pointerPixelX>=0 && frame->pointerPixelY>=0 &&
            frame->pointerPixelX<frame->pixelWidth && frame->pointerPixelY<frame->pixelHeight;
        io.MouseDrawCursor=inside;
        io.AddMousePosEvent(inside?frame->pointerPixelX/io.DisplayFramebufferScale.x:-FLT_MAX,
            inside?frame->pointerPixelY/io.DisplayFramebufferScale.y:-FLT_MAX);
        io.AddMouseButtonEvent(0,inside && frame->primaryDown);
        // Apply the selected controller's vertical axis directly to the list
        // below. ImGui's hover-based wheel routing ignores input over the name
        // and other panel areas; panel focus is the intended routing boundary.
        auto* target=static_cast<ID3D11RenderTargetView*>(frame->renderTargetView);
        context->OMSetRenderTargets(1,&target,nullptr);
        ImGui_ImplDX11_NewFrame();ImGui::NewFrame();
        ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Dialogue",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoBackground);
        const auto& conversation=value->conversation;
        const bool waiting=conversation.stage==Stage::Waiting && opaque;
        const bool showSkip=conversation.stage==Stage::Speaking && value->speechKey;
        if (!value->name.empty()) {
            ImGui::SetCursorPosX(8);
            ImGui::PushFont(nullptr,28);ImGui::PushTextWrapPos(io.DisplaySize.x-(showSkip?130.f:8.f));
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
            draw->AddRectFilled(p,{p.x+114.f,p.y+34.f},fade(hovered?IM_COL32(190,190,190,245):IM_COL32(0,0,0,150)));
            draw->AddText(ImGui::GetFont(),28.f,{p.x+28.f,p.y+1.f},fade(hovered?IM_COL32(42,42,42,255):ui::color(ui::green())),"Skip");
            if (clicked && inside && opaque) {
                std::unique_lock lock(self.commandMutex_,std::try_to_lock);
                if (lock.owns_lock() && !self.skip_) self.skip_=SkipRequest{conversation.id,conversation.revision,value->speechKey};
            }
            ImGui::PopID();ImGui::PopID();
        }
        ImGui::BeginChild("Responses",{0,0},false,ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoBackground);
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
            draw->AddRectFilled(position,{position.x+width,position.y+height},fade(hovered?IM_COL32(190,190,190,245):IM_COL32(0,0,0,150)));
            const ImU32 textColor=fade(hovered?IM_COL32(42,42,42,255):ui::color(option.enabled?ui::green():ui::muted()));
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
        ImGui::End();ImGui::Render();ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    } catch (...) {self.failed_.store(true);}
}
}
