#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <cstdint>
#include <mutex>
#include <vector>
#include <stdexcept>

namespace p5rvr {

class DeferredContextPool {
    friend class DeferredContextLease;
    using Context=Microsoft::WRL::ComPtr<ID3D11DeviceContext>;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::mutex mutex_;
    std::vector<Context> idle_;
    uint64_t created_{},reused_{};
    Context acquire(ID3D11Device* device){
        if(device!=device_.Get())throw std::invalid_argument("Recording context pool device");
        {std::lock_guard lock(mutex_);if(!idle_.empty()){auto result=std::move(idle_.back());idle_.pop_back();++reused_;return result;}}
        Context result;if(FAILED(device_->CreateDeferredContext(0,&result)))throw std::runtime_error("Private recording context");
        {std::lock_guard lock(mutex_);++created_;}return result;
    }
    void release(Context context,bool clean)noexcept{

        if(!clean){context->ClearState();Microsoft::WRL::ComPtr<ID3D11CommandList> discarded;
            if(FAILED(context->FinishCommandList(FALSE,&discarded)))return;
        }
        try{std::lock_guard lock(mutex_);if(idle_.size()<16)idle_.push_back(std::move(context));}catch(...){}
    }
public:
    explicit DeferredContextPool(ID3D11Device* device):device_(device){if(!device)throw std::invalid_argument("Recording context pool device");}
    struct Stats{uint64_t created{},reused{},idle{};};
    Stats stats(){std::lock_guard lock(mutex_);return {created_,reused_,idle_.size()};}
};
class DeferredContextLease {
    std::shared_ptr<DeferredContextPool> pool_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    bool clean_{true};
public:
    DeferredContextLease()=default;
    DeferredContextLease(const DeferredContextLease&)=delete;
    DeferredContextLease& operator=(const DeferredContextLease&)=delete;
    ~DeferredContextLease(){Reset();}
    void acquire(ID3D11Device* device,const std::shared_ptr<DeferredContextPool>& pool){
        if(context_)throw std::logic_error("Recording context already leased");
        clean_=true;
        if(pool){context_=pool->acquire(device);pool_=pool;}
        else if(FAILED(device->CreateDeferredContext(0,&context_)))throw std::runtime_error("Private recording context");
    }
    void Reset()noexcept{if(context_&&pool_)pool_->release(std::move(context_),clean_);context_.Reset();pool_.reset();}

    ID3D11DeviceContext* Get(){clean_=false;return context_.Get();}
    ID3D11DeviceContext* operator->(){return Get();}
    HRESULT finish(ID3D11CommandList** list){const auto hr=context_->FinishCommandList(FALSE,list);clean_=SUCCEEDED(hr);return hr;}
    explicit operator bool()const{return bool(context_);}
};
}
