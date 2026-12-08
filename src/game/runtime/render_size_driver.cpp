#include "src/renderer/shared/native_render_size.h"
#include "src/renderer/shared/diagnostics.h"
#include "src/game/runtime/exact_guard.h"
#include "third_party/minhook/include/MinHook.h"
#include <intrin.h>
#include <mutex>
using namespace p5rvr;
namespace p5rvr {std::atomic<bool> capture_enabled{true};}
namespace {
HMODULE self{};std::atomic<bool> started{};std::mutex requestMutex;
struct Request {Extent extent{};uint64_t expires{};};Request requested;
using Query=bool(*)();Query original{};DWORD owner{};bool overridden{},verifyNext{};Extent last{};
constexpr uintptr_t queryRva=0x1f3b30, callerRva=0x1a1a61, tableRva=0x2530ec4, dirtyRva=0x2530f2c;
std::wstring setting(const wchar_t* key){wchar_t value[256]{};GetPrivateProfileStringW(L"WorldSize",key,L"",value,256,(module_dir()/L"render-size-driver.ini").c_str());return value;}
template<class T>T read(uintptr_t address){T value{};if(!safe_copy(&value,reinterpret_cast<void*>(address),sizeof(value)))throw std::runtime_error("Unreadable native size state");return value;}
void inspect(){

    for(unsigned index:{0u,3u,4u,8u,34u,35u,36u}){
        const auto descriptor=game_base+0x2535bc8+32*index;
        const auto slot=read<uintptr_t>(descriptor+24),surface=read<uintptr_t>(slot);
        const auto extent=read<std::array<uint16_t,2>>(surface+0x14);
        const auto group=read<unsigned>(descriptor+4);
        log("WORLD_SIZE_HEADER index=%u group=%u width=%u height=%u",index,group,unsigned(extent[0]),unsigned(extent[1]));
        if(group==2||group==4)if(extent[0]!=last.width||extent[1]!=last.height)throw std::runtime_error("Engine world header differs from requested extent");
        if(group==1){const auto sizes=read<NativeRenderSizes>(game_base+tableRva);if(extent[0]!=sizes.groups[1].width||extent[1]!=sizes.groups[1].height)throw std::runtime_error("Engine fixed UI header changed unexpectedly");}
    }
}
bool query(){
    if(reinterpret_cast<uintptr_t>(_ReturnAddress())!=game_base+callerRva||GetCurrentThreadId()!=owner)return original();
    try{
        if(verifyNext){verifyNext=false;inspect();}
        Request next;{std::lock_guard lock(requestMutex);next=requested;}
        const bool active=next.expires&&GetTickCount64()<next.expires;
        if(overridden&&!active){*reinterpret_cast<unsigned char*>(game_base+dirtyRva)=1;overridden=false;log("WORLD_SIZE restore=CURRENT_NATIVE_WINDOW_AND_USER_SCALE");}

        bool changed=original();
        if(read<unsigned>(game_base+0x2535bc0)!=58)return changed;
        const auto currentSizes=read<NativeRenderSizes>(game_base+tableRva);if(!currentSizes.groups[1].width||!currentSizes.groups[1].height)return changed;
        if(active){auto sizes=currentSizes;
            if(sizes.headset_world(next.extent)){
                for(unsigned group:{2u,3u,4u})memcpy(reinterpret_cast<void*>(game_base+tableRva+group*8),&sizes.groups[group],8);

                changed=original()||changed;last=next.extent;verifyNext=true;
                log("WORLD_SIZE request=%u,%u fixed_ui=%u,%u native_rebuild=%u",last.width,last.height,sizes.groups[1].width,sizes.groups[1].height,unsigned(changed));
            }
            overridden=true;
        }
        return changed;
    }catch(const std::exception& error){
        {std::lock_guard lock(requestMutex);requested={};}

        *reinterpret_cast<unsigned char*>(game_base+dirtyRva)=1;overridden=false;
        log("WORLD_SIZE rejected=%s restoring_native=1",error.what());return original();
    }
}
}

extern "C" __declspec(dllexport) DWORD WINAPI P5RWorldSizeSet(void* input){
    struct PublicRequest{uint32_t bytes,width,height,leaseMs;};PublicRequest value{};
    if(!input||!safe_copy(&value,input,sizeof(value))||value.bytes!=sizeof(value)||value.leaseMs<100||value.leaseMs>60000)return 1;
    try{NativeRenderSizes test;test.headset_world({value.width,value.height});}catch(...){return 2;}
    {std::lock_guard lock(requestMutex);requested={{value.width,value.height},GetTickCount64()+value.leaseMs};}return 0;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RWorldSizeStop(void*){std::lock_guard lock(requestMutex);requested={};return 0;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
    if(started.exchange(true))return 0;if(!init_log(self)||!validated_host()||exact_guard::integer(setting(L"Pid"))!=GetCurrentProcessId())return 1;
    owner=DWORD(exact_guard::integer(setting(L"OwnerThread")));if(!owner)return 2;
    const auto module=GetModuleHandleW(nullptr);const auto target=game_base+queryRva;
    if(!exact_guard::matches(module,target,L"48895c2410574883ec60803debd33302"))return 3;
    const auto sizes=read<NativeRenderSizes>(game_base+tableRva);
    HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pinned))return 6;
    const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return 7;
    if(MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(&query),reinterpret_cast<void**>(&original))!=MH_OK)return 8;
    if(MH_EnableHook(reinterpret_cast<void*>(target))!=MH_OK)return 9;
    log("WORLD_SIZE_DRIVER installed owner=%lu automatic_window_settings=UNCHANGED initial_world=%u,%u fixed_ui=%u,%u",owner,sizes.groups[2].width,sizes.groups[2].height,sizes.groups[1].width,sizes.groups[1].height);return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,void*){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}
