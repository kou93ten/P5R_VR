#include "src/renderer/shared/runtime_startup.h"
#include "src/renderer/shared/runtime_startup_retry.h"
#include "src/settings/launch_render_settings.h"
#include "src/renderer/shared/diagnostics.h"
#include "src/game/runtime/exact_guard.h"
#include "src/renderer/shared/native_d3d11.h"
#include "src/game/runtime/protected_scenarios.h"
#include "src/renderer/runtime/context_methods.h"
#include <map>
#include <set>
#include <mutex>
#include <fstream>
#include <vector>

extern "C" DWORD WINAPI P5RDebugStart(void*);
namespace {
using namespace p5rvr;
std::mutex startupMutex;bool attempted{};DWORD startupResult{ERROR_NOT_READY};
using Values=std::map<std::wstring,std::wstring>;
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::filesystem::path module_path(HMODULE module){wchar_t path[32768]{};require(GetModuleFileNameW(module,path,32768)!=0,"Runtime module path");return path;}
HMODULE owner(const void* address){HMODULE module{};require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(address),&module)!=0,"Runtime symbol owner");return module;}
std::wstring prefix(const void* address){unsigned char bytes[16]{};require(safe_copy(bytes,address,sizeof(bytes)),"Runtime symbol bytes");std::wstring out;constexpr wchar_t hex[]=L"0123456789abcdef";for(auto byte:bytes){out+=hex[byte>>4];out+=hex[byte&15];}return out;}
void save(const std::filesystem::path& folder,const wchar_t* file,const wchar_t* section,const Values& values){
    std::wofstream out(folder/file,std::ios::trunc);require(bool(out),"Runtime binding file unavailable");out<<L'['<<section<<L"]\n";for(const auto& [key,value]:values)out<<key<<L'='<<value<<L'\n';out.close();require(bool(out),"Runtime binding write failed");WritePrivateProfileStringW(nullptr,nullptr,nullptr,(folder/file).c_str());
}
HMODULE start_module(const std::filesystem::path& folder,const wchar_t* file){
    auto module=GetModuleHandleW(file);require(!module,"Runtime adapter already loaded outside automatic startup");module=LoadLibraryExW((folder/file).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);require(module!=nullptr,"Packaged runtime adapter unavailable");
    const auto start=reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(module,"P5RDebugStart"));require(start&&start(nullptr)==0,"Runtime adapter initialization failed");return module;
}
void* jump_destination(void* input){auto address=reinterpret_cast<uintptr_t>(input);for(unsigned i=0;i<6;++i){unsigned char bytes[16]{};if(!safe_copy(bytes,reinterpret_cast<void*>(address),16))break;if(bytes[0]==0xe9){int32_t offset{};memcpy(&offset,bytes+1,4);address+=5+offset;}else if(bytes[0]==0xff&&bytes[1]==0x25){int32_t offset{};memcpy(&offset,bytes+2,4);uintptr_t next{};if(!safe_copy(&next,reinterpret_cast<void*>(address+6+offset),8))break;address=next;}else break;}return reinterpret_cast<void*>(address);}
}

