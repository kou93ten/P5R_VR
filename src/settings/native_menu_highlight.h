#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace p5rvr::menu {

class NativeMenuHighlight {
    bool initialized_{};
    double from_{}, target_{}, started_{};
    double position(double now) const {
        auto t=std::clamp((now-started_)/80.,0.,1.);
        t=t*t*(3.-2.*t);
        return from_+(target_-from_)*t;
    }
public:
    double sample(size_t physical,double now) {
        const auto row=double(std::min<size_t>(physical,6));
        if(!initialized_||!std::isfinite(now)) {
            initialized_=std::isfinite(now);from_=target_=row;started_=now;
            return row;
        }
        const auto current=position(now);
        if(target_!=row){from_=current;target_=row;started_=now;}
        return current;
    }
};
}
