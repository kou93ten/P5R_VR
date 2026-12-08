#include "src/game/native_shadows.h"
#include "src/game/native_shadow_policy.h"
#include "src/renderer/shared/diagnostics.h"
#include "third_party/minhook/include/MinHook.h"
#include <atomic>
#include <cstring>
#include <array>
extern "C" {void* P5RShadowFitOriginal{};void* P5RShadowQualityOriginal{};void P5RShadowFitBridge();void P5RShadowQualityBridge();}
namespace p5rvr {
namespace {
std::atomic<bool> enabled{};
std::atomic<uint64_t> fits{},adjusted{},qualityRestored{};
std::atomic<float> sourceFov{},sourceAspect{},packetFov{},packetAspect{};
std::atomic<uint32_t> selectedQuality{},resolution{};
constexpr uintptr_t fitRva=0x1ce910,qualityRva=0x1a19a0;
bool packet_projection(const void* view,std::array<float,16>& projection){
    std::array<uintptr_t,4> packets{};
    if(!safe_copy(packets.data(),reinterpret_cast<void*>(game_base+0x252ef18),sizeof(packets)))return false;
    for(auto p:packets)if(p&&p<=UINTPTR_MAX-0x100&&reinterpret_cast<uintptr_t>(view)==p+0x40)
        return safe_copy(projection.data(),reinterpret_cast<void*>(p+0xc0),sizeof(projection));
    return false;
}
}
extern "C" void P5RShadowFitAdjust(const void* view,float* fov,float* aspect)noexcept{
    if(!enabled.load(std::memory_order_relaxed))return;
    ++fits;
    std::array<float,16> projection{};
    if(!packet_projection(view,projection))return;
    const auto lens=shadows::packet_lens(projection);if(!lens)return;
    sourceFov=*fov;sourceAspect=*aspect;packetFov=lens->verticalDegrees;packetAspect=lens->aspect;
    if(std::abs(*fov-lens->verticalDegrees)>.0001f||std::abs(*aspect-lens->aspect)>.0001f)++adjusted;
    *fov=lens->verticalDegrees;*aspect=lens->aspect;
}
extern "C" void P5RShadowQualityAdjust()noexcept{
    if(!enabled.load(std::memory_order_relaxed))return;
    uint8_t quality{};uint32_t current{};
    if(!safe_copy(&quality,reinterpret_cast<void*>(game_base+0x28df265),1)||
       !safe_copy(&current,reinterpret_cast<void*>(game_base+0x25307b8),4))return;
    const auto desired=shadows::selected_resolution(quality,current);
    selectedQuality=quality;resolution=desired;
    if(desired==current)return;

    memcpy(reinterpret_cast<void*>(game_base+0x25307b8),&desired,4);++qualityRestored;
}
bool install_native_shadows(){
    if(enabled)return true;
    const std::array<unsigned char,16> fit{0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x78,0x10,0x55,0x48,0x8d,0xa8,0xb8};
    const std::array<unsigned char,16> quality{0x40,0x55,0x53,0x48,0x8d,0x6c,0x24,0xd8,0x48,0x81,0xec,0x28,0x01,0,0,0x80};
    std::array<unsigned char,16> bytes{};
    for(auto [rva,expected]:{std::pair{fitRva,fit},std::pair{qualityRva,quality}})
        if(!safe_copy(bytes.data(),reinterpret_cast<void*>(game_base+rva),bytes.size())||bytes!=expected){log("SHADOWS signature_rejected rva=%llx",rva);return false;}
    const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED)return false;
    auto a=reinterpret_cast<void*>(game_base+fitRva),b=reinterpret_cast<void*>(game_base+qualityRva);
    if(MH_CreateHook(a,reinterpret_cast<void*>(&P5RShadowFitBridge),&P5RShadowFitOriginal)!=MH_OK)return false;
    if(MH_CreateHook(b,reinterpret_cast<void*>(&P5RShadowQualityBridge),&P5RShadowQualityOriginal)!=MH_OK){MH_RemoveHook(a);return false;}
    MH_QueueEnableHook(a);MH_QueueEnableHook(b);
    if(MH_ApplyQueued()!=MH_OK){MH_DisableHook(a);MH_DisableHook(b);MH_RemoveHook(a);MH_RemoveHook(b);return false;}
    enabled=true;log("SHADOWS enabled lens=COMPLETED_CAMERA_PACKET quality=NATIVE_SELECTED rebuild=NATIVE_OWNER_THREAD");return true;
}
NativeShadowStats native_shadow_stats(){return {sizeof(NativeShadowStats),uint32_t(enabled.load()),fits.load(),adjusted.load(),qualityRestored.load(),sourceFov.load(),sourceAspect.load(),packetFov.load(),packetAspect.load(),selectedQuality.load(),resolution.load()};}
bool stop_native_shadows(){
    enabled=false;
    return MH_DisableHook(reinterpret_cast<void*>(game_base+fitRva))==MH_OK&&MH_DisableHook(reinterpret_cast<void*>(game_base+qualityRva))==MH_OK;
}
}
