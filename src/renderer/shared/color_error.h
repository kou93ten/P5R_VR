#pragma once
#include <dxgiformat.h>
#include <algorithm>
#include <cstring>
#include <cstdint>
#include <cstdlib>
namespace p5rvr {
struct ColorError {unsigned maximum{};bool bounded{};};

inline ColorError display_color_error(const unsigned char* a,const unsigned char* b,DXGI_FORMAT format,unsigned bytes){
    if(format==DXGI_FORMAT_R10G10B10A2_UNORM||format==DXGI_FORMAT_R10G10B10A2_TYPELESS){uint32_t x{},y{};memcpy(&x,a,4);memcpy(&y,b,4);unsigned maximum{};for(unsigned shift:{0u,10u,20u})maximum=std::max(maximum,unsigned(std::abs(int((x>>shift)&1023)-int((y>>shift)&1023))));return {maximum,maximum<=4&&(x>>30)==(y>>30)};}
    unsigned maximum{};for(unsigned i=0;i<bytes;++i)maximum=std::max(maximum,unsigned(std::abs(int(a[i])-int(b[i]))));const bool eight=format==DXGI_FORMAT_R8G8B8A8_TYPELESS||format==DXGI_FORMAT_R8G8B8A8_UNORM||format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||format==DXGI_FORMAT_B8G8R8A8_TYPELESS||format==DXGI_FORMAT_B8G8R8A8_UNORM||format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;return {maximum,maximum==0||(eight&&maximum<=1)};
}
}
