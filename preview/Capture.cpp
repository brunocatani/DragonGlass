#include <algorithm>
#include "Capture.h"
#include "PreviewApp.h"
#include <wincodec.h>
#include <vector>
#include <stdexcept>

namespace dg::preview {
void savePng(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* texture,const std::filesystem::path& path){
    using Microsoft::WRL::ComPtr;
    D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> cpu;check(device->CreateTexture2D(&desc,nullptr,&cpu),"Capture texture creation failed");
    context->CopyResource(cpu.Get(),texture);
    D3D11_MAPPED_SUBRESOURCE map{};check(context->Map(cpu.Get(),0,D3D11_MAP_READ,0,&map),"Capture readback failed");
    struct Unmap {ID3D11DeviceContext* context;ID3D11Resource* resource;~Unmap(){context->Unmap(resource,0);}} unmap{context,cpu.Get()};
    std::vector<BYTE> pixels(std::size_t(desc.Width)*desc.Height*4);
    std::size_t visibleText{};
    for(unsigned y=0;y<desc.Height;++y){
        const auto* row=static_cast<const BYTE*>(map.pData)+y*map.RowPitch;auto* out=pixels.data()+y*desc.Width*4;
        for(unsigned x=0;x<desc.Width;++x){out[x*4]=row[x*4+2];out[x*4+1]=row[x*4+1];out[x*4+2]=row[x*4];out[x*4+3]=255;
            if(std::max({row[x*4],row[x*4+1],row[x*4+2]})>100)++visibleText;
        }
    }
    if(visibleText<100)throw std::runtime_error("Capture has no visible dialogue text");
    ComPtr<IWICImagingFactory> factory;check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)),"PNG factory creation failed");
    ComPtr<IWICStream> stream;check(factory->CreateStream(&stream),"PNG stream creation failed");
    check(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE),"PNG destination unavailable");
    ComPtr<IWICBitmapEncoder> encoder;check(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder),"PNG encoder unavailable");
    check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache),"PNG encoder initialization failed");
    ComPtr<IWICBitmapFrameEncode> frame;check(encoder->CreateNewFrame(&frame,nullptr),"PNG frame creation failed");
    check(frame->Initialize(nullptr),"PNG frame initialization failed");check(frame->SetSize(desc.Width,desc.Height),"PNG size failed");
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;check(frame->SetPixelFormat(&format),"PNG pixel format failed");
    if(format!=GUID_WICPixelFormat32bppBGRA)throw std::runtime_error("PNG encoder changed the pixel format");
    check(frame->WritePixels(desc.Height,desc.Width*4,static_cast<UINT>(pixels.size()),pixels.data()),"PNG pixels failed");
    check(frame->Commit(),"PNG frame commit failed");check(encoder->Commit(),"PNG encoder commit failed");
}
}
