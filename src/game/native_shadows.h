#pragma once
#include <cstdint>
namespace p5rvr {
bool install_native_shadows();
struct NativeShadowStats {
    uint32_t size{sizeof(NativeShadowStats)},enabled{};
    uint64_t fits{},adjusted{},qualityRestored{};
    float sourceFov{},sourceAspect{},packetFov{},packetAspect{};
    uint32_t selectedQuality{},resolution{};
};
NativeShadowStats native_shadow_stats();
bool stop_native_shadows();
}
