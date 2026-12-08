#pragma once
#include "src/game/gfd_camera.h"
#include <numbers>
namespace p5rvr {
struct GameCameraInputs {float nearZ,farZ,verticalDegrees,aspect;};

inline bool untracked_game_camera(const gfd::Source& captured,const gfd::Rows& nativeBase,
    GameCameraInputs inputs,float unitsPerMeter=100){
    try{
        if(!(std::isfinite(inputs.verticalDegrees)&&inputs.verticalDegrees>0&&inputs.verticalDegrees<179&&
            std::isfinite(inputs.aspect)&&inputs.aspect>0&&std::isfinite(unitsPerMeter)&&unitsPerMeter>0))return false;
        const float vertical=inputs.verticalDegrees*std::numbers::pi_v<float>/360;
        const float horizontal=std::atan(std::tan(vertical)*inputs.aspect);
        const auto expected=projection({-horizontal,horizontal,-vertical,vertical},inputs.nearZ,inputs.farZ,DepthRange::D3D);

        for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c){const auto at=r*4+c;const float reference=expected[c*4+r],value=captured.projection[at];
            const float tolerance=(at==0||at==2||at==5||at==6)?2e-4f:((at==11)?.02f:.002f);
            if(!std::isfinite(value)||std::abs(value-reference)>tolerance)return false;
        }
        const auto renderedWorld=gfd::inverse(captured.view),baseWorld=gfd::inverse(nativeBase);
        float distanceSquared{};for(unsigned i=0;i<3;++i){const float difference=renderedWorld[i*4+3]-baseWorld[i*4+3];distanceSquared+=difference*difference;}
        if(distanceSquared>std::pow(.1f*unitsPerMeter,2))return false;
        float trace{};for(unsigned r=0;r<3;++r)for(unsigned k=0;k<3;++k)trace+=captured.view[r*4+k]*nativeBase[r*4+k];
        return std::isfinite(trace)&&trace>1+2*std::cos(2*std::numbers::pi_v<float>/180);
    }catch(...){return false;}
}
}
