#pragma once
#include <d3d11.h>
namespace p5rvr {

inline bool uses_depth_stencil(const D3D11_DEPTH_STENCIL_DESC& d) {
    return d.StencilEnable || (d.DepthEnable &&
        (d.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO || d.DepthFunc != D3D11_COMPARISON_ALWAYS));
}
}
