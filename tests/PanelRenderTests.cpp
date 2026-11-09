#include "DialoguePanel.h"
#include "DialogueStyle.h"
#include <RPS_UI_Framework/ImGuiPanelHost.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <iostream>
#include <stdexcept>
namespace {
using Microsoft::WRL::ComPtr;
void require(bool condition,const char* message) {if(!condition)throw std::runtime_error(message);}
void check(HRESULT result) {require(SUCCEEDED(result),"D3D11 WARP operation failed");}
}
int main() try {
    dg::ui::prepareFonts();
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
        &device,nullptr,&context));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=dg::panelPixelWidth;desc.Height=dg::panelPixelHeight;desc.MipLevels=1;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11RenderTargetView> target;
    check(device->CreateTexture2D(&desc,nullptr,&texture));
    check(device->CreateRenderTargetView(texture.Get(),nullptr,&target));
    // RPS UI's own panel frame code stands in for the host.
    rpsui::imgui_host::PanelInput frame;frame.deltaSeconds=1.f/60;
    auto snapshot=std::make_shared<dg::DialogueSnapshot>();
    snapshot->name="Iris";
    snapshot->conversation={.id=17,.sceneId=21,.actionId=34,.phase=2,.revision=8,.stage=dg::Stage::Waiting};
    snapshot->choices.push_back({.infoId=50,.nativeOption=3,.text="What happened near the water tower?"});
    snapshot->choices.push_back({.infoId=51,.nativeOption=0,.text=std::string(500,'W')});
    snapshot->choices.push_back({.infoId=52,.nativeOption=1,.text="A speech challenge.",.challenge=2});
    snapshot->choices.push_back({.infoId=53,.nativeOption=2,.text="The final response must remain reachable."});
    dg::DialoguePanel panel;panel.publish(snapshot);
    const auto host=[&](dg::DialoguePanel& value) {
        rpsui::api::framework::PanelRegistration registration;value.describe(registration);
        return std::make_unique<rpsui::imgui_host::LocalPanelHost>(device.Get(),context.Get(),registration,std::span<const char>{});
    };
    const auto panelHost=host(panel);
    const auto render=[&] {
        const float blank[4]{};context->ClearRenderTargetView(target.Get(),blank);
        panelHost->frame(target.Get(),frame);
        require(!panel.failed(),"panel renderer failed");
    };
    const auto click=[&](float x,float y) {
        frame.pointerValid=1;frame.pointerPixelX=x*dg::panelPixelWidth/dg::panelLayoutWidth;
        frame.pointerPixelY=y*dg::panelPixelHeight/dg::panelLayoutHeight;
        frame.primaryDown=0;render();frame.primaryDown=1;render();frame.primaryDown=0;render();
    };
    render();render();click(300,55);
    const auto selected=panel.takeSelection();
    require(selected && selected->session==17 && selected->revision==8 && selected->option==0,
        "visible first response did not dispatch correct identity/revision");
    frame.pointerValid=0;frame.primaryDown=1;render();frame.primaryDown=0;render();
    require(!panel.takeSelection(),"off-panel click leaked into a response");
    auto suspended=std::make_shared<dg::DialogueSnapshot>(*snapshot);
    suspended->conversation.stage=dg::Stage::Suspended;panel.publish(suspended);click(300,55);
    require(!panel.takeSelection(),"suspended panel accepted selection");
    panel.publish(snapshot);frame.pointerValid=1;
    frame.pointerPixelX=400.f*dg::panelPixelWidth/dg::panelLayoutWidth;
    // The list must scroll even when pointing at the NPC name, outside the
    // child window that ImGui's ordinary wheel-hover routing would target.
    frame.pointerPixelY=15.f*dg::panelPixelHeight/dg::panelLayoutHeight;
    frame.scrollAxisY=-1;
    for(unsigned i=0;i<100;++i)render();
    frame.scrollAxisY=0;
    bool finalReachable=false;
    for(float y=50;y<390 && !finalReachable;y+=12) {
        click(500,y);
        const auto option=panel.takeSelection();
        finalReachable=option && option->option==3;
    }
    require(finalReachable,"long text made the final response unreachable after scrolling");
    frame.pointerPixelY=15.f*dg::panelPixelHeight/dg::panelLayoutHeight;frame.scrollAxisY=1;
    for(unsigned i=0;i<100;++i)render();
    frame.pointerValid=0;frame.scrollAxisY=-1;
    for(unsigned i=0;i<100;++i)render();
    frame.scrollAxisY=0;click(300,55);
    const auto firstAgain=panel.takeSelection();
    require(firstAgain && firstAgain->option==0,"off-panel stick input moved the response list");
    auto spoken=std::make_shared<dg::DialogueSnapshot>(*snapshot);
    spoken->conversation.stage=dg::Stage::Speaking;spoken->speechKey=0x123400000001;
    panel.publish(spoken);render();click(1055,17);
    const auto skip=panel.takeSkip();
    require(skip && skip->session==17 && skip->revision==8 && skip->speechKey==spoken->speechKey,"visible Skip button lost the current line identity");
    require(!panel.takeSelection(),"Skip also selected a response");
    frame.primaryDown=1;render();
    auto nextLine=std::make_shared<dg::DialogueSnapshot>(*spoken);++nextLine->speechKey;++nextLine->conversation.revision;
    panel.publish(nextLine);render();frame.primaryDown=0;render();
    require(!panel.takeSkip(),"a held Skip click skipped the next spoken line");
    frame.pointerValid=0;frame.primaryDown=1;render();frame.primaryDown=0;render();
    require(!panel.takeSkip(),"off-panel Skip command was accepted");
    panel.publish(snapshot);render();click(1055,17);
    require(!panel.takeSkip(),"Skip remained actionable while waiting for a response");
    // Verify actual rendered output contains text pixels; this is a software
    // DX11 check, not proof of VR stereo/depth or native dialogue behavior.
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;check(device->CreateTexture2D(&desc,nullptr,&readback));
    context->CopyResource(readback.Get(),texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};check(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::size_t lightPixels=0;
    for(unsigned y=0;y<desc.Height;++y) {
        const auto* row=static_cast<const std::uint8_t*>(mapped.pData)+y*mapped.RowPitch;
        for(unsigned x=0;x<desc.Width;++x)if(row[x*4+1]>180 && row[x*4+1]>row[x*4]*1.3f)++lightPixels;
    }
    context->Unmap(readback.Get(),0);
    require(lightPixels>1000,"panel text was not rendered");
    // A retired panel's context must not corrupt another panel's renderer.
    {dg::DialoguePanel retired;retired.publish(snapshot);host(retired)->frame(target.Get(),frame);}
    render();
    std::cout<<"DX11 panel rendering, choice identity, off-panel gating, suspension and retirement passed\n";
    return 0;
} catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
