#include "src/renderer/shared/diagnostics.h"
#include "src/renderer/shared/runtime_startup.h"
#include "src/host/render_trace.h"
#include "src/host/shader_capture.h"
#include "src/host/feature_host.h"
#include "src/host/gpu_service.h"
#include "src/renderer/shared/stereo_replay.h"
#include "src/renderer/shared/native_d3d11.h"
#include "src/renderer/shared/hook_lock.h"
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include "third_party/minhook/include/MinHook.h"
#include <array>
#include <atomic>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
using PresentFn=HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);
using TargetsFn=void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*);
using TargetsUavFn=void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*,UINT,UINT,ID3D11UnorderedAccessView* const*,const UINT*);
using ExecuteFn=void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);
using Present1Fn=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*,UINT,UINT,const DXGI_PRESENT_PARAMETERS*);
PresentFn originalPresent{};Present1Fn originalPresent1{};
thread_local unsigned presentDepth{};
ExecuteFn originalExecute{};
std::atomic<ID3D11DeviceContext*> gameContext{};
std::atomic<ID3D11Device*> startupDevice{};std::atomic<ID3D11DeviceContext*> startupContext{};std::atomic<DWORD> startupOwner{};
std::atomic<IDXGISwapChain*> mainChain{};
std::atomic<uint64_t> frame{};
std::atomic<bool> sample{};
std::atomic<FeatureHost*> frameFeatures{};
std::atomic<GpuService*> frameGpu{};
std::atomic<StereoReplay*> frameStereo{};
std::atomic<uint64_t> nativeAdapter{};
std::atomic<bool> nativeVerified{};
std::atomic<unsigned> contextSetup{};
ComPtr<ID3D11DeviceContext> activeNativeContext;
void* activeContextEntries[4]{};
bool initialize_game_context(ID3D11DeviceContext*);
struct Resource { uintptr_t identity{}; D3D11_TEXTURE2D_DESC desc{}; };
struct Event {
    uint64_t frame{}; DWORD thread{}; unsigned kind{}, count{}, contextType{}; uintptr_t chain{}, device{}, context{}, commandList{};
    DXGI_ADAPTER_DESC adapter{}; D3D_FEATURE_LEVEL feature{};
    Resource targets[8]{}, depth{}; DXGI_SWAP_CHAIN_DESC swap{};
    UINT viewportCount{}; D3D11_VIEWPORT viewports[16]{};
};
SRWLOCK eventLock=SRWLOCK_INIT;
std::array<Event,256> events;
size_t eventCount{};
std::atomic<unsigned> dropped{};
void push(const Event& e) {
    if (!TryAcquireSRWLockExclusive(&eventLock)) {++dropped; return;}
    if (eventCount<events.size()) events[eventCount++]=e; else ++dropped;
    ReleaseSRWLockExclusive(&eventLock);
}
template<class View> Resource describe(View* view) {
    Resource out{};
    if (!view) return out;
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    if (!resource) return out;
    out.identity=reinterpret_cast<uintptr_t>(resource.Get());
    ComPtr<ID3D11Texture2D> texture;
    if (SUCCEEDED(resource.As(&texture))) texture->GetDesc(&out.desc);
    return out;
}
void capture_targets(ID3D11DeviceContext* context,UINT count,ID3D11RenderTargetView* const* views,ID3D11DepthStencilView* depth,unsigned kind) {
    if (!capture_enabled.load(std::memory_order_relaxed) || !sample.load(std::memory_order_relaxed)) return;
    Event e{}; e.kind=kind; e.frame=frame.load(std::memory_order_relaxed)+1; e.thread=GetCurrentThreadId();
    e.context=reinterpret_cast<uintptr_t>(context); e.contextType=context->GetType();
    e.count=std::min(count,8u);
    if (views) for (unsigned i=0;i<e.count;++i) e.targets[i]=describe(views[i]);
    e.depth=describe(depth);
    e.viewportCount=16; context->RSGetViewports(&e.viewportCount,e.viewports);
    push(e);
}
void STDMETHODCALLTYPE execute(ID3D11DeviceContext* context,ID3D11CommandList* list,BOOL restore) {
    const auto token=trace_execute(context,list,restore);
    if (capture_enabled.load(std::memory_order_relaxed) && sample.load(std::memory_order_relaxed)) {
        Event e{}; e.kind=3; e.frame=frame.load(std::memory_order_relaxed)+1; e.thread=GetCurrentThreadId();
        e.context=reinterpret_cast<uintptr_t>(context); e.commandList=reinterpret_cast<uintptr_t>(list); push(e);
    }
    originalExecute(context,list,restore);
    trace_execute_complete(context,restore,token);
}
Presentation observe_present(IDXGISwapChain* chain,UINT flags) {

    if (capture_enabled.load(std::memory_order_relaxed) && !(flags&DXGI_PRESENT_TEST)) {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (SUCCEEDED(chain->GetDesc(&desc))) {
            DWORD pid{}; GetWindowThreadProcessId(desc.OutputWindow,&pid);
            if (pid==GetCurrentProcessId() && IsWindowVisible(desc.OutputWindow)) {
                IDXGISwapChain* expected=nullptr;
                mainChain.compare_exchange_strong(expected,chain);
                if (chain==mainChain.load()) {
                    ComPtr<ID3D11Device> currentDevice;ComPtr<ID3D11DeviceContext> currentContext;
                    if(SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&currentDevice)))){
                        currentDevice->GetImmediateContext(&currentContext);initialize_game_context(currentContext.Get());
                    }
                    auto n=++frame;
                    if (n==1 || n%300==0) {
                        ComPtr<ID3D11Device> device;
                        if (SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device)))) {
                            ComPtr<ID3D11DeviceContext> context; device->GetImmediateContext(&context);

                            gameContext.store(context.Get());
                            install_shader_capture(device.Get());
                            NativeDeviceInfo nativeInfo{};if(auto native=native_d3d11_device(device.Get(),&nativeInfo)){
                                nativeAdapter.store(uint64_t(nativeInfo.adapter.LowPart)|(uint64_t(uint32_t(nativeInfo.adapter.HighPart))<<32));nativeVerified.store(true,std::memory_order_release);
                            }
                            Event e{}; e.kind=0; e.frame=n; e.thread=GetCurrentThreadId(); e.swap=desc;
                            e.chain=reinterpret_cast<uintptr_t>(chain); e.device=reinterpret_cast<uintptr_t>(device.Get());
                            e.context=reinterpret_cast<uintptr_t>(context.Get()); e.feature=device->GetFeatureLevel();
                            ComPtr<IDXGIDevice> dxgiDevice; ComPtr<IDXGIAdapter> adapter;
                            if (SUCCEEDED(device.As(&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) adapter->GetDesc(&e.adapter);
                            ComPtr<ID3D11Texture2D> backbuffer;
                            if (SUCCEEDED(chain->GetBuffer(0,IID_PPV_ARGS(&backbuffer)))) {
                                e.targets[0].identity=reinterpret_cast<uintptr_t>(backbuffer.Get());
                                backbuffer->GetDesc(&e.targets[0].desc);
                            }
                            push(e);
                        }
                    }
                    sample.store(n==1 || n%300==0,std::memory_order_relaxed);
                }
            }
        }
    }
    if(chain==mainChain.load()&&!(flags&DXGI_PRESENT_TEST))if(auto host=frameFeatures.load(std::memory_order_acquire)){
        ComPtr<ID3D11Texture2D> backbuffer;
        if(SUCCEEDED(chain->GetBuffer(0,IID_PPV_ARGS(&backbuffer)))){
            D3D11_TEXTURE2D_DESC d{};backbuffer->GetDesc(&d);LARGE_INTEGER time{};QueryPerformanceCounter(&time);
            features::v2::Frame info{};info.number=frame.load();info.qpc=uint64_t(time.QuadPart);info.thread=GetCurrentThreadId();
            info.width=d.Width;info.height=d.Height;info.format=d.Format;info.flags=flags;info.nativeVerified=uint32_t(nativeVerified.load(std::memory_order_acquire));
            const auto adapter=nativeAdapter.load();info.adapterLow=uint32_t(adapter);info.adapterHigh=int32_t(adapter>>32);
            host->observe_frame(info);
        }
    }
    if(chain==mainChain.load()&&!(flags&DXGI_PRESENT_TEST))if(auto gpu=frameGpu.load(std::memory_order_acquire)){
        try{ComPtr<ID3D11Device> device;if(gpu->needs_pump()&&SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device))))if(auto native=native_d3d11_device(device.Get())){
            ComPtr<ID3D11DeviceContext> immediate;native->GetImmediateContext(&immediate);gpu->pump(native.Get(),immediate.Get(),!trace_busy());
        }}catch(...){gpu->request_drain();log("GPU service exception; admission stopped, resources retained until completion");}
    }

    if(chain==mainChain.load()&&!(flags&DXGI_PRESENT_TEST))if(auto stereo=frameStereo.load(std::memory_order_acquire)){
        try{if(stereo->needs_pump()){
            ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
            if(SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device))))if(auto native=native_d3d11_device(device.Get())){
                native->GetImmediateContext(&context);const auto result=stereo->pump(context.Get());
                if(result!=StereoReplay::Result::Ok){stereo->request_drain();log("STEREO pump rejected result=%u resources=RETAINED",unsigned(result));}
            }
        }}catch(...){stereo->request_drain();log("STEREO pump exception; resource admission stopped");}
    }
    return chain==mainChain.load()?trace_present_begin(chain,frame.load(),flags):Presentation{};
}
struct PresentDepth {PresentDepth(){++presentDepth;}~PresentDepth(){--presentDepth;}};
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* chain,UINT sync,UINT flags){
    const bool nested=presentDepth!=0;PresentDepth depth;Presentation token{};
    if(!nested)try{token=observe_present(chain,flags);}catch(...){trace_observation_failed();}
    const auto result=originalPresent(chain,sync,flags);
    if(!nested)try{trace_present_end(token,result);}catch(...){trace_observation_failed();}return result;
}
HRESULT STDMETHODCALLTYPE present1(IDXGISwapChain1* chain,UINT sync,UINT flags,const DXGI_PRESENT_PARAMETERS* parameters){
    const bool nested=presentDepth!=0;PresentDepth depth;Presentation token{};
    if(!nested)try{token=observe_present(chain,flags);}catch(...){trace_observation_failed();}
    const auto result=originalPresent1(chain,sync,flags,parameters);
    if(!nested)try{trace_present_end(token,result);}catch(...){trace_observation_failed();}return result;
}
bool create_hook(void* target,void* detour,void** original) {
    const auto result=MH_CreateHook(target,detour,original);
    log("HOOK create target=%p result=%s",target,MH_StatusToString(result));
    return result==MH_OK;
}
bool initialize_game_context(ID3D11DeviceContext* context){
    if(!context)return false;
    constexpr unsigned indices[]={0,12,58,110};auto table=*reinterpret_cast<void***>(context);
    if(contextSetup.load()==2){
        bool same=context==activeNativeContext.Get();for(unsigned i=0;i<4;++i)same=same&&table[indices[i]]==activeContextEntries[i];
        if(!same){contextSetup.store(3);trace_observation_failed();trace_context_ready(false);log("D3D11 active native context changed; trace admission stopped");}
        return same;
    }
    unsigned expected=0;if(!contextSetup.compare_exchange_strong(expected,1))return false;
    try{
        auto native=native_d3d11_context(context);ComPtr<ID3D11Device> device;
        if(native)native->GetDevice(&device);ComPtr<ID3D11DeviceContext> deferred;
        if(!native||!device||FAILED(device->CreateDeferredContext(0,&deferred))||!native_d3d11_context(deferred.Get())){
            contextSetup.store(3);trace_context_ready(false);log("D3D11 active native context validation failed");return false;}
        ComPtr<ID3D11DeviceContext1> immediate1,deferred1;native.As(&immediate1);deferred.As(&deferred1);
        std::unique_lock lock(host_hook_mutex());auto cv=*reinterpret_cast<void***>(native.Get());
        const bool executeCreated=create_hook(cv[58],reinterpret_cast<void*>(&execute),reinterpret_cast<void**>(&originalExecute));
        bool ok=executeCreated&&install_context_trace(cv,0)&&install_context_trace(*reinterpret_cast<void***>(deferred.Get()),1);
        if(ok&&immediate1)ok=install_context1_trace(*reinterpret_cast<void***>(immediate1.Get()),0);
        if(ok&&deferred1)ok=install_context1_trace(*reinterpret_cast<void***>(deferred1.Get()),1);
        if(ok)ok=MH_QueueEnableHook(cv[58])==MH_OK&&MH_ApplyQueued()==MH_OK;
        if(!ok){cancel_context_trace_hooks();if(executeCreated)MH_QueueDisableHook(cv[58]);MH_ApplyQueued();}
        if(ok){startupDevice.store(device.Get());startupContext.store(native.Get());startupOwner.store(GetCurrentThreadId(),std::memory_order_release);activeNativeContext=native;for(unsigned i=0;i<4;++i)activeContextEntries[i]=cv[indices[i]];trace_target_observer(&capture_targets);}
        contextSetup.store(ok?2:3);trace_context_ready(ok);
        log("D3D11 capture layer=NATIVE_INTERFACES source=ACTIVE_GAME_DEVICE immediate=%p deferred=%p execute=%p feature=0x%x installation=%s",native.Get(),deferred.Get(),cv[58],device->GetFeatureLevel(),ok?"OK":"FAILED");
        return ok;
    }catch(...){std::scoped_lock lock(host_hook_mutex());cancel_context_trace_hooks();if(originalExecute&&context)MH_QueueDisableHook(table[58]);MH_ApplyQueued();
        contextSetup.store(3);trace_context_ready(false);trace_observation_failed();log("D3D11 active context installation exception; trace admission stopped");return false;}
}
}
void set_frame_feature_host(FeatureHost* host){frameFeatures.store(host,std::memory_order_release);}
void set_frame_gpu_service(GpuService* service){frameGpu.store(service,std::memory_order_release);}
void set_frame_stereo_replay_service(StereoReplay* service){frameStereo.store(service,std::memory_order_release);}
bool install_d3d_observer() {
    const auto status=MH_Initialize();
    if (status!=MH_OK && status!=MH_ERROR_ALREADY_INITIALIZED) return false;

    const auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc=DefWindowProcW; wc.hInstance=instance; wc.lpszClassName=L"P5RVrObserverProbe";
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    HWND window=CreateWindowW(wc.lpszClassName,L"P5R VR diagnostic probe",WS_OVERLAPPEDWINDOW,0,0,64,64,nullptr,nullptr,instance,nullptr);
    if (!window) return false;
    DXGI_SWAP_CHAIN_DESC desc{}; desc.BufferDesc.Width=64; desc.BufferDesc.Height=64;
    desc.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count=1;
    desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount=1; desc.OutputWindow=window;
    desc.Windowed=TRUE; desc.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
    ComPtr<IDXGISwapChain> chain; ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    const auto hr=D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
        &desc,&chain,&device,nullptr,&context);
    log("D3D11 hidden probe hr=0x%08lx",hr);
    if (FAILED(hr)) {DestroyWindow(window); return false;}
    log("Shader creation capture installation=%s",install_shader_capture(device.Get())?"OK":"PARTIAL_OR_UNAVAILABLE");

    auto nativeChain=native_dxgi_swapchain(chain.Get());
    if(!nativeChain){trace_context_ready(false);chain.Reset();context.Reset();device.Reset();DestroyWindow(window);return false;}
    ComPtr<IDXGISwapChain1> extendedChain;nativeChain.As(&extendedChain);
    std::unique_lock hookLock(host_hook_mutex());auto sv=*reinterpret_cast<void***>(nativeChain.Get());
    const bool presentCreated=create_hook(sv[8],reinterpret_cast<void*>(&present),reinterpret_cast<void**>(&originalPresent));
    bool ok=presentCreated;void* extendedPresent=nullptr;bool extendedCreated=false;
    if(ok&&extendedChain){auto v=*reinterpret_cast<void***>(extendedChain.Get());extendedPresent=v[22];
        extendedCreated=create_hook(extendedPresent,reinterpret_cast<void*>(&present1),reinterpret_cast<void**>(&originalPresent1));ok=extendedCreated;}
    if(ok){ok=MH_QueueEnableHook(sv[8])==MH_OK;if(extendedPresent)ok=(MH_QueueEnableHook(extendedPresent)==MH_OK)&&ok;ok=(MH_ApplyQueued()==MH_OK)&&ok;}
    if(!ok){if(presentCreated)MH_QueueDisableHook(sv[8]);if(extendedCreated)MH_QueueDisableHook(extendedPresent);MH_ApplyQueued();
        log("D3D11 presentation setup incomplete; owned hooks disabled, shader/preexisting hooks preserved");}
    trace_context_ready(false);log("D3D11 native presentation installation=%s context_hooks=WAITING_FOR_ACTIVE_GAME_DEVICE",ok?"OK":"FAILED");
    hookLock.unlock();extendedChain.Reset();nativeChain.Reset();chain.Reset();context.Reset();device.Reset();DestroyWindow(window);
    return ok;
}
void drain_d3d_events() {

    static std::array<Event,256> batch;
    AcquireSRWLockExclusive(&eventLock);
    const auto count=eventCount;
    std::copy_n(events.begin(),count,batch.begin()); eventCount=0;
    ReleaseSRWLockExclusive(&eventLock);
    for (size_t i=0;i<count;++i) {
        const auto& e=batch[i];
        if (!e.kind) {
            const auto& d=e.targets[0].desc;
            log("PRESENT frame=%llu thread=%lu chain=%p device=%p context=%p hwnd=%p backbuffer=%ux%u format=%u samples=%u windowed=%d adapter=%ls luid=%08lx:%08lx feature=0x%x",
                e.frame,e.thread,reinterpret_cast<void*>(e.chain),reinterpret_cast<void*>(e.device),reinterpret_cast<void*>(e.context),e.swap.OutputWindow,d.Width,d.Height,d.Format,d.SampleDesc.Count,e.swap.Windowed,e.adapter.Description,static_cast<unsigned long>(e.adapter.AdapterLuid.HighPart),e.adapter.AdapterLuid.LowPart,e.feature);
        } else if (e.kind==3) {
            log("COMMAND_LIST frame=%llu thread=%lu context=%p list=%p",e.frame,e.thread,reinterpret_cast<void*>(e.context),reinterpret_cast<void*>(e.commandList));
        } else {
            log("PASS frame=%llu thread=%lu context=%p context_type=%u api=%s color_count=%u depth=%p depth_size=%ux%u viewport_count=%u viewport0=%.0fx%.0f phase=BIND viewport_timing=BEFORE_BIND",
                e.frame,e.thread,reinterpret_cast<void*>(e.context),e.contextType,e.kind==1?"OMSetRenderTargets":"OMSetRenderTargetsAndUnorderedAccessViews",e.count,
                reinterpret_cast<void*>(e.depth.identity),e.depth.desc.Width,e.depth.desc.Height,e.viewportCount,
                e.viewportCount?e.viewports[0].Width:0,e.viewportCount?e.viewports[0].Height:0);
            for (unsigned j=0;j<e.count;++j) {
                const auto& r=e.targets[j];
                log("TARGET frame=%llu slot=%u resource=%p size=%ux%u format=%u samples=%u bind=0x%x",e.frame,j,reinterpret_cast<void*>(r.identity),r.desc.Width,r.desc.Height,r.desc.Format,r.desc.SampleDesc.Count,r.desc.BindFlags);
            }
        }
    }
    const auto lost=dropped.exchange(0);
    if (lost) log("OBSERVER dropped_events=%u capture_complete=NO",lost);
}
}

namespace p5rvr {bool runtime_startup_context(RuntimeStartupBindings& output){const auto owner=startupOwner.load(std::memory_order_acquire);if(!owner||contextSetup.load()!=2)return false;output.device=startupDevice.load();output.context=startupContext.load();output.owner=owner;return output.device&&output.context;}}
