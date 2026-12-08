#include "src/renderer/shared/vr_performance.h"
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_NO_PROTOTYPES
#include "src/openxr/xr_runtime.h"
#include "src/openxr/xr_runtime_discovery.h"
#include "src/renderer/shared/reference_space_changes.h"
#include "src/renderer/shared/mono_projection.h"
#include "src/renderer/shared/alternate_eye_schedule.h"
#include "src/openxr/xr_color.h"
#include "src/openxr/xr_view_change_compat.h"
#include "src/openxr/xr_controller_input.h"
#include "src/renderer/shared/frame_wait_pipeline.h"
#include "third_party/openxr/include/openxr/openxr.h"
#include "third_party/openxr/include/openxr/openxr_platform.h"
#include <dxgi.h>
#include <wrl/client.h>
#include <vector>
#include <string>
#include <cstring>
#include <map>
#include <thread>
#include <condition_variable>
#include <chrono>
#include <atomic>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void xrcheck(XrResult r,const char* why){

    if(r==XR_ERROR_FORM_FACTOR_UNAVAILABLE||r==XR_ERROR_RUNTIME_UNAVAILABLE||r==XR_ERROR_SESSION_LOST||r==XR_ERROR_INSTANCE_LOST||r==XR_ERROR_RUNTIME_FAILURE||r==XR_ERROR_INITIALIZATION_FAILED)throw XrUnavailable(std::string(why)+" XrResult="+std::to_string(r));
    if(XR_FAILED(r))throw std::runtime_error(std::string(why)+" XrResult="+std::to_string(r));
}
void xrstartupcheck(XrResult r,const char* why){

    xrcheck(r,why);
}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
HMODULE retain_loader(const std::filesystem::path& path){

    struct Less {bool operator()(const std::filesystem::path& a,const std::filesystem::path& b)const{return _wcsicmp(a.c_str(),b.c_str())<0;}};
    struct Cache {std::mutex mutex;std::map<std::filesystem::path,HMODULE,Less> loaders;};
    static auto* cache=new Cache;
    std::lock_guard lock(cache->mutex);auto key=path.lexically_normal();
    if(auto found=cache->loaders.find(key);found!=cache->loaders.end())return found->second;
    const auto module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if(module)cache->loaders.emplace(std::move(key),module);return module;
}
#define XR_API(M) M(DestroyInstance) M(GetInstanceProperties) M(GetSystem) M(GetD3D11GraphicsRequirementsKHR) M(EnumerateViewConfigurationViews) M(EnumerateEnvironmentBlendModes) M(CreateSession) M(DestroySession) M(PollEvent) M(BeginSession) M(EndSession) M(RequestExitSession) M(CreateReferenceSpace) M(DestroySpace) M(LocateSpace) M(EnumerateSwapchainFormats) M(CreateSwapchain) M(DestroySwapchain) M(EnumerateSwapchainImages) M(AcquireSwapchainImage) M(WaitSwapchainImage) M(ReleaseSwapchainImage) M(WaitFrame) M(BeginFrame) M(EndFrame) M(LocateViews)
struct Api {
    PFN_xrGetInstanceProcAddr get{};
    PFN_xrConvertTimeToWin32PerformanceCounterKHR toCounter{};
#define DECL(n) PFN_xr##n n{};
    XR_API(DECL)
#undef DECL
    template<class T>void proc(XrInstance instance,const char* name,T& out){xrcheck(get(instance,name,reinterpret_cast<PFN_xrVoidFunction*>(&out)),name);require(out!=nullptr,name);}
    void load(XrInstance instance){
#define LOAD(n) proc(instance,"xr" #n,n);
        XR_API(LOAD)
#undef LOAD
    }
};
Pose pose(const XrPosef& p){return {{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},{p.position.x,p.position.y,p.position.z}};}
XrPosef rendered_pose(const Pose& p){float norm=0;for(float v:p.orientation){require(std::isfinite(v),"Nonfinite rendered orientation");norm+=v*v;}require(std::abs(norm-1)<.002f,"Invalid rendered orientation");for(float v:p.position)require(std::isfinite(v),"Nonfinite rendered position");return {{p.orientation[0],p.orientation[1],p.orientation[2],p.orientation[3]},{p.position[0],p.position[1],p.position[2]}};}
}
struct XrRuntimeDiscovery::State {
    Config config;mutable std::mutex mutex;std::condition_variable wake;
    std::atomic<bool> stop{};Snapshot result;
    explicit State(Config c):config(std::move(c)){}
    Snapshot probe(const std::filesystem::path& manifest){
        xr_discovery::Environment environment(manifest);
        Api api;const auto loader=retain_loader(config.loader);require(loader!=nullptr,"Discovery OpenXR loader unavailable");
        api.get=reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(loader,"xrGetInstanceProcAddr"));require(api.get!=nullptr,"Discovery loader export");
        PFN_xrEnumerateInstanceExtensionProperties enumerate{};PFN_xrCreateInstance create{};
        api.proc(XR_NULL_HANDLE,"xrEnumerateInstanceExtensionProperties",enumerate);api.proc(XR_NULL_HANDLE,"xrCreateInstance",create);
        uint32_t count{};xrstartupcheck(enumerate(nullptr,0,&count,nullptr),"Discovery extensions");
        std::vector<XrExtensionProperties> extensions(count,{XR_TYPE_EXTENSION_PROPERTIES});xrstartupcheck(enumerate(nullptr,count,&count,extensions.data()),"Discovery extensions");
        if(!std::any_of(extensions.begin(),extensions.end(),[](const auto& extension){return !strcmp(extension.extensionName,XR_KHR_D3D11_ENABLE_EXTENSION_NAME);}))throw XrUnavailable("Provider does not support D3D11");
        const char* extension=XR_KHR_D3D11_ENABLE_EXTENSION_NAME;
        XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};strcpy_s(info.applicationInfo.applicationName,"P5R OpenXR VR");info.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);info.enabledExtensionCount=1;info.enabledExtensionNames=&extension;
        XrInstance instance{};xrstartupcheck(create(&info,&instance),"Discovery create instance");
        PFN_xrDestroyInstance destroy{};api.proc(instance,"xrDestroyInstance",destroy);
        struct Instance {XrInstance instance;PFN_xrDestroyInstance destroy;~Instance(){destroy(instance);}}lease{instance,destroy};
        PFN_xrGetSystem getSystem{};PFN_xrGetInstanceProperties properties{};api.proc(instance,"xrGetSystem",getSystem);api.proc(instance,"xrGetInstanceProperties",properties);
        XrInstanceProperties details{XR_TYPE_INSTANCE_PROPERTIES};xrstartupcheck(properties(instance,&details),"Discovery runtime properties");
        XrSystemGetInfo system{XR_TYPE_SYSTEM_GET_INFO};system.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;XrSystemId id{};
        xrstartupcheck(getSystem(instance,&system,&id),"Discovery find headset");require(id!=XR_NULL_SYSTEM_ID,"Discovery invalid system");
        Snapshot ready;ready.ready=true;ready.manifest=manifest;ready.runtime=details.runtimeName;return ready;
    }
    void run()noexcept{
        try{
            while(!stop.load()){
                Snapshot found;std::string error="No installed OpenXR provider is available";
                {
                    std::scoped_lock selection(xr_discovery::selection_mutex());
                    const auto pin=xr_discovery::environment();
                    auto choices=!pin.empty()?std::vector<std::filesystem::path>{pin}:(config.candidates.empty()?xr_discovery::candidates():config.candidates);
                    for(const auto& candidate:choices){
                        if(stop.load())return;
                        const bool available=config.providerReady?config.providerReady(candidate):xr_discovery::provider_ready(candidate);
                        if(!available){error="SteamVR compositor is not running; waiting for headset connection without launching SteamVR";continue;}
                        try{found=probe(candidate);break;}catch(const XrUnavailable& unavailable){error=unavailable.what();}
                    }
                }
                std::unique_lock lock(mutex);if(stop.load())return;
                found.attempts=result.attempts+1;
                if(found.ready){result=std::move(found);return;}
                found.error=std::move(error);result=std::move(found);
                wake.wait_for(lock,std::chrono::milliseconds(config.retryMs),[&]{return stop.load();});
            }
        }catch(const std::exception& error){std::lock_guard lock(mutex);result.failed=true;result.error=error.what();}
        catch(...){std::lock_guard lock(mutex);result.failed=true;result.error="OpenXR discovery worker exception";}
    }
};
XrRuntimeDiscovery::XrRuntimeDiscovery(Config config):state_(std::make_shared<State>(std::move(config))){
    require(state_->config.loader.is_absolute()&&!_wcsicmp(state_->config.loader.filename().c_str(),L"openxr_loader.dll"),"Discovery explicit loader path");
    auto state=state_;std::thread([state]{state->run();}).detach();
}
XrRuntimeDiscovery::~XrRuntimeDiscovery(){state_->stop.store(true);state_->wake.notify_all();}
XrRuntimeDiscovery::Snapshot XrRuntimeDiscovery::snapshot()const{std::lock_guard lock(state_->mutex);return state_->result;}

