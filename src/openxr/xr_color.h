#pragma once
#include <dxgiformat.h>
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
namespace p5rvr {

inline DXGI_FORMAT xr_color_format(std::span<const int64_t> available){
  for(auto format:{DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_B8G8R8A8_UNORM})
    if(std::find(available.begin(),available.end(),int64_t(format))!=available.end())return format;
  throw std::runtime_error("No supported SDR OpenXR color format");
}
}
