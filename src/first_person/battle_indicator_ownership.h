#pragma once
#include <cstdint>
#include <span>
namespace fp::battle_hud {

inline bool heart_sprite_caller(uintptr_t rva) noexcept {
    switch(rva){case 0xabb19d:case 0xabb2cd:case 0xabb5a1:case 0xabb723:case 0xabb89a:return true;default:return false;}
}
inline bool indexed_indicator_owner(uint32_t kind,std::span<const uintptr_t> stack,uintptr_t base) noexcept {
    if(kind==1)return true;
    if(kind!=2)return false;
    for(auto address:stack)if(address>=base&&heart_sprite_caller(address-base))return true;
    return false;
}
}
