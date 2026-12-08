#include "src/host/gpu_service.h"
#include <wrl/client.h>
#include <cmath>
#include <algorithm>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
thread_local GpuService* client{};thread_local uint64_t clientGeneration{};
HRESULT poll_default(ID3D11DeviceContext* c,ID3D11Query* q,BOOL* done){return c->GetData(q,done,sizeof(*done),D3D11_ASYNC_GETDATA_DONOTFLUSH);}
uint32_t WINAPI enqueue(void* context,const features::v2::ProbeClear* clear) noexcept {
    if(!context||!clear)return 0;return static_cast<GpuService*>(context)->queue(*clear);
}
uint32_t WINAPI snapshot(void* context,features::v2::GpuStatus* output) noexcept {
    if(!context||!output||output->size!=sizeof(*output)||output->version!=1)return 0;
    *output=static_cast<GpuService*>(context)->status();return 1;
}
}
struct GpuService::State {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> immediate,deferred;
    ComPtr<ID3D11Texture2D> target;ComPtr<ID3D11RenderTargetView> rtv;DWORD thread{};
    struct Flight {ComPtr<ID3D11Query> query;ComPtr<ID3D11CommandList> commands;};
    std::array<Flight,3> flights;
};
GpuService::ClientScope::ClientScope(GpuService* service,uint64_t generation):previous_(client),generation_(clientGeneration){client=service;clientGeneration=generation;}
GpuService::ClientScope::~ClientScope(){client=previous_;clientGeneration=generation_;}
GpuService::GpuService(Poll poll):state_(std::make_unique<State>()),poll_(poll?poll:&poll_default){}
GpuService::~GpuService(){

    if(pending_.load())state_.release();
}
features::v2::PrivateGpu GpuService::api(){return {sizeof(features::v2::PrivateGpu),1,this,&enqueue,&snapshot};}
bool GpuService::queue(const features::v2::ProbeClear& clear){
    if(client!=this||!clientGeneration||clear.size!=sizeof(clear)||clear.version!=1||draining_.load()||fault_.load())return false;
    for(float value:clear.color)if(!std::isfinite(value)||value<0||value>1)return false;
    std::unique_lock lock(lock_,std::try_to_lock);if(!lock.owns_lock()||count_==queue_.size()||draining_.load())return false;
    auto& work=queue_[count_++];work.generation=clientGeneration;std::copy_n(clear.color,4,work.color.begin());return true;
}
features::v2::GpuStatus GpuService::status()const {
    features::v2::GpuStatus result{};result.submitted=submitted_.load();result.completed=completed_.load();result.lastGeneration=lastGeneration_.load();
    result.pending=pending_.load();result.draining=draining_.load();result.drained=drained_.load();result.fault=fault_.load();return result;
}
bool GpuService::needs_pump()const {if(fault_.load()||drained_.load())return false;if(pending_.load()||draining_.load())return true;std::lock_guard lock(lock_);return count_!=0;}
void GpuService::retire(uint64_t generation){std::lock_guard lock(lock_);auto end=std::remove_if(queue_.begin(),queue_.begin()+count_,[&](const Work& w){return w.generation==generation;});count_=size_t(end-queue_.begin());}
void GpuService::request_drain(){draining_.store(1);std::lock_guard lock(lock_);count_=0;}
bool GpuService::pump(ID3D11Device* device,ID3D11DeviceContext* context,bool allowSubmit){
    if(!device||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||fault_.load()||drained_.load())return false;
    auto& s=*state_;
    if(s.thread&&s.thread!=GetCurrentThreadId()){fault_.store(1);return false;}
    ComPtr<ID3D11Device> contextDevice;context->GetDevice(&contextDevice);
    if(contextDevice.Get()!=device||(s.device&&(s.device.Get()!=device||s.immediate.Get()!=context))){fault_.store(2);return false;}
    if(!s.device){
        s.thread=GetCurrentThreadId();s.device=device;s.immediate=context;
        if(device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED){fault_.store(3);return false;}
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=64;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(device->CreateDeferredContext(0,&s.deferred))||FAILED(device->CreateTexture2D(&d,nullptr,&s.target))||FAILED(device->CreateRenderTargetView(s.target.Get(),nullptr,&s.rtv))){fault_.store(4);return false;}
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};for(auto& flight:s.flights)if(FAILED(device->CreateQuery(&q,&flight.query))){fault_.store(4);return false;}
    }
    for(auto& flight:s.flights)if(flight.commands){BOOL done{};const auto result=poll_(context,flight.query.Get(),&done);
        if(FAILED(result)){fault_.store(5);return false;}
        if(result==S_OK&&done){flight.commands.Reset();--pending_;++completed_;}
    }
    if(draining_.load()){
        if(!pending_.load()){state_=std::make_unique<State>();drained_.store(1);}
        return false;
    }
    if(!allowSubmit)return false;
    auto flight=std::find_if(s.flights.begin(),s.flights.end(),[](const auto& f){return !f.commands;});if(flight==s.flights.end())return false;
    Work work{};{std::unique_lock lock(lock_,std::try_to_lock);if(!lock.owns_lock()||!count_||draining_.load())return false;work=queue_[0];std::move(queue_.begin()+1,queue_.begin()+count_,queue_.begin());--count_;}
    s.deferred->ClearState();s.deferred->ClearRenderTargetView(s.rtv.Get(),work.color.data());
    if(FAILED(s.deferred->FinishCommandList(FALSE,&flight->commands))||!flight->commands){fault_.store(6);return false;}

    context->ExecuteCommandList(flight->commands.Get(),TRUE);context->End(flight->query.Get());
    ++pending_;++submitted_;lastGeneration_.store(work.generation);return true;
}
ID3D11Texture2D* GpuService::test_target()const{return state_->target.Get();}
}
