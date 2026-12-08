#pragma once
#include <d3d11.h>
#include <unordered_map>
#include <cstdint>
namespace p5rvr {

class UiStencilCoverage {
    std::unordered_map<const void*,UINT8> written_;
    bool needed_{};
    static bool writes(const D3D11_DEPTH_STENCILOP_DESC& f){return f.StencilFailOp!=D3D11_STENCIL_OP_KEEP||f.StencilDepthFailOp!=D3D11_STENCIL_OP_KEEP||f.StencilPassOp!=D3D11_STENCIL_OP_KEEP;}
    static bool reads(const D3D11_DEPTH_STENCILOP_DESC& f){return f.StencilFunc!=D3D11_COMPARISON_ALWAYS&&f.StencilFunc!=D3D11_COMPARISON_NEVER;}
public:
    void observe(const void* depth,bool projected,D3D11_PRIMITIVE_TOPOLOGY topology,const D3D11_DEPTH_STENCIL_DESC& state,bool colored){
        if(!projected||!depth||!state.StencilEnable)return;
        if(colored&&(reads(state.FrontFace)||reads(state.BackFace))){const auto found=written_.find(depth);if(found!=written_.end()&&(found->second&state.StencilReadMask))needed_=true;}
        if((topology==D3D11_PRIMITIVE_TOPOLOGY_LINELIST||topology==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP)&&state.StencilWriteMask&&(writes(state.FrontFace)||writes(state.BackFace)))written_[depth]|=state.StencilWriteMask;
    }
    bool needed()const{return needed_;}
};
}
