#include "src/renderer/shared/diagnostics.h"
#include "src/host/render_trace.h"
#include "src/host/shader_capture.h"
#include "src/host/feature_host.h"
#include "src/host/gpu_service.h"
#include "src/renderer/shared/stereo_replay.h"
#include "src/game/background_mode.h"
#include "src/settings/launch_render_settings.h"
#include "src/renderer/shared/runtime_startup.h"
#include "src/renderer/shared/integrated_camera.h"
#include "src/input/game_input.h"
#include "src/settings/native_graphics_menu.h"
#include "src/game/native_shadows.h"
#include "src/settings/live_render_settings.h"
#include "src/first_person/first_person.h"
#include <atomic>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <sstream>
static HMODULE selfModule{};
static std::atomic<bool> started{};
static std::atomic<bool> reloadRequested{};
static p5rvr::LaunchRenderSettings launchRenderSettings;
static p5rvr::RenderSettingsStore liveRenderSettings;
static std::atomic<uint32_t> launchSettingsState{};
static p5rvr::FeatureHost* liveFeatures{};
static p5rvr::GpuService* liveGpu{};
static p5rvr::StereoReplay* liveStereo{};
namespace {
struct NativePreparedSettings final:p5rvr::menu::PreparedSettings {
    p5rvr::LaunchRenderSettings rendering;
    p5rvr::controllers::Settings input;
    std::unique_ptr<p5rvr::controllers::Arbiter> arbitration;
    uint32_t samples{},density{},animation{};bool background{};
    explicit NativePreparedSettings(const std::filesystem::path& file):rendering(p5rvr::read_launch_render_settings(file)),input(p5rvr::controllers::read_settings(file)),arbitration(std::make_unique<p5rvr::controllers::Arbiter>(input)){
        p5rvr::menu::SettingsTransaction validation(file);validation.validate();
        std::ifstream source(file,std::ios::binary);if(!source)throw std::runtime_error("Cannot read pending graphics settings");std::ostringstream text;text<<source.rdbuf();if(source.bad())throw std::runtime_error("Cannot read pending graphics settings");fp::parse_vr_ini(text.str());
        samples=GetPrivateProfileIntW(L"UI",L"MsaaSamples",1,file.c_str());
        density=GetPrivateProfileIntW(L"Performance",L"CrowdDensityPercent",25,file.c_str());animation=GetPrivateProfileIntW(L"Performance",L"CrowdAnimationRateDivisor",1,file.c_str());background=GetPrivateProfileIntW(L"Runtime",L"RunInBackground",1,file.c_str())!=0;
    }
    void publish()noexcept override{
        p5rvr::apply_game_input_settings(input,std::move(arbitration));
        liveRenderSettings.publish(rendering,samples);
        p5rvr::request_background_mode(background);
        for(const auto& item:{std::pair{L"P5R_CrowdDensity.dll","P5RCrowdSetDensity"},std::pair{L"P5R_CrowdAnimation.dll","P5RCrowdSetAnimationDivisor"}}){
            auto module=GetModuleHandleW(item.first);auto set=module?reinterpret_cast<DWORD(WINAPI*)(const uint32_t*)>(GetProcAddress(module,item.second)):nullptr;if(set)set(item.second==std::string_view("P5RCrowdSetDensity")?&density:&animation);
        }
        p5rvr::log("NATIVE_GRAPHICS_SETTINGS committed revision=%llu apply=OWNER_THREAD_REQUEST quality=%u percent=%u",liveRenderSettings.revision(),unsigned(rendering.upscaler),rendering.openxrRenderPercent);
    }
};
}
namespace p5rvr { std::atomic<bool> capture_enabled{true}; }
void WINAPI feature_log(const char* message){p5rvr::log("FEATURE %s",message?message:"");}
uint32_t WINAPI feature_directory(wchar_t* buffer,uint32_t capacity,uint32_t* required){
    const auto path=p5rvr::module_dir().wstring();const auto count=uint32_t(path.size()+1);if(required)*required=count;
    if(!buffer||capacity<count)return 0;memcpy(buffer,path.c_str(),size_t(count)*sizeof(wchar_t));return 1;
}
uint32_t WINAPI feature_service(const GUID* id,uint32_t version,uint32_t bytes,void* output){
    using namespace p5rvr::features;
    if(id&&output&&*id==v2::privateGpuId&&version==1&&bytes==sizeof(v2::PrivateGpu)&&liveGpu){*static_cast<v2::PrivateGpu*>(output)=liveGpu->api();return 1;}
    if(!id||!output||*id!=v2::hostInfoId||version!=1||bytes!=sizeof(v2::HostInfo))return 0;
    *static_cast<v2::HostInfo*>(output)={sizeof(v2::HostInfo),1,800,v2::supported,0,&feature_directory};return 1;
}
DWORD WINAPI worker(void*) {
    using namespace p5rvr;
    try {
        if (!init_log(selfModule)) return 1;
        log("START version=%s stage=NATIVE_AUTOSTART queue=MPSC_SEQUENCE_SLOTS runtime=LAUNCH_INI_CONTROLLED",P5RVR_BUILD_VERSION);
        if (!validated_host()) { log("STOP unsupported executable or changed signature; no hooks installed"); return 2; }
        const auto ini=module_dir()/L"P5R_VR.ini";
        try{launchRenderSettings=read_launch_render_settings(ini);auto samples=GetPrivateProfileIntW(L"UI",L"MsaaSamples",1,ini.c_str());if(samples!=1&&samples!=2&&samples!=4&&samples!=8)samples=1;liveRenderSettings.initialize(launchRenderSettings,samples);launchSettingsState.store(1,std::memory_order_release);log("RENDER_SETTINGS source=%ls loaded=HOST_STARTUP percent=%u upscaler=%u ui_anchor=%u",ini.c_str(),launchRenderSettings.openxrRenderPercent,uint32_t(launchRenderSettings.upscaler),uint32_t(launchRenderSettings.uiAnchor));}catch(const std::exception& error){launchSettingsState.store(2,std::memory_order_release);log("RENDER_SETTINGS rejected source=%ls reason=%s renderer_start=DISABLED",ini.c_str(),error.what());}
        const bool vrEnabled=launchSettingsState.load()==1&&launchRenderSettings.vrEnabled;
        if(vrEnabled){

            for(const auto name:{L"P5R_CrowdDensity.dll",L"P5R_CrowdAnimation.dll"}){
                const auto crowdPath=module_dir()/L"runtime"/name;
                if(std::filesystem::exists(crowdPath)){
                    auto crowd=LoadLibraryExW(crowdPath.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
                    auto initialize=crowd?reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(crowd,"P5RDebugStart")):nullptr;
                    const auto result=initialize?initialize(nullptr):(crowd?ERROR_PROC_NOT_FOUND:GetLastError());
                    log("CROWD_COMPONENT name=%ls startup_result=%lu initialization=BEFORE_NATIVE_DEVICE",name,result);
                }
            }
        }
        RuntimeAutoStart automaticVr(vrEnabled);HMODULE renderer{};log("VR_MODE enabled=%u startup=%s",unsigned(vrEnabled),vrEnabled?"WAITING_FOR_NATIVE_DEVICE":"DESKTOP");

        const bool graphicsEnabled=true;
        liveStereo=new StereoReplay;set_frame_stereo_replay_service(liveStereo);
        log("STEREO service=HOST_OWNED paired_recording=AVAILABLE scene_retargeting=NOT_CONNECTED xr_submission=NO");
        if(GetPrivateProfileIntW(L"Diagnostics",L"PrivateGpuProbe",0,ini.c_str())){liveGpu=new GpuService;set_frame_gpu_service(liveGpu);}
        liveFeatures=new FeatureHost({sizeof(features::HostApi),features::abiVersion,&feature_log},&feature_service,liveGpu);
        set_frame_feature_host(liveFeatures);
        if (graphicsEnabled){
            const auto factory=install_shader_factory_capture();log("Shader factory capture installation=%s",factory?"OK":"FAILED");
            if(factory)for(unsigned wait=0;wait<200&&!shader_factory_seen()&&capture_enabled.load();++wait){Sleep(50);}
            log("D3D11 observer installation=%s",install_d3d_observer()?"OK":"FAILED");
        }
        const auto cameras=graphicsEnabled&&install_camera_trace();log("Camera boundary trace installation=%s",cameras?"OK":"FAILED");
        if(graphicsEnabled)log("Native shadow correction installation=%s",install_native_shadows()?"OK":"FAILED");
        controllers::Settings controllerSettings;
        try{controllerSettings=controllers::read_settings(ini);}catch(const std::exception& e){controllerSettings.enabled=0;log("VR_INPUT settings rejected reason=%s physical_controllers=UNCHANGED",e.what());}
        log("VR_INPUT installation=%s",install_game_input(controllerSettings)?"OK":"FAILED");
        log("NATIVE_GRAPHICS_MENU installation=%s",menu::install_native_graphics_menu(ini,[](const auto& candidate){return std::make_unique<NativePreparedSettings>(candidate);})?"OK":"FAILED");
        if(graphicsEnabled&&(!cameras||!start_trace_writer())){trace_context_ready(false);log("TRACE writer unavailable; capture disabled");}
        if(!vrEnabled&&graphicsEnabled)inventory_xr();
        const auto featureSource=module_dir()/L"P5R_VR_Features.dll";
        log("FEATURE initial result=%s",feature_result_name(liveFeatures->reload(featureSource)));
        bool cameraStarted{};DWORD cameraState=ERROR_NOT_READY;uint64_t effectsRevision=liveRenderSettings.revision();
        for (unsigned tick=0;capture_enabled.load();++tick) {
            const auto liveSettings=liveRenderSettings.snapshot();
            if(liveSettings.revision!=effectsRevision){
                effectsRevision=liveSettings.revision;
                if(liveSettings.rendering.vrEnabled&&(automaticVr.state()==AutoStartState::Disabled||automaticVr.state()==AutoStartState::Failed))automaticVr=RuntimeAutoStart(true);
                if(!liveSettings.rendering.vrEnabled&&automaticVr.state()==AutoStartState::Waiting)automaticVr=RuntimeAutoStart(false);
                for(const auto name:{L"P5R_CrowdDensity.dll",L"P5R_CrowdAnimation.dll"}){
                    auto component=GetModuleHandleW(name);
                    if(!component&&liveSettings.rendering.vrEnabled)component=LoadLibraryExW((module_dir()/L"runtime"/name).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
                    if(component){const bool animationOff=!wcscmp(name,L"P5R_CrowdAnimation.dll")&&GetPrivateProfileIntW(L"Performance",L"CrowdAnimationRateDivisor",1,ini.c_str())==1;const auto entry=GetProcAddress(component,liveSettings.rendering.vrEnabled&&!animationOff?"P5RDebugStart":"P5RVrStopCapture");if(entry)reinterpret_cast<DWORD(WINAPI*)(void*)>(entry)(nullptr);}
                }
            }
            if(tick%100==0)log_game_input_status();
            if(!cameraStarted&&(!liveSettings.rendering.vrEnabled||automaticVr.state()==AutoStartState::Running)){
                cameraStarted=true;const auto result=start_integrated_camera(module_dir());
                log("FIRST_THIRD_PERSON integrated=1 startup_result=%lu source=camera/P5R_FP.dll toggle=CAMERA_INI startup=CAMERA_INI duplicate_instance=PREVENTED",result);
            }
            if(cameraStarted&&tick%10==0){const auto state=integrated_camera_startup_state();if(state!=cameraState){cameraState=state;log("FIRST_THIRD_PERSON state=%s result=%lu detail=camera/P5R_FP.status.json",state==ERROR_SUCCESS?"READY":state==ERROR_IO_PENDING?"INITIALIZING":"UNAVAILABLE",state);}}
            if(tick%10==0){const bool background=GetPrivateProfileIntW(L"Runtime",L"RunInBackground",1,ini.c_str())!=0;const auto status=background_status();if(!status.installed)install_background_mode(selfModule,find_game_window(),background);else if(status.enabled!=background)request_background_mode(background);}
            if(liveSettings.rendering.vrEnabled&&automaticVr.state()==AutoStartState::Waiting){RuntimeStartupBindings bindings;if(runtime_startup_context(bindings)){
                runtime_startup_sites(bindings);const auto result=automaticVr.pump(true,[&]()->DWORD{
                    const auto runtimePath=module_dir()/L"runtime"/L"P5R_VR_Renderer.dll";
                    if(!renderer){
                        const auto experimental=module_dir()/L"runtime"/L"P5R_VR_Renderer_FG.dll";
                        renderer=LoadLibraryExW(experimental.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
                        log("FRAME_GENERATION_BACKEND runtime_switching=AVAILABLE enabled=%u renderer=%s error=%lu",liveSettings.rendering.experimentalFgEnabled,renderer?"FG_CAPABLE":"NORMAL_FALLBACK",renderer?0:GetLastError());
                    }
                    if(!renderer)renderer=LoadLibraryExW(runtimePath.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
                    if(!renderer)return GetLastError();const auto start=reinterpret_cast<StartRuntime>(GetProcAddress(renderer,"P5RVrRuntimeStart"));if(!start)return ERROR_PROC_NOT_FOUND;return start(&bindings);
                });if(result!=ERROR_NOT_READY)log("VR_AUTOSTART result=%lu state=%u",result,unsigned(automaticVr.state()));
            }}
            drain_d3d_events();
                if(reloadRequested.exchange(false)){
                const auto result=liveFeatures->reload(featureSource);
                log("FEATURE reload result=%s generation=%llu build=%llu",feature_result_name(result),liveFeatures->generation(),liveFeatures->build());
            }
            LARGE_INTEGER qpc{};QueryPerformanceCounter(&qpc);features::Tick info{};info.number=tick;info.qpc=uint64_t(qpc.QuadPart);liveFeatures->tick(info);
            if (graphicsEnabled&&tick%10==0&&(liveSettings.rendering.vrEnabled||GetPrivateProfileIntW(L"Diagnostics",L"ObserveD3D11",0,ini.c_str()))) observe_cameras();
            Sleep(100);
        }
        drain_d3d_events();
        stop_trace_writer();
        stop_shader_capture_writer();
        set_frame_feature_host(nullptr);
        if(liveGpu)liveGpu->request_drain();
        if(liveStereo)liveStereo->request_drain();
        log("FEATURE stop result=%s",feature_result_name(liveFeatures->shutdown()));
        log("CAPTURE stopped; forwarding hooks remain loaded until process exit");
        close_log();
        return 0;
    } catch (const std::exception& ex) {p5rvr::set_frame_feature_host(nullptr);if(liveGpu)liveGpu->request_drain();if(liveStereo)liveStereo->request_drain();if(liveFeatures)liveFeatures->shutdown();p5rvr::stop_trace_writer();p5rvr::stop_shader_capture_writer();p5rvr::log("STOP exception=%s",ex.what());return 3;}
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrArmTrace(void*) {return p5rvr::arm_trace()?0:1;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrReloadFeatures(void*) {
    if(!started.load()||!p5rvr::capture_enabled.load())return 2;
    bool expected=false;return reloadRequested.compare_exchange_strong(expected,true)?0:1;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrStopCapture(void*) {
    p5rvr::capture_enabled.store(false);
    p5rvr::trace_capture_disabled();
    return 0;
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrStart(void*) {
    if (started.exchange(true)) return 0;

    HMODULE pinned{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                          reinterpret_cast<LPCWSTR>(&P5RVrStart),&pinned)) return 4;
    HANDLE thread=CreateThread(nullptr,0,worker,nullptr,0,nullptr);
    if (!thread) return 5;
    CloseHandle(thread); return 0;
}
extern "C" __declspec(dllexport) void ReloadedStart() { P5RVrStart(nullptr); }
extern "C" __declspec(dllexport) bool ReloadedCanUnload() { return false; }
extern "C" __declspec(dllexport) bool ReloadedCanSuspend() { return false; }
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if (reason==DLL_PROCESS_ATTACH) {selfModule=instance; DisableThreadLibraryCalls(instance);}
    return TRUE;
}

extern "C" __declspec(dllexport) DWORD WINAPI P5RVrGetLaunchRenderSettings(p5rvr::LaunchRenderSettings* output){
    struct Header{uint32_t size,abi;}header{};if(!output||!p5rvr::safe_copy(&header,output,sizeof(header)))return ERROR_INVALID_PARAMETER;

    constexpr uint32_t oldBytes=44;
    static_assert(offsetof(p5rvr::LaunchRenderSettings,recenterKey)==oldBytes);
    static_assert(offsetof(p5rvr::LaunchRenderSettings,alternateEyeRendering)==48);
    static_assert(offsetof(p5rvr::LaunchRenderSettings,alternateEyeBlackFrames)==52);
    static_assert(offsetof(p5rvr::LaunchRenderSettings,monoStereoToggleKey)==56&&offsetof(p5rvr::LaunchRenderSettings,experimentalFgBackend)==76&&sizeof(p5rvr::LaunchRenderSettings)==80);

    const bool old=(header.abi==2&&header.size==oldBytes)||(header.abi==3&&header.size==48)||(header.abi==4&&header.size==52)||(header.abi==5&&header.size==56)||((header.abi==6||header.abi==8)&&header.size==60)||(header.abi==9&&header.size==76);
    if(!old&&(header.abi!=10||header.size!=sizeof(p5rvr::LaunchRenderSettings)))return ERROR_INVALID_PARAMETER;
    const auto state=launchSettingsState.load(std::memory_order_acquire);if(state!=1)return state==2?ERROR_INVALID_DATA:ERROR_NOT_READY;
    auto snapshot=liveRenderSettings.snapshot().rendering;snapshot.size=header.size;snapshot.abi=header.abi;
    return p5rvr::safe_copy(output,&snapshot,header.size)?ERROR_SUCCESS:ERROR_INVALID_PARAMETER;
}
extern "C" __declspec(dllexport) uint64_t WINAPI P5RVrSettingsRevision(){return liveRenderSettings.revision();}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrGetLiveRenderSettings(p5rvr::LiveRenderSettings* output){
    struct Header{uint32_t size,abi;} header{};if(!output||!p5rvr::safe_copy(&header,output,sizeof(header))||header.size!=sizeof(*output)||header.abi!=1)return ERROR_INVALID_PARAMETER;
    if(launchSettingsState.load(std::memory_order_acquire)!=1)return ERROR_NOT_READY;
    const auto snapshot=liveRenderSettings.snapshot();return p5rvr::safe_copy(output,&snapshot,sizeof(snapshot))?ERROR_SUCCESS:ERROR_INVALID_PARAMETER;
}
