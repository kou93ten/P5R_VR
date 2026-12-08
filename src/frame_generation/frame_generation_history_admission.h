#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
namespace p5rvr {

struct FrameGenerationHistoryAdmission {
    bool requested{},hardFault{},xr{},anchored{},monoscopic{},alternating{},panel{},ending{},stopping{};
    uint32_t requestedMultiplier{2};
    bool enabled()const noexcept{return requested&&!hardFault&&xr&&anchored&&!monoscopic&&!alternating&&!panel&&!ending&&!stopping&&requestedMultiplier>1;}
};

class FrameGenerationHistoryRecovery {
    uint64_t retryAfter_{};unsigned failures_{};
public:
    bool ready(uint64_t now)const noexcept{return now>=retryAfter_;}
    uint64_t failed(uint64_t now)noexcept{
        const uint64_t delay=std::min<uint64_t>(30000,2000ull<<std::min(failures_,4u));
        retryAfter_=now>std::numeric_limits<uint64_t>::max()-delay?std::numeric_limits<uint64_t>::max():now+delay;
        failures_=std::min(failures_+1,5u);return delay;
    }
    void healthy(uint64_t completeFrames)noexcept{if(completeFrames>=120)reset();}
    void reset()noexcept{retryAfter_=0;failures_=0;}
};
}
