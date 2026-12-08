#pragma once
#include "src/renderer/shared/frame_rate_lease.h"
#include <windows.h>
namespace p5rvr {

class NativeFrameRate {
    FrameRateLease lease_;DWORD owner_{GetCurrentThreadId()};
public:
    bool current(uintptr_t&,float&);
    bool set(uintptr_t,float);
    bool update(bool active,float target=0);
    bool owned()const{return lease_.owned();}
};
}
