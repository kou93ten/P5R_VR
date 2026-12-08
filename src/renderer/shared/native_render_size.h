#pragma once
#include "src/renderer/shared/vr_math.h"
#include <array>
#include <cstring>

namespace p5rvr {

struct NativeRenderSizes {
    std::array<Extent,6> groups{};
    bool headset_world(Extent extent) {
        if(!extent.width||!extent.height||extent.width>16384||extent.height>16384)
            throw std::invalid_argument("Native world extent exceeds DX11 limits");
        bool changed{};
        for(unsigned group:{2u,3u,4u}) {
            changed|=groups[group].width!=extent.width||groups[group].height!=extent.height;
            groups[group]=extent;
        }
        return changed;
    }
};
static_assert(sizeof(NativeRenderSizes)==48);
}
