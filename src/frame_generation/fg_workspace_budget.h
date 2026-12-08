#pragma once
#include "src/renderer/shared/stereo_replay.h"
#include <array>
#include <cstdint>
namespace p5rvr {
struct FgWorkspaceBudget {
    uint64_t renderBytes{},inputBytes{},geometryBytes{};
    bool fits{};
};

inline FgWorkspaceBudget fg_workspace_budget(const std::array<Extent,2>& color,const std::array<Extent,2>& guides,bool asynchronous,bool prefetch,uint64_t available){
    FgWorkspaceBudget result;
    for(unsigned eye=0;eye<2;++eye){
        if(!color[eye].width||!color[eye].height||!guides[eye].width||!guides[eye].height||color[eye].width>16384||color[eye].height>16384||guides[eye].width>16384||guides[eye].height>16384)return result;
        const auto bytes=[](Extent e,uint64_t pixel){return ((uint64_t(e.width)*pixel+255)/256)*256*e.height;};
        const uint64_t rgba=bytes(color[eye],4);
        result.renderBytes+=rgba*(1+unsigned(asynchronous)+unsigned(asynchronous&&prefetch));
        result.inputBytes+=rgba+bytes(guides[eye],4)+bytes(guides[eye],8);
    }
    if(result.renderBytes>=available||result.inputBytes>=available-result.renderBytes)return result;
    result.geometryBytes=available-result.renderBytes-result.inputBytes;
    result.fits=true;return result;
}
}
