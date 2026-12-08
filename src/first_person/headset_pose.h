#pragma once
#include "src/first_person/first_person.h"
#include <unordered_map>
namespace fp {
inline Matrix rotation_fraction(const Matrix& m,float fraction){
    if(!usable_transform(m)||!std::isfinite(fraction)||fraction<0||fraction>1)throw std::runtime_error("invalid headset rotation");
    for(int i=0;i<3;++i)for(int j=0;j<3;++j){float d{};for(int k=0;k<3;++k)d+=m[i*4+k]*m[j*4+k];if(std::abs(d-(i==j?1.f:0.f))>.002f)throw std::runtime_error("nonrigid headset rotation");}
    Vec3 a{m[0],m[1],m[2]},b{m[4],m[5],m[6]},c{m[8],m[9],m[10]};
    if(dot(cross(a,b),c)<.998f)throw std::runtime_error("reflected headset rotation");

    float x{},y{},z{},w{},trace=m[0]+m[5]+m[10];
    if(trace>0){float s=2*std::sqrt(trace+1);w=s/4;x=(m[6]-m[9])/s;y=(m[8]-m[2])/s;z=(m[1]-m[4])/s;}
    else if(m[0]>m[5]&&m[0]>m[10]){float s=2*std::sqrt(1+m[0]-m[5]-m[10]);w=(m[6]-m[9])/s;x=s/4;y=(m[4]+m[1])/s;z=(m[8]+m[2])/s;}
    else if(m[5]>m[10]){float s=2*std::sqrt(1+m[5]-m[0]-m[10]);w=(m[8]-m[2])/s;x=(m[4]+m[1])/s;y=s/4;z=(m[9]+m[6])/s;}
    else{float s=2*std::sqrt(1+m[10]-m[0]-m[5]);w=(m[1]-m[4])/s;x=(m[8]+m[2])/s;y=(m[9]+m[6])/s;z=s/4;}
    float n=std::sqrt(x*x+y*y+z*z+w*w);x/=n;y/=n;z/=n;w/=n;
    if(w<0){x=-x;y=-y;z=-z;w=-w;}
    const float length=std::sqrt(x*x+y*y+z*z);
    if(length<1e-6f||fraction==0)return identity();
    return axis_rotation({x/length,y/length,z/length},2*std::atan2(length,w)*fraction);
}
struct HeadsetPoseDeltas {Matrix neck,head;};
inline HeadsetPoseDeltas headset_pose_deltas(const Matrix& neck,const Matrix& head,const Look& base,const Matrix& localRotation,float neckShare){
    if(!usable_transform(neck)||!usable_transform(head))throw std::runtime_error("invalid headset rig");
    const auto basis=camera_world({},base.yaw,base.pitch),inverseBasis=rigid_inverse(basis);
    auto pivot=[](Vec3 p,const Matrix& r){return multiply(multiply(translation(p),r),translation(p*-1));};
    auto neckRotation=multiply(multiply(basis,rotation_fraction(localRotation,neckShare)),inverseBasis);
    auto neckTurn=pivot(position(neck),neckRotation);
    auto headRotation=multiply(multiply(basis,rotation_fraction(localRotation,1-neckShare)),inverseBasis);
    auto headTurn=pivot(position(multiply(neckTurn,head)),headRotation);
    return {neckTurn,multiply(headTurn,neckTurn)};
}

class HeadsetPoseHistory {
    struct Entry {uintptr_t parent{};Matrix base{},posed{};};
    std::unordered_map<uintptr_t,Entry> entries_;
public:
    Matrix neutral(uintptr_t node,uintptr_t parent,const Matrix& current)const{
        auto it=entries_.find(node);return it!=entries_.end()&&it->second.parent==parent&&it->second.posed==current?it->second.base:current;
    }
    void record(uintptr_t node,uintptr_t parent,const Matrix& base,const Matrix& posed){entries_[node]={parent,base,posed};}
    void clear(){entries_.clear();}
};
}
