#include "PCH.h"
#include "DialoguePanel.h"
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cfloat>

thread_local ImGuiContext* dgImGuiContext{};

namespace dg {
struct DialoguePanel::Graphics {
    ImGuiContext* context{};
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    bool backend{};
    std::uint32_t scene{},action{};
    std::int32_t phase{-1};
    ~Graphics() {reset();}
    void reset() noexcept {
        if (context) {
            ImGui::SetCurrentContext(context);
            if (backend) ImGui_ImplDX11_Shutdown();
            ImGui::DestroyContext(context);
        }
        context=nullptr;backend=false;device.Reset();scene=0;action=0;phase=-1;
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
void RPSUI_CALL DialoguePanel::render(const rpsui::sdk::PanelRenderFrameV1* frame,void* data) noexcept {
    if (!frame || !data || frame->structSize<sizeof(*frame)) return;
    auto& self=*static_cast<DialoguePanel*>(data);
    struct ClearCurrentContext {~ClearCurrentContext(){ImGui::SetCurrentContext(nullptr);}} clearContext;
    try {
        const auto value=self.snapshot_.load(std::memory_order_acquire);
        if (!value || !frame->d3dDevice || !frame->d3dContext || !frame->renderTargetView) return;
        auto& graphics=*self.graphics_;
        auto* device=static_cast<ID3D11Device*>(frame->d3dDevice);
        auto* context=static_cast<ID3D11DeviceContext*>(frame->d3dContext);
        if (!graphics.context || graphics.device.Get()!=device) {
            graphics.reset();graphics.context=ImGui::CreateContext();graphics.device=device;
            if (!graphics.context) throw std::runtime_error("dialogue context allocation failed");
            ImGui::SetCurrentContext(graphics.context);
            auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
            io.ConfigInputTrickleEventQueue=false;
            ImFontConfig font;font.SizePixels=29;io.Fonts->AddFontDefault(&font);
            auto& style=ImGui::GetStyle();
            style.WindowPadding={30,26};style.ItemSpacing={0,12};style.FramePadding={18,14};
            style.WindowRounding=12;style.FrameRounding=7;style.ScrollbarSize=9;style.ScrollbarRounding=5;
            style.Colors[ImGuiCol_WindowBg]={0.045f,0.065f,0.063f,0.97f};
            style.Colors[ImGuiCol_Border]={0.37f,0.49f,0.40f,0.65f};
            style.Colors[ImGuiCol_Text]={0.94f,0.91f,0.80f,1};
            style.Colors[ImGuiCol_TextDisabled]={0.52f,0.58f,0.52f,1};
            style.Colors[ImGuiCol_ScrollbarBg]={0.08f,0.12f,0.10f,1};
            style.Colors[ImGuiCol_ScrollbarGrab]={0.54f,0.65f,0.47f,1};
            if (!ImGui_ImplDX11_Init(device,context)) throw std::runtime_error("dialogue DX11 initialization failed");
            graphics.backend=true;
        }
        ImGui::SetCurrentContext(graphics.context);
        auto& io=ImGui::GetIO();
        io.DisplaySize={static_cast<float>(frame->pixelWidth),static_cast<float>(frame->pixelHeight)};
        io.DeltaTime=std::clamp(frame->deltaSeconds,1.f/240.f,0.1f);
        const bool inside=frame->pointerValid && frame->pointerPixelX>=0 && frame->pointerPixelY>=0 &&
            frame->pointerPixelX<io.DisplaySize.x && frame->pointerPixelY<io.DisplaySize.y;
        io.MouseDrawCursor=inside;
        io.AddMousePosEvent(inside?frame->pointerPixelX:-FLT_MAX,inside?frame->pointerPixelY:-FLT_MAX);
        io.AddMouseButtonEvent(0,inside && frame->primaryDown);
        io.AddMouseWheelEvent(0,inside?frame->scrollAxisY*7.f*io.DeltaTime:0);
        auto* target=static_cast<ID3D11RenderTargetView*>(frame->renderTargetView);
        context->OMSetRenderTargets(1,&target,nullptr);
        ImGui_ImplDX11_NewFrame();ImGui::NewFrame();
        ImGui::SetNextWindowPos({1,1});ImGui::SetNextWindowSize({io.DisplaySize.x-2,io.DisplaySize.y-2});
        ImGui::Begin("Dialogue",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
            ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoNav|ImGuiWindowFlags_NoScrollWithMouse);
        const auto& conversation=value->conversation;
        const bool waiting=conversation.stage==Stage::Waiting;
        const bool suspended=conversation.stage==Stage::Suspended;
        const ImVec4 accent{0.75f,0.86f,0.55f,1};
        ImGui::PushStyleColor(ImGuiCol_Text,accent);
        ImGui::TextUnformatted("DIALOGUE");
        ImGui::PopStyleColor();
        ImGui::SetWindowFontScale(1.6f);ImGui::TextWrapped("%s",value->name.c_str());ImGui::SetWindowFontScale(1);
        ImGui::TextDisabled("%s",suspended?"Point here to resume":waiting?"Choose your response":"Listening");
        ImGui::Spacing();ImGui::Separator();ImGui::Spacing();
        if (!value->spokenText.empty()) {
            const auto size=ImGui::CalcTextSize(value->spokenText.c_str(),nullptr,false,ImGui::GetContentRegionAvail().x-12);
            ImGui::BeginChild("Spoken line",{0,std::min(size.y+12,180.f)},false,ImGuiWindowFlags_NoNav);
            ImGui::TextWrapped("%s",value->spokenText.c_str());ImGui::EndChild();ImGui::Spacing();
        }
        const float footer=42;
        ImGui::BeginChild("Responses",{0,ImGui::GetContentRegionAvail().y-footer},false,ImGuiWindowFlags_NoNav);
        if (graphics.scene!=conversation.sceneId || graphics.action!=conversation.actionId || graphics.phase!=conversation.phase) {
            ImGui::SetScrollY(0);graphics.scene=conversation.sceneId;graphics.action=conversation.actionId;graphics.phase=conversation.phase;
        }
        for (std::size_t i=0;i<value->choices.size();++i) {
            const auto& option=value->choices[i];
            ImGui::PushID(static_cast<int>(i));
            const float width=ImGui::GetContentRegionAvail().x;
            const float wrap=std::max(80.f,width-72.f);
            const ImVec2 size=ImGui::CalcTextSize(option.text.c_str(),nullptr,false,wrap);
            const float badge=option.challenge?30.f:0.f;
            const float height=std::max(64.f,size.y+30.f+badge);
            const ImVec2 position=ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(!waiting || !option.enabled);
            const bool clicked=ImGui::InvisibleButton("Response",{width,height});
            const bool hovered=inside && ImGui::IsItemHovered();
            auto* draw=ImGui::GetWindowDrawList();
            draw->AddRectFilled(position,{position.x+width,position.y+height},
                hovered?IM_COL32(49,65,48,255):IM_COL32(24,35,31,255),7);
            if (hovered) draw->AddRectFilled(position,{position.x+4,position.y+height},IM_COL32(190,219,139,255),2);
            char number[16];std::snprintf(number,sizeof(number),"%zu",i+1);
            draw->AddText({position.x+15,position.y+15},IM_COL32(142,166,122,255),number);
            const ImU32 color=option.enabled?option.said?IM_COL32(170,177,158,255):IM_COL32(239,232,207,255):IM_COL32(119,130,118,255);
            draw->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{position.x+49,position.y+15},color,
                option.text.c_str(),nullptr,wrap);
            if (option.challenge) draw->AddText({position.x+49,position.y+height-29},IM_COL32(224,184,103,255),"Speech check");
            ImGui::EndDisabled();
            if (clicked && waiting && inside) {
                std::unique_lock lock(self.commandMutex_,std::try_to_lock);
                if (lock.owns_lock() && !self.selection_) self.selection_=Selection{conversation.id,conversation.revision,static_cast<std::uint32_t>(i)};
            }
            ImGui::PopID();
        }
        ImGui::EndChild();ImGui::Spacing();
        ImGui::TextDisabled("%s",suspended?"Conversation preserved":"Point away to pause  /  Move beyond 10 m to leave");
        ImGui::End();ImGui::Render();ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    } catch (...) {self.failed_.store(true);}
}
}
