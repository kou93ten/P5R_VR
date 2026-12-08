#pragma once
#include "src/settings/launch_render_settings.h"
#include <mutex>
#include <atomic>

namespace p5rvr {

struct LiveRenderSettings {
    uint32_t size{sizeof(LiveRenderSettings)},abi{1};
    uint64_t revision{};
    LaunchRenderSettings rendering;
    uint32_t uiSamples{1},reserved{};
};
static_assert(sizeof(LiveRenderSettings)==104);
using GetLiveRenderSettings=DWORD(WINAPI*)(LiveRenderSettings*);
struct RenderSettingsChanges {bool output{},history{},ui{},alternating{},frameGeneration{},keys{},mode{};};
inline RenderSettingsChanges render_settings_changes(const LiveRenderSettings& before,const LiveRenderSettings& after){
    const auto& a=before.rendering;const auto& b=after.rendering;RenderSettingsChanges result;
    result.output=a.openxrRenderPercent!=b.openxrRenderPercent;
    result.alternating=a.alternateEyeRendering!=b.alternateEyeRendering||a.alternateEyeBlackFrames!=b.alternateEyeBlackFrames;
    const bool dlss=(a.upscaler==RenderUpscaler::DLSS||b.upscaler==RenderUpscaler::DLSS)&&(a.dlssQuality!=b.dlssQuality||a.dlssPreset!=b.dlssPreset);
    const bool fsr=(a.upscaler==RenderUpscaler::FSR31||b.upscaler==RenderUpscaler::FSR31)&&(a.fsrQuality!=b.fsrQuality||a.fsrSharpening!=b.fsrSharpening||a.fsrSharpness!=b.fsrSharpness);
    result.history=result.output||result.alternating||a.upscaler!=b.upscaler||dlss||fsr;
    result.ui=before.uiSamples!=after.uiSamples||a.uiAnchor!=b.uiAnchor;
    result.keys=a.recenterKey!=b.recenterKey||a.monoStereoToggleKey!=b.monoStereoToggleKey;
    result.frameGeneration=result.history||a.experimentalFgEnabled!=b.experimentalFgEnabled||a.experimentalFgBackend!=b.experimentalFgBackend||a.experimentalFgMultiplier!=b.experimentalFgMultiplier||a.experimentalFgAutoGameFrameLimit!=b.experimentalFgAutoGameFrameLimit;
    result.mode=a.vrEnabled!=b.vrEnabled;return result;
}

class RenderSettingsStore {
    mutable std::mutex mutex_;
    LiveRenderSettings current_;
    std::atomic<uint64_t> revision_{};
public:
    void initialize(const LaunchRenderSettings& rendering,uint32_t uiSamples){
        std::lock_guard lock(mutex_);current_.rendering=rendering;current_.uiSamples=uiSamples;current_.revision=1;revision_.store(1,std::memory_order_release);
    }
    LiveRenderSettings snapshot()const{std::lock_guard lock(mutex_);return current_;}
    uint64_t revision()const noexcept{return revision_.load(std::memory_order_acquire);}

    void publish(const LaunchRenderSettings& rendering,uint32_t uiSamples){
        std::lock_guard lock(mutex_);current_.rendering=rendering;current_.uiSamples=uiSamples;++current_.revision;revision_.store(current_.revision,std::memory_order_release);
    }
};
}
