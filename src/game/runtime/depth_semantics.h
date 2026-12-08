#pragma once
#include <d3d11.h>
#include <cmath>
namespace depth_bridge {
inline bool normalize_both_flags(const D3D11_DEPTH_STENCIL_VIEW_DESC& view,UINT flags,float depth){
 return view.Format==DXGI_FORMAT_D32_FLOAT&&flags==(D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL)&&
  !(view.Flags&D3D11_DSV_READ_ONLY_DEPTH)&&view.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D&&
  view.Texture2D.MipSlice==0&&std::isfinite(depth)&&depth>=0&&depth<=1;
}
}
