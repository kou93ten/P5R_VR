#pragma once
#include "src/game/gfd_camera.h"
namespace p5rvr {

inline gfd::Rows tracked_pose(const Pose& pose,float unitsPerMeter){
    if(!std::isfinite(unitsPerMeter)||unitsPerMeter<=0)throw std::invalid_argument("Invalid world scale");
    const auto& q=pose.orientation;double norm{};for(float v:q){if(!std::isfinite(v))throw std::invalid_argument("Nonfinite orientation");norm+=double(v)*v;}
    if(std::abs(norm-1)>.002)throw std::invalid_argument("Unnormalized orientation");
    const float x=q[0],y=q[1],z=q[2],w=q[3];auto m=gfd::identity();
    m[0]=1-2*(y*y+z*z);m[1]=2*(x*y-z*w);m[2]=2*(x*z+y*w);
    m[4]=2*(x*y+z*w);m[5]=1-2*(x*x+z*z);m[6]=2*(y*z-x*w);
    m[8]=2*(x*z-y*w);m[9]=2*(y*z+x*w);m[10]=1-2*(x*x+y*y);
    for(unsigned i=0;i<3;++i){const float v=pose.position[i]*unitsPerMeter;if(!std::isfinite(v))throw std::invalid_argument("Nonfinite position");m[i*4+3]=v;}return m;
}
inline gfd::Rows tracked_view_delta(const Pose& eye,const Pose& anchor,float unitsPerMeter){
    return gfd::multiply(gfd::inverse(tracked_pose(eye,unitsPerMeter)),tracked_pose(anchor,unitsPerMeter));
}
}
