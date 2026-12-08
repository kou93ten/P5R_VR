#pragma once
#include "src/game/gfd_camera.h"
#include "src/first_person/battle_hud_api.h"
#include "src/first_person/battle_indicator.h"
#include <optional>
namespace p5rvr {
inline gfd::Rows battle_hud_meters(gfd::Rows view){for(unsigned i:{3u,7u,11u})view[i]/=100.f;return view;}

inline std::optional<gfd::Rows> battle_hud_model(const fp::battle_hud::DrawAnchor& a,const gfd::Rows& headDelta,Fov centerFov){
    if(!a.valid||a.abi!=1||a.size!=sizeof(a)||!std::isfinite(a.width)||!std::isfinite(a.height)||a.width<=0||a.height<=0||!std::isfinite(a.centerX)||!std::isfinite(a.centerY))return {};
    for(auto v:a.cameraPoint)if(!std::isfinite(v))return {};
    for(auto v:headDelta)if(!std::isfinite(v))return {};
    try{
        const auto head=battle_hud_meters(headDelta);const auto inv=gfd::inverse(head);
        std::array<float,3> point{};for(unsigned r=0;r<3;++r)point[r]=head[r*4]*a.cameraPoint[0]/100+head[r*4+1]*a.cameraPoint[1]/100+head[r*4+2]*a.cameraPoint[2]/100+head[r*4+3];
        const auto lens=projection(centerFov,.01f,1000,DepthRange::D3D);

        auto projected=fp::battle_hud::project({1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1},lens,point,a.width,a.height,fp::battle_hud::safe_insets(a.width,a.height));
        if(!projected)return {};
        const auto depth=std::max(-point[2],.05f);
        const float x=(lens[0]*point[0]+lens[8]*point[2])/depth,y=(lens[5]*point[1]+lens[9]*point[2])/depth;
        if(point[2]>=-.05f||std::abs(x)>1||std::abs(y)>1){
            const float z=std::max(depth,2.f);point[2]=-z;
            point[0]=((2*projected->x/a.width-1)+lens[8])*z/lens[0];
            point[1]=((1-2*projected->y/a.height)+lens[9])*z/lens[5];
        }
        const float sx=-point[2]*std::tan(1.22173048f/2),sy=sx*a.height/a.width;
        auto local=gfd::identity();local[0]=sx;local[5]=sy;
        local[3]=point[0]-sx*(2*a.centerX/a.width-1);local[7]=point[1]-sy*(1-2*a.centerY/a.height);local[11]=point[2];
        return gfd::multiply(inv,local);
    }catch(...){return {};}
}
inline gfd::Rows battle_hud_eye(const gfd::Rows& model,const gfd::Rows& eyeDelta,Fov fov){
    const auto lens=projection(fov,.01f,1000,DepthRange::D3D);gfd::Rows rows{};for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)rows[r*4+c]=lens[c*4+r];
    return gfd::multiply(rows,gfd::multiply(battle_hud_meters(eyeDelta),model));
}
}