struct XrRuntime::State {
    struct WaitResult {XrResult result{};XrFrameState time{XR_TYPE_FRAME_STATE};};
    std::unique_ptr<FrameWaitPipeline<WaitResult>> waiter;
    bool overlapWait{},waitPending{};
    std::unique_ptr<XrControllerInput> input;
    std::string inputError;std::array<std::string,2> inputProfiles;
    Api api;HMODULE loader{};XrInstance instance{};XrSession session{};XrSpace local{},view{};DWORD owner{};
    XrSystemId system{};float scale{1},requestedScale{1};bool resizeRequested{},viewChanges{};uint64_t resolutionGeneration{};
    XrSessionState sessionState{XR_SESSION_STATE_UNKNOWN};XrEnvironmentBlendMode blend{XR_ENVIRONMENT_BLEND_MODE_OPAQUE};
    int64_t lastDisplayTime{};bool running{},exitRequested{},exitSent{},ended{},futurePrediction{},extraFrame{};uint32_t predictionAhead{1},generationAhead{},interpolationCullingAhead{};uint64_t sequence{},pairs{};std::array<uint64_t,2> renderCounts{};char runtime[XR_MAX_RUNTIME_NAME_SIZE]{};
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;DXGI_FORMAT format{};
    AlternateEyeSchedule schedule;bool refreshStereo{true},blackFrames{true},monoscopic{},modeRefresh{};ReferenceSpaceChanges referenceChanges;std::array<uint64_t,2> blackCounts{};Render observer{};void* observerUser{};
    struct Eye {XrSwapchain chain{};Extent recommended{},extent{};std::vector<XrSwapchainImageD3D11KHR> images;std::vector<ComPtr<ID3D11RenderTargetView>> blackTargets;XrPosef renderedPose{};XrFovf renderedFov{};bool rendered{};};std::array<Eye,2> eyes;
    void thread()const{require(owner==GetCurrentThreadId(),"OpenXR owner thread");}
    void queue_wait(){
        require(!waitPending,"Outstanding XR frame-wait ticket");
        if(!waiter){const auto function=api.WaitFrame;const auto handle=session;
            waiter=std::make_unique<FrameWaitPipeline<WaitResult>>([function,handle]{WaitResult result;XrFrameWaitInfo info{XR_TYPE_FRAME_WAIT_INFO};result.result=function(handle,&info,&result.time);return result;});}
        waiter->request();waitPending=true;
    }
    XrFrameState wait_frame(){
        if(overlapWait&&!waitPending)queue_wait();
        if(waitPending){auto result=waiter->take(std::chrono::milliseconds(2000));
            require(result.has_value(),"OpenXR wait worker timed out; session retained for safety");
            waitPending=false;xrcheck(result->result,"Wait XR frame (overlapped)");return result->time;}
        WaitResult result;XrFrameWaitInfo info{XR_TYPE_FRAME_WAIT_INFO};result.result=api.WaitFrame(session,&info,&result.time);xrcheck(result.result,"Wait XR frame");return result.time;
    }

