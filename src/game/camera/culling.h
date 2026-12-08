#pragma once
#include "src/game/camera/api.h"
#include "src/renderer/shared/stereo_culling_tight.h"
namespace p5rvr::camera_driver {
inline Pose culling_midpoint(const Pose& a,const Pose& b){
    Pose out;auto second=b.orientation;float dot{};for(unsigned i=0;i<4;++i)dot+=a.orientation[i]*second[i];
    if(dot<0){for(auto& v:second)v=-v;dot=-dot;}
    const float angle=std::acos(std::clamp(dot,-1.f,1.f));
    const float weight=angle<.001f?.5f:std::sin(angle*.5f)/std::sin(angle);
    float norm{};for(unsigned i=0;i<4;++i){out.orientation[i]=(a.orientation[i]+second[i])*weight;norm+=out.orientation[i]*out.orientation[i];}
    for(auto& v:out.orientation)v/=std::sqrt(norm);
    for(unsigned i=0;i<3;++i)out.position[i]=(a.position[i]+b.position[i])*.5f;
    return out;
}
struct CullingPlan {CullingFrustum frustum;gfd::Rows delta;};
inline CullingPlan culling_plan(const Request& request,float nearZ,float farZ,bool tight){
    if(!tight)return {stereo_culling(request.head,request.eyes,nearZ,farZ,request.unitsPerMeter,request.translationGuardMeters,request.angularGuard),request.headViewDelta};
    auto center=request.head;auto delta=request.headViewDelta;
    std::array<CullingEye,4> eyes{request.eyes[0],request.eyes[1],request.predictedEyes[0],request.predictedEyes[1]};
    if(request.predicted){
        center=culling_midpoint(request.head,request.predictedHead);
        delta=gfd::multiply(gfd::multiply(gfd::inverse(tracked_pose(center,request.unitsPerMeter)),tracked_pose(request.head,request.unitsPerMeter)),delta);
    }
    const auto volume=tight_stereo_culling(center,std::span<const CullingEye>(eyes.data(),request.predicted?4:2),nearZ,farZ,request.unitsPerMeter,request.translationGuardMeters,request.angularGuard);
    return {volume.frustum,volume.native_delta(delta)};
}
}
