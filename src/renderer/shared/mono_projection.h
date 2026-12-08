#pragma once
#include "src/renderer/shared/vr_math.h"
namespace p5rvr {

inline Fov mono_projection_fov(const Pose& head,const std::array<Pose,2>& poses,const std::array<Fov,2>& fovs){
 auto normalized=[](std::array<float,4> q){float n{};for(auto v:q)n+=v*v;if(!std::isfinite(n)||n<1e-12f)throw std::invalid_argument("Invalid mono view orientation");n=1/std::sqrt(n);for(auto& v:q)v*=n;return q;};
 auto h=normalized(head.orientation);for(unsigned i=0;i<3;++i)h[i]=-h[i];
 float left=INFINITY,right=-INFINITY,down=INFINITY,up=-INFINITY;
 for(unsigned eye=0;eye<2;++eye){auto e=normalized(poses[eye].orientation);std::array<float,4> q{h[3]*e[0]+h[0]*e[3]+h[1]*e[2]-h[2]*e[1],h[3]*e[1]-h[0]*e[2]+h[1]*e[3]+h[2]*e[0],h[3]*e[2]+h[0]*e[1]-h[1]*e[0]+h[2]*e[3],h[3]*e[3]-h[0]*e[0]-h[1]*e[1]-h[2]*e[2]};
  const auto& f=fovs[eye];(void)projection(f,.1f,100.f,DepthRange::D3D);
  for(float x:{std::tan(f.left),std::tan(f.right)})for(float y:{std::tan(f.down),std::tan(f.up)}){
   const std::array<float,3> v{x,y,-1};const std::array<float,3> t{2*(q[1]*v[2]-q[2]*v[1]),2*(q[2]*v[0]-q[0]*v[2]),2*(q[0]*v[1]-q[1]*v[0])};const std::array<float,3> r{v[0]+q[3]*t[0]+q[1]*t[2]-q[2]*t[1],v[1]+q[3]*t[1]+q[2]*t[0]-q[0]*t[2],v[2]+q[3]*t[2]+q[0]*t[1]-q[1]*t[0]};
   if(!(r[2]<-1e-5f))throw std::invalid_argument("Mono frusta exceed one perspective image");const float sx=r[0]/-r[2],sy=r[1]/-r[2];left=std::min(left,sx);right=std::max(right,sx);down=std::min(down,sy);up=std::max(up,sy);
  }
 }
 return {std::atan(left),std::atan(right),std::atan(down),std::atan(up)};
}
}
