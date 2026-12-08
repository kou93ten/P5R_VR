#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace p5rvr::snapshot_texture {

inline UINT pixel_bytes(DXGI_FORMAT f){switch(f){
case DXGI_FORMAT_R8_TYPELESS:case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_UINT:
case DXGI_FORMAT_R8_SNORM:case DXGI_FORMAT_R8_SINT:case DXGI_FORMAT_A8_UNORM:return 1;
case DXGI_FORMAT_R8G8_TYPELESS:case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R8G8_UINT:
case DXGI_FORMAT_R8G8_SNORM:case DXGI_FORMAT_R8G8_SINT:
case DXGI_FORMAT_R16_TYPELESS:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_D16_UNORM:
case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R16_UINT:case DXGI_FORMAT_R16_SNORM:case DXGI_FORMAT_R16_SINT:
case DXGI_FORMAT_B5G6R5_UNORM:case DXGI_FORMAT_B5G5R5A1_UNORM:case DXGI_FORMAT_B4G4R4A4_UNORM:return 2;
case DXGI_FORMAT_R8G8B8A8_TYPELESS:case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
case DXGI_FORMAT_R8G8B8A8_UINT:case DXGI_FORMAT_R8G8B8A8_SNORM:case DXGI_FORMAT_R8G8B8A8_SINT:
case DXGI_FORMAT_B8G8R8A8_TYPELESS:case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
case DXGI_FORMAT_B8G8R8X8_TYPELESS:case DXGI_FORMAT_B8G8R8X8_UNORM:case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
case DXGI_FORMAT_R10G10B10A2_TYPELESS:case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R10G10B10A2_UINT:
case DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM:case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
case DXGI_FORMAT_R16G16_TYPELESS:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16G16_UNORM:
case DXGI_FORMAT_R16G16_UINT:case DXGI_FORMAT_R16G16_SNORM:case DXGI_FORMAT_R16G16_SINT:
case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R32_UINT:case DXGI_FORMAT_R32_SINT:case DXGI_FORMAT_D32_FLOAT:
case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_D24_UNORM_S8_UINT:case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:case DXGI_FORMAT_X24_TYPELESS_G8_UINT:return 4;
case DXGI_FORMAT_R16G16B16A16_TYPELESS:case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_UNORM:
case DXGI_FORMAT_R16G16B16A16_UINT:case DXGI_FORMAT_R16G16B16A16_SNORM:case DXGI_FORMAT_R16G16B16A16_SINT:
case DXGI_FORMAT_R32G32_TYPELESS:case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R32G32_UINT:case DXGI_FORMAT_R32G32_SINT:
case DXGI_FORMAT_R32G8X24_TYPELESS:case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:return 8;
case DXGI_FORMAT_R32G32B32_TYPELESS:case DXGI_FORMAT_R32G32B32_FLOAT:case DXGI_FORMAT_R32G32B32_UINT:case DXGI_FORMAT_R32G32B32_SINT:return 12;
case DXGI_FORMAT_R32G32B32A32_TYPELESS:case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R32G32B32A32_UINT:case DXGI_FORMAT_R32G32B32A32_SINT:return 16;
default:return 0;}}
inline UINT block_bytes(DXGI_FORMAT f){switch(f){
case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
case DXGI_FORMAT_BC4_TYPELESS:case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:return 8;
case DXGI_FORMAT_BC2_TYPELESS:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
case DXGI_FORMAT_BC3_TYPELESS:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:
case DXGI_FORMAT_BC5_TYPELESS:case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC5_SNORM:
case DXGI_FORMAT_BC6H_TYPELESS:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:return 16;
default:return 0;}}
inline uint64_t bytes(const D3D11_TEXTURE2D_DESC& d){
    const auto pixel=pixel_bytes(d.Format),block=block_bytes(d.Format);
    if(!pixel&&!block)throw std::runtime_error("unsupported texture format="+std::to_string(unsigned(d.Format))+" size="+std::to_string(d.Width)+"x"+std::to_string(d.Height));
    const UINT allowed=D3D11_RESOURCE_MISC_GENERATE_MIPS|D3D11_RESOURCE_MISC_TEXTURECUBE;
    const bool cube=(d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE)!=0;
    if(!d.Width||!d.Height||!d.MipLevels||d.MipLevels>15||!d.ArraySize||d.ArraySize>2048||d.SampleDesc.Count!=1||(d.MiscFlags&~allowed)||(cube&&(d.Width!=d.Height||d.ArraySize%6)))
        throw std::runtime_error("unsupported snapshot texture shape/flags array="+std::to_string(d.ArraySize)+" mips="+std::to_string(d.MipLevels)+" samples="+std::to_string(d.SampleDesc.Count)+" misc="+std::to_string(d.MiscFlags));
    uint64_t size{};
    for(UINT mip=0;mip<d.MipLevels;++mip){const auto w=std::max(1u,d.Width>>mip),h=std::max(1u,d.Height>>mip);size+=block?uint64_t((w+3)/4)*((h+3)/4)*block:uint64_t(w)*h*pixel;}
    return size*d.ArraySize;
}
inline Microsoft::WRL::ComPtr<ID3D11Resource> clone(ID3D11Device* device,D3D11_TEXTURE2D_DESC desc,uint64_t& used,uint64_t budget){
    const auto size=bytes(desc);if(used>budget||size>budget-used)throw std::runtime_error("snapshot byte budget size="+std::to_string(size)+" used="+std::to_string(used)+" budget="+std::to_string(budget)+" extent="+std::to_string(desc.Width)+"x"+std::to_string(desc.Height));
    desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    const auto hr=device->CreateTexture2D(&desc,nullptr,&texture);
    if(hr==E_OUTOFMEMORY)throw std::runtime_error("snapshot memory budget: texture allocation unavailable");
    if(FAILED(hr))throw std::runtime_error("snapshot texture");
    used+=size;Microsoft::WRL::ComPtr<ID3D11Resource> result=texture;return result;
}
}
