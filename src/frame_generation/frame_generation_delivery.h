#pragma once
#include <cstdint>

namespace p5rvr {

class FrameGenerationDelivery {
    uint32_t outcomes_{},stable_{},generated_{};
public:
    enum class Action { Selected, RealEndpoint, Cooldown };
    void reset(){outcomes_=stable_=generated_=0;}
    Action observe(bool onTime,bool generated){
        outcomes_=((outcomes_<<1)|unsigned(!onTime))&255u;
        stable_=onTime?stable_+unsigned(stable_<8):0;
        generated_=((generated_<<1)|unsigned(onTime&&generated))&255u;
        unsigned failures{};for(auto bits=outcomes_;bits;bits>>=1)failures+=bits&1;
        return failures>=3?Action::Cooldown:onTime?Action::Selected:Action::RealEndpoint;
    }
    bool acquire_cap()const{return stable_>=8&&generated_;}
};
}
