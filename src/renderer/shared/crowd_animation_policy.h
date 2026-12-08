#pragma once
#include <array>
#include <cstdint>
#include <limits>
namespace p5rvr {

constexpr int crowd_animation_interval(int native,unsigned divisor) noexcept {
    if(native<0||divisor<1||divisor>8)return native;
    const auto base=native>0?native:1;
    return base>std::numeric_limits<int>::max()/static_cast<int>(divisor)?native:base*static_cast<int>(divisor);
}
struct CrowdClipIdentity {
    uint32_t mask{};
    std::array<uintptr_t,32> assets{};
    std::array<uint32_t,32> flags{};
    bool operator==(const CrowdClipIdentity&) const=default;
};

constexpr bool reuse_crowd_pose(bool throttled,bool complete,bool stableWeight,
    float delta,const CrowdClipIdentity& previous,const CrowdClipIdentity& now) noexcept {
    return throttled&&complete&&stableWeight&&delta==0.0f&&previous==now;
}
}
