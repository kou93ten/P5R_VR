#pragma once
#include <cstdint>
#include <filesystem>
#include <windows.h>
#include "src/frame_generation/frame_generation_backend.h"

namespace p5rvr {
enum class RenderUpscaler : uint32_t { Native, DLSS, FSR31 };
enum class RenderDlssQuality : uint32_t { Quality, Balanced, Performance, UltraPerformance, DLAA };
enum class RenderDlssPreset : uint32_t { Default, J, K, L, M };
enum class RenderFsrQuality : uint32_t { NativeAA, Quality, Balanced, Performance, UltraPerformance };
enum class RenderUiAnchor : uint32_t { GameCamera, Head };

struct LaunchRenderSettings {
    uint32_t size{sizeof(LaunchRenderSettings)}, abi{10};
    uint32_t vrEnabled{1};
    uint32_t openxrRenderPercent{70};
    RenderUpscaler upscaler{RenderUpscaler::Native};
    RenderDlssQuality dlssQuality{RenderDlssQuality::Quality};
    RenderDlssPreset dlssPreset{RenderDlssPreset::Default};
    RenderFsrQuality fsrQuality{RenderFsrQuality::Balanced};
    uint32_t fsrSharpening{1};
    float fsrSharpness{.2f};
    RenderUiAnchor uiAnchor{RenderUiAnchor::GameCamera};
    uint32_t recenterKey{VK_F2};
    uint32_t alternateEyeRendering{};
    uint32_t alternateEyeBlackFrames{};
    uint32_t monoStereoToggleKey{VK_F3};
    uint32_t experimentalFgEnabled{},experimentalFgMultiplier{2},experimentalFgAutoGameFrameLimit{1};
    uint32_t experimentalFgInvalid{};
    FrameGenerationBackend experimentalFgBackend{FrameGenerationBackend::DLSS};
};
uint32_t read_mono_stereo_toggle_key(const std::filesystem::path&);
LaunchRenderSettings read_launch_render_settings(const std::filesystem::path&);
using GetLaunchRenderSettings = DWORD(WINAPI*)(LaunchRenderSettings*);
}
