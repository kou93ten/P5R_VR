#pragma once
#include <windows.h>
#include <array>
#include <cstdint>
namespace p5rvr::camera_interop {

struct AvatarTracking {
    uint32_t size{sizeof(AvatarTracking)},abi{1},valid{},reserved{};
    uint64_t sequence{};
    std::array<float,16> rotation{};
};
using GetAvatarTracking=DWORD(WINAPI*)(AvatarTracking*);
}
