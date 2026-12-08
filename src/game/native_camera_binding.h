#pragma once
#include <cstdint>
namespace p5rvr {

inline bool primary_camera_binding(uintptr_t source,uint32_t index,uintptr_t primary){return primary&&source==primary&&index<2;}
}
