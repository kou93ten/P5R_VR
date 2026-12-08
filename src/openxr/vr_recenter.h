#pragma once
#include "src/openxr/tracked_camera.h"

namespace p5rvr {
class RecenterPress {
public:
    bool update(bool down){const bool pressed=down&&!down_;down_=down;return pressed;}
    void reset(bool down=false){down_=down;}
private:
    bool down_{};
};

class RuntimeRecenter {
    uint64_t generation_{};
public:
    bool update(uint64_t generation){if(generation==generation_)return false;generation_=generation;return generation!=0;}
    void reset(){generation_=0;}
};

inline Pose recentered_anchor(const Pose& head,const Pose& previous={}){
    const auto pose=tracked_pose(head,1);
    const auto old=tracked_pose(previous,1);
    const float horizontal=pose[2]*pose[2]+pose[10]*pose[10];
    const float yaw=horizontal>1e-6f?std::atan2(pose[2],pose[10]):std::atan2(old[2],old[10]);
    return {{0,std::sin(yaw*.5f),0,std::cos(yaw*.5f)},head.position};
}
}
