#include "src/game/camera/api.h"
#include "src/renderer/shared/camera_interop.h"
#include "src/renderer/shared/avatar_tracking_api.h"
#include "src/game/native_camera_patch.h"
#include "src/game/native_camera_binding.h"
#ifdef P5R_CAMERA_TIGHT_CULLING
#include "src/game/camera/culling.h"
#endif
#include "src/renderer/shared/live_camera_source.h"
#include "src/renderer/shared/diagnostics.h"
#include "src/game/runtime/exact_guard.h"
#include "third_party/minhook/include/MinHook.h"
#include <atomic>
#include <optional>
#include <mutex>
#include <cstring>
using namespace p5rvr;
#ifndef P5R_CAMERA_SETTINGS
#define P5R_CAMERA_SETTINGS L"camera-driver.ini"
#endif
extern "C" {std::atomic<uint32_t> P5RCameraActive{};void* P5RCameraOriginalBefore{};void* P5RCameraOriginalAfter{};void P5RCameraBeforeBridge();void P5RCameraAfterBridge();}
namespace {
camera_interop::Host* interop{};
HMODULE self{};std::atomic<bool> started{},ready{};
using Builder=void(*)(void*,uint32_t,uint32_t);Builder originalBuilder{};camera_driver::Set inheritedSet{};
std::mutex requestMutex,resultMutex;camera_driver::Request desired;ULONGLONG requestedAt{};
std::atomic<bool> tightCulling{true};
std::array<camera_driver::Applied,128> history{};size_t nextResult{};std::atomic<uint64_t> appliedCount{},skippedCount{};
struct Call {
    Call* previous{};void* source{};uint32_t index{};camera_driver::Request request;
    std::optional<NativeCameraPatch> patch;std::array<unsigned char,NativeCameraPatch::sourceBytes> before{};
    camera_driver::Applied result;bool published{};
};
thread_local Call* current{};
std::wstring setting(const wchar_t* name){wchar_t text[32768]{};GetPrivateProfileStringW(L"Bridge",name,L"",text,32768,(module_dir()/P5R_CAMERA_SETTINGS).c_str());return text;}
bool writable(void* pointer){MEMORY_BASIC_INFORMATION m{};if(!VirtualQuery(pointer,&m,sizeof(m))||m.State!=MEM_COMMIT||m.Protect&(PAGE_GUARD|PAGE_NOACCESS))return false;const auto p=m.Protect&0xff;const auto start=reinterpret_cast<uintptr_t>(pointer),end=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;return (p==PAGE_READWRITE||p==PAGE_WRITECOPY||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY)&&start<=end&&NativeCameraPatch::sourceBytes<=end-start;}
bool primary(void* source,uint32_t index){uintptr_t node{},camera{};return safe_copy(&node,reinterpret_cast<void*>(game_base+0x252e3b0),8)&&node&&safe_copy(&camera,reinterpret_cast<void*>(node+0x10),8)&&primary_camera_binding(reinterpret_cast<uintptr_t>(source),index,camera);}
uintptr_t packet(uint32_t index){uint32_t slot{};uintptr_t result{};if(index>=2||!safe_copy(&slot,reinterpret_cast<void*>(game_base+0x2530ea4),4)||slot>=2||!safe_copy(&result,reinterpret_cast<void*>(game_base+0x252ef18+(size_t(slot)*2+index)*8),8))return 0;return result;}
gfd::Rows native_rows(const unsigned char* raw){gfd::Rows out{};float columns[16];memcpy(columns,raw,64);for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)out[r*4+c]=columns[c*4+r];return out;}
bool restored(const Call& call){std::array<unsigned char,NativeCameraPatch::sourceBytes> after{};return safe_copy(after.data(),call.source,after.size())&&!memcmp(after.data()+8,call.before.data()+8,8)&&!memcmp(after.data()+0x20,call.before.data()+0x20,128)&&!memcmp(after.data()+0x1a0,call.before.data()+0x1a0,24);}
void publish(Call& call){call.result.sourceRestored=restored(call);call.result.valid&=call.result.sourceRestored;if(!call.result.valid)return;std::lock_guard lock(resultMutex);history[nextResult++%history.size()]=call.result;}
void builder(void* source,uint32_t index,uint32_t flags){
    camera_driver::Request request;{std::lock_guard lock(requestMutex);request=desired;if(GetTickCount64()-requestedAt>1500)request.enabled=0;}
    if(!request.enabled||!primary(source,index)){originalBuilder(source,index,flags);return;}
    Call call;call.previous=current;call.source=source;call.index=index;call.request=request;current=&call;
    try{originalBuilder(source,index,flags);}catch(...){call.patch.reset();current=call.previous;throw;}
    call.patch.reset();current=call.previous;if(!call.published)publish(call);
}
bool copy_out(void* output,const void* data,SIZE_T bytes){SIZE_T written{};return WriteProcessMemory(GetCurrentProcess(),output,data,bytes,&written)&&written==bytes;}
}
extern "C" void P5RCameraBefore(void* source,uint64_t index)noexcept{
    if(auto client=camera_interop::client(interop))client->before(source,index);
    auto* call=current;if(!call||call->source!=source||call->index!=index||call->patch)return;
    try{
        if(!writable(source)||!safe_copy(call->before.data(),source,call->before.size()))throw std::runtime_error("source camera is not owned writable storage");
        auto fov=call->request.centerFov;float nearOverride{},farOverride{};auto nativeDelta=call->request.headViewDelta;
        if(call->request.stereo){float clips[2];memcpy(clips,call->before.data()+0x1a0,8);
#ifdef P5R_CAMERA_TIGHT_CULLING
            CullingFrustum coverage;const auto plan=camera_driver::culling_plan(call->request,clips[0],clips[1],tightCulling);coverage=plan.frustum;nativeDelta=plan.delta;
#else
            const auto coverage=stereo_culling(call->request.head,call->request.eyes,clips[0],clips[1],call->request.unitsPerMeter,call->request.translationGuardMeters,call->request.angularGuard);
#endif
            fov=coverage.fov;nearOverride=coverage.nearZ;farOverride=coverage.farZ;}
        const auto parent=read_camera_parent(call->before);
        call->patch.emplace(std::span(static_cast<unsigned char*>(source),NativeCameraPatch::sourceBytes),nativeDelta,fov,nearOverride,farOverride,parent?&*parent:nullptr);
        auto& result=call->result;result.sequence=call->request.sequence;result.source=reinterpret_cast<uintptr_t>(source);result.thread=GetCurrentThreadId();result.packet=packet(call->index);result.baseView=call->patch->base_view();result.view=call->patch->view();result.projection=call->patch->projection();result.headViewDelta=nativeDelta;result.nearZ=call->patch->near_z();result.farZ=call->patch->far_z();
    }catch(const std::exception& e){call->patch.reset();if(skippedCount.fetch_add(1)%120==0)log("CAMERA_DRIVER skipped reason=%s source=%p index=%llu",e.what(),source,static_cast<unsigned long long>(index));}catch(...){call->patch.reset();}
}
extern "C" void P5RCameraAfter(void* source,uint64_t index)noexcept{
    auto* call=current;
    const bool tracked=call&&call->source==source&&call->index==index&&call->patch.has_value();
    struct Notify {void* source;uint64_t index;Call* call;bool tracked;~Notify(){if(auto client=camera_interop::client(interop))client->after(source,index,tracked,tracked&&call->result.valid&&call->result.sourceRestored);}} notify{source,index,call,tracked};
    if(!tracked)return;
    try{std::array<unsigned char,0x160> data{};const auto expectedView=gfd::columns(call->result.view),expectedProjection=gfd::columns(call->result.projection);const auto address=packet(call->index);const bool valid=address&&address==call->result.packet&&safe_copy(data.data(),reinterpret_cast<void*>(address),data.size())&&!memcmp(data.data()+0x40,expectedView.data(),64)&&!memcmp(data.data()+0xc0,expectedProjection.data(),64);
        std::array<unsigned char,0xf0> visibility{};call->result.visibilityChanged=safe_copy(visibility.data(),static_cast<unsigned char*>(source)+0xb0,visibility.size())&&memcmp(visibility.data(),call->before.data()+0xb0,visibility.size())!=0;LARGE_INTEGER qpc{};QueryPerformanceCounter(&qpc);call->result.qpc=qpc.QuadPart;call->result.valid=valid;call->patch.reset();call->result.sourceRestored=restored(*call);
        const auto count=appliedCount.fetch_add(1)+1;if(count<=3||count%120==0)log("CAMERA_DRIVER applied=%llu sequence=%llu packet_verified=%u base_restored=%u visibility_changed=%u source=%p packet=%p thread=%lu buffer_index=%llu",static_cast<unsigned long long>(count),static_cast<unsigned long long>(call->result.sequence),valid,call->result.sourceRestored,call->result.visibilityChanged,source,reinterpret_cast<void*>(address),call->result.thread,static_cast<unsigned long long>(index));
        publish(*call);call->published=true;
    }catch(...){call->patch.reset();call->result.valid=0;}
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RSetTrackedCamera(const camera_driver::Request* input){if(!ready.load())return ERROR_NOT_READY;camera_driver::Request request;if(!safe_copy(&request,input,sizeof(request))||request.size!=sizeof(request)||request.abi!=camera_driver::version||request.enabled>1||request.reserved||request.stereo>1||request.predicted>1||request.padding)return ERROR_INVALID_PARAMETER;
    if(request.enabled){try{if(request.stereo){(void)tracked_pose(request.head,request.unitsPerMeter);for(const auto& eye:request.eyes){(void)tracked_pose(eye.pose,request.unitsPerMeter);(void)projection(eye.fov,.1f,100,DepthRange::OpenGL);}if(request.predicted){(void)tracked_pose(request.predictedHead,request.unitsPerMeter);for(const auto& eye:request.predictedEyes){(void)tracked_pose(eye.pose,request.unitsPerMeter);(void)projection(eye.fov,.1f,100,DepthRange::OpenGL);}}}else (void)projection(request.centerFov,.1f,100,DepthRange::OpenGL);for(float v:request.headViewDelta)if(!std::isfinite(v))return ERROR_INVALID_PARAMETER;gfd::inverse(request.headViewDelta);}catch(...){return ERROR_INVALID_PARAMETER;}}
    if(inheritedSet&&inheritedSet(&request)!=0)return ERROR_INVALID_PARAMETER;
    {std::lock_guard lock(requestMutex);desired=request;requestedAt=GetTickCount64();}P5RCameraActive.store(interop?1u:request.enabled,std::memory_order_release);return 0;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCameraGetApplied(camera_driver::Applied* output){camera_driver::Applied header;if(!safe_copy(&header,output,sizeof(header))||header.size!=sizeof(header)||header.abi!=camera_driver::version)return ERROR_INVALID_PARAMETER;camera_driver::Applied result;{std::lock_guard lock(resultMutex);if(nextResult)result=history[(nextResult-1)%history.size()];}return copy_out(output,&result,sizeof(result))?0:ERROR_INVALID_PARAMETER;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCameraFindApplied(camera_driver::Lookup* output){camera_driver::Lookup query;if(!safe_copy(&query,output,sizeof(query))||query.size!=sizeof(query)||query.abi!=camera_driver::version)return ERROR_INVALID_PARAMETER;query.result={};{std::lock_guard lock(resultMutex);for(const auto& candidate:history)if(candidate.valid&&candidate.view==query.view){if(query.result.valid&&query.result.headViewDelta!=candidate.headViewDelta){query.result={};break;}if(!query.result.valid||candidate.qpc>query.result.qpc)query.result=candidate;}}return copy_out(output,&query,sizeof(query))?0:ERROR_INVALID_PARAMETER;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
    if(started.exchange(true))return 0;if(!init_log(self)||!validated_host()||exact_guard::integer(setting(L"Pid"))!=GetCurrentProcessId())return 1;
#ifdef P5R_CAMERA_TIGHT_CULLING
    if(!setting(L"ChainedModule").empty()){
        const auto old=GetModuleHandleW(setting(L"ChainedModule").c_str());wchar_t path[32768]{};
        if(!old||!GetModuleFileNameW(old,path,32768)||exact_guard::sha(path)!=setting(L"ChainedSha256"))return 20;
        auto site=[&](const wchar_t* name){const std::wstring key=name;const auto address=reinterpret_cast<uintptr_t>(old)+exact_guard::integer(setting((key+L"Rva").c_str()));return exact_guard::matches(old,address,setting((key+L"Prefix").c_str()))?reinterpret_cast<void*>(address):nullptr;};
        auto data=reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(old)+exact_guard::integer(setting(L"NativeBuilderDataRva")));
        if(!safe_copy(&originalBuilder,data,sizeof(originalBuilder))||!originalBuilder)return 21;
        unsigned char prefix[16]{};if(!safe_copy(prefix,reinterpret_cast<void*>(originalBuilder),16))return 21;std::wstring actual;constexpr wchar_t hex[]=L"0123456789abcdef";for(auto b:prefix){actual+=hex[b>>4];actual+=hex[b&15];}if(actual!=setting(L"NativeBuilderPrefix"))return 21;
        inheritedSet=reinterpret_cast<camera_driver::Set>(GetProcAddress(old,"P5RSetTrackedCamera"));if(!inheritedSet)return 22;
        void* originals[3]{};const std::array<void*,3> targets{site(L"Builder"),site(L"Before"),site(L"After")};const std::array<void*,3> detours{reinterpret_cast<void*>(&builder),reinterpret_cast<void*>(&P5RCameraBefore),reinterpret_cast<void*>(&P5RCameraAfter)};
        HMODULE pin{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pin)||MH_Initialize()!=MH_OK)return 23;
        unsigned created{};for(unsigned i=0;i<3;++i){if(!targets[i]||MH_CreateHook(targets[i],detours[i],&originals[i])!=MH_OK){for(unsigned n=0;n<created;++n)MH_RemoveHook(targets[n]);return 24;}++created;}
        for(auto target:targets)if(MH_QueueEnableHook(target)!=MH_OK)return 25;if(MH_ApplyQueued()!=MH_OK)return 26;
        ready=true;log("CAMERA_DRIVER ready strategy=TIGHT_STEREO_ENVELOPE native_bridges=INHERITED rendered_eye_offset=COMPENSATED");return 0;
    }
#endif
    const auto core=GetModuleHandleW(setting(L"BuilderModule").c_str());wchar_t path[32768]{};if(!core||!GetModuleFileNameW(core,path,32768)||exact_guard::sha(path)!=setting(L"BuilderSha256"))return 2;const auto target=reinterpret_cast<uintptr_t>(core)+exact_guard::integer(setting(L"BuilderRva"));if(!exact_guard::matches(core,target,setting(L"BuilderPrefix")))return 3;
    uintptr_t before=game_base+0x1b1cc3,after=game_base+0x1b250d;const auto game=GetModuleHandleW(nullptr);
#ifdef P5R_CAMERA_CHAINED
    auto chained_target=[&](const std::wstring& key){const auto module=GetModuleHandleW(setting((key+L"Module").c_str()).c_str());wchar_t file[32768]{};const auto address=reinterpret_cast<uintptr_t>(module)+exact_guard::integer(setting((key+L"Rva").c_str()));return module&&GetModuleFileNameW(module,file,32768)&&exact_guard::sha(file)==setting((key+L"Sha256").c_str())&&exact_guard::matches(module,address,setting((key+L"Prefix").c_str()))?address:uintptr_t{};};
    before=chained_target(L"Before");after=chained_target(L"After");const auto enableOld=chained_target(L"EnableOld");if(!before||!after||!enableOld)return 4;
    if(!exact_guard::matches(game,game_base+0x1b1cc3,setting(L"NativeBeforePrefix"))||!exact_guard::matches(game,game_base+0x1b250d,setting(L"NativeAfterPrefix")))return 4;
#else
    if(!exact_guard::matches(game,before,setting(L"BeforePrefix"))||!exact_guard::matches(game,after,setting(L"AfterPrefix")))return 4;
#endif
    if(!exact_guard::matches(game,game_base+0x1ef610,setting(L"VisibilityPrefix")))return 4;
    HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pinned)||MH_Initialize()!=MH_OK)return 5;
    struct Hook{void* target;void* detour;void** original;};Hook hooks[]={{reinterpret_cast<void*>(target),reinterpret_cast<void*>(&builder),reinterpret_cast<void**>(&originalBuilder)},{reinterpret_cast<void*>(before),reinterpret_cast<void*>(&P5RCameraBeforeBridge),&P5RCameraOriginalBefore},{reinterpret_cast<void*>(after),reinterpret_cast<void*>(&P5RCameraAfterBridge),&P5RCameraOriginalAfter}};size_t created{};
    for(const auto& hook:hooks){const auto status=MH_CreateHook(hook.target,hook.detour,hook.original);log("CAMERA_DRIVER hook_create index=%llu target=%p detour=%p status=%s",static_cast<unsigned long long>(created),hook.target,hook.detour,MH_StatusToString(status));if(status!=MH_OK){for(size_t n=0;n<created;++n)MH_RemoveHook(hooks[n].target);return 6;}++created;}for(const auto& hook:hooks)if(MH_QueueEnableHook(hook.target)!=MH_OK)return 7;if(MH_ApplyQueued()!=MH_OK)return 8;