    bool stop_waiter() noexcept {
        if(!waiter)return true;
        if(!waiter->finish(std::chrono::milliseconds(2000)))return false;
        if(waitPending){try{auto result=waiter->take(std::chrono::milliseconds(0));waitPending=false;
            if(result&&XR_SUCCEEDED(result->result)&&running){XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
                if(XR_SUCCEEDED(api.BeginFrame(session,&begin))){XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};end.displayTime=result->time.predictedDisplayTime;end.environmentBlendMode=blend;api.EndFrame(session,&end);}}
        }catch(...){waitPending=false;}}
        waiter.reset();return true;
    }
    void drain(){
        D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT,0};ComPtr<ID3D11Query> fence;
        require(SUCCEEDED(device->CreateQuery(&desc,&fence)),"XR resize fence creation");
        context->End(fence.Get());context->Flush();const auto deadline=GetTickCount64()+5000;
        for(;;){const auto result=context->GetData(fence.Get(),nullptr,0,0);require(SUCCEEDED(result),"XR resize GPU fence failed");if(result==S_OK)return;require(GetTickCount64()<deadline,"XR resize GPU drain timeout; old swapchains retained");Sleep(1);}
    }
    void rebuild(){
        uint32_t count{};std::array<XrViewConfigurationView,2> configs{{{XR_TYPE_VIEW_CONFIGURATION_VIEW},{XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
        xrcheck(api.EnumerateViewConfigurationViews(instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,2,&count,configs.data()),"XR current view recommendations");require(count==2,"Primary stereo required");
        std::array<Eye,2> replacement;bool changed=!resolutionGeneration;
        for(UINT i=0;i<2;++i){const auto& c=configs[i];auto& eye=replacement[i];eye.recommended={c.recommendedImageRectWidth,c.recommendedImageRectHeight};eye.extent=eye_extent(eye.recommended,requestedScale,{std::min(c.maxImageRectWidth,16384u),std::min(c.maxImageRectHeight,16384u)});
            changed|=eye.extent.width!=eyes[i].extent.width||eye.extent.height!=eyes[i].extent.height||eye.recommended.width!=eyes[i].recommended.width||eye.recommended.height!=eyes[i].recommended.height;
        }
        if(!changed){scale=requestedScale;resizeRequested=false;return;}

        try{for(auto& eye:replacement){
            XrSwapchainCreateInfo chain{XR_TYPE_SWAPCHAIN_CREATE_INFO};chain.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT|XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;chain.format=format;chain.sampleCount=chain.faceCount=chain.arraySize=chain.mipCount=1;chain.width=eye.extent.width;chain.height=eye.extent.height;
            xrcheck(api.CreateSwapchain(session,&chain,&eye.chain),"Create XR eye swapchain");xrcheck(api.EnumerateSwapchainImages(eye.chain,0,&count,nullptr),"Count XR images");require(count&&count<=16,"XR image count");eye.images.assign(count,{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});xrcheck(api.EnumerateSwapchainImages(eye.chain,count,&count,reinterpret_cast<XrSwapchainImageBaseHeader*>(eye.images.data())),"XR eye images");
            eye.blackTargets.resize(eye.images.size());for(const auto& image:eye.images){require(image.texture!=nullptr,"Null XR eye image");D3D11_TEXTURE2D_DESC physical{};image.texture->GetDesc(&physical);require(physical.Width==eye.extent.width&&physical.Height==eye.extent.height&&physical.SampleDesc.Count==1&&physical.ArraySize==1,"XR physical image differs from requested dimensions");}
        }if(resolutionGeneration)drain();}catch(...){for(auto& eye:replacement)if(eye.chain)api.DestroySwapchain(eye.chain);throw;}
        eyes.swap(replacement);++resolutionGeneration;scale=requestedScale;resizeRequested=false;schedule.invalidate();refreshStereo=true;
        for(auto& eye:replacement){eye.blackTargets.clear();eye.images.clear();if(eye.chain)api.DestroySwapchain(eye.chain);}
    }
    void events(){for(;;){XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};const auto result=api.PollEvent(instance,&event);if(result==XR_EVENT_UNAVAILABLE)break;xrcheck(result,"Poll XR event");
        if(event.type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED){const auto& change=*reinterpret_cast<XrEventDataSessionStateChanged*>(&event);if(change.session!=session)continue;sessionState=change.state;
            if(sessionState==XR_SESSION_STATE_READY&&!running){XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};begin.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;xrcheck(api.BeginSession(session,&begin),"Begin XR session");running=true;}
        if(sessionState==XR_SESSION_STATE_STOPPING){if(input)input->release();require(stop_waiter(),"OpenXR stopping wait timed out");if(running)xrcheck(api.EndSession(session),"End XR session");running=false;ended=exitRequested;schedule.invalidate();refreshStereo=true;}
        if(sessionState==XR_SESSION_STATE_LOSS_PENDING){if(input)input->release();running=false;throw XrUnavailable("XR session connection lost");}
        if(sessionState==XR_SESSION_STATE_EXITING){if(input)input->release();running=false;ended=true;}
        }else if(event.type==XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED){if(input)input->profile_changed();
        }else if(viewChanges&&event.type==xr_compat::viewChangeType){const auto& change=*reinterpret_cast<const xr_compat::ViewChangeEvent*>(&event);if(change.systemId==system&&change.viewConfigurationType==XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)resizeRequested=true;
        }else if(event.type==XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING){const auto& change=*reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&event);if(change.session==session&&change.referenceSpaceType==XR_REFERENCE_SPACE_TYPE_LOCAL)referenceChanges.queue(change.changeTime);
        }else if(event.type==XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING){if(input)input->release();running=false;throw XrUnavailable("XR runtime instance lost");}
    }}
    ~State(){
        if(input)input->release();

        if(context&&session){D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};ComPtr<ID3D11Query> fence;if(SUCCEEDED(device->CreateQuery(&q,&fence))){context->End(fence.Get());context->Flush();const auto limit=GetTickCount64()+2000;while(context->GetData(fence.Get(),nullptr,0,0)==S_FALSE&&GetTickCount64()<limit)Sleep(1);}}
        for(auto& eye:eyes){eye.blackTargets.clear();eye.images.clear();if(eye.chain&&api.DestroySwapchain)api.DestroySwapchain(eye.chain);}
        if(view&&api.DestroySpace)api.DestroySpace(view);if(local&&api.DestroySpace)api.DestroySpace(local);
        if(session&&api.DestroySession)api.DestroySession(session);input.reset();if(instance&&api.DestroyInstance)api.DestroyInstance(instance);

    }
};
XrRuntime::XrRuntime():state_(std::make_unique<State>()){}
XrRuntime::~XrRuntime(){
    if(state_&&!state_->stop_waiter()){

        OutputDebugStringA("P5R VR: stalled OpenXR wait; retaining failed session\n");
        (void)state_.release();
    }
}
void XrRuntime::initialize(ID3D11Device* device,Config config){
    std::scoped_lock selection(xr_discovery::selection_mutex());
    if(!config.discoverRuntimes){initialize_selected(device,config);return;}

    if(!xr_discovery::environment().empty()){initialize_selected(device,config);return;}
    auto choices=config.runtimeCandidates.empty()?xr_discovery::candidates():config.runtimeCandidates;
    std::string reason="No installed OpenXR runtime is available";
    for(const auto& candidate:choices){
        if(!xr_discovery::provider_ready(candidate)){reason="SteamVR compositor is not running; waiting for headset connection without launching SteamVR";continue;}
        xr_discovery::Environment environment(candidate);
        try{initialize_selected(device,config);return;}
        catch(const XrUnavailable& error){
            reason=std::string(state_->runtime[0]?state_->runtime:"OpenXR loader")+": "+error.what();

            state_=std::make_unique<State>();
        }
    }
    throw XrUnavailable(reason+"; registered runtimes checked="+std::to_string(choices.size()));
}
void XrRuntime::initialize_selected(ID3D11Device* device,const Config& config){
    auto& s=*state_;require(device&&!s.instance&&!s.owner,"OpenXR initialization order");s.owner=GetCurrentThreadId();s.device=device;device->GetImmediateContext(&s.context);
    require(config.loader.is_absolute()&&!_wcsicmp(config.loader.filename().c_str(),L"openxr_loader.dll"),"Explicit OpenXR loader path required");
    require(std::isfinite(config.renderScale)&&config.renderScale>0&&config.renderScale<=2,"OpenXR render scale");
    s.loader=retain_loader(config.loader);require(s.loader!=nullptr,"OpenXR loader unavailable");s.api.get=reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(s.loader,"xrGetInstanceProcAddr"));require(s.api.get!=nullptr,"OpenXR loader export");
    PFN_xrCreateInstance create{};PFN_xrEnumerateInstanceExtensionProperties enumerate{};s.api.proc(XR_NULL_HANDLE,"xrCreateInstance",create);s.api.proc(XR_NULL_HANDLE,"xrEnumerateInstanceExtensionProperties",enumerate);
    uint32_t count{};xrstartupcheck(enumerate(nullptr,0,&count,nullptr),"Count extensions");std::vector<XrExtensionProperties> extensions(count,{XR_TYPE_EXTENSION_PROPERTIES});xrstartupcheck(enumerate(nullptr,count,&count,extensions.data()),"XR extensions");require(std::any_of(extensions.begin(),extensions.end(),[](auto& e){return !strcmp(e.extensionName,XR_KHR_D3D11_ENABLE_EXTENSION_NAME);}),"Runtime lacks D3D11 binding");
    std::vector<const char*> enabled{XR_KHR_D3D11_ENABLE_EXTENSION_NAME};s.viewChanges=std::any_of(extensions.begin(),extensions.end(),[](const auto& e){return !strcmp(e.extensionName,xr_compat::viewChangeExtension);});if(s.viewChanges)enabled.push_back(xr_compat::viewChangeExtension);
    if(config.controllerSink)for(const char* name:{"XR_HTC_vive_cosmos_controller_interaction","XR_HTC_vive_focus3_controller_interaction","XR_BD_controller_interaction","XR_META_touch_controller_plus","XR_FB_touch_controller_pro","XR_EXT_hp_mixed_reality_controller","XR_EXT_samsung_odyssey_controller"})if(std::any_of(extensions.begin(),extensions.end(),[&](const auto& e){return !strcmp(e.extensionName,name);}))enabled.push_back(name);
    const bool convertTime=config.interpolationTiming&&std::any_of(extensions.begin(),extensions.end(),[](const auto& e){return !strcmp(e.extensionName,XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME);});
    if(convertTime)enabled.push_back(XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME);
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};strcpy_s(info.applicationInfo.applicationName,"P5R OpenXR VR");info.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);info.enabledExtensionCount=uint32_t(enabled.size());info.enabledExtensionNames=enabled.data();xrstartupcheck(create(&info,&s.instance),"Create XR instance");s.api.load(s.instance);if(convertTime&&XR_FAILED(s.api.get(s.instance,"xrConvertTimeToWin32PerformanceCounterKHR",reinterpret_cast<PFN_xrVoidFunction*>(&s.api.toCounter))))s.api.toCounter=nullptr;
    XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};xrstartupcheck(s.api.GetInstanceProperties(s.instance,&properties),"Runtime properties");strcpy_s(s.runtime,properties.runtimeName);
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};systemInfo.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;auto& system=s.system;xrstartupcheck(s.api.GetSystem(s.instance,&systemInfo,&system),"Find connected headset");XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};xrstartupcheck(s.api.GetD3D11GraphicsRequirementsKHR(s.instance,system,&requirements),"XR graphics requirements");
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;DXGI_ADAPTER_DESC gpu{};require(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))&&SUCCEEDED(dxgi->GetAdapter(&adapter))&&SUCCEEDED(adapter->GetDesc(&gpu)),"Game GPU identity");require(gpu.AdapterLuid.LowPart==requirements.adapterLuid.LowPart&&gpu.AdapterLuid.HighPart==requirements.adapterLuid.HighPart&&device->GetFeatureLevel()>=requirements.minFeatureLevel,"Headset requires a different GPU or feature level");
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};binding.device=device;XrSessionCreateInfo session{XR_TYPE_SESSION_CREATE_INFO};session.next=&binding;session.systemId=system;xrstartupcheck(s.api.CreateSession(s.instance,&session,&s.session),"Create game-device XR session");
    if(config.controllerSink){s.input=std::make_unique<XrControllerInput>();try{s.input->initialize(s.instance,s.session,s.api.get,config.controllerSettings,config.controllerSink,config.controllerRumble,config.controllerReport);}catch(const std::exception& e){s.inputError=e.what();s.input->release();}}
    XrReferenceSpaceCreateInfo reference{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};reference.poseInReferenceSpace.orientation.w=1;reference.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL;xrstartupcheck(s.api.CreateReferenceSpace(s.session,&reference,&s.local),"XR local space");reference.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;xrstartupcheck(s.api.CreateReferenceSpace(s.session,&reference,&s.view),"XR head space");
    xrstartupcheck(s.api.EnumerateEnvironmentBlendModes(s.instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,0,&count,nullptr),"Count blend modes");std::vector<XrEnvironmentBlendMode> modes(count);xrstartupcheck(s.api.EnumerateEnvironmentBlendModes(s.instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,count,&count,modes.data()),"XR blend modes");require(!modes.empty(),"No XR blend mode");s.blend=std::find(modes.begin(),modes.end(),XR_ENVIRONMENT_BLEND_MODE_OPAQUE)!=modes.end()?XR_ENVIRONMENT_BLEND_MODE_OPAQUE:modes.front();
    xrstartupcheck(s.api.EnumerateSwapchainFormats(s.session,0,&count,nullptr),"Count XR formats");std::vector<int64_t> formats(count);xrstartupcheck(s.api.EnumerateSwapchainFormats(s.session,count,&count,formats.data()),"XR formats");s.format=xr_color_format(formats);
    s.monoscopic=config.monoscopic;s.blackFrames=config.alternateEyeBlackFrames;s.schedule=AlternateEyeSchedule(config.alternateEyeRendering);s.requestedScale=config.renderScale;s.rebuild();
}
bool XrRuntime::tick(void* user,Render render){return tick_impl(user,render,nullptr);}
bool XrRuntime::controllers_ready()const{return state_->input&&state_->input->status().ready;}
const char* XrRuntime::controller_error()const{return state_->inputError.c_str();}
const char* XrRuntime::controller_profile(UINT hand)const{auto& s=*state_;if(hand>=2||!s.input)return "";s.inputProfiles[hand]=s.input->status().profiles[hand];return s.inputProfiles[hand].c_str();}
bool XrRuntime::tick_with_pose(void* user,RenderWithPose render){return tick_impl(user,nullptr,render);}
bool XrRuntime::tick_impl(void* user,Render render,RenderWithPose renderWithPose){
    auto& s=*state_;s.thread();require(s.session&&(render||renderWithPose),"XR frame admission");s.events();if(s.input)s.input->poll(s.running&&!s.ended&&!s.exitRequested&&s.sessionState==XR_SESSION_STATE_FOCUSED);if(s.exitRequested&&s.running&&!s.exitSent){xrcheck(s.api.RequestExitSession(s.session),"Request XR exit");s.exitSent=true;}if(!s.running||s.ended)return false;if(s.resizeRequested&&!s.exitRequested)s.rebuild();
    vrperf::Frame performance(s.context.Get(),s.sequence+1);
    auto time=vrperf::call("OpenXR / WaitFrame",[&]{return s.wait_frame();});performance.metadata(time.predictedDisplayTime,time.predictedDisplayPeriod,0);XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};xrcheck(vrperf::call("OpenXR / BeginFrame",[&]{return s.api.BeginFrame(s.session,&begin);}),"Begin XR frame");
    struct Lease {State& s;XrTime time;bool begun{true};std::array<bool,2> waited{},released{};
        void release(){for(UINT i=0;i<2;++i)if(waited[i]&&!released[i]){XrSwapchainImageReleaseInfo r{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};xrcheck(vrperf::call("OpenXR / ReleaseSwapchainImage",[&]{return s.api.ReleaseSwapchainImage(s.eyes[i].chain,&r);}),"Release XR image");released[i]=true;}}
        void end(const XrCompositionLayerBaseHeader* layer){release();XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};end.displayTime=time;end.environmentBlendMode=s.blend;end.layerCount=layer?1u:0u;end.layers=layer?&layer:nullptr;begun=false;xrcheck(vrperf::call("OpenXR / EndFrame",[&]{return s.api.EndFrame(s.session,&end);}),"End XR frame");if(layer)s.lastDisplayTime=time;}
        ~Lease(){if(begun){try{end(nullptr);}catch(...){}}}
    } lease{s,time.predictedDisplayTime};
    if(s.overlapWait&&!s.exitRequested)s.queue_wait();
    const auto runtimeTime=time.predictedDisplayTime;
    if(s.extraFrame&&time.predictedDisplayPeriod>0&&runtimeTime>0&&runtimeTime<=INT64_MAX-time.predictedDisplayPeriod){time.predictedDisplayTime+=time.predictedDisplayPeriod;lease.time=time.predictedDisplayTime;}
    if(renderWithPose&&s.lastDisplayTime&&time.predictedDisplayPeriod>0&&s.lastDisplayTime<=INT64_MAX-time.predictedDisplayPeriod){time.predictedDisplayTime=std::max(time.predictedDisplayTime,s.lastDisplayTime+time.predictedDisplayPeriod);lease.time=time.predictedDisplayTime;}
    ++s.sequence;if(!time.shouldRender||s.exitRequested){s.schedule.invalidate();s.refreshStereo=true;lease.end(nullptr);performance.complete();return false;}
    std::array<XrView,2> views{{{XR_TYPE_VIEW},{XR_TYPE_VIEW}}};XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};locate.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;locate.displayTime=time.predictedDisplayTime;locate.space=s.local;XrViewState valid{XR_TYPE_VIEW_STATE};uint32_t count{};auto viewResult=vrperf::call("OpenXR / LocateViews",[&]{return s.api.LocateViews(s.session,&locate,&valid,2,&count,views.data());});
    if(XR_FAILED(viewResult)&&time.predictedDisplayTime!=runtimeTime){time.predictedDisplayTime=runtimeTime;lease.time=runtimeTime;locate.displayTime=runtimeTime;viewResult=s.api.LocateViews(s.session,&locate,&valid,2,&count,views.data());}
    xrcheck(viewResult,"Locate XR eyes");performance.metadata(time.predictedDisplayTime,time.predictedDisplayPeriod,0);
    constexpr auto flags=XR_VIEW_STATE_ORIENTATION_VALID_BIT|XR_VIEW_STATE_POSITION_VALID_BIT|XR_VIEW_STATE_ORIENTATION_TRACKED_BIT|XR_VIEW_STATE_POSITION_TRACKED_BIT;
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};xrcheck(s.api.LocateSpace(s.view,s.local,time.predictedDisplayTime,&head),"Locate XR head");constexpr auto headFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if(count!=2||(valid.viewStateFlags&flags)!=flags||(head.locationFlags&headFlags)!=headFlags){s.schedule.invalidate();s.refreshStereo=true;lease.end(nullptr);performance.complete();return false;}
    if(s.referenceChanges.apply(time.predictedDisplayTime)){s.schedule.invalidate();s.refreshStereo=true;s.modeRefresh=true;}
    Frame frame{s.sequence,time.predictedDisplayTime,pose(head.pose)};frame.referenceSpaceGeneration=s.referenceChanges.generation();frame.predictedPeriod=time.predictedDisplayPeriod;frame.resolutionGeneration=s.resolutionGeneration;std::array<XrCompositionLayerProjectionView,2> submitted{{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};std::array<uint32_t,2> indices{};
    const auto cullingAhead=std::max(s.predictionAhead,s.interpolationCullingAhead);
    if((s.futurePrediction||s.interpolationCullingAhead)&&time.predictedDisplayPeriod>0&&time.predictedDisplayTime>0&&cullingAhead<=uint64_t((INT64_MAX-time.predictedDisplayTime)/time.predictedDisplayPeriod)){
        auto nextLocate=locate;nextLocate.displayTime+=time.predictedDisplayPeriod*cullingAhead;
        if(!s.referenceChanges.crosses(time.predictedDisplayTime,nextLocate.displayTime)){std::array<XrView,2> next{{{XR_TYPE_VIEW},{XR_TYPE_VIEW}}};XrViewState nextValid{XR_TYPE_VIEW_STATE};uint32_t nextCount{};XrSpaceLocation nextHead{XR_TYPE_SPACE_LOCATION};
        const auto nextResult=s.api.LocateViews(s.session,&nextLocate,&nextValid,2,&nextCount,next.data());const auto headResult=s.api.LocateSpace(s.view,s.local,nextLocate.displayTime,&nextHead);
        if(XR_SUCCEEDED(nextResult)&&XR_SUCCEEDED(headResult)&&nextCount==2&&(nextValid.viewStateFlags&flags)==flags&&(nextHead.locationFlags&headFlags)==headFlags){frame.nextPredictedTime=nextLocate.displayTime;frame.nextHead=pose(nextHead.pose);for(UINT i=0;i<2;++i){const auto& f=next[i].fov;frame.nextViews[i]={pose(next[i].pose),{f.angleLeft,f.angleRight,f.angleDown,f.angleUp},s.eyes[i].extent};}frame.nextViewsKnown=true;}
        }
    }
    if(s.api.toCounter){LARGE_INTEGER deadline{},frequency{};if(XR_SUCCEEDED(s.api.toCounter(s.instance,time.predictedDisplayTime,&deadline))&&QueryPerformanceFrequency(&frequency)&&frequency.QuadPart>0){frame.deadlineQpc=deadline.QuadPart;frame.qpcFrequency=frequency.QuadPart;}}
    if(s.generationAhead&&time.predictedDisplayPeriod>0&&time.predictedDisplayTime>0&&s.generationAhead<=uint64_t((INT64_MAX-time.predictedDisplayTime)/time.predictedDisplayPeriod)){
        auto nextLocate=locate;nextLocate.displayTime+=time.predictedDisplayPeriod*s.generationAhead;
        if(!s.referenceChanges.crosses(time.predictedDisplayTime,nextLocate.displayTime)){
            std::array<XrView,2> next{{{XR_TYPE_VIEW},{XR_TYPE_VIEW}}};XrViewState nextValid{XR_TYPE_VIEW_STATE};uint32_t nextCount{};
            if(XR_SUCCEEDED(s.api.LocateViews(s.session,&nextLocate,&nextValid,2,&nextCount,next.data()))&&nextCount==2&&(nextValid.viewStateFlags&flags)==flags){
                frame.generationTime=nextLocate.displayTime;for(UINT i=0;i<2;++i){const auto& f=next[i].fov;frame.generationViews[i]={pose(next[i].pose),{f.angleLeft,f.angleRight,f.angleDown,f.angleUp},s.eyes[i].extent};}frame.generationViewsKnown=true;
            }
        }
    }

    for(UINT i=0;i<2;++i){const auto& f=views[i].fov;frame.cullingViews[i]={pose(views[i].pose),{f.angleLeft,f.angleRight,f.angleDown,f.angleUp},s.eyes[i].extent};}frame.cullingViewsKnown=true;
    frame.monoscopic=s.monoscopic;if(s.monoscopic){
        const auto f=mono_projection_fov(frame.head,{pose(views[0].pose),pose(views[1].pose)},{{{views[0].fov.angleLeft,views[0].fov.angleRight,views[0].fov.angleDown,views[0].fov.angleUp},{views[1].fov.angleLeft,views[1].fov.angleRight,views[1].fov.angleDown,views[1].fov.angleUp}}});
        for(auto& view:views){view.pose=head.pose;view.fov={f.left,f.right,f.up,f.down};}
    }
    frame.renderMask=s.monoscopic?1u:s.modeRefresh?3u:s.schedule.mask(s.refreshStereo,s.blackFrames);frame.alternating=!s.monoscopic&&s.schedule.enabled();frame.blackMask=frame.alternating&&s.blackFrames?(frame.renderMask^3u):0u;
    for(UINT i=0;i<2;++i){const auto& f=views[i].fov;frame.views[i]={pose(views[i].pose),{f.angleLeft,f.angleRight,f.angleDown,f.angleUp},s.monoscopic?s.eyes[0].extent:s.eyes[i].extent};}
    for(UINT i=0;i<2;++i){if(!((frame.renderMask|frame.blackMask)&(1u<<i)))continue;auto& eye=s.eyes[i];XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};xrcheck(vrperf::call("OpenXR / AcquireSwapchainImage",[&]{return s.api.AcquireSwapchainImage(eye.chain,&acquire,&indices[i]);}),"Acquire XR image");XrSwapchainImageWaitInfo ready{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};ready.timeout=XR_INFINITE_DURATION;const auto result=vrperf::call("OpenXR / WaitSwapchainImage",[&]{return s.api.WaitSwapchainImage(eye.chain,&ready);});xrcheck(result,"Wait XR image");require(result==XR_SUCCESS,"XR image wait incomplete");lease.waited[i]=true;require(indices[i]<eye.images.size(),"XR acquired image index");}
    performance.metadata(time.predictedDisplayTime,time.predictedDisplayPeriod,frame.renderMask,frame.blackMask,frame.monoscopic,frame.alternating);
    int64_t requestedDisplayTime{};
    for(UINT i=0;i<2;++i){
        vrperf::Eye performanceEye{int(i)};
        if(s.monoscopic&&i==1){

            submitted[1]=submitted[0];
            if(s.observer){frame.firstEye=false;frame.lastEye=true;s.observer(s.observerUser,frame,1,s.eyes[0].images[indices[0]].texture,s.format);}continue;
        }
        auto& eye=s.eyes[i];if(frame.renderMask&(1u<<i)){vrperf::gpu_mark(s.context.Get(),"OpenXR / Eye rendering");frame.firstEye=i==0||frame.renderMask==2;frame.lastEye=i==1||frame.renderMask==1;if(renderWithPose){const auto output=renderWithPose(user,frame,i,eye.images[indices[i]].texture,s.format);const auto target=output.displayTime?output.displayTime:frame.predictedTime;require(target>=frame.predictedTime&&(!requestedDisplayTime||requestedDisplayTime==target),"Stereo views require one non-early display slot");requestedDisplayTime=target;lease.time=target;(void)projection(output.fov,.1f,100.f,DepthRange::D3D);eye.renderedPose=rendered_pose(output.pose);eye.renderedFov={output.fov.left,output.fov.right,output.fov.up,output.fov.down};}else{render(user,frame,i,eye.images[indices[i]].texture,s.format);eye.renderedPose=views[i].pose;eye.renderedFov=views[i].fov;}++s.renderCounts[i];eye.rendered=true;}else if(frame.blackMask&(1u<<i)){vrperf::gpu_mark(s.context.Get(),"OpenXR / Black eye");auto& target=eye.blackTargets[indices[i]];if(!target){D3D11_RENDER_TARGET_VIEW_DESC desc{};desc.Format=s.format;desc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;require(SUCCEEDED(s.device->CreateRenderTargetView(eye.images[indices[i]].texture,&desc,&target)),"XR black-frame RTV");}const float black[4]{0,0,0,1};s.context->ClearRenderTargetView(target.Get(),black);++s.blackCounts[i];eye.renderedPose=views[i].pose;eye.renderedFov=views[i].fov;eye.rendered=true;}
        if(s.observer&&((frame.renderMask|frame.blackMask)&(1u<<i))){frame.firstEye=i==0||(frame.renderMask|frame.blackMask)==2;frame.lastEye=!s.monoscopic&&(i==1||(frame.renderMask|frame.blackMask)==1);s.observer(s.observerUser,frame,i,eye.images[indices[i]].texture,s.format);}

        require(eye.rendered,"Retained XR eye was not initialized");auto& projection=submitted[i];projection.pose=eye.renderedPose;projection.fov=eye.renderedFov;projection.subImage.swapchain=eye.chain;projection.subImage.imageRect.extent={int32_t(eye.extent.width),int32_t(eye.extent.height)};
    }
    vrperf::gpu_finish();vrperf::call("DX11 / Flush XR submission",[&]{s.context->Flush();});
