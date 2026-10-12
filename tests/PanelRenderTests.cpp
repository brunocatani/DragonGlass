#include "PCH.h"
#include "DialoguePanel.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <iostream>

namespace REL {
bool renderingTest{};
Module::Module() {}
IDDB::IDDB() {}
std::size_t IDDB::id2offset(std::uint64_t) const {
    if(renderingTest) throw std::runtime_error("renderer touched native relocation");
    return 0;
}
}
namespace {
using Microsoft::WRL::ComPtr;
void require(bool condition,const char* message) {if(!condition)throw std::runtime_error(message);}
void check(HRESULT result) {require(SUCCEEDED(result),"D3D11 WARP operation failed");}
}
int main() try {
    REL::renderingTest=true;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
        &device,nullptr,&context));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=1120;desc.Height=900;desc.MipLevels=1;desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11RenderTargetView> target;
    check(device->CreateTexture2D(&desc,nullptr,&texture));
    check(device->CreateRenderTargetView(texture.Get(),nullptr,&target));
    rpsui::sdk::PanelRenderFrameV1 frame;
    frame.d3dDevice=device.Get();frame.d3dContext=context.Get();frame.renderTargetView=target.Get();
    frame.pixelWidth=1120;frame.pixelHeight=900;frame.deltaSeconds=1.f/60;
    auto snapshot=std::make_shared<dg::DialogueSnapshot>();
    snapshot->name="Iris";
    snapshot->conversation={.id=17,.sceneId=21,.actionId=34,.phase=2,.revision=8,.stage=dg::Stage::Waiting};
    snapshot->choices.push_back({.infoId=50,.nativeOption=3,.text="What happened near the water tower?"});
    snapshot->choices.push_back({.infoId=51,.nativeOption=0,.text=std::string(500,'W')});
    snapshot->choices.push_back({.infoId=52,.nativeOption=1,.text="A speech challenge.",.challenge=2});
    snapshot->choices.push_back({.infoId=53,.nativeOption=2,.text="The final response must remain reachable."});
    dg::DialoguePanel panel;panel.publish(snapshot);
    const auto render=[&] {
        const float blank[4]{};context->ClearRenderTargetView(target.Get(),blank);
        ++frame.frameSequence;dg::DialoguePanel::render(&frame,&panel);
        require(!panel.failed(),"panel renderer failed");
    };
    const auto click=[&](float x,float y) {
        frame.pointerValid=1;frame.pointerPixelX=x;frame.pointerPixelY=y;
        frame.primaryDown=0;render();frame.primaryDown=1;render();frame.primaryDown=0;render();
    };
    render();render();click(300,260);
    const auto selected=panel.takeSelection();
    require(selected && selected->session==17 && selected->revision==8 && selected->option==0,
        "visible first response did not dispatch correct identity/revision");
    frame.pointerValid=0;frame.primaryDown=1;render();frame.primaryDown=0;render();
    require(!panel.takeSelection(),"off-panel click leaked into a response");
    auto suspended=std::make_shared<dg::DialogueSnapshot>(*snapshot);
    suspended->conversation.stage=dg::Stage::Suspended;panel.publish(suspended);click(300,260);
    require(!panel.takeSelection(),"suspended panel accepted selection");
    panel.publish(snapshot);frame.pointerValid=1;frame.pointerPixelX=400;frame.pointerPixelY=700;
    frame.scrollAxisY=-1;
    for(unsigned i=0;i<100;++i)render();
    frame.scrollAxisY=0;
    bool finalReachable=false;
    for(float y=240;y<830 && !finalReachable;y+=16) {
        click(500,y);
        const auto option=panel.takeSelection();
        finalReachable=option && option->option==3;
    }
    require(finalReachable,"long text made the final response unreachable after scrolling");
    // Verify actual rendered output contains text pixels; this is a software
    // DX11 check, not proof of VR stereo/depth or native dialogue behavior.
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;check(device->CreateTexture2D(&desc,nullptr,&readback));
    context->CopyResource(readback.Get(),texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};check(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::size_t lightPixels=0;
    for(unsigned y=0;y<desc.Height;++y) {
        const auto* row=static_cast<const std::uint8_t*>(mapped.pData)+y*mapped.RowPitch;
        for(unsigned x=0;x<desc.Width;++x)if(row[x*4]>180 && row[x*4+1]>180)++lightPixels;
    }
    context->Unmap(readback.Get(),0);
    require(lightPixels>1000,"panel text was not rendered");
    // A retired panel's context must not corrupt another panel's renderer.
    {dg::DialoguePanel retired;retired.publish(snapshot);dg::DialoguePanel::render(&frame,&retired);}
    render();
    std::cout<<"DX11 panel rendering, choice identity, off-panel gating, suspension and retirement passed\n";
    return 0;
} catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
