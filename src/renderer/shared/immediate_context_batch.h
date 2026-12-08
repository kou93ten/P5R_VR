#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>
#include <cstdint>
#include <stdexcept>
namespace p5rvr {

class ImmediateContextBatch {
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context_;
    Microsoft::WRL::ComPtr<ID3DDeviceContextState> state_;
    ID3D11DeviceContext* base_{};DWORD owner_{};
    uint64_t lists_{},scopes_{};
    inline static thread_local ImmediateContextBatch* current_{};
public:
    ImmediateContextBatch(ID3D11Device*,ID3D11DeviceContext*);
    struct Stats {uint64_t lists{},scopes{};};
    Stats stats()const{return {lists_,scopes_};}
    class Guard {
        ImmediateContextBatch* batch_{};
        Microsoft::WRL::ComPtr<ID3DDeviceContextState> previous_;
    public:
        explicit Guard(ImmediateContextBatch*);
        ~Guard()noexcept;
        Guard(const Guard&)=delete;Guard& operator=(const Guard&)=delete;
    };
    static void execute(ID3D11DeviceContext*,ID3D11CommandList*);
};

inline ImmediateContextBatch::ImmediateContextBatch(ID3D11Device* device,ID3D11DeviceContext* context):base_(context),owner_(GetCurrentThreadId()){
    if(!device||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)throw std::invalid_argument("Private batch immediate context");
    Microsoft::WRL::ComPtr<ID3D11Device> actual;context->GetDevice(&actual);
    Microsoft::WRL::ComPtr<ID3D11Device1> extended;
    if(actual.Get()!=device||FAILED(device->QueryInterface(IID_PPV_ARGS(&extended)))||FAILED(context->QueryInterface(IID_PPV_ARGS(&context_))))throw std::runtime_error("Private batch device/context identity");
    const D3D_FEATURE_LEVEL level=device->GetFeatureLevel();
    if(FAILED(extended->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state_)))throw std::runtime_error("Private batch context state");
}
inline ImmediateContextBatch::Guard::Guard(ImmediateContextBatch* batch):batch_(batch){
    if(!batch_)return;
    if(batch_->owner_!=GetCurrentThreadId()||current_)throw std::runtime_error("Private batch ownership/nesting");
    batch_->context_->SwapDeviceContextState(batch_->state_.Get(),&previous_);
    if(!previous_)throw std::runtime_error("Private batch previous context state");
    current_=batch_;++batch_->scopes_;
}
inline ImmediateContextBatch::Guard::~Guard()noexcept{
    if(!batch_)return;
    batch_->context_->SwapDeviceContextState(previous_.Get(),nullptr);
    current_=nullptr;
}
inline void ImmediateContextBatch::execute(ID3D11DeviceContext* context,ID3D11CommandList* commands){
    const bool owned=current_&&(context==current_->base_||context==current_->context_.Get());
    context->ExecuteCommandList(commands,owned?FALSE:TRUE);
    if(owned)++current_->lists_;
}
}
