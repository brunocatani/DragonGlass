#pragma once
#include "PreviewModel.h"
#include "DialoguePanel.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <imgui.h>
#include <RPS_UI_Framework/ImGuiPanelHost.h>
#include <memory>

namespace dg::preview {
enum Command : unsigned {ViewIris=101,ViewRowan,ViewBoth,ShowControls,RightHand,LeftHand,
    FinishReply=201,Reset, IrisNear=301,IrisInside,IrisBoundary,IrisOutside,
    RowanNear=311,RowanInside,RowanBoundary,RowanOutside, LookIris=401,LookRowan,LookAway};
struct Rect {
    ImVec2 min{},max{};
    bool contains(ImVec2 p) const {return p.x>=min.x && p.y>=min.y && p.x<max.x && p.y<max.y;}
};
class App {
public:
    App(ID3D11Device* device,ID3D11DeviceContext* context);
    void draw(float width,float height);
    Model& model(){return model_;}
    Rect panelRect(int i) const{return rects_.at(i);}
    float opacity(int i) const{return opacity_.at(i);}
    void display(int value){if(value>=0 && value<=2)display_=value;}
    void toggleControls(){controls_=!controls_;}
    void command(unsigned value);
private:
    struct Target {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resource;
    };
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    std::array<Target,2> targets_;
    std::array<DialoguePanel,2> panels_;
    // RPS UI's own panel frame code stands in for the host, one per panel.
    std::array<std::unique_ptr<rpsui::imgui_host::LocalPanelHost>,2> hosts_;
    std::array<std::shared_ptr<const DialogueSnapshot>,2> published_;
    std::array<Rect,2> rects_;
    std::array<float,2> opacity_{};
    Model model_;
    bool left_{},down_{},controls_{};
    int display_{0},pressPanel_{-1},lastHover_{-1};
    float wheelDebt_{};
};
void check(HRESULT result,const char* operation);
}
