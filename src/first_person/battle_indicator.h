#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
namespace fp::battle_hud {
struct Point {float x{},y{};};
struct Insets {float left{},top{},right{},bottom{};};

inline std::optional<Point> project(const std::array<float,16>& view,const std::array<float,16>& projection,
    const std::array<float,3>& world,float width,float height,Insets insets={}) noexcept {
    if(!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0)return {};
    for(auto v:view)if(!std::isfinite(v))return {};
    for(auto v:projection)if(!std::isfinite(v))return {};
    for(auto v:world)if(!std::isfinite(v))return {};
    for(auto v:{insets.left,insets.top,insets.right,insets.bottom})if(!std::isfinite(v)||v<0)return {};
    if(insets.left+insets.right>=width||insets.top+insets.bottom>=height)return {};
    std::array<double,4> eye{},clip{};
    for(unsigned row=0;row<4;++row)eye[row]=double(view[row])*world[0]+double(view[4+row])*world[1]+double(view[8+row])*world[2]+view[12+row];
    for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)clip[row]+=double(projection[col*4+row])*eye[col];
    for(auto v:clip)if(!std::isfinite(v))return {};

    const double divisor=std::max(std::abs(clip[3]),1e-8);
    double x=clip[0]/divisor*width*.5,y=-clip[1]/divisor*height*.5;
    const double cx=width*.5,cy=height*.5;
    if(clip[3]>0&&std::abs(x)<=cx&&std::abs(y)<=cy)return Point{float(cx+x),float(cy+y)};
    const double l=cx-insets.left,r=cx-insets.right,t=cy-insets.top,b=cy-insets.bottom;
    if(l<=0||r<=0||t<=0||b<=0)return {};
    double ratio=std::max(x>=0?x/r:-x/l,y>=0?y/b:-y/t);
    if(clip[3]<=0&&ratio<1){if(ratio<1e-8){x=0;y=b;ratio=1;}else{x/=ratio;y/=ratio;ratio=1;}}
    if(clip[3]>0){x=std::clamp(x,-l,r);y=std::clamp(y,-t,b);}
    else if(ratio>1){x/=ratio;y/=ratio;}
    return Point{float(cx+x),float(cy+y)};
}

inline Insets safe_insets(float width,float height) noexcept {
    return {width*(100.f/1920),height*(100.f/1080),width*(150.f/1920),height*(150.f/1080)};
}
inline constexpr bool indicator_caller(uintptr_t returnRva) noexcept {return returnRva==0xaf3af4||returnRva==0xab6a08;}
}
