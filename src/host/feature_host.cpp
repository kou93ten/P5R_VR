#include "src/host/feature_host.h"
#include "src/host/gpu_service.h"
#include <atomic>
#include <cstring>
#include <string>
namespace p5rvr {
namespace {std::atomic<uint64_t> names{};}
const char* feature_result_name(FeatureResult r){
    switch(r){case FeatureResult::Loaded:return "LOADED";case FeatureResult::Stopped:return "STOPPED";
    case FeatureResult::Missing:return "MISSING";case FeatureResult::CopyFailed:return "COPY_FAILED";
    case FeatureResult::LoadFailed:return "LOAD_FAILED";case FeatureResult::InvalidAbi:return "INVALID_ABI";
    case FeatureResult::CreateFailed:return "CREATE_FAILED";case FeatureResult::Busy:return "BUSY";
    case FeatureResult::RestartRequired:return "RESTART_REQUIRED";}return "UNKNOWN";
}
FeatureHost::~FeatureHost(){shutdown();}
void FeatureHost::discard(Module& m){
    if(m.created){if(m.modern)m.api2.destroy(m.context);else m.api.destroy(m.context);}
    if(m.library)FreeLibrary(m.library);
    if(!m.shadow.empty())DeleteFileW(m.shadow.c_str());
    m={};
}
features::Ready FeatureHost::readiness(const Module& m){return m.modern?m.api2.prepareUnload(m.context):m.api.prepareUnload(m.context);}
FeatureResult FeatureHost::reload(const std::filesystem::path& source){
    GpuService::ClientScope noGpu(nullptr,0);
    std::unique_lock transaction(transaction_,std::try_to_lock);if(!transaction.owns_lock())return FeatureResult::Busy;
    std::error_code error;auto absolute=std::filesystem::absolute(source,error);
    if(error||!std::filesystem::is_regular_file(absolute,error))return FeatureResult::Missing;
    auto cache=absolute.parent_path()/L"reload-cache";std::filesystem::create_directories(cache,error);if(error)return FeatureResult::CopyFailed;
    Module next{};next.shadow=cache/(L"P5R_VR_Features-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(++names)+L".dll");
    if(!CopyFileW(absolute.c_str(),next.shadow.c_str(),TRUE))return FeatureResult::CopyFailed;

    DWORD previousMode{};
    if(!SetThreadErrorMode(SEM_FAILCRITICALERRORS|SEM_NOOPENFILEERRORBOX,&previousMode)){discard(next);return FeatureResult::LoadFailed;}
    next.library=LoadLibraryExW(next.shadow.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetThreadErrorMode(previousMode,nullptr);
    if(!next.library){discard(next);return FeatureResult::LoadFailed;}
    auto modern=reinterpret_cast<features::v2::GetApi>(GetProcAddress(next.library,"P5RVrGetFeatureApi2"));
    if(modern){
        next.modern=true;auto& a=next.api2;
        if(!modern(features::v2::abiVersion,sizeof(a),&a)||a.size!=sizeof(a)||a.version!=features::v2::abiVersion||
           !(a.capabilities&features::v2::worker)||(a.capabilities&~features::v2::supported)||a.reserved||
           !std::memchr(a.name,0,sizeof(a.name))||!a.create||!a.tick||!a.prepareUnload||!a.destroy||
           bool(a.observeFrame)!=bool(a.capabilities&features::v2::presentObserver)){
            discard(next);return FeatureResult::InvalidAbi;}
        if(!a.create(&hostApi2_,&next.context)){discard(next);return FeatureResult::CreateFailed;}
    }else{
        auto get=reinterpret_cast<features::GetApi>(GetProcAddress(next.library,"P5RVrGetFeatureApi"));
        if(!get||!get(features::abiVersion,sizeof(next.api),&next.api)||next.api.size!=sizeof(next.api)||
           next.api.version!=features::abiVersion||next.api.capabilities!=features::workerOnly||next.api.reserved||
           !std::memchr(next.api.name,0,sizeof(next.api.name))||!next.api.create||!next.api.tick||!next.api.prepareUnload||!next.api.destroy){
            discard(next);return FeatureResult::InvalidAbi;}
        if(!next.api.create(&hostApi_,&next.context)){discard(next);return FeatureResult::CreateFailed;}
    }
    next.created=true;
    std::unique_lock callbacks(callbacks_,std::try_to_lock);
    if(!callbacks.owns_lock()){discard(next);return FeatureResult::Busy;}
    if(active_.created){const auto ready=readiness(active_);
        if(ready!=features::Ready::Yes){discard(next);return ready==features::Ready::RestartRequired?FeatureResult::RestartRequired:FeatureResult::Busy;}}

    if(gpu_)gpu_->retire(generation_);
    discard(active_);active_=std::move(next);++generation_;return FeatureResult::Loaded;
}
FeatureResult FeatureHost::shutdown(){
    GpuService::ClientScope noGpu(nullptr,0);
    std::unique_lock transaction(transaction_,std::try_to_lock);if(!transaction.owns_lock())return FeatureResult::Busy;
    std::unique_lock callbacks(callbacks_,std::try_to_lock);if(!callbacks.owns_lock())return FeatureResult::Busy;
    if(active_.created){auto ready=readiness(active_);if(ready!=features::Ready::Yes)return ready==features::Ready::RestartRequired?FeatureResult::RestartRequired:FeatureResult::Busy;}
    if(gpu_)gpu_->retire(generation_);
    discard(active_);return FeatureResult::Stopped;
}
void FeatureHost::tick(const features::Tick& tick){std::lock_guard invocation(invocation_);std::shared_lock lock(callbacks_);GpuService::ClientScope gpu(gpu_,generation_);if(active_.created){if(active_.modern)active_.api2.tick(active_.context,&tick);else active_.api.tick(active_.context,&tick);}}
bool FeatureHost::observe_frame(const features::v2::Frame& frame){
    if(frame.size<sizeof(frame)||frame.version!=features::v2::abiVersion||frame.thread!=GetCurrentThreadId()||!frame.width||!frame.height||(frame.flags&1))return false;
    std::unique_lock invocation(invocation_,std::try_to_lock);if(!invocation.owns_lock())return false;
    std::shared_lock callbacks(callbacks_,std::try_to_lock);if(!callbacks.owns_lock()||!active_.created||!active_.modern||!active_.api2.observeFrame)return false;
    GpuService::ClientScope gpu(gpu_,generation_);active_.api2.observeFrame(active_.context,&frame);return true;
}
uint64_t FeatureHost::generation()const{std::shared_lock lock(callbacks_);return generation_;}
uint64_t FeatureHost::build()const{std::shared_lock lock(callbacks_);return active_.created?(active_.modern?active_.api2.build:active_.api.build):0;}
}
