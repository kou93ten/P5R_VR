#pragma once
#include "src/frame_generation/frame_generation_settings.h"
#include <cmath>
#include <stdexcept>
#include <algorithm>
namespace p5rvr {

struct ExperimentalFrameGeneration {
    bool enabled{},autoGameFrameLimit{true};
    uint32_t multiplier{2};
};
struct FrameGenerationSceneAdmission {
    bool graph{},uiOnly{},perspectiveCanvas{},lateUi{},motionSource{},panel{},recenter{},monoscopic{},alternating{},retainedWorld{};
    enum class Blocker {None,NoGraph,Panel,UiOnly,PerspectiveCanvas,Recenter,Mono,Alternating,LateUi,Motion};
    Blocker blocker()const noexcept{
        if(!graph)return Blocker::NoGraph;if(!retainedWorld){if(panel)return Blocker::Panel;if(uiOnly)return Blocker::UiOnly;if(perspectiveCanvas)return Blocker::PerspectiveCanvas;}if(recenter)return Blocker::Recenter;if(monoscopic)return Blocker::Mono;if(alternating)return Blocker::Alternating;if(!lateUi)return Blocker::LateUi;if(!motionSource)return Blocker::Motion;return Blocker::None;
    }
    static const char* reason(Blocker value)noexcept{switch(value){case Blocker::None:return "READY";case Blocker::NoGraph:return "NO_GRAPH";case Blocker::Panel:return "IMAGE_PANEL";case Blocker::UiOnly:return "UI_ONLY";case Blocker::PerspectiveCanvas:return "PERSPECTIVE_CANVAS";case Blocker::Recenter:return "RECENTER";case Blocker::Mono:return "MONOSCOPIC";case Blocker::Alternating:return "ALTERNATING_EYES";case Blocker::LateUi:return "LATE_UI_UNPROVEN";case Blocker::Motion:return "MOTION_SOURCE_UNAVAILABLE";}return "UNKNOWN";}
    bool eligible()const noexcept{return blocker()==Blocker::None;}
};
inline float frame_generation_base_rate(int64_t displayPeriodNs,uint32_t effectiveMultiplier){
    if(displayPeriodNs<=0||effectiveMultiplier<2)throw std::invalid_argument("FG needs a measured display period and effective multiplier");
    const double rate=1e9/double(displayPeriodNs)/effectiveMultiplier;
    if(!std::isfinite(rate)||rate<1||rate>1000)throw std::invalid_argument("FG base frame rate outside native timer range");
    return float(rate);
}

inline bool frame_generation_delivery_current(int64_t imageTime,int64_t displayTime,int64_t period){
    if(imageTime<=0||displayTime<=0||period<=0)return false;
    return std::abs(static_cast<long double>(imageTime)-displayTime)<=static_cast<long double>(period)/4;
}

inline bool frame_generation_image_usable(int64_t imageTime,int64_t displayTime,int64_t period,uint32_t multiplier,int64_t completionLatenessNs=0,int64_t sourceIntervalNs=0){
    if(imageTime<=0||displayTime<=0||period<=0||multiplier<2||multiplier>6||completionLatenessNs<0)return false;
    const auto age=static_cast<long double>(displayTime)-imageTime;
    return age>=-1000&&age+completionLatenessNs<=std::max(static_cast<long double>(period)*multiplier,static_cast<long double>(sourceIntervalNs));
}
}