extern "C" __declspec(dllexport) DWORD WINAPI P5RVrRuntimeStart(const p5rvr::RuntimeStartupBindings* input){
    using namespace p5rvr;std::lock_guard lock(startupMutex);if(attempted)return startupResult;
    RuntimeStartupBindings b;if(!input||!safe_copy(&b,input,sizeof(b))||b.size!=sizeof(b)||b.abi!=1||b.count>32||!b.device||!b.context||!b.owner)return ERROR_INVALID_PARAMETER;
    if(!validated_host())return ERROR_BAD_EXE_FORMAT;
    attempted=true;
    try{
        const auto core=GetModuleHandleW(L"P5R_VR.dll");require(core!=nullptr,"Runtime host absent");
        auto getSettings=reinterpret_cast<GetLaunchRenderSettings>(GetProcAddress(core,"P5RVrGetLaunchRenderSettings"));LaunchRenderSettings settings;require(getSettings&&getSettings(&settings)==0&&settings.vrEnabled,"VR disabled or launch snapshot unavailable");
        const auto folder=module_path(owner(reinterpret_cast<void*>(&P5RVrRuntimeStart))).parent_path();const auto coreHash=exact_guard::sha(module_path(core).c_str());
        std::map<HMODULE,std::wstring> hashes;auto symbol=[&](Values& values,const std::wstring& name,void* address){require(address!=nullptr,"Runtime symbol missing");auto module=owner(address);auto path=module_path(module);if(!hashes.contains(module))hashes[module]=exact_guard::sha(path.c_str());require(!hashes[module].empty(),"Runtime module hash unavailable");values[name+L"Module"]=path.filename().wstring();values[name+L"Sha256"]=hashes[module];values[name+L"Rva"]=std::to_wstring(reinterpret_cast<uintptr_t>(address)-reinterpret_cast<uintptr_t>(module));values[name+L"Prefix"]=prefix(address);};
        Values camera{{L"Pid",std::to_wstring(GetCurrentProcessId())}};symbol(camera,L"Builder",b.builder);
        camera[L"BeforePrefix"]=prefix(reinterpret_cast<void*>(game_base+0x1b1cc3));camera[L"AfterPrefix"]=prefix(reinterpret_cast<void*>(game_base+0x1b250d));camera[L"VisibilityPrefix"]=prefix(reinterpret_cast<void*>(game_base+0x1ef610));
        save(folder,L"camera-driver9.ini",L"Bridge",camera);start_module(folder,L"P5R_CameraDriver9.dll");start_module(folder,L"P5R_VisibilityProbe4.dll");
        save(folder,L"render-size-driver.ini",L"WorldSize",{{L"Pid",std::to_wstring(GetCurrentProcessId())},{L"OwnerThread",std::to_wstring(b.owner)}});start_module(folder,L"P5R_RenderSizeDriver.dll");
        Values presentation{{L"Pid",std::to_wstring(GetCurrentProcessId())},{L"CoreSha256",coreHash},{L"PresentRva",std::to_wstring(reinterpret_cast<uintptr_t>(b.presentBegin)-reinterpret_cast<uintptr_t>(core))},{L"PresentPrefix",prefix(b.presentBegin)}};
        save(folder,L"presentation-probe.ini",L"Bridge",presentation);auto proxy=start_module(folder,L"P5R_PresentationProbe.dll");
        void* presentationSites[3]{};const auto getSites=reinterpret_cast<DWORD(WINAPI*)(void**)>(GetProcAddress(proxy,"P5RPresentationSites"));require(getSites&&getSites(presentationSites)==0,"Presentation adapter bindings missing");
        Values frame{{L"Pid",std::to_wstring(GetCurrentProcessId())},{L"CoreSha256",coreHash},{L"Device",std::to_wstring(reinterpret_cast<uintptr_t>(b.device))},{L"Context",std::to_wstring(reinterpret_cast<uintptr_t>(b.context))},{L"Source",L"0"},{L"Thread",std::to_wstring(b.owner)},{L"LiveHeadset",L"1"},{L"DisableInputCache",L"0"},{L"WaitForForeground",L"0"},{L"ArenaDrawStorage",L"1"},{L"BaselineOnly",L"0"},{L"SizeDriverSha256",exact_guard::sha((folder/L"P5R_RenderSizeDriver.dll").c_str())}};
#ifdef P5R_FRAME_FG_DEVELOPMENT

        for(const auto* key:{L"SimulatedLoader",L"FrameGenerationProof",L"FrameGenerationProofMultiplier",L"FrameGenerationProofBackend",L"FrameGenerationProofWaitOverlap",L"FrameGenerationProofDirectShared",L"FrameGenerationProofAsync",L"FrameGenerationProofPrefetch",L"FrameGenerationProofBatchGeometry"}){
            wchar_t value[32768]{};const auto length=GetPrivateProfileStringW(L"Bridge",key,L"",value,32768,(folder/L"fg-development.ini").c_str());
            require(length<32767,"Private FG override too long");if(length)frame[key]=value;
        }
#endif

        for(const auto& [key,value]:std::initializer_list<std::pair<const wchar_t*,const wchar_t*>>{
            {L"BorrowDrawViews",L"1"},{L"BorrowDrawSamplers",L"1"},
            {L"CacheTextureRoutes",L"1"},{L"CaptureInputAssembler",L"1"},
            {L"CacheInputFacts",L"1"},{L"HashIndexRanges",L"1"},
            {L"ArenaGraphMetadata",L"1"},{L"ShareShaderMetadata",L"1"},
            {L"CacheObserverLease",L"1"},{L"BorrowFixedStates",L"1"},
            {L"ObserveUpdatesOnce",L"1"},
            {L"BorrowGraphSources",L"0"},{L"CacheResourceDescriptions",L"0"},
            {L"CacheResourceBindings",L"0"},{L"BatchImmediateState",L"0"},
            {L"AsyncRetirement",L"1"},{L"CacheCaptureMetadata",L"1"},{L"CompactMotionBindings",L"1"},
            {L"PackPixelConstants",L"1"},{L"PackVertexConstants",L"1"},{L"TrimInactiveOutputs",L"1"},
            {L"DeduplicateNativeUpdates",L"1"},{L"CacheUiStates",L"1"},{L"LeanSeedTextures",L"1"},

            {L"BorrowDrawResources",L"1"},{L"BorrowSnapshotSeeds",L"0"},{L"CacheDynamicGeometry",L"1"},{L"SelectiveConstantRefs",L"1"},{L"DiscoverStateVariants",L"1"},{L"HashViewCache",L"1"},{L"DirectReconstruction",L"1"},{L"CachePoolViews",L"1"},
            {L"StableCpuMetadata",L"1"},{L"CachePipelineChecks",L"1"},{L"DirectPresentationOutput",L"1"},
            {L"RetainPoolMetadata",L"0"},{L"FlushSourceCopies",L"0"},{L"PreciseTimers",L"1"},{L"SeparateRetirementWorker",L"1"},
            {L"FusedUpscaleComposite",L"1"},{L"ProveConditionalOutputs",L"0"},{L"CacheTemporalResources",L"0"},{L"CaptureCpuArena",L"1"},{L"ReserveFrameOperations",L"1"},{L"CacheShaderBindings",L"1"},{L"DiscardFullOutputs",L"1"},{L"FenceReferenceReplay",L"1"},{L"CacheRecordingContexts",L"1"},{L"CapturePipelineDepth",L"2"},{L"ReuseNativeInvariants",L"0"},{L"NonBlockingDesktopMirror",L"0"},{L"BatchDiagnosticLogs",L"1"}})frame[key]=value;
        const auto uiIni=module_path(core).parent_path()/L"P5R_VR.ini";const auto uiSamples=GetPrivateProfileIntW(L"UI",L"MsaaSamples",1,uiIni.c_str());frame[L"UiSamples"]=std::to_wstring(uiSamples==1||uiSamples==2||uiSamples==4||uiSamples==8?uiSamples:1u);
        for(const auto& [name,address]:std::initializer_list<std::pair<const wchar_t*,void*>>{{L"Finish",b.finish},{L"Begin",b.begin},{L"End",b.end},{L"PresentEnd",b.presentEnd},{L"Facts",b.facts},{L"ContextId",b.contextId},{L"Background",b.background},{L"PresentBegin",presentationSites[0]},{L"ProxyPresent",presentationSites[1]},{L"ProxyPresent1",presentationSites[2]}})symbol(frame,name,address);
        unsigned count{};for(unsigned i=0;i<b.count;++i){const auto key=L"H"+std::to_wstring(count++);symbol(frame,key,b.sites[i].address);frame[key+L"Slot"]=std::to_wstring(b.sites[i].slot);frame[key+L"Variant"]=L"8";}

        Microsoft::WRL::ComPtr<ID3D11Device> ownedDevice;Microsoft::WRL::ComPtr<ID3D11DeviceContext> ownedContext;
        const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,levels,2,D3D11_SDK_VERSION,&ownedDevice,nullptr,&ownedContext)),"Owned native discovery device");auto nativeDevice=native_d3d11_device(ownedDevice.Get());auto nativeContext=native_d3d11_context(ownedContext.Get());require(nativeDevice&&nativeContext,"Owned native discovery interfaces");
        std::map<unsigned,std::vector<void*>> methods;discover_renderer_contexts(nativeDevice.Get(),nativeContext.Get(),[&](ID3D11DeviceContext* context){auto table=*reinterpret_cast<void***>(context);if(context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE)for(unsigned i=0;i<=b.count;++i){const auto slot=i==b.count?58u:b.sites[i].slot;auto& variants=methods[slot];if(std::find(variants.begin(),variants.end(),table[slot])==variants.end())variants.push_back(table[slot]);}

            for(unsigned slot:{17u,18u,19u,24u,8u,25u,33u,68u,131u,9u,11u,23u,60u,64u,30u,37u,34u,110u,43u,44u,45u,35u,36u,7u,16u,119u,123u,26u,10u}){auto& variants=methods[slot];if(std::find(variants.begin(),variants.end(),table[slot])==variants.end())variants.push_back(table[slot]);}
        });
        for(const auto& [slot,variants]:methods)for(unsigned variant=0;variant<variants.size();++variant){require(variant<8,"Native context variant capacity");auto address=variants[variant];if(owner(jump_destination(address))==core)continue;require(!_wcsicmp(module_path(owner(address)).filename().c_str(),L"d3d11.dll"),"Unexpected native context owner");const auto key=L"H"+std::to_wstring(count++);symbol(frame,key,address);frame[key+L"Slot"]=std::to_wstring(slot);frame[key+L"Variant"]=std::to_wstring(variant);}

        auto refreshPrefixes=[&]{
            unsigned changed{};
            for(const auto& [module,hash]:hashes)require(exact_guard::sha(module_path(module).c_str())==hash,"Runtime module changed during discovery");
            for(auto& [key,value]:frame)if(key.ends_with(L"Prefix")){
                const auto name=key.substr(0,key.size()-6);const auto ownerModule=GetModuleHandleW(frame.at(name+L"Module").c_str());
                require(ownerModule!=nullptr,"Runtime prefix owner unloaded");const auto address=reinterpret_cast<uintptr_t>(ownerModule)+std::stoull(frame.at(name+L"Rva"));
                const auto latest=prefix(reinterpret_cast<void*>(address));if(latest==value)continue;
                unsigned char instruction[2]{};require(safe_copy(instruction,reinterpret_cast<void*>(address),2)&&(instruction[0]==0xe9||(instruction[0]==0xff&&instruction[1]==0x25)),"Runtime entry changed without a verified overlay jump");
                const auto destination=jump_destination(reinterpret_cast<void*>(address));const auto targetOwner=owner(destination);MEMORY_BASIC_INFORMATION region{};
                require(targetOwner&&VirtualQuery(destination,&region,sizeof(region))==sizeof(region)&&region.State==MEM_COMMIT&&(region.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)),"Overlay jump target is not executable image code");
                value=latest;++changed;
            }
            frame[L"Count"]=std::to_wstring(count);save(folder,L"runtime-bindings.ini",L"Bridge",frame);return changed;
        };
        refreshPrefixes();
        startupResult=start_after_late_overlay([]{return P5RDebugStart(nullptr);},refreshPrefixes,[]{Sleep(100);});
        if(b.message)b.message(startupResult==0?"automatic renderer initialized; awaiting headset frames":"automatic renderer initialization rejected");return startupResult;
    }catch(const std::exception& error){if(b.message)b.message(error.what());startupResult=ERROR_DLL_INIT_FAILED;return startupResult;}
}
