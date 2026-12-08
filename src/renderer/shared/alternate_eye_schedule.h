#pragma once
#include <cstdint>
namespace p5rvr {

class AlternateEyeSchedule {
public:
    explicit AlternateEyeSchedule(bool enabled=false):enabled_(enabled){}
    uint32_t mask(bool refresh=false,bool blackFrames=false)const{return !enabled_||(!blackFrames&&(!primed_||refresh))?3u:1u<<next_;}
    void commit(uint32_t mask){if(!enabled_)return;primed_=true;next_=mask==3?0u:mask==1?1u:0u;}
    void invalidate(){primed_=false;next_=0;}
    bool enabled()const{return enabled_;}
private:
    bool enabled_{},primed_{};uint32_t next_{};
};
}
