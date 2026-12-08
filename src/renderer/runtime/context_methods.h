#pragma once
#include "src/game/runtime/protected_scenarios.h"
#include <d3d11_4.h>
namespace p5rvr {

template<class Snapshot>
void discover_renderer_contexts(ID3D11Device* device,ID3D11DeviceContext* immediate,Snapshot snapshot){
    using Microsoft::WRL::ComPtr;
    auto aliases=[&](ID3D11DeviceContext* context){
        snapshot(context);
        auto one=[&]<class T>(){ComPtr<T> value;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&value))))snapshot(static_cast<ID3D11DeviceContext*>(value.Get()));};
        one.template operator()<ID3D11DeviceContext1>();one.template operator()<ID3D11DeviceContext2>();
        one.template operator()<ID3D11DeviceContext3>();one.template operator()<ID3D11DeviceContext4>();
    };
    protected_bridge::discover(device,immediate,aliases);
    ComPtr<ID3D11DeviceContext> deferred;
    if(FAILED(device->CreateDeferredContext(0,&deferred)))throw std::runtime_error("Owned deferred discovery context");
    protected_bridge::discover(device,deferred.Get(),aliases);
    ComPtr<ID3D11CommandList> discarded;
    if(FAILED(deferred->FinishCommandList(FALSE,&discarded)))throw std::runtime_error("Owned discovery recording finish");
}
}
