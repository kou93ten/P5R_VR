#pragma once
#include "src/game/gfd_camera.h"
#include <cmath>
namespace p5rvr {

inline bool fg_view_cut(const gfd::Rows& before,const gfd::Rows& after)noexcept{
    for(const auto& matrix:{before,after})for(float v:matrix)if(!std::isfinite(v))return true;
    try{const auto relative=gfd::multiply(after,gfd::inverse(before));return double(relative[3])*relative[3]+double(relative[7])*relative[7]+double(relative[11])*relative[11]>90000.||relative[0]+relative[5]+relative[10]<1.f;}
    catch(...){return true;}
}
}
