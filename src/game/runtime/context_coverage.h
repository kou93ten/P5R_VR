#pragma once
#include <cstdint>
namespace protected_bridge {
inline constexpr unsigned variantCount=8;
inline constexpr unsigned observedSlots[]={7,8,9,11,12,13,14,15,16,17,18,19,20,21,24,25,33,34,35,36,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,57,58,67,68,69,71,110,115,116,117,118,119,123,124,132,133};
struct Coverage {
    uintptr_t accepted[134][variantCount]{};
    unsigned count[134]{};
    bool add(unsigned slot,uintptr_t address){
        if(slot>=134||!address||count[slot]>=variantCount||accepts(slot,address))return false;
        accepted[slot][count[slot]++]=address;return true;
    }
    bool accepts(unsigned slot,uintptr_t address)const{
        if(slot>=134)return false;
        for(unsigned i=0;i<count[slot];++i)if(accepted[slot][i]==address)return true;
        return false;
    }
    template<class Missing>bool check(void*const* methods,Missing missing)const{
        bool complete=true;
        for(const auto slot:observedSlots)if(!accepts(slot,reinterpret_cast<uintptr_t>(methods[slot]))){complete=false;missing(slot,methods[slot]);}
        return complete;
    }
};
}
