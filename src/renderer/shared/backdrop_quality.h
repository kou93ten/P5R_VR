#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <memory>
#include <mutex>
#include <map>
#include <optional>
#include <stdexcept>
#include <cstring>

namespace p5rvr {

class BackdropQuality {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    static void check(HRESULT result){if(FAILED(result))throw std::runtime_error("Backdrop content predicate");}
    struct Programs {
        Ptr<ID3D11Device> device;Ptr<ID3D11VertexShader> vertex;
        Ptr<ID3D11PixelShader> pixel;Ptr<ID3D11SamplerState> sampler;
        Ptr<ID3D11RenderTargetView> target;Ptr<ID3D11RasterizerState> raster;
        explicit Programs(ID3D11Device* d):device(d){
            const char* code=R"(
                struct V{float4 p:SV_Position;float2 uv:TEXCOORD;};
                V vs(uint id:SV_VertexID){V v;v.uv=float2((id<<1)&2,id&2);v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;}
                Texture2D image:register(t0);SamplerState pointSampler:register(s0);
                float4 ps(V v):SV_Target{
                    float3 reference=image.SampleLevel(pointSampler,float2(.5,.5),0).rgb;
                    float3 difference=abs(image.SampleLevel(pointSampler,v.uv*.9+.05,0).rgb-reference);
                    if(max(difference.r,max(difference.g,difference.b))<=2.0/255.0)discard;
                    return 1;
                })";
            auto compile=[&](const char* entry,const char* profile){Ptr<ID3DBlob> blob,error;
                check(D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error));return blob;};
            auto vs=compile("vs","vs_5_0"),ps=compile("ps","ps_5_0");
            check(d->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex));
            check(d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&pixel));
            D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
            s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;check(d->CreateSamplerState(&s,&sampler));
            D3D11_TEXTURE2D_DESC t{};t.Width=t.Height=16;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.BindFlags=D3D11_BIND_RENDER_TARGET;
            Ptr<ID3D11Texture2D> image;check(d->CreateTexture2D(&t,nullptr,&image));check(d->CreateRenderTargetView(image.Get(),nullptr,&target));
            D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;check(d->CreateRasterizerState(&r,&raster));
        }
    };
    static std::shared_ptr<Programs> programs(ID3D11Device* d){
        static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<Programs>> cache;
        std::lock_guard lock(mutex);if(auto p=cache[d].lock())return p;
        auto p=std::make_shared<Programs>(d);cache[d]=p;return p;
    }
    std::shared_ptr<Programs> programs_;Ptr<ID3D11Query> query_;
    Ptr<ID3D11ShaderResourceView> input_;std::optional<bool> result_;
public:
    BackdropQuality(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* image):programs_(programs(d)){
        D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.Format=desc.Format;
        if(view.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS)view.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        if(view.Format==DXGI_FORMAT_B8G8R8A8_TYPELESS)view.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
        check(d->CreateShaderResourceView(image,&view,&input_));
        const D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE,0};check(d->CreateQuery(&q,&query_));
        c->ClearState();auto target=programs_->target.Get();c->OMSetRenderTargets(1,&target,nullptr);
        const D3D11_VIEWPORT viewport{0,0,16,16,0,1};c->RSSetViewports(1,&viewport);c->RSSetState(programs_->raster.Get());
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(programs_->vertex.Get(),nullptr,0);c->PSSetShader(programs_->pixel.Get(),nullptr,0);
        auto srv=input_.Get();auto sampler=programs_->sampler.Get();c->PSSetShaderResources(0,1,&srv);c->PSSetSamplers(0,1,&sampler);
        c->Begin(query_.Get());c->Draw(3,0);c->End(query_.Get());c->ClearState();
    }
    std::optional<bool> poll(ID3D11DeviceContext* c){
        if(result_)return result_;BOOL varied{};const auto hr=c->GetData(query_.Get(),&varied,sizeof(varied),D3D11_ASYNC_GETDATA_DONOTFLUSH);
        check(hr);if(hr==S_OK)result_=varied!=FALSE;return result_;
    }
};
}
