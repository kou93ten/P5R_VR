#include "src/renderer/shared/diagnostics.h"
#include "src/settings/launch_render_settings.h"
#include "third_party/minhook/include/MinHook.h"
#include <atomic>
#include <array>
#include <cstring>
#include <mutex>
using namespace p5rvr;
extern "C" {
std::atomic<uint32_t> P5RCrowdActive{},P5RCrowdPercent{25};
alignas(8) std::atomic<uint64_t> P5RCrowdRequested{},P5RCrowdGenerated{},P5RCrowdCalls{};
void* P5RCrowdResumeA{};void* P5RCrowdResumeB{};
void P5RCrowdBridgeA();void P5RCrowdBridgeB();
}
namespace {
HMODULE self{};std::atomic<bool> started{};
std::mutex startupMutex;
constexpr std::array<uintptr_t,2> sites{0x1078f59,0x107abd5};
constexpr std::array<unsigned char,8> expected{0x41,0x0f,0xb6,0x45,0x02,0x89,0x45,0x04};
void* originals[2]{};
bool vr_enabled(){auto core=GetModuleHandleW(L"P5R_VR.dll");auto get=core?reinterpret_cast<GetLaunchRenderSettings>(GetProcAddress(core,"P5RVrGetLaunchRenderSettings")):nullptr;LaunchRenderSettings settings;return get&&get(&settings)==ERROR_SUCCESS&&settings.vrEnabled;}
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdStatus(void*){
    log("CROWD_DENSITY active=%u percent=%u calls=%llu requested=%llu generated=%llu scope=BACKGROUND_CROWD_ONLY",P5RCrowdActive.load(),P5RCrowdPercent.load(),P5RCrowdCalls.load(),P5RCrowdRequested.load(),P5RCrowdGenerated.load());return 0;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdEnable(void*){P5RCrowdActive=started&&vr_enabled();return P5RCrowdStatus(nullptr);}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdDisable(void*){P5RCrowdActive=0;return P5RCrowdStatus(nullptr);}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdSetDensity(const uint32_t* input){
    uint32_t percent{};if(!input||!safe_copy(&percent,input,sizeof(percent))||percent<1||percent>100)return ERROR_INVALID_PARAMETER;
    P5RCrowdPercent.store(percent);P5RCrowdActive=started&&vr_enabled();return ERROR_SUCCESS;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrStopCapture(void*){return P5RCrowdDisable(nullptr);}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
    std::lock_guard lock(startupMutex);if(started)return P5RCrowdEnable(nullptr);if(!init_log(self)||!validated_host())return ERROR_BAD_EXE_FORMAT;
    auto core=GetModuleHandleW(L"P5R_VR.dll");wchar_t path[32768]{};
    if(!core||!GetModuleFileNameW(core,path,32768)||!vr_enabled())return ERROR_NOT_READY;
    const auto ini=std::filesystem::path(path).parent_path()/L"P5R_VR.ini";
    const auto percent=GetPrivateProfileIntW(L"Performance",L"CrowdDensityPercent",25,ini.c_str());
    if(percent<1||percent>100)return ERROR_INVALID_PARAMETER;P5RCrowdPercent=percent;
    for(auto rva:sites){std::array<unsigned char,8> actual{};if(!safe_copy(actual.data(),reinterpret_cast<void*>(game_base+rva),actual.size())||actual!=expected)return ERROR_REVISION_MISMATCH;}
    const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED)return ERROR_DLL_INIT_FAILED;
    void* detours[]{reinterpret_cast<void*>(&P5RCrowdBridgeA),reinterpret_cast<void*>(&P5RCrowdBridgeB)};
    for(size_t i=0;i<sites.size();++i)if(MH_CreateHook(reinterpret_cast<void*>(game_base+sites[i]),detours[i],&originals[i])!=MH_OK){for(size_t j=0;j<i;++j)MH_RemoveHook(reinterpret_cast<void*>(game_base+sites[j]));return ERROR_INVALID_FUNCTION;}
    P5RCrowdResumeA=reinterpret_cast<void*>(game_base+sites[0]+5);P5RCrowdResumeB=reinterpret_cast<void*>(game_base+sites[1]+5);
    HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pinned)){for(auto rva:sites)MH_RemoveHook(reinterpret_cast<void*>(game_base+rva));return ERROR_DLL_INIT_FAILED;}
    const auto rollback=[&]{for(auto rva:sites)MH_QueueDisableHook(reinterpret_cast<void*>(game_base+rva));MH_ApplyQueued();for(auto rva:sites)MH_DisableHook(reinterpret_cast<void*>(game_base+rva));for(auto rva:sites)MH_RemoveHook(reinterpret_cast<void*>(game_base+rva));};
    for(auto rva:sites)if(MH_QueueEnableHook(reinterpret_cast<void*>(game_base+rva))!=MH_OK){rollback();return ERROR_INVALID_FUNCTION;}
    if(MH_ApplyQueued()!=MH_OK){rollback();return ERROR_INVALID_FUNCTION;}

    for(auto rva:sites){unsigned char store[3]{};if(!safe_copy(store,reinterpret_cast<void*>(game_base+rva+5),3)||memcmp(store,expected.data()+5,3)){P5RCrowdActive=0;for(auto site:sites)MH_DisableHook(reinterpret_cast<void*>(game_base+site));for(auto site:sites)MH_RemoveHook(reinterpret_cast<void*>(game_base+site));return ERROR_REVISION_MISMATCH;}}
    started=true;P5RCrowdActive=1;log("CROWD_DENSITY installed sites=1078f59,107abd5 percent=%u generation=BEFORE_ALLOCATION vr_only=1",percent);return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}
