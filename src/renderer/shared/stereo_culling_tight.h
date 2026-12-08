#pragma once
#include "src/renderer/shared/stereo_culling.h"
#include <algorithm>
#include <array>
#include <span>

namespace p5rvr {
struct StereoCullingEnvelope {
    CullingFrustum frustum;
    float apexBack{};
    gfd::Rows native_delta(const gfd::Rows& headDelta)const{
        auto offset=gfd::identity();offset[11]=-apexBack;
        return gfd::multiply(offset,headDelta);
    }
};

inline double culling_rotated_support(const std::array<double,3>& p,const std::array<double,3>& n,double guard){
    const auto dot=p[0]*n[0]+p[1]*n[1]+p[2]*n[2];
    const auto radius=std::sqrt(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]);
    if(radius==0)return 0;
    if(dot>=radius*std::cos(guard))return radius;
    return dot*std::cos(guard)+std::sqrt(std::max(0.,radius*radius-dot*dot))*std::sin(guard);
}

inline StereoCullingEnvelope tight_stereo_culling(const Pose& head,std::span<const CullingEye> eyes,
    float nearZ,float farZ,float unitsPerMeter,float translationGuardMeters=.02f,float angularGuard=.052359878f){
    if(!(std::isfinite(nearZ)&&std::isfinite(farZ)&&nearZ>0&&farZ>nearZ&&
        std::isfinite(translationGuardMeters)&&translationGuardMeters>=0&&
        std::isfinite(angularGuard)&&angularGuard>=0&&angularGuard<.35f))throw std::invalid_argument("Invalid tight culling bounds");
    const auto inverseHead=gfd::inverse(tracked_pose(head,unitsPerMeter));
    if(eyes.empty()||eyes.size()>4)throw std::invalid_argument("Invalid culling eye count");
    std::array<gfd::Rows,4> transforms;double horizontal{},vertical{};
    for(unsigned eye=0;eye<eyes.size();++eye){
        (void)projection(eyes[eye].fov,nearZ,farZ,DepthRange::OpenGL);
        transforms[eye]=gfd::multiply(inverseHead,tracked_pose(eyes[eye].pose,unitsPerMeter));
        const auto& m=transforms[eye];
        for(double x:{std::tan(double(eyes[eye].fov.left)),std::tan(double(eyes[eye].fov.right))})
        for(double y:{std::tan(double(eyes[eye].fov.down)),std::tan(double(eyes[eye].fov.up))}){
            const std::array<double,3> ray{m[0]*x+m[1]*y-m[2],m[4]*x+m[5]*y-m[6],m[8]*x+m[9]*y-m[10]};
            const auto radius=std::sqrt(ray[0]*ray[0]+ray[1]*ray[1]+ray[2]*ray[2]);
            const auto h=std::sqrt(ray[0]*ray[0]+ray[2]*ray[2]),v=std::sqrt(ray[1]*ray[1]+ray[2]*ray[2]);
            horizontal=std::max(horizontal,std::abs(std::atan2(ray[0],-ray[2]))+std::asin(std::clamp(std::sin(double(angularGuard))*radius/h,0.,1.)));
            vertical=std::max(vertical,std::abs(std::atan2(ray[1],-ray[2]))+std::asin(std::clamp(std::sin(double(angularGuard))*radius/v,0.,1.)));
        }
    }

    horizontal+=.00001;vertical+=.00001;
    if(!(horizontal>0&&vertical>0&&std::isfinite(horizontal)&&std::isfinite(vertical)))throw std::invalid_argument("Invalid tight optical envelope");

    horizontal=std::min(horizontal,1.55);vertical=std::min(vertical,1.55);
    const auto sh=std::sin(horizontal),ch=std::cos(horizontal),sv=std::sin(vertical),cv=std::cos(vertical);
    const std::array<std::array<double,3>,4> normals{{{ch,0,sh},{-ch,0,sh},{0,cv,sv},{0,-cv,sv}}};
    const double guard=double(translationGuardMeters)*unitsPerMeter;
    double back{},farthest{};
    for(unsigned eye=0;eye<eyes.size();++eye){const auto& m=transforms[eye];
        for(double depth:{double(nearZ),double(farZ)})
        for(double x:{std::tan(double(eyes[eye].fov.left)),std::tan(double(eyes[eye].fov.right))})
        for(double y:{std::tan(double(eyes[eye].fov.down)),std::tan(double(eyes[eye].fov.up))})
        for(double dx:{-guard,guard})for(double dy:{-guard,guard})for(double dz:{-guard,guard}){
            const std::array<double,3> p{m[0]*x*depth+m[1]*y*depth-m[2]*depth+m[3]+dx,m[4]*x*depth+m[5]*y*depth-m[6]*depth+m[7]+dy,m[8]*x*depth+m[9]*y*depth-m[10]*depth+m[11]+dz};
            for(unsigned side=0;side<4;++side)back=std::max(back,culling_rotated_support(p,normals[side],angularGuard)/(side<2?sh:sv));
            back=std::max(back,double(nearZ)+culling_rotated_support(p,{0,0,1},angularGuard));
            farthest=std::max(farthest,culling_rotated_support(p,{0,0,-1},angularGuard));
        }
    }

    const double quantum=double(unitsPerMeter)*.001;
    back=std::ceil((std::max(0.,back)+quantum*.01)/quantum)*quantum;
    StereoCullingEnvelope result{{{float(-horizontal),float(horizontal),float(-vertical),float(vertical)},nearZ,float((farthest+back)*1.00001)},float(back)};
    (void)projection(result.frustum.fov,result.frustum.nearZ,result.frustum.farZ,DepthRange::OpenGL);return result;
}
}
