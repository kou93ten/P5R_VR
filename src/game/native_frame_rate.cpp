#include "src/game/native_frame_rate.h"
#include "src/renderer/shared/diagnostics.h"
#include <array>
#include <cstring>
namespace p5rvr {
namespace {
constexpr std::array<unsigned char,7> reference{0x48,0x8b,0x0d,0x43,0xe4,0x79,0x02};
constexpr std::array<unsigned char,16> setter{0x40,0x53,0x48,0x83,0xec,0x20,0xf3,0x0f,0x11,0x49,0x14,0x48,0x8b,0xd9,0xf3,0x0f};
bool profile(){std::array<unsigned char,7> a{};std::array<unsigned char,16>b{};return game_base&&safe_copy(a.data(),reinterpret_cast<void*>(game_base+0x1bb42e),a.size())&&a==reference&&safe_copy(b.data(),reinterpret_cast<void*>(game_base+0x124900),b.size())&&b==setter;}
}
bool NativeFrameRate::current(uintptr_t& object,float& cap){
    if(GetCurrentThreadId()!=owner_||!profile()||!safe_copy(&object,reinterpret_cast<void*>(game_base+0x2959878),sizeof(object))||!object)return false;
    return safe_copy(&cap,reinterpret_cast<void*>(object+0x14),sizeof(cap));
}
bool NativeFrameRate::set(uintptr_t object,float cap){
    uintptr_t currentObject{};float currentCap{};if(!current(currentObject,currentCap)||currentObject!=object)return false;
    MEMORY_BASIC_INFORMATION memory{};
    if(!VirtualQuery(reinterpret_cast<void*>(object),&memory,sizeof(memory))||memory.State!=MEM_COMMIT||memory.Protect&(PAGE_GUARD|PAGE_NOACCESS)||reinterpret_cast<uintptr_t>(memory.BaseAddress)+memory.RegionSize<object+0x148)return false;
    const auto protection=memory.Protect&0xff;
    if(protection!=PAGE_READWRITE&&protection!=PAGE_WRITECOPY&&protection!=PAGE_EXECUTE_READWRITE&&protection!=PAGE_EXECUTE_WRITECOPY)return false;
    using Setter=void(*)(void*,float);
    reinterpret_cast<Setter>(game_base+0x124900)(reinterpret_cast<void*>(object),cap);
    return true;
}
bool NativeFrameRate::update(bool active,float target){return lease_.update(*this,active,target);}
}
