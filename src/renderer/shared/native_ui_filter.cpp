#include "src/renderer/shared/native_ui_filter.h"
#include <d3dcompiler.h>
#include <map>
#include <mutex>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
std::shared_ptr<ID3D11PixelShader> native_ui_mask_program(ID3D11Device* device){
 static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<ID3D11PixelShader>> cache;std::lock_guard lock(mutex);
 for(auto i=cache.begin();i!=cache.end();)if(i->second.expired())i=cache.erase(i);else ++i;
 if(auto i=cache.find(device);i!=cache.end())if(auto retained=i->second.lock())return retained;
 const char* source=R"(Texture2D<float4> image:register(t0);float4 main(float4 position:SV_Position):SV_Target{float4 c=image.Load(int3(uint2(position.xy),0));if(c.a<=0)return 0;return float4(c.rgb/c.a*(c.a>=1?1:.2475),1);})";
 Microsoft::WRL::ComPtr<ID3DBlob> code,error;auto hr=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"main","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);if(FAILED(hr))throw std::runtime_error("Native UI exact mask compile");
 Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;if(FAILED(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)))throw std::runtime_error("Native UI exact mask program");
 auto retained=std::shared_ptr<ID3D11PixelShader>(shader.Detach(),[](ID3D11PixelShader* shader){shader->Release();});cache[device]=retained;return retained;
}
namespace {
void check(HRESULT h){if(FAILED(h))throw std::runtime_error("Native UI constant resize D3D failure");}
std::shared_ptr<ID3D11ComputeShader> shader(ID3D11Device* d){static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<ID3D11ComputeShader>> cached;std::lock_guard lock(mutex);for(auto it=cached.begin();it!=cached.end();)if(it->second.expired())it=cached.erase(it);else ++it;if(auto it=cached.find(d);it!=cached.end())if(auto found=it->second.lock())return found;
 const char* source=R"(ByteAddressBuffer input:register(t0);RWByteAddressBuffer output:register(u0);cbuffer Parameters:register(b0){uint words;uint first;uint vertex;uint reserved;float2 scale;float2 padding;};[numthreads(64,1,1)]void main(uint3 id:SV_DispatchThreadID){uint i=id.x;if(i>=words)return;uint value=input.Load(i*4);uint offset=i*4-first;if(offset==24||offset==28){float f=offset==24?scale.x:scale.y;value=asuint(asfloat(value)*(vertex!=0?f:1/f));}else if(vertex==0&&(offset==16||offset==20))value=asuint(asfloat(value)*(offset==16?scale.x:scale.y));output.Store(i*4,value);})";
 ComPtr<ID3DBlob> code,error;check(D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error));ComPtr<ID3D11ComputeShader> result;check(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&result));auto retained=std::shared_ptr<ID3D11ComputeShader>(result.Detach(),[](ID3D11ComputeShader* s){s->Release();});cached[d]=retained;return retained;}
}
NativeUiConstantResize::NativeUiConstantResize(ID3D11Device* d,ID3D11Buffer* source,UINT first,bool vertex,float sx,float sy,uint64_t& used,uint64_t budget):source_(source){
 D3D11_BUFFER_DESC original{};source->GetDesc(&original);const uint64_t bytes=uint64_t(original.ByteWidth)*3+32;if(!original.ByteWidth||original.ByteWidth%16||uint64_t(first)*16+32>original.ByteWidth||used>budget||bytes>budget-used)throw std::runtime_error("Native UI constant resize budget/range");
 D3D11_BUFFER_DESC raw{};raw.ByteWidth=original.ByteWidth;raw.BindFlags=D3D11_BIND_SHADER_RESOURCE;raw.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;check(d->CreateBuffer(&raw,nullptr,&raw_));raw.BindFlags=D3D11_BIND_UNORDERED_ACCESS;check(d->CreateBuffer(&raw,nullptr,&scratch_));raw.BindFlags=D3D11_BIND_CONSTANT_BUFFER;raw.MiscFlags=0;check(d->CreateBuffer(&raw,nullptr,&constant_));
 D3D11_SHADER_RESOURCE_VIEW_DESC input{};input.Format=DXGI_FORMAT_R32_TYPELESS;input.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;input.BufferEx.NumElements=original.ByteWidth/4;input.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;check(d->CreateShaderResourceView(raw_.Get(),&input,&input_));D3D11_UNORDERED_ACCESS_VIEW_DESC output{};output.Format=DXGI_FORMAT_R32_TYPELESS;output.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;output.Buffer.NumElements=original.ByteWidth/4;output.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;check(d->CreateUnorderedAccessView(scratch_.Get(),&output,&output_));
 struct Data{UINT words,first,vertex,reserved;float sx,sy,padding[2];}data{original.ByteWidth/4,first*16,vertex?1u:0u,0,sx,sy,{}};raw.ByteWidth=sizeof(data);raw.Usage=D3D11_USAGE_IMMUTABLE;const D3D11_SUBRESOURCE_DATA initial{&data,0,0};check(d->CreateBuffer(&raw,&initial,&parameters_));shader_=shader(d);groups_=(data.words+63)/64;used+=bytes;
}
ID3D11Buffer* NativeUiConstantResize::output()const{return constant_.Get();}
void NativeUiConstantResize::record(ID3D11DeviceContext* c)const{c->ClearState();c->CopyResource(raw_.Get(),source_.Get());auto input=input_.Get();auto output=output_.Get();auto constants=parameters_.Get();c->CSSetShader(shader_.get(),nullptr,0);c->CSSetShaderResources(0,1,&input);c->CSSetUnorderedAccessViews(0,1,&output,nullptr);c->CSSetConstantBuffers(0,1,&constants);c->Dispatch(groups_,1,1);c->ClearState();c->CopyResource(constant_.Get(),scratch_.Get());}
}
