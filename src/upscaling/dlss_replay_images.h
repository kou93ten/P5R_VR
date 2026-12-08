#pragma once
#include "src/renderer/shared/vr_math.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <sstream>
#include <stdexcept>
namespace p5rvr {
class DlssReplayAllocationError:public std::runtime_error {
public:
    HRESULT result;
    DlssReplayAllocationError(HRESULT hr,const char* label,Extent size,UINT flags)
        :std::runtime_error(message(hr,label,size,flags)),result(hr){}
private:
    static std::string message(HRESULT hr,const char* label,Extent size,UINT flags){std::ostringstream text;text<<label<<" HRESULT=0x"<<std::hex<<static_cast<unsigned long>(hr)<<std::dec<<" size="<<size.width<<"x"<<size.height<<" format="<<unsigned(DXGI_FORMAT_R8G8B8A8_UNORM)<<" bind="<<flags;return text.str();}
};
struct DlssReplayImages {
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,2> resolved;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> typedColor,composited;
    Microsoft::WRL::ComPtr<ID3D11Query> fence;
};

template<class CreateTexture,class CreateQuery>
DlssReplayImages create_dlss_replay_images(Extent output,Extent input,CreateTexture texture,CreateQuery query,const char* provider="DLSS"){
    DlssReplayImages result;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=output.width;desc.Height=output.height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    auto allocate=[&](auto& image,const char* name){const auto hr=texture(desc,image.ReleaseAndGetAddressOf());if(FAILED(hr))throw DlssReplayAllocationError(hr,(std::string(provider)+name).c_str(),{desc.Width,desc.Height},desc.BindFlags);};
    for(auto& eye:result.resolved)allocate(eye," replay reconstruction texture");
    desc.Width=input.width;desc.Height=input.height;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;allocate(result.typedColor," typed world-only input");
    desc.Width=output.width;desc.Height=output.height;allocate(result.composited," RGB/native-alpha composite");
    const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};const auto hr=query(q,result.fence.ReleaseAndGetAddressOf());if(FAILED(hr))throw DlssReplayAllocationError(hr,(std::string(provider)+" composite retirement fence").c_str(),output,0);
    return result;
}
}