#ifdef P5RVR_DEBUG_VR_ANALYZER
    if(vrperf::state()==2){LARGE_INTEGER deadline{};const bool converted=s.api.toCounter&&XR_SUCCEEDED(s.api.toCounter(s.instance,lease.time,&deadline));performance.submission(lease.time,converted?deadline.QuadPart:0);}
#endif
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};layer.space=s.local;layer.viewCount=2;layer.views=submitted.data();lease.end(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer));s.schedule.commit(frame.renderMask);s.modeRefresh=false;if(frame.renderMask==3||frame.blackMask)s.refreshStereo=false;++s.pairs;performance.complete();return true;
}
void XrRuntime::request_monoscopic(bool enabled){auto& s=*state_;s.thread();if(s.monoscopic==enabled)return;s.monoscopic=enabled;s.modeRefresh=true;s.schedule.invalidate();s.refreshStereo=true;}
void XrRuntime::request_future_prediction(bool enabled){auto& s=*state_;s.thread();s.futurePrediction=enabled;}
void XrRuntime::request_prediction_ahead(uint32_t periods){auto& s=*state_;s.thread();require(periods>0,"OpenXR prediction periods");s.predictionAhead=periods;s.futurePrediction=true;}
void XrRuntime::ensure_prediction_ahead(uint32_t periods){auto& s=*state_;s.thread();require(periods>0,"OpenXR minimum prediction periods");s.predictionAhead=std::max(s.predictionAhead,periods);s.futurePrediction=true;}
void XrRuntime::request_interpolation_prediction_ahead(uint32_t periods){auto& s=*state_;s.thread();s.generationAhead=periods;}
void XrRuntime::request_interpolation_culling_ahead(uint32_t periods){auto& s=*state_;s.thread();s.interpolationCullingAhead=periods;}
void XrRuntime::request_extra_frame(bool enabled){auto& s=*state_;s.thread();s.extraFrame=enabled;}
void XrRuntime::request_wait_overlap(bool enabled){auto& s=*state_;s.thread();s.overlapWait=enabled;}
void XrRuntime::request_exit(){auto& s=*state_;s.thread();s.exitRequested=true;}
bool XrRuntime::stopped()const{return state_->ended;}
Extent XrRuntime::recommended(UINT eye)const{require(eye<2,"XR eye index");return state_->eyes[eye].recommended;}
Extent XrRuntime::extent(UINT eye)const{require(eye<2,"XR eye index");return state_->eyes[eye].extent;}
const char* XrRuntime::name()const{return state_->runtime;}uint64_t XrRuntime::submitted()const{return state_->pairs;}
}

