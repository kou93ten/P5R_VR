#include "src/renderer/shared/synthetic_scene.h"
#include <d3dcompiler.h>
#include <wincodec.h>
#include <cstring>
#include <stdexcept>
#include <string>
using Microsoft::WRL::ComPtr;
using namespace DirectX;
namespace p5rvr::synthetic {
namespace {
void check(HRESULT result,const char* operation){if(FAILED(result))throw std::runtime_error(std::string(operation)+" HRESULT="+std::to_string(uint32_t(result)));}
struct Vertex {float x,y,z;};
struct Constants {XMFLOAT4X4 matrix;XMFLOAT4 color;};
ComPtr<ID3DBlob> compile(const char* source,const char* entry,const char* profile){ComPtr<ID3DBlob> code,error;
    auto result=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&error);
    if(FAILED(result))throw std::runtime_error(error?static_cast<const char*>(error->GetBufferPointer()):"Synthetic shader compile failed");return code;
}
}
XMMATRIX view_matrix(const Pose& pose){
    for(float value:pose.orientation)if(!std::isfinite(value))throw std::invalid_argument("Invalid orientation");
    for(float value:pose.position)if(!std::isfinite(value))throw std::invalid_argument("Invalid position");
    auto q=XMVectorSet(pose.orientation[0],pose.orientation[1],pose.orientation[2],pose.orientation[3]);
    if(XMVectorGetX(XMVector4LengthSq(q))<0.0001f)throw std::invalid_argument("Zero quaternion");q=XMQuaternionNormalize(q);
    auto model=XMMatrixRotationQuaternion(q)*XMMatrixTranslation(pose.position[0],pose.position[1],pose.position[2]);
    return XMMatrixInverse(nullptr,model);
}
Snapshot room(uint64_t id,float seconds,float floor){
    Snapshot snapshot{id,{}};
    snapshot.objects.push_back({{-.35f,0,-1.5f},{.35f,.35f,.35f},{1,.08f,.04f,1},seconds*.35f});
    snapshot.objects.push_back({{.6f,-.3f,-4},{.8f,.8f,.8f},{.04f,.2f,1,1},-seconds*.2f});
    snapshot.objects.push_back({{0,floor-.05f,-3},{8,.08f,10},{.12f,.14f,.17f,1},0});
    for(int i=-4;i<=4;++i){
        snapshot.objects.push_back({{float(i),floor,-3},{.015f,.015f,10},{.32f,.34f,.36f,1},0});
        snapshot.objects.push_back({{0,floor,float(i)-3},{8,.015f,.015f},{.32f,.34f,.36f,1},0});
    }
    snapshot.objects.push_back({{-2.5f,floor+1,-5.5f},{.06f,2,.06f},{.6f,.6f,.6f,1},0});
    snapshot.objects.push_back({{2.5f,floor+1,-5.5f},{.06f,2,.06f},{.6f,.6f,.6f,1},0});return snapshot;
}
Scene::Scene(ID3D11Device* device):device_(device){
    if(!device)throw std::invalid_argument("Missing graphics device");device->GetImmediateContext(&context_);
    const char* shader=R"(
cbuffer Data : register(b0) {float4x4 mvp;float4 tint;};
struct SceneV {float4 position:SV_Position;float3 local:TEXCOORD0;};
SceneV vs(float3 position:POSITION){SceneV v;v.position=mul(float4(position,1),mvp);v.local=position;return v;}
float4 ps(SceneV input):SV_Target {float3 n=abs(normalize(cross(ddx(input.local),ddy(input.local))));float light=.8+.2*dot(n,float3(1,.75,.5));return float4(tint.rgb*light,tint.a);}
struct V {float4 position:SV_Position;float2 uv:TEXCOORD0;};
V full(uint id:SV_VertexID){V v;float2 uv=float2((id<<1)&2,id&2);v.position=float4(uv*float2(2,-2)+float2(-1,1),0,1);v.uv=uv;return v;}
Texture2D image:register(t0);SamplerState linearSampler:register(s0);
float4 copy(V input):SV_Target{return image.Sample(linearSampler,input.uv);})";
    auto vs=compile(shader,"vs","vs_5_0"),ps=compile(shader,"ps","ps_5_0"),full=compile(shader,"full","vs_5_0"),copy=compile(shader,"copy","ps_5_0");
    check(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex_),"Scene VS");
    check(device->CreateVertexShader(full->GetBufferPointer(),full->GetBufferSize(),nullptr,&full_),"Mirror VS");
    check(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&pixel_),"Scene PS");
    check(device->CreatePixelShader(copy->GetBufferPointer(),copy->GetBufferSize(),nullptr,&copy_),"Mirror PS");
    D3D11_INPUT_ELEMENT_DESC input{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    check(device->CreateInputLayout(&input,1,vs->GetBufferPointer(),vs->GetBufferSize(),&layout_),"Scene input layout");
    constexpr Vertex vertices[]={{-.5f,-.5f,-.5f},{.5f,-.5f,-.5f},{.5f,.5f,-.5f},{-.5f,.5f,-.5f},{-.5f,-.5f,.5f},{.5f,-.5f,.5f},{.5f,.5f,.5f},{-.5f,.5f,.5f}};
    constexpr uint16_t indices[]={0,1,2,0,2,3,4,6,5,4,7,6,0,4,5,0,5,1,3,2,6,3,6,7,0,3,7,0,7,4,1,5,6,1,6,2};
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(vertices);desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;D3D11_SUBRESOURCE_DATA data{vertices};
    check(device->CreateBuffer(&desc,&data,&vertices_),"Scene vertices");desc.ByteWidth=sizeof(indices);desc.BindFlags=D3D11_BIND_INDEX_BUFFER;data.pSysMem=indices;
    check(device->CreateBuffer(&desc,&data,&indices_),"Scene indices");desc.ByteWidth=sizeof(Constants);desc.Usage=D3D11_USAGE_DYNAMIC;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    check(device->CreateBuffer(&desc,nullptr,&constants_),"Scene constants");
    D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=TRUE;
    check(device->CreateRasterizerState(&raster,&raster_),"Scene raster");D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;depth.DepthFunc=D3D11_COMPARISON_LESS;
    check(device->CreateDepthStencilState(&depth,&depth_),"Scene depth");
    D3D11_SAMPLER_DESC sampler{};sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sampler.MaxLOD=D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler,&sampler_),"Mirror sampler");
}
Target Scene::target(ID3D11Texture2D* texture,DXGI_FORMAT format,bool sampled){
    if(!texture)throw std::invalid_argument("Missing render texture");Target result{};result.texture=texture;result.format=format;D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
    if(d.ArraySize!=1||d.SampleDesc.Count!=1||d.MipLevels!=1)throw std::invalid_argument("Synthetic target requires one slice, mip and sample");
    result.width=d.Width;result.height=d.Height;D3D11_RENDER_TARGET_VIEW_DESC color{};color.Format=format;color.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
    check(device_->CreateRenderTargetView(texture,&color,&result.color),"Eye color view");
    d.Format=DXGI_FORMAT_D32_FLOAT;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;d.MiscFlags=0;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;
    check(device_->CreateTexture2D(&d,nullptr,&result.depthTexture),"Eye depth");check(device_->CreateDepthStencilView(result.depthTexture.Get(),nullptr,&result.depth),"Eye depth view");
    if(sampled){D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=format;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        check(device_->CreateShaderResourceView(texture,&srv,&result.sampled),"Eye mirror input");}return result;
}
void Scene::render(const Target& target,const Pose& pose,Fov fov,const Snapshot& snapshot){
    auto projection=p5rvr::projection(fov,.05f,30.f,DepthRange::D3D);XMFLOAT4X4 matrix{};memcpy(&matrix,projection.data(),sizeof(matrix));
    const auto vp=view_matrix(pose)*XMLoadFloat4x4(&matrix);ID3D11ShaderResourceView* none{};context_->PSSetShaderResources(0,1,&none);
    auto color=target.color.Get();context_->OMSetRenderTargets(1,&color,target.depth.Get());const float clear[4]={.015f,.02f,.035f,1};context_->ClearRenderTargetView(color,clear);context_->ClearDepthStencilView(target.depth.Get(),D3D11_CLEAR_DEPTH,1,0);
    const D3D11_VIEWPORT viewport{0,0,float(target.width),float(target.height),0,1};context_->RSSetViewports(1,&viewport);context_->RSSetState(raster_.Get());
    context_->OMSetBlendState(nullptr,nullptr,~0u);context_->OMSetDepthStencilState(depth_.Get(),0);
    context_->IASetInputLayout(layout_.Get());UINT stride=sizeof(Vertex),offset{};auto vertices=vertices_.Get();context_->IASetVertexBuffers(0,1,&vertices,&stride,&offset);context_->IASetIndexBuffer(indices_.Get(),DXGI_FORMAT_R16_UINT,0);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);context_->VSSetShader(vertex_.Get(),nullptr,0);context_->PSSetShader(pixel_.Get(),nullptr,0);
    context_->GSSetShader(nullptr,nullptr,0);context_->HSSetShader(nullptr,nullptr,0);context_->DSSetShader(nullptr,nullptr,0);
    auto buffer=constants_.Get();context_->VSSetConstantBuffers(0,1,&buffer);context_->PSSetConstantBuffers(0,1,&buffer);
    for(const auto& object:snapshot.objects){auto world=XMMatrixScaling(object.scale[0],object.scale[1],object.scale[2])*XMMatrixRotationY(object.yaw)*XMMatrixTranslation(object.position[0],object.position[1],object.position[2]);
        Constants data{};XMStoreFloat4x4(&data.matrix,XMMatrixTranspose(world*vp));data.color={object.color[0],object.color[1],object.color[2],object.color[3]};
        D3D11_MAPPED_SUBRESOURCE mapped{};check(context_->Map(buffer,0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update scene constants");memcpy(mapped.pData,&data,sizeof(data));context_->Unmap(buffer,0);context_->DrawIndexed(36,0,0);
    }
}
void Scene::mirror(ID3D11RenderTargetView* output,uint32_t width,uint32_t height,const std::array<Target*,2>& eyes){
    context_->OMSetRenderTargets(1,&output,nullptr);const float clear[4]={.025f,.025f,.025f,1};context_->ClearRenderTargetView(output,clear);
    context_->OMSetDepthStencilState(nullptr,0);context_->OMSetBlendState(nullptr,nullptr,~0u);context_->RSSetState(raster_.Get());context_->IASetInputLayout(nullptr);context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(full_.Get(),nullptr,0);context_->PSSetShader(copy_.Get(),nullptr,0);auto sampler=sampler_.Get();context_->PSSetSamplers(0,1,&sampler);
    for(size_t i=0;i<2;++i){auto* eye=eyes[i];auto rect=fit_canvas(float(eye->width),float(eye->height),{float(width)*float(i)/2,0,float(width)/2,float(height)});
        const D3D11_VIEWPORT viewport{rect.x,rect.y,rect.width,rect.height,0,1};context_->RSSetViewports(1,&viewport);auto input=eye->sampled.Get();context_->PSSetShaderResources(0,1,&input);context_->Draw(3,0);}
    unbind();
}
void Scene::unbind(){ID3D11ShaderResourceView* none{};context_->PSSetShaderResources(0,1,&none);context_->OMSetRenderTargets(0,nullptr,nullptr);}
void save_png(ID3D11Device* device,ID3D11Texture2D* image,DXGI_FORMAT format,const std::filesystem::path& path,bool linearColor){
    D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);if(d.ArraySize!=1||d.SampleDesc.Count!=1)throw std::invalid_argument("Capture target unsupported");
    auto desc=d;desc.BindFlags=0;desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;check(device->CreateTexture2D(&desc,nullptr,&staging),"Capture staging");ComPtr<ID3D11DeviceContext> context;device->GetImmediateContext(&context);context->CopyResource(staging.Get(),image);
    D3D11_MAPPED_SUBRESOURCE mapped{};check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"Capture readback");std::vector<unsigned char> pixels(size_t(d.Width)*d.Height*4);
    const bool rgba=format==DXGI_FORMAT_R8G8B8A8_UNORM||format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    for(uint32_t y=0;y<d.Height;++y){auto source=static_cast<const unsigned char*>(mapped.pData)+size_t(y)*mapped.RowPitch;auto target=pixels.data()+size_t(y)*d.Width*4;
        for(uint32_t x=0;x<d.Width;++x){target[x*4]=source[x*4+(rgba?2:0)];target[x*4+1]=source[x*4+1];target[x*4+2]=source[x*4+(rgba?0:2)];target[x*4+3]=255;}}
    if(linearColor)for(size_t offset=0;offset<pixels.size();offset+=4)for(size_t channel=0;channel<3;++channel){const float value=pixels[offset+channel]/255.f;const float encoded=value<=.0031308f?value*12.92f:1.055f*std::pow(value,1.f/2.4f)-.055f;pixels[offset+channel]=static_cast<unsigned char>(std::clamp(std::lround(encoded*255),0l,255l));}
    context->Unmap(staging.Get(),0);ComPtr<IWICImagingFactory> factory;check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)),"PNG factory");
    ComPtr<IWICStream> stream;check(factory->CreateStream(&stream),"PNG stream");check(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE),"PNG file");
    ComPtr<IWICBitmapEncoder> encoder;check(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder),"PNG encoder");check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache),"PNG initialize");
    ComPtr<IWICBitmapFrameEncode> frame;check(encoder->CreateNewFrame(&frame,nullptr),"PNG frame");check(frame->Initialize(nullptr),"PNG frame initialize");check(frame->SetSize(d.Width,d.Height),"PNG size");
    auto pixelFormat=GUID_WICPixelFormat32bppBGRA;check(frame->SetPixelFormat(&pixelFormat),"PNG pixel format");if(pixelFormat!=GUID_WICPixelFormat32bppBGRA)throw std::runtime_error("PNG BGRA format unavailable");
    check(frame->WritePixels(d.Height,d.Width*4,UINT(pixels.size()),pixels.data()),"PNG pixels");check(frame->Commit(),"PNG frame commit");check(encoder->Commit(),"PNG commit");
}
}
