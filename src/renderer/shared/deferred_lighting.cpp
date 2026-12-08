#include "src/renderer/shared/deferred_lighting.h"
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void check(HRESULT hr,const char* why){require(SUCCEEDED(hr),why);}
bool buffer(ID3D11ShaderReflection* shader,const char* name,UINT size,UINT& slot){D3D11_SHADER_INPUT_BIND_DESC binding{};D3D11_SHADER_BUFFER_DESC desc{};if(FAILED(shader->GetResourceBindingDescByName(name,&binding))||binding.Type!=D3D_SIT_CBUFFER||binding.BindCount!=1||binding.BindPoint>=14||FAILED(shader->GetConstantBufferByName(name)->GetDesc(&desc))||desc.Size!=size)return false;slot=binding.BindPoint;return true;}
bool variable(ID3D11ShaderReflectionConstantBuffer* cb,const char* name,UINT offset,UINT bytes,D3D_SHADER_VARIABLE_CLASS type,UINT columns){D3D11_SHADER_VARIABLE_DESC d{};D3D11_SHADER_TYPE_DESC t{};auto v=cb->GetVariableByName(name);return SUCCEEDED(v->GetDesc(&d))&&SUCCEEDED(v->GetType()->GetDesc(&t))&&d.StartOffset==offset&&d.Size==bytes&&t.Type==D3D_SVT_FLOAT&&t.Class==type&&t.Columns==columns&&!t.Elements;}
bool used(ID3D11ShaderReflectionConstantBuffer* cb,const char* name){D3D11_SHADER_VARIABLE_DESC d{};return SUCCEEDED(cb->GetVariableByName(name)->GetDesc(&d))&&(d.uFlags&D3D_SVF_USED);}
const char* source=R"(
cbuffer Light:register(b10){float4 invProjParams;float3 lightPosition;float weightRatio;float3 lightDirection;float reserve1;float3 lightColor;float reserve2;float4 lightParams;float4 projectionBias;};
Texture2D<float4> depthTexture:register(t0);Texture2D<uint2> powerTexture:register(t1);Texture2D<float4> gbufferTexture:register(t13);
SamplerState depthSampler:register(s0);SamplerState gbufferSampler:register(s13);
float4 main(float4 pixel:SV_Position,float4 clip:TEXCOORD0):SV_Target{
 float2 uv=clip.xy/clip.w*float2(.5,-.5)+.5;
 float depth=depthTexture.Sample(depthSampler,uv).x;
 uint width,height;powerTexture.GetDimensions(width,height);uint power=powerTexture.Load(int3(int2(uv*float2(width,height)),0)).y;
 float z=invProjParams.w/(depth+invProjParams.z);
 float2 ndc=uv*2-1;ndc+=projectionBias.xy;
 float3 position=float3(ndc*invProjParams.xy*(-z),z);
 float3 toLight=lightPosition-position;float distance=length(toLight);toLight/=distance;
#if GBUFFER
 float3 normal=normalize(gbufferTexture.Sample(gbufferSampler,uv).xyz*2-1);
#else
 float3 normal=normalize(cross(ddy(position),ddx(position)));
#endif
 float t=saturate((distance-lightParams.x)/(lightParams.y-lightParams.x));float attenuation=1-t*t*(3-2*t);
 float spot=1;
#if SPOT
 t=saturate((1-dot(lightDirection,toLight)-lightParams.z)/(lightParams.w-lightParams.z));spot=1-t*t*(3-2*t);
#endif
 float3 color=saturate(dot(toLight,normal))*lightColor*attenuation;
#if WEIGHT
 color*=weightRatio;
#endif
 color*=spot;
 float specular=exp2(log2(max(dot(normalize(toLight-normalize(position)),normal),0))*float(power));
 return float4(color,saturate(specular*attenuation*spot));
})";
}
std::optional<DeferredLightLayout> deferred_light_layout(std::span<const unsigned char> vs,std::span<const unsigned char> ps){
    ComPtr<ID3D11ShaderReflection> vertex,pixel;if(FAILED(D3DReflect(vs.data(),vs.size(),IID_PPV_ARGS(&vertex)))||FAILED(D3DReflect(ps.data(),ps.size(),IID_PPV_ARGS(&pixel))))return {};
    DeferredLightLayout layout;if(!buffer(vertex.Get(),"GFD_VSCONST_DEFERRED_LIGHT",80,layout.vertexSlot)||!buffer(pixel.Get(),"GFD_PSCONST_DEFERRED_LIGHT",80,layout.pixelSlot)||layout.pixelSlot!=10)return {};
    auto v=vertex->GetConstantBufferByName("GFD_VSCONST_DEFERRED_LIGHT"),p=pixel->GetConstantBufferByName("GFD_PSCONST_DEFERRED_LIGHT");
    if(!variable(v,"mtxWorldViewProj",0,64,D3D_SVC_MATRIX_COLUMNS,4)||!variable(p,"invProjParams",0,16,D3D_SVC_VECTOR,4)||!variable(p,"lightPosition",16,12,D3D_SVC_VECTOR,3)||!variable(p,"lightDirection",32,12,D3D_SVC_VECTOR,3)||!variable(p,"lightColor",48,12,D3D_SVC_VECTOR,3)||!variable(p,"lightPrams",64,16,D3D_SVC_VECTOR,4))return {};
    D3D11_SHADER_INPUT_BIND_DESC gbuffer{};layout.gbuffer=SUCCEEDED(pixel->GetResourceBindingDescByName("gbufferTexture",&gbuffer));if(layout.gbuffer&&(gbuffer.Type!=D3D_SIT_TEXTURE||gbuffer.BindPoint!=13))return {};
    layout.spot=used(p,"lightDirection");layout.weight=used(p,"lightWeightAdditiveRatio");return layout;
}
DeferredLightPatch patch_deferred_light(const DeferredLightSource& captured,const gfd::Rows& delta,const Fov* fov,const gfd::PixelJitter* jitter){
    DeferredLightPatch out;out.vertex=captured.vertex;std::copy(captured.pixel.begin(),captured.pixel.end(),out.pixel.begin());
    float params[4];memcpy(params,captured.pixel.data(),16);for(float value:params)require(std::isfinite(value),"Nonfinite deferred projection");require(params[0]>0&&params[1]<0&&params[2]<0&&params[3]>0,"Deferred projection convention");
    gfd::Rows projection{};projection[0]=1/params[0];projection[5]=-1/params[1];projection[10]=params[2];projection[11]=-params[3];projection[14]=-1;
    auto target=fov?gfd::with_fov(projection,*fov):projection;if(jitter)target=gfd::with_pixel_jitter(target,jitter->extent,jitter->x,jitter->y);
    if(delta!=gfd::identity()||fov||jitter){gfd::Rows matrix;memcpy(matrix.data(),captured.vertex.data(),64);const auto transform=gfd::multiply(gfd::multiply(target,delta),gfd::inverse(projection));matrix=gfd::multiply(transform,matrix);memcpy(out.vertex.data(),matrix.data(),64);}
    const float updated[4]{1/target[0],-1/target[5],target[10],-target[11]};memcpy(out.pixel.data(),updated,16);

    const float bias[4]{target[2],-target[6],0,0};memcpy(out.pixel.data()+80,bias,16);
    for(unsigned offset:{16u,32u}){float input[3];memcpy(input,captured.pixel.data()+offset,12);float result[3]{};for(unsigned row=0;row<3;++row){result[row]=offset==16?delta[row*4+3]:0;for(unsigned col=0;col<3;++col)result[row]+=delta[row*4+col]*input[col];require(std::isfinite(result[row]),"Nonfinite deferred light transform");}memcpy(out.pixel.data()+offset,result,12);}return out;
}
ComPtr<ID3D11PixelShader> deferred_light_shader(ID3D11Device* device,DeferredLightLayout layout){
    struct Entry{ComPtr<ID3D11Device> device;ComPtr<ID3D11PixelShader> shader;};static std::mutex mutex;static std::map<std::pair<ID3D11Device*,unsigned>,Entry> programs;std::lock_guard lock(mutex);
    const unsigned flags=unsigned(layout.gbuffer)|(unsigned(layout.spot)<<1)|(unsigned(layout.weight)<<2);const auto key=std::make_pair(device,flags);if(auto found=programs.find(key);found!=programs.end())return found->second.shader;
    const D3D_SHADER_MACRO defines[]={{"GBUFFER",layout.gbuffer?"1":"0"},{"SPOT",layout.spot?"1":"0"},{"WEIGHT",layout.weight?"1":"0"},{nullptr,nullptr}};

#ifdef P5R_OPTIMIZED_LIGHTING
    constexpr UINT compileFlags=D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_IEEE_STRICTNESS;
#else
    constexpr UINT compileFlags=D3DCOMPILE_SKIP_OPTIMIZATION|D3DCOMPILE_IEEE_STRICTNESS;
#endif
    ComPtr<ID3DBlob> code,error;const auto hr=D3DCompile(source,strlen(source),"p5r-stereo-deferred-light",defines,nullptr,"main","ps_5_0",compileFlags,0,&code,&error);if(FAILED(hr))throw std::runtime_error(error?static_cast<const char*>(error->GetBufferPointer()):"Deferred light shader compilation");
    ComPtr<ID3D11PixelShader> shader;check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader),"Deferred light PS");programs.emplace(key,Entry{device,shader});return shader;
}
void DeferredLightBinding::update(ID3D11DeviceContext* context,const gfd::Rows& delta,const Fov* fov,const gfd::PixelJitter* jitter){auto captured=source;if(!layout.spot)std::fill(captured.pixel.begin()+32,captured.pixel.begin()+44,0);auto data=patch_deferred_light(captured,delta,fov,jitter);if(!layout.spot)memcpy(data.pixel.data()+32,source.pixel.data()+32,12);context->UpdateSubresource(vertex.Get(),0,nullptr,data.vertex.data(),0,0);context->UpdateSubresource(pixel.Get(),0,nullptr,data.pixel.data(),0,0);}
void DeferredLightBinding::bind(ID3D11DeviceContext* context)const{auto v=vertex.Get(),p=pixel.Get();context->VSSetConstantBuffers(layout.vertexSlot,1,&v);context->PSSetConstantBuffers(layout.pixelSlot,1,&p);context->PSSetShader(shader.Get(),nullptr,0);}
}
