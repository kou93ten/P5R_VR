#pragma once
#include "src/settings/launch_render_settings.h"
#include "src/upscaling/dlss_settings.h"
#include "src/upscaling/fsr_settings.h"

namespace p5rvr {
inline DlssPreferences dlss_preferences(const LaunchRenderSettings& settings) {
    DlssPreferences result;result.enabled=settings.upscaler==RenderUpscaler::DLSS;
    constexpr DlssD3D11::Quality quality[]{DlssD3D11::Quality::Quality,DlssD3D11::Quality::Balanced,DlssD3D11::Quality::Performance,DlssD3D11::Quality::UltraPerformance,DlssD3D11::Quality::DLAA};
    constexpr DlssD3D11::Preset preset[]{DlssD3D11::Preset::Default,DlssD3D11::Preset::J,DlssD3D11::Preset::K,DlssD3D11::Preset::L,DlssD3D11::Preset::M};
    result.options.quality=quality[uint32_t(settings.dlssQuality)];result.options.preset=preset[uint32_t(settings.dlssPreset)];return result;
}
inline FsrPreferences fsr_preferences(const LaunchRenderSettings& settings) {
    FsrPreferences result;result.enabled=settings.upscaler==RenderUpscaler::FSR31;
    constexpr FsrD3D11::Quality quality[]{FsrD3D11::Quality::NativeAA,FsrD3D11::Quality::Quality,FsrD3D11::Quality::Balanced,FsrD3D11::Quality::Performance,FsrD3D11::Quality::UltraPerformance};
    result.options.quality=quality[uint32_t(settings.fsrQuality)];result.options.sharpening=settings.fsrSharpening!=0;result.options.sharpness=settings.fsrSharpness;return result;
}
}
