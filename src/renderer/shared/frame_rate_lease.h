#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace p5rvr {

class FrameRateLease {
    uintptr_t object_{};float original_{},written_{};
    static bool same(float a,float b){return std::isfinite(a)&&std::isfinite(b)&&std::abs(a-b)<=.0001f;}
public:
    template<class Backend> bool update(Backend& backend,bool active,float target=0){
        uintptr_t object{};float current{};
        if(!backend.current(object,current)||!object||!std::isfinite(current)||current<0||current>1000){object_=0;return false;}
        if(object_&&object_!=object)object_=0;
        if(!active){
            if(object_&&same(current,written_)){
                if(!backend.set(object_,original_))return false;
            }
            object_=0;return true;
        }
        if(!std::isfinite(target)||target<1||target>1000)return false;
        if(!object_){object_=object;original_=current;written_=current;}
        else if(!same(current,written_))original_=current;
        const bool closeTarget=std::abs(current-target)<=std::max(.0001f,std::abs(target)*.001f);
        if(!closeTarget){
            if(!backend.set(object,target))return false;
        }
        written_=closeTarget?current:target;return true;
    }
    bool owned()const{return object_!=0;}
};
}
