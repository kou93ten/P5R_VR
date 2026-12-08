#include "src/renderer/shared/diagnostics.h"
#include "src/settings/launch_render_settings.h"
#include "src/renderer/shared/crowd_animation_policy.h"
#include "third_party/minhook/include/MinHook.h"
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
using namespace p5rvr;
namespace {
HMODULE self{};std::mutex startupMutex,registryMutex;
std::atomic<bool> started{},enabled{};
std::atomic<unsigned> divisor{1};
std::atomic<uint64_t> registered{},updates{},evaluations{},reused{},identityFallbacks{},retirements{};
using UnitUpdate=void(*)(void*,const void*,uintptr_t,float,float);
using UnitDestroy=void(*)(void*);
using ModelUpdate=void(*)(void*,float);
using Evaluate=void(*)(void*,float,uint32_t);
UnitUpdate originalUnit{};UnitDestroy originalDestroy{};ModelUpdate originalModel{};Evaluate originalEvaluate{};
struct State {uintptr_t unit{},instance{},handle{},model{},parent{},hierarchy{},controller{},lastPose{};bool valid{},managed{};CrowdClipIdentity clip;};
std::unordered_map<uintptr_t,std::shared_ptr<State>> models;
template<class T> bool read(uintptr_t p,T& value){return safe_copy(&value,reinterpret_cast<void*>(p),sizeof(value));}
bool vr_enabled(){auto core=GetModuleHandleW(L"P5R_VR.dll");auto get=core?reinterpret_cast<GetLaunchRenderSettings>(GetProcAddress(core,"P5RVrGetLaunchRenderSettings")):nullptr;LaunchRenderSettings s;return get&&get(&s)==ERROR_SUCCESS&&s.vrEnabled;}
void enroll(void* unit){
    const auto u=reinterpret_cast<uintptr_t>(unit);uint32_t flags{},count{};uintptr_t instances{};
    if(!read(u,flags)||!(flags&4)||!read(u+4,count)||count>255||!read(u+0x60,instances)||!instances)return;
    using GetModel=uintptr_t(*)(uintptr_t);
    auto get=reinterpret_cast<GetModel>(game_base+0x1552440);
    for(unsigned i=0;i<count;++i)for(auto part:{8u,16u}){
        uintptr_t handle{};const auto instance=instances+i*0x130;
        if(!read(instance+part,handle)||!handle)continue;
        auto model=get(handle);uint32_t type{};uintptr_t parent{},hierarchy{},controller{};
        if(!model||!read(model,type)||type!=2||!read(model+8,parent)||!read(model+0x28,hierarchy)||!read(model+0x70,controller)||!controller)continue;
        std::lock_guard lock(registryMutex);auto it=models.find(model);
        if(it!=models.end()&&it->second->unit==u&&it->second->instance==instance&&it->second->handle==handle&&it->second->controller==controller)continue;
        auto state=std::make_shared<State>();state->unit=u;state->instance=instance;state->handle=handle;state->model=model;state->parent=parent;state->hierarchy=hierarchy;state->controller=controller;models[model]=std::move(state);++registered;
    }
}
void unit_update(void* u,const void* position,uintptr_t reserved,float distance,float dt){
    try{enroll(u);}catch(const std::bad_alloc&){enabled=false;}
    originalUnit(u,position,reserved,distance,dt);
}
void destroy(void* u){
    {std::lock_guard lock(registryMutex);for(auto it=models.begin();it!=models.end();)if(it->second->unit==reinterpret_cast<uintptr_t>(u)){it=models.erase(it);++retirements;}else ++it;}
    originalDestroy(u);
}
struct Context {State* state{};bool throttled{};float catchup{};Context* previous{};};
thread_local Context* context{};
bool clip_identity(uintptr_t pose,CrowdClipIdentity& out,bool& weight){
    weight=true;if(!read(pose+0x400,out.mask)||!out.mask)return false;
    for(unsigned i=0;i<32;++i)if(out.mask&(1u<<i)){
        const auto row=pose+i*32;float w{};
        if(!read(row,out.flags[i])||!read(row+8,out.assets[i])||!read(row+0x14,w)||!std::isfinite(w))return false;
        weight=weight&&w==1.0f;
    }
    return true;
}
void evaluate(void* pose,float dt,uint32_t channels){
    auto c=context;
    if(!c||channels!=0xe){originalEvaluate(pose,dt,channels);return;}
    dt+=c->catchup;c->catchup=0;
    CrowdClipIdentity current;bool weight{};
    const bool known=clip_identity(reinterpret_cast<uintptr_t>(pose),current,weight);
    if(known&&c->state->lastPose==reinterpret_cast<uintptr_t>(pose)&&reuse_crowd_pose(c->throttled,c->state->valid,weight,dt,c->state->clip,current)){++reused;return;}
    ++evaluations;if(!known||!weight)++identityFallbacks;
    originalEvaluate(pose,dt,channels);
    c->state->valid=known;c->state->clip=current;c->state->lastPose=reinterpret_cast<uintptr_t>(pose);
}
void model_update(void* model,float dt){
    std::shared_ptr<State> state;
    {std::lock_guard lock(registryMutex);auto it=models.find(reinterpret_cast<uintptr_t>(model));if(it!=models.end())state=it->second;}
    if(!state){originalModel(model,dt);return;}
    uintptr_t parent{},hierarchy{},controller{};
    const auto m=reinterpret_cast<uintptr_t>(model);
    if(!read(m+8,parent)||!read(m+0x28,hierarchy)||!read(m+0x70,controller)||parent!=state->parent||hierarchy!=state->hierarchy||controller!=state->controller){originalModel(model,dt);return;}
    auto rate=reinterpret_cast<int*>(controller+0x2d0);
    auto counter=reinterpret_cast<int*>(controller+0x2d4);
    auto pending=reinterpret_cast<float*>(controller+0x2d8);
    int native{};if(!read(reinterpret_cast<uintptr_t>(rate),native)||native<0){originalModel(model,dt);return;}
    const auto rateDivisor=divisor.load();
    const bool active=enabled&&rateDivisor>1&&std::isfinite(dt)&&dt>=0;
    const auto effective=active?crowd_animation_interval(native,rateDivisor):native;
    float catchup{};const bool draining=!active&&state->managed;
    if(draining){

        if(std::isfinite(*pending)&&*pending>0)catchup=*pending;
        *pending=0;*counter=0;state->managed=false;state->valid=false;
    }
    if(active){*rate=effective;state->managed=true;}
    else if(draining)*rate=1;
    Context call{state.get(),active,catchup,context};context=&call;
    struct Restore {Context* old;int* rate;int native;~Restore(){*rate=native;context=old;}} restore{call.previous,rate,native};
    ++updates;originalModel(model,dt);
}
struct Hook {uintptr_t rva;std::vector<unsigned char> prefix;void* detour;void** original;};
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdAnimationStatus(void*){
    size_t count{};{std::lock_guard lock(registryMutex);count=models.size();}
    log("CROWD_ANIMATION active=%u divisor=%u models=%zu registered=%llu updates=%llu evaluations=%llu reused=%llu fallbacks=%llu retired=%llu movement=NATIVE_EVERY_FRAME",enabled.load(),divisor.load(),count,registered.load(),updates.load(),evaluations.load(),reused.load(),identityFallbacks.load(),retirements.load());return 0;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdAnimationDisable(void*){enabled=false;return P5RCrowdAnimationStatus(nullptr);}
extern "C" __declspec(dllexport) DWORD WINAPI P5RCrowdSetAnimationDivisor(const uint32_t* input){
    uint32_t value{};if(!input||!safe_copy(&value,input,sizeof(value))||value<1||value>8)return ERROR_INVALID_PARAMETER;
    divisor.store(value);enabled=started&&vr_enabled()&&value>1;return ERROR_SUCCESS;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrStopCapture(void*){return P5RCrowdAnimationDisable(nullptr);}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
    std::lock_guard lock(startupMutex);
    if(started){enabled=vr_enabled();return P5RCrowdAnimationStatus(nullptr);}
    if(!init_log(self)||!validated_host()||!vr_enabled())return ERROR_NOT_READY;
    auto core=GetModuleHandleW(L"P5R_VR.dll");wchar_t path[32768]{};GetModuleFileNameW(core,path,32768);
    const auto ini=std::filesystem::path(path).parent_path()/L"P5R_VR.ini";
    divisor=GetPrivateProfileIntW(L"Performance",L"CrowdAnimationRateDivisor",1,ini.c_str());if(divisor<1||divisor>8)return ERROR_INVALID_PARAMETER;
    if(divisor==1){enabled=false;log("CROWD_ANIMATION divisor=1 mode=NATIVE hooks=NONE");return ERROR_SUCCESS;}
    const Hook hooks[]{
        {0x107d730,{0x48,0x85,0xc9,0x0f,0x84,0x14,0x0b,0,0},reinterpret_cast<void*>(&unit_update),reinterpret_cast<void**>(&originalUnit)},
        {0x107a9c0,{0x48,0x85,0xc9,0x0f,0x84,0x70,0x01,0,0},reinterpret_cast<void*>(&destroy),reinterpret_cast<void**>(&originalDestroy)},
        {0x190400,{0x48,0x89,0x5c,0x24,0x18,0x55,0x48,0x81,0xec,0x80,0,0,0},reinterpret_cast<void*>(&model_update),reinterpret_cast<void**>(&originalModel)},
        {0x1fe710,{0x48,0x8b,0xc4,0x44,0x89,0x40,0x18},reinterpret_cast<void*>(&evaluate),reinterpret_cast<void**>(&originalEvaluate)}};
    for(const auto& h:hooks){if(h.prefix.empty())return ERROR_REVISION_MISMATCH;std::vector<unsigned char> actual(h.prefix.size());if(!safe_copy(actual.data(),reinterpret_cast<void*>(game_base+h.rva),actual.size())||actual!=h.prefix)return ERROR_REVISION_MISMATCH;}
    const auto init=MH_Initialize();if(init!=MH_OK&&init!=MH_ERROR_ALREADY_INITIALIZED)return ERROR_DLL_INIT_FAILED;
    size_t made{};for(const auto& h:hooks){if(MH_CreateHook(reinterpret_cast<void*>(game_base+h.rva),h.detour,h.original)!=MH_OK)break;++made;}
    const auto remove=[&]{for(size_t i=0;i<made;++i)MH_RemoveHook(reinterpret_cast<void*>(game_base+hooks[i].rva));};
    if(made!=std::size(hooks)){remove();return ERROR_INVALID_FUNCTION;}
    HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pinned)){remove();return ERROR_DLL_INIT_FAILED;}
    for(const auto& h:hooks)if(MH_QueueEnableHook(reinterpret_cast<void*>(game_base+h.rva))!=MH_OK){for(const auto& undo:hooks)MH_QueueDisableHook(reinterpret_cast<void*>(game_base+undo.rva));MH_ApplyQueued();remove();return ERROR_INVALID_FUNCTION;}
    if(MH_ApplyQueued()!=MH_OK){for(const auto& h:hooks)MH_DisableHook(reinterpret_cast<void*>(game_base+h.rva));remove();return ERROR_INVALID_FUNCTION;}
    started=true;enabled=true;log("CROWD_ANIMATION installed divisor=%u scope=NATIVE_CROWD_UNITS clocks=NATIVE_ACCUMULATOR transforms=EVERY_FRAME",divisor.load());return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}