DXGI_FORMAT p5rvr::XrRuntime::color_format()const{return state_->format;}

void p5rvr::XrRuntime::request_render_scale(float scale){auto& s=*state_;s.thread();require(s.session&&!s.exitRequested&&!s.ended,"XR scale change after shutdown");require(std::isfinite(scale)&&scale>0&&scale<=2,"OpenXR render scale");s.requestedScale=scale;s.resizeRequested=true;}
p5rvr::XrRuntime::Resolution p5rvr::XrRuntime::resolution()const{const auto& s=*state_;Resolution result;result.generation=s.resolutionGeneration;for(unsigned i=0;i<2;++i){result.recommended[i]=s.eyes[i].recommended;result.submitted[i]=s.eyes[i].extent;}return result;}

void p5rvr::XrRuntime::request_stereo_refresh(){auto& s=*state_;s.thread();s.refreshStereo=true;}

std::array<uint64_t,2> p5rvr::XrRuntime::rendered_views()const{return state_->renderCounts;}

std::array<uint64_t,2> p5rvr::XrRuntime::black_views()const{return state_->blackCounts;}
void p5rvr::XrRuntime::set_output_observer(void* user,Render observer){auto& s=*state_;s.thread();s.observerUser=user;s.observer=observer;}

void p5rvr::XrRuntime::request_alternate_eye_rendering(bool enabled,bool blackFrames){auto& s=*state_;s.thread();s.schedule=AlternateEyeSchedule(enabled);s.blackFrames=blackFrames;s.modeRefresh=true;s.refreshStereo=true;}
void p5rvr::XrRuntime::request_controller_settings(const controllers::Settings& settings){auto& s=*state_;s.thread();if(s.input)s.input->configure(settings);}
