#pragma once
#include <array>
#include <cstdint>
#include <windows.h>
namespace fp::battle_hud {

struct DrawAnchor {
    uint32_t size{sizeof(DrawAnchor)},abi{1},valid{},kind{};
    uint64_t sequence{};
    std::array<float,3> cameraPoint{};
    float width{},height{},centerX{},centerY{};
    bool operator==(const DrawAnchor&)const=default;
};
using GetDrawAnchor=DWORD(WINAPI*)(DrawAnchor*);
}
