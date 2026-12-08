#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <optional>
#include <span>
namespace p5rvr {
struct VideoPlaneBindings {UINT y{},u{},v{};bool interleaved{};};

inline std::optional<VideoPlaneBindings> video_plane_bindings(std::span<const unsigned char> code){
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    if(code.empty()||FAILED(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection))))return {};
    auto texture=[&](const char* name)->std::optional<UINT>{D3D11_SHADER_INPUT_BIND_DESC b{};if(FAILED(reflection->GetResourceBindingDescByName(name,&b))||b.Type!=D3D_SIT_TEXTURE||b.Dimension!=D3D_SRV_DIMENSION_TEXTURE2D||b.BindCount!=1||b.BindPoint>=128)return {};return b.BindPoint;};
    const auto y=texture("texY");if(!y)return {};
    if(const auto uv=texture("texUV");uv&&*uv!=*y)return VideoPlaneBindings{*y,*uv,*uv,true};
    const auto u=texture("texU"),v=texture("texV");if(u&&v&&*y!=*u&&*y!=*v&&*u!=*v)return VideoPlaneBindings{*y,*u,*v,false};return {};
}
inline bool video_plane_shape(ID3D11Resource* resource,UINT channels,D3D11_TEXTURE2D_DESC& desc){
    if(!resource)return false;Microsoft::WRL::ComPtr<ID3D11Texture2D> image;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return false;image->GetDesc(&desc);
    const auto f=desc.Format;const bool scalar=f==DXGI_FORMAT_R8_TYPELESS||f==DXGI_FORMAT_R8_UNORM||f==DXGI_FORMAT_R16_TYPELESS||f==DXGI_FORMAT_R16_UNORM;
    const bool pair=f==DXGI_FORMAT_R8G8_TYPELESS||f==DXGI_FORMAT_R8G8_UNORM||f==DXGI_FORMAT_R16G16_TYPELESS||f==DXGI_FORMAT_R16G16_UNORM;
    return desc.Width&&desc.Height&&desc.MipLevels&&desc.ArraySize==1&&desc.SampleDesc.Count==1&&(channels==1?scalar:pair);
}
}
