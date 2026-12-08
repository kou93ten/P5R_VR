#pragma once
#include "src/upscaling/dlss_d3d11.h"
namespace p5rvr {
struct DlssPreferences {
  bool enabled{};
  DlssD3D11::Options options;
};

DlssPreferences read_dlss_preferences(const std::filesystem::path &ini);
}
