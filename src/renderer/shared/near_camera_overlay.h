#pragma once
#include "src/game/gfd_camera.h"
#include <cstring>
namespace p5rvr {

inline bool near_overlay_candidate(const gfd::Rows& clip,float maximumDepth=.2f){
    if(!std::all_of(clip.begin(),clip.end(),[](float v){return std::isfinite(v);}))return false;

    return maximumDepth>0&&maximumDepth<=1;
}
template<class Index>
inline bool near_overlay_references(const gfd::Rows& clip,std::span<const unsigned char> vertices,uint32_t stride,uint32_t offset,uint32_t count,Index index,float maximumDepth=.2f,Extent canvas={}){
    if(!near_overlay_candidate(clip,maximumDepth)||!count||stride<12||offset>vertices.size()||vertices.size()-offset<12)return false;
    const auto capacity=(vertices.size()-offset-12)/stride;
    double lo=INFINITY,hi=-INFINITY,loDepth=INFINITY,hiDepth=-INFINITY,maxAbsX{},maxAbsY{};float minX=INFINITY,maxX=-INFINITY,minY=INFINITY,maxY=-INFINITY;bool any{};
    for(uint32_t i=0;i<count;++i){const int64_t vertex=index(i);if(vertex==-2)continue;if(vertex<0||uint64_t(vertex)>capacity)return false;
        std::array<float,3> v;memcpy(v.data(),vertices.data()+offset+size_t(vertex)*stride,12);std::array<double,4> p{};
        for(uint32_t r=0;r<4;++r)p[r]=double(clip[r*4])*v[0]+double(clip[r*4+1])*v[1]+double(clip[r*4+2])*v[2]+clip[r*4+3];
        if(!std::all_of(p.begin(),p.end(),[](double x){return std::isfinite(x);})||p[3]<=0||p[2]/p[3]<0||p[2]/p[3]>maximumDepth)return false;
        maxAbsX=std::max(maxAbsX,std::abs(p[0]/p[3]));maxAbsY=std::max(maxAbsY,std::abs(p[1]/p[3]));
        any=true;lo=std::min(lo,p[3]);hi=std::max(hi,p[3]);loDepth=std::min(loDepth,p[2]/p[3]);hiDepth=std::max(hiDepth,p[2]/p[3]);const auto x=float(p[0]/p[3]),y=float(p[1]/p[3]);minX=std::min(minX,x);maxX=std::max(maxX,x);minY=std::min(minY,y);maxY=std::max(maxY,y);
    }
    if(!any||maxX<=minX||maxY<=minY)return false;
    if(hi-lo<=std::max(hi,1e-8)*1e-4&&hiDepth-loDepth<=1e-4)return true;

    if(maximumDepth!=1||!canvas.width||!canvas.height||hiDepth-loDepth>1e-3||(hi-lo)*2/(hi+lo)>.002)return false;
    const double relative=(hi-lo)/(hi+lo);
    return maxAbsX*relative*canvas.width*.5<=1&&maxAbsY*relative*canvas.height*.5<=1;
}
inline bool near_overlay_geometry(const gfd::Rows& clip,std::span<const unsigned char> vertices,uint32_t stride,uint32_t offset,uint32_t count,uint32_t start=0,float maximumDepth=.2f,Extent canvas={}){
    return near_overlay_references(clip,vertices,stride,offset,count,[start](uint32_t i){return int64_t(start)+i;},maximumDepth,canvas);
}
inline bool near_overlay_indexed_geometry(const gfd::Rows& clip,std::span<const unsigned char> vertices,uint32_t stride,uint32_t offset,std::span<const unsigned char> indices,uint32_t width,uint32_t count,int32_t base,bool strip=false,float maximumDepth=.2f,Extent canvas={}){
    if((width!=2&&width!=4)||uint64_t(count)*width>indices.size())return false;
    return near_overlay_references(clip,vertices,stride,offset,count,[&](uint32_t i)->int64_t{
        uint32_t value{};memcpy(&value,indices.data()+size_t(i)*width,width);
        if(strip&&value==(width==2?0xffffu:0xffffffffu))return -2;
        const auto vertex=int64_t(value)+base;return vertex<0?-1:vertex;
    },maximumDepth,canvas);
}
}
