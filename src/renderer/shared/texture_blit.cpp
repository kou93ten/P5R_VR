#include "src/renderer/shared/gpu_phase_audit.h"
#include "src/renderer/shared/texture_blit.h"
#include "src/renderer/shared/immediate_context_batch.h"
#include <d3dcompiler.h>
#include <stdexcept>
#include <cstring>
#include <mutex>
#include <map>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {void check(HRESULT r,const char* why){if(FAILED(r))throw std::runtime_error(why);}}
struct TextureBlit::Programs {ComPtr<ID3D11Device> device;ComPtr<ID3D11VertexShader> vertex_,panel_;ComPtr<ID3D11PixelShader> pixel_,srgbPixel_,encodePixel_,rgbAlpha_,rgbAlphaExact_,overlay_;ComPtr<ID3D11SamplerState> sampler_;ComPtr<ID3D11RasterizerState> raster_;ComPtr<ID3D11DepthStencilState> depth_;ComPtr<ID3D11BlendState> rgbOnly_;};
std::shared_ptr<TextureBlit::Programs> TextureBlit::programs(ID3D11Device* device){
    static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<Programs>> cache;std::lock_guard lock(mutex);
    for(auto i=cache.begin();i!=cache.end();)if(i->second.expired())i=cache.erase(i);else ++i;
    if(auto found=cache.find(device);found!=cache.end())if(auto existing=found->second.lock())return existing;
    auto result=std::make_shared<Programs>();result->device=device;
    const char* code=R"(Texture2D source:register(t0);SamplerState linearClamp:register(s0);struct V{float4 p:SV_Position;float2 uv:TEXCOORD;};
V vs(uint id:SV_VertexID){V v;v.uv=float2((id<<1)&2,id&2);v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;}
cbuffer Panel:register(b0){row_major float4x4 panelProjection;};
V panel(uint id:SV_VertexID){V v;uint corner[6]={0,1,2,2,1,3};uint k=corner[id];v.uv=float2(k&1,k>>1);v.p=mul(panelProjection,float4(v.uv*float2(2,-2)+float2(-1,1),0,1));return v;}
float4 ps(V v):SV_Target{return source.Sample(linearClamp,v.uv);}
float4 srgb(V v):SV_Target{float4 c=source.Sample(linearClamp,v.uv);float3 low=c.rgb/12.92;float3 high=pow((c.rgb+.055)/1.055,2.4);return float4(float3(c.r<=.04045?low.r:high.r,c.g<=.04045?low.g:high.g,c.b<=.04045?low.b:high.b),c.a);}
float4 encode(V v):SV_Target{float4 c=source.Sample(linearClamp,v.uv);return float4(float3(c.r<=.0031308?c.r*12.92:1.055*pow(max(c.r,0),1/2.4)-.055,c.g<=.0031308?c.g*12.92:1.055*pow(max(c.g,0),1/2.4)-.055,c.b<=.0031308?c.b*12.92:1.055*pow(max(c.b,0),1/2.4)-.055),c.a);}
Texture2D nativeAlpha:register(t1);
float4 rgb_alpha(V v):SV_Target{float4 c=source.Sample(linearClamp,v.uv);c.a=nativeAlpha.Sample(linearClamp,v.uv).a;return c;}
float4 rgb_alpha_exact(V v):SV_Target{float4 c=source.Sample(linearClamp,v.uv);c.a=nativeAlpha.Load(int3(v.p.xy,0)).a;return c;}
Texture2D<float> geometryDepth:register(t2);cbuffer Overlay:register(b1){row_major float4x4 inversePanel;float4 options;};
float4 overlay(V v):SV_Target{float4 q=mul(inversePanel,float4(v.uv*float2(2,-2)+float2(-1,1),0,1));bool panel=options.w>.5&&q.w>0&&all(abs(q.xy)<=q.w);bool geometry=false;if(options.z>.5){uint w,h;geometryDepth.GetDimensions(w,h);int2 pixel=clamp(int2(v.uv*float2(w,h)),int2(0,0),int2(w,h)-1);geometry=geometryDepth.Load(int3(pixel,0))<.9999999;}if(!panel&&!geometry)discard;float4 c=source.Sample(linearClamp,v.uv);if(options.x>.5){float3 low=c.rgb/12.92,high=pow((c.rgb+.055)/1.055,2.4);c.rgb=float3(c.r<=.04045?low.r:high.r,c.g<=.04045?low.g:high.g,c.b<=.04045?low.b:high.b);}else if(options.y>.5)c.rgb=float3(c.r<=.0031308?c.r*12.92:1.055*pow(max(c.r,0),1/2.4)-.055,c.g<=.0031308?c.g*12.92:1.055*pow(max(c.g,0),1/2.4)-.055,c.b<=.0031308?c.b*12.92:1.055*pow(max(c.b,0),1/2.4)-.055);return c;})";
    D3D11_BLEND_DESC rgbOnly{};rgbOnly.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED|D3D11_COLOR_WRITE_ENABLE_GREEN|D3D11_COLOR_WRITE_ENABLE_BLUE;check(device->CreateBlendState(&rgbOnly,&result->rgbOnly_),"Blit RGB write mask");
    auto compile=[&](const char* entry,const char* target){ComPtr<ID3DBlob> blob,error;check(D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,entry,target,0,0,&blob,&error),"Blit shader compile");return blob;};
    const auto panel=compile("panel","vs_5_0"),vs=compile("vs","vs_5_0"),ps=compile("ps","ps_5_0"),srgb=compile("srgb","ps_5_0"),encode=compile("encode","ps_5_0"),rgbAlpha=compile("rgb_alpha","ps_5_0"),rgbAlphaExact=compile("rgb_alpha_exact","ps_5_0");check(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&result->vertex_),"Blit VS");check(device->CreateVertexShader(panel->GetBufferPointer(),panel->GetBufferSize(),nullptr,&result->panel_),"Panel VS");check(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&result->pixel_),"Blit PS");check(device->CreatePixelShader(srgb->GetBufferPointer(),srgb->GetBufferSize(),nullptr,&result->srgbPixel_),"Blit sRGB PS");check(device->CreatePixelShader(encode->GetBufferPointer(),encode->GetBufferSize(),nullptr,&result->encodePixel_),"Blit encoded PS");check(device->CreatePixelShader(rgbAlpha->GetBufferPointer(),rgbAlpha->GetBufferSize(),nullptr,&result->rgbAlpha_),"RGB/native alpha PS");check(device->CreatePixelShader(rgbAlphaExact->GetBufferPointer(),rgbAlphaExact->GetBufferSize(),nullptr,&result->rgbAlphaExact_),"RGB/exact native alpha PS");
    {const auto shader=compile("overlay","ps_5_0");check(device->CreatePixelShader(shader->GetBufferPointer(),shader->GetBufferSize(),nullptr,&result->overlay_),"Canvas coverage overlay shader");}
    D3D11_SAMPLER_DESC sampler{};sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sampler.MaxLOD=D3D11_FLOAT32_MAX;check(device->CreateSamplerState(&sampler,&result->sampler_),"Blit sampler");D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=TRUE;check(device->CreateRasterizerState(&raster,&result->raster_),"Blit raster");D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthFunc=D3D11_COMPARISON_ALWAYS;check(device->CreateDepthStencilState(&depth,&result->depth_),"Blit depth");
    cache[device]=result;return result;
}
TextureBlit::TextureBlit(ID3D11Device* device):device_(device){
    if(!device)throw std::invalid_argument("Blit device");check(device->CreateDeferredContext(0,&recording_),"Blit context");programs_=programs(device);
    vertex_=programs_->vertex_;
    pixel_=programs_->pixel_;
    srgbPixel_=programs_->srgbPixel_;
    encodePixel_=programs_->encodePixel_;
    sampler_=programs_->sampler_;
    raster_=programs_->raster_;
    depth_=programs_->depth_;
    rgbOnly_=programs_->rgbOnly_;
}

