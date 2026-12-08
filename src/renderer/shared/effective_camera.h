#pragma once
#include "src/game/gfd_camera.h"
#include <cstring>
#include <numbers>
namespace p5rvr {
inline gfd::Rows camera_rows(const unsigned char* bytes) {
    Matrix columns;std::memcpy(columns.data(),bytes,64);gfd::Rows result{};
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)result[r*4+c]=columns[c*4+r];
    return result;
}

inline gfd::Rows effective_camera_view(const gfd::Rows& local,const gfd::Rows* parent,float rollDegrees) {
    if(!std::isfinite(rollDegrees))throw std::invalid_argument("Nonfinite camera roll");
    auto view=parent?gfd::multiply(local,gfd::inverse(*parent)):local;
    if(rollDegrees!=0){const float angle=rollDegrees*std::numbers::pi_v<float>/180;
        auto roll=gfd::identity();roll[0]=roll[5]=std::cos(angle);roll[1]=-std::sin(angle);roll[4]=std::sin(angle);view=gfd::multiply(roll,view);}
    return view;
}
}
