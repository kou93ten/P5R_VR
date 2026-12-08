#pragma once
#include "src/upscaling/fsr_d3d11.h"
#include <filesystem>
namespace p5rvr {struct FsrPreferences {bool enabled{};FsrD3D11::Options options;};FsrPreferences read_fsr_preferences(const std::filesystem::path&);}
