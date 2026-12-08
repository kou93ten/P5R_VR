#include "src/game/camera/api.h"
#include "src/renderer/shared/camera_interop.h"
#include "src/game/native_camera_patch.h"
#ifdef P5R_VISIBILITY_TIGHT_CULLING
#include "src/game/camera/culling.h"
#endif
#include "src/renderer/shared/live_camera_source.h"
#include "src/renderer/shared/diagnostics.h"
#include "src/game/runtime/exact_guard.h"
#include "third_party/minhook/include/MinHook.h"
#include <intrin.h>
#include <atomic>
#include <mutex>
#include <optional>
using namespace p5rvr;
extern "C" {std::atomic<uint32_t> P5RVisibilityActive{};void* P5RVisibilityOriginalRestore{};void P5RVisibilityRestoreBridge();}
namespace {
camera_interop::Host* interop{};
HMODULE self{};std::atomic<bool> started{},ready{};
using Build=uintptr_t(*)(void*,void*);Build original{};camera_driver::Set inheritedSet{};
std::mutex requestMutex;camera_driver::Request desired;ULONGLONG requestedAt{};
std::atomic<bool> tightCulling{true};
std::atomic<uint64_t> count{},appliedCount{};
struct Call{Call* previous{};void* source{};void* output{};std::optional<NativeCameraPatch> patch;uint64_t sequence{};bool restoredEarly{};};
thread_local Call* current{};
bool owned(void* node,void*& source){uintptr_t primary{},camera{};if(!safe_copy(&primary,reinterpret_cast<void*>(game_base+0x252e3b0),8)||primary!=reinterpret_cast<uintptr_t>(node)||!safe_copy(&camera,static_cast<unsigned char*>(node)+0x10,8)||!camera)return false;source=reinterpret_cast<void*>(camera);MEMORY_BASIC_INFORMATION m{};if(!VirtualQuery(source,&m,sizeof(m))||m.State!=MEM_COMMIT||m.Protect&(PAGE_GUARD|PAGE_NOACCESS))return false;const auto p=m.Protect&255;return (p==PAGE_READWRITE||p==PAGE_WRITECOPY||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY)&&camera+NativeCameraPatch::sourceBytes<=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;}
uintptr_t build_native(void* node,void* output){
    void* source{};const bool primary=owned(node,source);const auto n=count.fetch_add(1)+1;
    if(n<=3||n%600==0)log("VISIBILITY secondary_calls=%llu node=%p output=%p source=%p primary=%u caller=%p thread=%lu",static_cast<unsigned long long>(n),node,output,source,primary,_ReturnAddress(),GetCurrentThreadId());
    camera_driver::Request request;{std::lock_guard lock(requestMutex);request=desired;if(GetTickCount64()-requestedAt>1500)request.enabled=0;}
    if(!request.enabled||!primary)return original(node,output);
    Call call;call.previous=current;call.source=source;call.output=output;call.sequence=request.sequence;
    try{float clips[2];if(!safe_copy(clips,static_cast<unsigned char*>(source)+0x1a0,8))throw std::runtime_error("visibility source clip read");auto nativeDelta=request.headViewDelta;
#ifdef P5R_VISIBILITY_TIGHT_CULLING
        CullingFrustum coverage;const auto plan=camera_driver::culling_plan(request,clips[0],clips[1],tightCulling);coverage=plan.frustum;nativeDelta=plan.delta;
#else
        auto coverage=stereo_culling(request.head,request.eyes,clips[0],clips[1],request.unitsPerMeter,request.translationGuardMeters,request.angularGuard);
#endif

        const float horizontal=std::max(-coverage.fov.left,coverage.fov.right),vertical=std::max(-coverage.fov.down,coverage.fov.up);coverage.fov={-horizontal,horizontal,-vertical,vertical};
        std::array<unsigned char,NativeCameraPatch::sourceBytes> snapshot{};if(!safe_copy(snapshot.data(),source,snapshot.size()))throw std::runtime_error("Visibility source read");const auto parent=read_camera_parent(snapshot);
        call.patch.emplace(std::span(static_cast<unsigned char*>(source),NativeCameraPatch::sourceBytes),nativeDelta,coverage.fov,coverage.nearZ,coverage.farZ,parent?&*parent:nullptr);
    }catch(const std::exception& e){if(n%120==1)log("VISIBILITY skipped reason=%s",e.what());return original(node,output);}
    current=&call;uintptr_t result{};try{result=original(node,output);}catch(...){call.patch.reset();current=call.previous;throw;}call.patch.reset();current=call.previous;
    const auto applied=appliedCount.fetch_add(1)+1;if(applied<=3||applied%120==0)log("VISIBILITY tracked_builds=%llu sequence=%llu restored_before_callbacks=%u source=%p output=%p",static_cast<unsigned long long>(applied),static_cast<unsigned long long>(call.sequence),call.restoredEarly,source,output);return result;
}
uintptr_t build(void* node,void* output){if(auto client=camera_interop::client(interop))return client->visibility(node,output);return build_native(node,output);}
}
extern "C" void P5RVisibilityRestore(void* output,void* source)noexcept{auto* c=current;if(c&&c->output==output&&c->source==source){c->patch.reset();c->restoredEarly=true;}if(auto client=camera_interop::client(interop))client->restoreVisibility(output,source);}
extern "C" __declspec(dllexport) DWORD WINAPI P5RSetTrackedVisibility(const camera_driver::Request* input){camera_driver::Request request;if(!ready.load()||!safe_copy(&request,input,sizeof(request))||request.size!=sizeof(request)||request.abi!=camera_driver::version||request.enabled>1||request.reserved||request.padding||request.predicted>1||request.stereo!=request.enabled)return ERROR_INVALID_PARAMETER;
    if(request.enabled){try{(void)tracked_pose(request.head,request.unitsPerMeter);gfd::inverse(request.headViewDelta);for(const auto& eye:request.eyes){(void)tracked_pose(eye.pose,request.unitsPerMeter);(void)projection(eye.fov,.1f,100,DepthRange::OpenGL);}if(request.predicted){(void)tracked_pose(request.predictedHead,request.unitsPerMeter);for(const auto& eye:request.predictedEyes){(void)tracked_pose(eye.pose,request.unitsPerMeter);(void)projection(eye.fov,.1f,100,DepthRange::OpenGL);}}}catch(...){return ERROR_INVALID_PARAMETER;}}
    if(inheritedSet&&inheritedSet(&request)!=0)return ERROR_INVALID_PARAMETER;
    {std::lock_guard lock(requestMutex);desired=request;requestedAt=GetTickCount64();}P5RVisibilityActive.store(interop?1u:request.enabled);return 0;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
    if(started.exchange(true))return 0;if(!init_log(self)||!validated_host())return 1;
#ifdef P5R_VISIBILITY_TIGHT_CULLING
    const auto ini=module_dir()/L"visibility4.ini";auto setting=[&](const wchar_t* key){wchar_t value[1024]{};GetPrivateProfileStringW(L"Bridge",key,L"",value,1024,ini.c_str());return std::wstring(value);};
    if(!setting(L"ChainedModule").empty()){
        if(exact_guard::integer(setting(L"Pid"))!=GetCurrentProcessId())return 20;
        const auto old=GetModuleHandleW(setting(L"ChainedModule").c_str());wchar_t path[32768]{};if(!old||!GetModuleFileNameW(old,path,32768)||exact_guard::sha(path)!=setting(L"ChainedSha256"))return 21;
        auto site=[&](const wchar_t* name){const std::wstring key=name;const auto address=reinterpret_cast<uintptr_t>(old)+exact_guard::integer(setting((key+L"Rva").c_str()));return exact_guard::matches(old,address,setting((key+L"Prefix").c_str()))?reinterpret_cast<void*>(address):nullptr;};
        if(!safe_copy(&original,reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(old)+exact_guard::integer(setting(L"NativeBuilderDataRva"))),sizeof(original))||!original)return 22;
        unsigned char prefix[16]{};if(!safe_copy(prefix,reinterpret_cast<void*>(original),16))return 22;std::wstring actual;constexpr wchar_t hex[]=L"0123456789abcdef";for(auto b:prefix){actual+=hex[b>>4];actual+=hex[b&15];}if(actual!=setting(L"NativeBuilderPrefix"))return 22;
        inheritedSet=reinterpret_cast<camera_driver::Set>(GetProcAddress(old,"P5RSetTrackedVisibility"));if(!inheritedSet)return 23;
        HMODULE pin{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pin)||MH_Initialize()!=MH_OK)return 24;
        void* ignored[2]{};const std::array<void*,2> targets{site(L"Builder"),site(L"Restore")};const std::array<void*,2> detours{reinterpret_cast<void*>(&build),reinterpret_cast<void*>(&P5RVisibilityRestore)};
        unsigned created{};for(unsigned i=0;i<2;++i){if(!targets[i]||MH_CreateHook(targets[i],detours[i],&ignored[i])!=MH_OK){for(unsigned n=0;n<created;++n)MH_RemoveHook(targets[n]);return 25;}++created;}
        for(auto target:targets)if(MH_QueueEnableHook(target)!=MH_OK)return 26;if(MH_ApplyQueued()!=MH_OK)return 27;
        ready=true;log("VISIBILITY ready strategy=TIGHT_STEREO_ENVELOPE native_restore_bridge=INHERITED");return 0;
    }
