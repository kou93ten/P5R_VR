#pragma once
#include <array>
#include <span>
#include <cstdint>
namespace p5rvr {
struct HookFootprint {void* address{};std::array<unsigned char,16> bytes{};};

template<class Read>bool owns_hook_entries(std::span<const HookFootprint> entries,Read read){
    for(const auto& entry:entries){std::array<unsigned char,16> now{};if(!read(entry.address,now.data(),now.size())||now!=entry.bytes)return false;}
    return true;
}
}
