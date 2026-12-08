#pragma once
#include "src/game/runtime/protected_api.h"
#include <d3dcompiler.h>
#include <stdexcept>
namespace protected_bridge {

template<class Snapshot>void discover(ID3D11Device* d,C* c,Snapshot snapshot){
    using Microsoft::WRL::ComPtr;
    auto check=[](HRESULT hr){if(FAILED(hr))throw std::runtime_error("owned scenario API failed");};
    const char* source="struct V{float4 p:SV_Position;};V vs(uint id:SV_VertexID){float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};V v;v.p=float4(p[id],0,1);return v;} float4 ps():SV_Target{return float4(.3,.6,.9,1);} [numthreads(1,1,1)]void cs(uint3 id:SV_DispatchThreadID){}";
    ComPtr<ID3DBlob> vb,pb,cb;check(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vb,nullptr));check(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&pb,nullptr));check(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"cs","cs_5_0",0,0,&cb,nullptr));
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11ComputeShader> cs;
    check(d->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),nullptr,&vs));check(d->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,&ps));check(d->CreateComputeShader(cb->GetBufferPointer(),cb->GetBufferSize(),nullptr,&cs));
    D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=16;td.MipLevels=td.ArraySize=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11RenderTargetView> rtv;check(d->CreateTexture2D(&td,nullptr,&texture));check(d->CreateRenderTargetView(texture.Get(),nullptr,&rtv));
    ComPtr<ID3D11Multithread> threading;const auto threaded=c->QueryInterface(IID_PPV_ARGS(&threading));
    if(c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE)check(threaded);
    const auto saved=threading?threading->GetMultithreadProtected():FALSE;
    for(const BOOL protection:{FALSE,TRUE}){
        if(!threading&&protection)continue;
        if(threading)threading->SetMultithreadProtected(protection);snapshot(c);
        c->ClearState();snapshot(c);c->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);snapshot(c);
        D3D11_VIEWPORT vp{0,0,16,16,0,1};c->RSSetViewports(1,&vp);snapshot(c);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);snapshot(c);
        c->VSSetShader(vs.Get(),nullptr,0);snapshot(c);c->PSSetShader(ps.Get(),nullptr,0);snapshot(c);
        c->Draw(3,0);snapshot(c);c->Draw(3,0);snapshot(c);
        c->VSSetShader(nullptr,nullptr,0);snapshot(c);c->VSSetShader(vs.Get(),nullptr,0);snapshot(c);
        c->CSSetShader(cs.Get(),nullptr,0);snapshot(c);c->Dispatch(1,1,1);snapshot(c);
        ComPtr<ID3D11Device1> device1;ComPtr<ID3D11DeviceContext1> context1;

        if(c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&device1)))&&SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&context1)))){
            ComPtr<ID3DDeviceContextState> state,old;const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
            check(device1->CreateDeviceContextState(0,levels,2,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&state));
            context1->SwapDeviceContextState(state.Get(),&old);snapshot(c);context1->SwapDeviceContextState(old.Get(),nullptr);snapshot(c);
        }
        c->ClearState();snapshot(c);
    }
    if(threading)threading->SetMultithreadProtected(saved);
}
}