#endif
    const auto game=GetModuleHandleW(nullptr);const auto target=game_base+0x15567b0,restore=game_base+0x155706d;
    if(!exact_guard::matches(game,target,L"488bc4555356574156488da868fdffff")||!exact_guard::matches(game,restore,L"e8aeeec2fef30f117424484c8d45e0f3"))return 2;
    HMODULE pin{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pin)||MH_Initialize()!=MH_OK)return 3;
    auto status=MH_CreateHook(reinterpret_cast<void*>(target),reinterpret_cast<void*>(&build),reinterpret_cast<void**>(&original));if(status!=MH_OK){log("VISIBILITY create entry=%s",MH_StatusToString(status));return 4;}
    status=MH_CreateHook(reinterpret_cast<void*>(restore),reinterpret_cast<void*>(&P5RVisibilityRestoreBridge),&P5RVisibilityOriginalRestore);if(status!=MH_OK){MH_RemoveHook(reinterpret_cast<void*>(target));log("VISIBILITY create restore=%s",MH_StatusToString(status));return 5;}
    if(MH_QueueEnableHook(reinterpret_cast<void*>(target))!=MH_OK||MH_QueueEnableHook(reinterpret_cast<void*>(restore))!=MH_OK||MH_ApplyQueued()!=MH_OK)return 6;interop=camera_interop::find();if(interop){interop->visibility=&build_native;interop->ready.fetch_or(4,std::memory_order_release);P5RVisibilityActive=1;}ready.store(true);log("VISIBILITY ready secondary_native_path=0x15567b0 scalar_frustum_rebuild=YES writes=DISABLED_UNTIL_TRACKED_REQUEST restore=AFTER_FINAL_SOURCE_INPUT_READ_BEFORE_CALLBACKS");return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RSetCullingStrategy(const uint32_t* input){uint32_t value{};if(!safe_copy(&value,input,sizeof(value))||value>1)return ERROR_INVALID_PARAMETER;tightCulling=value!=0;return 0;}
