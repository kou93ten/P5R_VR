#pragma once
#include <windows.h>
#include <timeapi.h>
#pragma comment(lib,"winmm.lib")
namespace p5rvr {

class RenderTiming {
    bool period_{},policy_{};
    PROCESS_POWER_THROTTLING_STATE previous_{PROCESS_POWER_THROTTLING_CURRENT_VERSION};
public:
    explicit RenderTiming(bool enabled=true) noexcept {
        if(!enabled)return;
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
        if(GetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&previous_,sizeof(previous_))){
            auto desired=previous_;desired.ControlMask|=PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;desired.StateMask&=~PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
            policy_=SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&desired,sizeof(desired))!=FALSE;
        }
#endif
        period_=timeBeginPeriod(1)==TIMERR_NOERROR;
    }
    ~RenderTiming() noexcept {
        if(period_)timeEndPeriod(1);
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
        if(policy_){PROCESS_POWER_THROTTLING_STATE current{PROCESS_POWER_THROTTLING_CURRENT_VERSION};if(GetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&current,sizeof(current))){
            constexpr auto mask=PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
            current.ControlMask=(current.ControlMask&~mask)|(previous_.ControlMask&mask);current.StateMask=(current.StateMask&~mask)|(previous_.StateMask&mask);
            SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&current,sizeof(current));
        }}
#endif
    }
    RenderTiming(const RenderTiming&)=delete;RenderTiming& operator=(const RenderTiming&)=delete;
    bool requested()const noexcept{return period_;}
    bool background_honored()const noexcept{return policy_;}
};
}