void TextureBlit::render(ID3D11DeviceContext* context,ID3D11Texture2D* input,ID3D11Texture2D* output,DXGI_FORMAT format,bool preserveDestinationAlpha,ColorTarget target,const gfd::Rows* panelProjection){
    if(!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)throw std::invalid_argument("Blit immediate owner");
    gpu_phase::mark(context,"color_transfer_blit");
    record(recording_.Get(),input,output,format,preserveDestinationAlpha,target,panelProjection);ComPtr<ID3D11CommandList> list;check(recording_->FinishCommandList(FALSE,&list),"Blit command finish");ImmediateContextBatch::execute(context,list.Get());
}
void TextureBlit::record(ID3D11DeviceContext* context,ID3D11Texture2D* input,ID3D11Texture2D* output,DXGI_FORMAT format,bool preserveDestinationAlpha,ColorTarget target,const gfd::Rows* panelProjection){
    if(!context||!input||!output||input==output||context->GetType()!=D3D11_DEVICE_CONTEXT_DEFERRED)throw std::invalid_argument("Blit recording admission");
    D3D11_TEXTURE2D_DESC src{},dst{};input->GetDesc(&src);output->GetDesc(&dst);if(src.SampleDesc.Count!=1||!dst.SampleDesc.Count||src.ArraySize!=1||dst.ArraySize!=1)throw std::invalid_argument("Blit image shape");
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=src.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS?(target==ColorTarget::LinearCompositor?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM):src.Format==DXGI_FORMAT_B8G8R8A8_TYPELESS?(target==ColorTarget::LinearCompositor?DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:DXGI_FORMAT_B8G8R8A8_UNORM):src.Format;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;ComPtr<ID3D11ShaderResourceView> srv;check(device_->CreateShaderResourceView(input,&sv,&srv),"Blit input view");
    D3D11_RENDER_TARGET_VIEW_DESC rv{};rv.Format=format;rv.ViewDimension=dst.SampleDesc.Count>1?D3D11_RTV_DIMENSION_TEXTURE2DMS:D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> rtv;check(device_->CreateRenderTargetView(output,&rv,&rtv),"Blit output view");
    const bool srgbOut=format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;const bool srgbIn=sv.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||sv.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    auto c=context;c->ClearState();c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);if(panelProjection){for(float v:*panelProjection)if(!std::isfinite(v))throw std::invalid_argument("Panel projection");if(!panelConstants_){const D3D11_BUFFER_DESC cb{64,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};check(device_->CreateBuffer(&cb,nullptr,&panelConstants_),"Panel constants");}c->UpdateSubresource(panelConstants_.Get(),0,nullptr,panelProjection->data(),0,0);auto constants=panelConstants_.Get();c->VSSetConstantBuffers(0,1,&constants);}c->VSSetShader(panelProjection?programs_->panel_.Get():vertex_.Get(),nullptr,0);const bool linearOutput=target==ColorTarget::LinearCompositor||srgbOut;c->PSSetShader(linearOutput&&!srgbIn?srgbPixel_.Get():!linearOutput&&srgbIn?encodePixel_.Get():pixel_.Get(),nullptr,0);auto resource=srv.Get();auto sampler=sampler_.Get();auto color=rtv.Get();c->PSSetShaderResources(0,1,&resource);c->PSSetSamplers(0,1,&sampler);c->OMSetRenderTargets(1,&color,nullptr);c->OMSetDepthStencilState(depth_.Get(),0);c->OMSetBlendState(preserveDestinationAlpha?rgbOnly_.Get():nullptr,nullptr,~0u);c->RSSetState(raster_.Get());const D3D11_VIEWPORT viewport{0,0,float(dst.Width),float(dst.Height),0,1};c->RSSetViewports(1,&viewport);c->Draw(panelProjection?6:3,0);
}
void TextureBlit::render_rgb_alpha(ID3D11DeviceContext* context,ID3D11Texture2D* rgb,ID3D11Texture2D* alpha,ID3D11Texture2D* output){
    if(!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!rgb||!alpha||!output||rgb==output||alpha==output)throw std::invalid_argument("RGB/alpha composition admission");
    D3D11_TEXTURE2D_DESC r{},a{},dst{};rgb->GetDesc(&r);alpha->GetDesc(&a);output->GetDesc(&dst);
    if(r.SampleDesc.Count!=1||a.SampleDesc.Count!=1||dst.SampleDesc.Count!=1||r.ArraySize!=1||a.ArraySize!=1||dst.ArraySize!=1||r.Width!=dst.Width||r.Height!=dst.Height||(dst.Format!=DXGI_FORMAT_R8G8B8A8_UNORM&&dst.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS))throw std::invalid_argument("RGB/alpha composition shape");
    const auto typed=[](DXGI_FORMAT format){return format==DXGI_FORMAT_R8G8B8A8_TYPELESS?DXGI_FORMAT_R8G8B8A8_UNORM:format==DXGI_FORMAT_B8G8R8A8_TYPELESS?DXGI_FORMAT_B8G8R8A8_UNORM:format;};
    const auto rgbFormat=typed(r.Format);if(rgbFormat==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||rgbFormat==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)throw std::invalid_argument("Provider RGB must be display encoded in a non-sRGB view");
    std::array<ComPtr<ID3D11ShaderResourceView>,2> views;for(UINT i=0;i<2;++i){D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.Format=i?typed(a.Format):rgbFormat;view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;check(device_->CreateShaderResourceView(i?alpha:rgb,&view,&views[i]),"RGB/alpha source view");}
    D3D11_RENDER_TARGET_VIEW_DESC colorDesc{};colorDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;colorDesc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> color;check(device_->CreateRenderTargetView(output,&colorDesc,&color),"RGB/alpha output view");
    auto* c=recording_.Get();c->ClearState();c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vertex_.Get(),nullptr,0);c->PSSetShader(a.Width==dst.Width&&a.Height==dst.Height?programs_->rgbAlphaExact_.Get():programs_->rgbAlpha_.Get(),nullptr,0);ID3D11ShaderResourceView* inputs[]{views[0].Get(),views[1].Get()};c->PSSetShaderResources(0,2,inputs);auto sampler=sampler_.Get();c->PSSetSamplers(0,1,&sampler);auto target=color.Get();c->OMSetRenderTargets(1,&target,nullptr);c->OMSetDepthStencilState(depth_.Get(),0);c->OMSetBlendState(nullptr,nullptr,~0u);c->RSSetState(raster_.Get());const D3D11_VIEWPORT viewport{0,0,float(dst.Width),float(dst.Height),0,1};c->RSSetViewports(1,&viewport);c->Draw(3,0);ComPtr<ID3D11CommandList> commands;check(c->FinishCommandList(FALSE,&commands),"RGB/alpha composition finish");ImmediateContextBatch::execute(context,commands.Get());
}

