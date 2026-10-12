#pragma once
#include <d3d11.h>
#include <filesystem>
namespace dg::preview {
void savePng(ID3D11Device*,ID3D11DeviceContext*,ID3D11Texture2D*,const std::filesystem::path&);
}