#ifdef P5R_CAMERA_CHAINED

    const auto old=GetModuleHandleW(L"P5R_CameraDriver4.dll");const auto disableRequest=reinterpret_cast<camera_driver::Set>(GetProcAddress(old,"P5RSetTrackedCamera"));camera_driver::Request off;
    if(!disableRequest||disableRequest(&off)!=0||reinterpret_cast<MH_STATUS(WINAPI*)(LPVOID)>(enableOld)(MH_ALL_HOOKS)!=MH_OK)return 9;
#endif
    interop=camera_interop::find();if(interop){interop->ready.fetch_or(2,std::memory_order_release);P5RCameraActive=1;}
    ready.store(true);
    log("CAMERA_DRIVER ready hooks=3 input_writes=DISABLED_UNTIL_TRACKED_REQUEST phase=AFTER_NATIVE_CAMERA_SYNC source_fields=SCOPED_RESTORE visibility=NATIVE_BUILDER request_expiry_ms=1500 stick_control=BASE_CAMERA");return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCameraReady(void*){return ready.load();}
extern "C" __declspec(dllexport) DWORD WINAPI P5RSetCullingStrategy(const uint32_t* input){uint32_t value{};if(!safe_copy(&value,input,sizeof(value))||value>1)return ERROR_INVALID_PARAMETER;tightCulling=value!=0;return 0;}

extern "C" __declspec(dllexport) DWORD WINAPI P5RCameraGetAvatarTracking(camera_interop::AvatarTracking* output){
    camera_interop::AvatarTracking query;if(!safe_copy(&query,output,sizeof(query))||query.size!=sizeof(query)||query.abi!=1)return ERROR_INVALID_PARAMETER;
    camera_driver::Request request;ULONGLONG updated{};{std::lock_guard lock(requestMutex);request=desired;updated=requestedAt;}
    camera_interop::AvatarTracking result;
    if(ready.load()&&request.enabled&&GetTickCount64()-updated<=1500){
        try{auto world=gfd::inverse(request.headViewDelta);world[3]=world[7]=world[11]=0;result.rotation=gfd::columns(world);result.sequence=request.sequence;result.valid=1;}catch(...){return ERROR_INVALID_DATA;}
    }
    return copy_out(output,&result,sizeof(result))?0:ERROR_INVALID_PARAMETER;
}
