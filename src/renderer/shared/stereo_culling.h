#pragma once
#include "src/openxr/tracked_camera.h"
#include <limits>
namespace p5rvr {
struct CullingEye {Pose pose;Fov fov;};
struct CullingFrustum {Fov fov;float nearZ{},farZ{};};

inline CullingFrustum stereo_culling(const Pose& head,const std::array<CullingEye,2>& eyes,
    float nearZ,float farZ,float unitsPerMeter,float translationGuardMeters=.02f,float angularGuard=.052359878f){
    if(!(std::isfinite(nearZ)&&std::isfinite(farZ)&&nearZ>0&&farZ>nearZ&&
        std::isfinite(translationGuardMeters)&&translationGuardMeters>=0&&
        std::isfinite(angularGuard)&&angularGuard>=0&&angularGuard<.35f))throw std::invalid_argument("Invalid culling bounds");
    const auto headInverse=gfd::inverse(tracked_pose(head,unitsPerMeter));
    float left=std::numeric_limits<float>::infinity(),right=-left,down=left,up=-left,minDepth=left,maxDepth=right;
    const float guard=translationGuardMeters*unitsPerMeter;
    for(const auto& eye:eyes){
        (void)projection(eye.fov,nearZ,farZ,DepthRange::OpenGL);
        const auto transform=gfd::multiply(headInverse,tracked_pose(eye.pose,unitsPerMeter));
        for(float depth:{nearZ,farZ})for(float x:{std::tan(eye.fov.left),std::tan(eye.fov.right)})for(float y:{std::tan(eye.fov.down),std::tan(eye.fov.up)}){
            const std::array<float,4> point{x*depth,y*depth,-depth,1};std::array<float,3> p{};
            for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)p[r]+=transform[r*4+c]*point[c];

            for(float dx:{-guard,guard})for(float dy:{-guard,guard})for(float dz:{-guard,guard}){
                const float d=-p[2]+dz;
                if(!(std::isfinite(d)&&d>0))throw std::invalid_argument("Stereo culling volume crosses head plane");
                left=std::min(left,std::atan2(p[0]+dx,d));right=std::max(right,std::atan2(p[0]+dx,d));
                down=std::min(down,std::atan2(p[1]+dy,d));up=std::max(up,std::atan2(p[1]+dy,d));
                minDepth=std::min(minDepth,d);maxDepth=std::max(maxDepth,d);
            }
        }
    }

    const float maxX=std::max(std::abs(std::tan(left)),std::abs(std::tan(right)));
    const float maxY=std::max(std::abs(std::tan(down)),std::abs(std::tan(up)));
    const float radiusRatio=std::sqrt(1+maxX*maxX+maxY*maxY);
    const float relative=2*std::sin(angularGuard*.5f)*radiusRatio;
    if(!(relative<1))throw std::invalid_argument("Unbounded culling rotation guard");
    const float l=(std::min(0.f,std::tan(left))-relative)/(1-relative),r=(std::max(0.f,std::tan(right))+relative)/(1-relative);
    const float b=(std::min(0.f,std::tan(down))-relative)/(1-relative),t=(std::max(0.f,std::tan(up))+relative)/(1-relative);
    CullingFrustum result{{std::atan(l),std::atan(r),std::atan(b),std::atan(t)},minDepth*(1-relative)*.9999f,maxDepth*(1+relative)*1.0001f};
    (void)projection(result.fov,result.nearZ,result.farZ,DepthRange::OpenGL);return result;
}
}