void TextureBlit::render_canvas_overlay(ID3D11DeviceContext* context,ID3D11Texture2D* input,ID3D11Texture2D* depth,DXGI_FORMAT depthFormat,ID3D11Texture2D* output,DXGI_FORMAT format,const gfd::Rows& panel,ColorTarget target){
    if(!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!input||!output||input==output)throw std::invalid_argument("Canvas overlay admission");

    D3D11_TEXTURE2D_DESC src{},dst{},z{};input->GetDesc(&src);output->GetDesc(&dst);if(depth)depth->GetDesc(&z);if(src.SampleDesc.Count!=1||dst.SampleDesc.Count!=1||src.ArraySize!=1||dst.ArraySize!=1||(depth&&(z.SampleDesc.Count!=1||z.ArraySize!=1)))throw std::invalid_argument("Canvas overlay image shape");
    gfd::Rows homography=gfd::identity();for(auto k:{0,1,3,4,5,7,12,13,15})homography[k]=panel[k];auto inverse=gfd::identity();bool visiblePlane=true;try{inverse=gfd::inverse(homography);}catch(const std::exception&){visiblePlane=false;}
    const bool linear=target==ColorTarget::LinearCompositor||format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=src.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS?(linear?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM):src.Format==DXGI_FORMAT_B8G8R8A8_TYPELESS?(linear?DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:DXGI_FORMAT_B8G8R8A8_UNORM):src.Format;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;ComPtr<ID3D11ShaderResourceView> imageView,depthView;check(device_->CreateShaderResourceView(input,&sv,&imageView),"Canvas overlay input");const bool srgb=sv.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB||sv.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;if(depth){sv.Format=depthFormat;check(device_->CreateShaderResourceView(depth,&sv,&depthView),"Canvas overlay depth");}
    struct Parameters{gfd::Rows inverse;float options[4];}data{inverse,{linear&&!srgb?1.f:0.f,!linear&&srgb?1.f:0.f,depth?1.f:0.f,visiblePlane?1.f:0.f}};if(!overlayConstants_){D3D11_BUFFER_DESC d{};d.ByteWidth=sizeof(data);d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device_->CreateBuffer(&d,nullptr,&overlayConstants_),"Canvas overlay parameters");}
    D3D11_RENDER_TARGET_VIEW_DESC rv{};rv.Format=format;rv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> color;check(device_->CreateRenderTargetView(output,&rv,&color),"Canvas overlay target");auto* c=recording_.Get();c->ClearState();c->UpdateSubresource(overlayConstants_.Get(),0,nullptr,&data,0,0);auto constants=overlayConstants_.Get();c->PSSetConstantBuffers(1,1,&constants);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);c->VSSetShader(vertex_.Get(),nullptr,0);c->PSSetShader(programs_->overlay_.Get(),nullptr,0);ID3D11ShaderResourceView* inputs[]{imageView.Get(),nullptr,depthView.Get()};c->PSSetShaderResources(0,3,inputs);auto sampler=sampler_.Get();c->PSSetSamplers(0,1,&sampler);auto view=color.Get();c->OMSetRenderTargets(1,&view,nullptr);c->OMSetDepthStencilState(depth_.Get(),0);c->OMSetBlendState(nullptr,nullptr,~0u);c->RSSetState(raster_.Get());const D3D11_VIEWPORT viewport{0,0,float(dst.Width),float(dst.Height),0,1};c->RSSetViewports(1,&viewport);c->Draw(3,0);ComPtr<ID3D11CommandList> list;check(c->FinishCommandList(FALSE,&list),"Canvas overlay commands");ImmediateContextBatch::execute(context,list.Get());
}

}
