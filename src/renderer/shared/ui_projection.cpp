#include "src/renderer/shared/ui_projection.h"
#include "src/renderer/shared/battle_hud_projection.h"
#include "src/renderer/shared/ui_depth.h"
#include "src/renderer/shared/screen_space_shader.h"
#include "src/renderer/shared/video_source.h"
#include "src/renderer/shared/resource_copy.h"
#include "src/renderer/shared/canvas_transfer.h"
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <unordered_map>
#include <map>
#include <sstream>
#include <cctype>
#include <mutex>
#include <bit>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}void check(HRESULT h,const char* why){require(SUCCEEDED(h),why);}
struct MatrixData {gfd::Rows matrix;float enabled{},padding[3]{};};
struct UiShader {ComPtr<ID3D11VertexShader> source;bool ui{},clipOnly{},screenGenerated{},resourceFreePosition{},rigidSprite{},matrixOnlyCamera{};std::optional<UiProjection::ClipProjection> clipProjection;std::vector<unsigned char> code;std::map<UINT,ComPtr<ID3D11GeometryShader>> geometry;struct PixelProgram{ComPtr<ID3D11PixelShader> owner;std::vector<unsigned char> code;std::map<UINT,UiDepthProgram> programs;bool videoChecked{},spriteChecked{},simpleSprite{},canvasSprite{},copyChecked{},imageChecked{};std::optional<fullscreen::CanvasCopy> imageSource;std::optional<fullscreen::CanvasCopy> copy;std::optional<VideoPlaneBindings> video;};std::map<ID3D11PixelShader*,PixelProgram> pixels;};
template<class T>using DescriptorKey=std::array<unsigned char,sizeof(T)>;
template<class T>DescriptorKey<T> descriptor_key(const T& value){return std::bit_cast<DescriptorKey<T>>(value);}
struct UiShaderCache {ComPtr<ID3D11Device> device;std::recursive_mutex mutex;std::unordered_map<ID3D11VertexShader*,UiShader> shaders;
    std::map<DescriptorKey<D3D11_RASTERIZER_DESC>,ComPtr<ID3D11RasterizerState>> raster;
    std::map<DescriptorKey<D3D11_DEPTH_STENCIL_DESC>,ComPtr<ID3D11DepthStencilState>> depth;
    std::map<std::array<float,4>,ComPtr<ID3D11Buffer>> clips;};
std::shared_ptr<UiShaderCache> shader_cache(ID3D11Device* device){
    static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<UiShaderCache>> caches;std::lock_guard lock(mutex);
    for(auto it=caches.begin();it!=caches.end();)if(it->second.expired())it=caches.erase(it);else ++it;
    if(auto existing=caches[device].lock())return existing;auto created=std::make_shared<UiShaderCache>();created->device=device;caches[device]=created;return created;
}

}
struct UiProjection::State {
    bool cacheStates{true},stableDepth{true};Stats stats;ComPtr<ID3D11Device> device;ComPtr<ID3D11Resource> target;using Shader=UiShader;std::shared_ptr<UiShaderCache> cache;
    struct Reference {DrawSnapshot* draw{};ComPtr<ID3D11DepthStencilView> view;};
    struct Depth {ComPtr<ID3D11Resource> image;ComPtr<ID3D11DepthStencilView> clear;UINT clearFlags{};std::map<DescriptorKey<D3D11_DEPTH_STENCIL_VIEW_DESC>,ComPtr<ID3D11DepthStencilView>> views;};
    struct Anchor {fp::battle_hud::DrawAnchor source;ComPtr<ID3D11Buffer> matrix;};
    struct Group {ComPtr<ID3D11Resource> source;ComPtr<ID3D11Buffer> matrix;UINT draws{};bool stencil{};std::vector<Reference> references;std::vector<Anchor> anchors;std::unordered_map<ID3D11Resource*,Depth> depths;};std::unordered_map<ID3D11Resource*,Group> groups;ID3D11Resource* selected{};uint64_t used{};
    gfd::Rows hudHead{gfd::identity()};Fov hudFov{-1,1,-1,1};
    struct CanvasCandidate{DrawSnapshot* draw;ComPtr<ID3D11VertexShader> vertex;};std::vector<CanvasCandidate> canvasCandidates;
    std::map<std::array<float,4>,ComPtr<ID3D11Buffer>> clips;
    template<class T>ComPtr<ID3D11Buffer> constant(const T& value){D3D11_BUFFER_DESC d{};d.ByteWidth=sizeof(T);d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA data{&value,0,0};ComPtr<ID3D11Buffer> b;check(device->CreateBuffer(&d,&data,&b),"UI private constant");return b;}
    Shader& shader(ID3D11VertexShader* source,std::span<const unsigned char> code){
        if(auto it=cache->shaders.find(source);it!=cache->shaders.end())return it->second;Shader out;out.source=source;ComPtr<ID3D11ShaderReflection> reflect;check(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflect)),"UI VS reflection");D3D11_SHADER_DESC desc{};check(reflect->GetDesc(&desc),"UI VS descriptor");D3D11_SHADER_INPUT_BIND_DESC b{};const char* systemName="GFD_VSCONST_SYSTEM";if(FAILED(reflect->GetResourceBindingDescByName(systemName,&b)))systemName="GFDVSCONST_SYSTEM";auto cb=reflect->GetConstantBufferByName(systemName);D3D11_SHADER_VARIABLE_DESC scale{},constants{};
        out.ui=SUCCEEDED(reflect->GetResourceBindingDescByName(systemName,&b))&&b.Type==D3D_SIT_CBUFFER&&SUCCEEDED(cb->GetVariableByName("scale2D")->GetDesc(&scale))&&scale.StartOffset==32&&scale.Size==12&&(scale.uFlags&D3D_SVF_USED)&&SUCCEEDED(cb->GetVariableByName("constants")->GetDesc(&constants))&&constants.StartOffset==16&&constants.Size==16;
        if(!out.ui&&SUCCEEDED(reflect->GetResourceBindingDescByName(systemName,&b))&&b.Type==D3D_SIT_CBUFFER&&b.BindCount==1&&SUCCEEDED(cb->GetVariableByName("constants")->GetDesc(&constants))&&constants.StartOffset==16&&constants.Size==16)
            out.ui=system_screen_position(code,reflect.Get(),desc,b.BindPoint);

        D3D11_SIGNATURE_PARAMETER_DESC position{};
        if(!desc.BoundResources)for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};if(SUCCEEDED(reflect->GetOutputParameterDesc(i,&p))&&p.SystemValueType==D3D_NAME_POSITION&&p.Mask==15)out.resourceFreePosition=true;}
        out.clipOnly=desc.BoundResources==0&&desc.OutputParameters==1&&SUCCEEDED(reflect->GetOutputParameterDesc(0,&position))&&position.SystemValueType==D3D_NAME_POSITION&&position.Mask==15;

        out.screenGenerated=desc.InputParameters==1;
        if(out.screenGenerated){D3D11_SIGNATURE_PARAMETER_DESC input{};out.screenGenerated=SUCCEEDED(reflect->GetInputParameterDesc(0,&input))&&input.SystemValueType==D3D_NAME_VERTEX_ID;}
        for(UINT i=0;i<desc.BoundResources&&out.screenGenerated;++i){D3D11_SHADER_INPUT_BIND_DESC resource{};check(reflect->GetResourceBindingDesc(i,&resource),"Canvas binding descriptor");out.screenGenerated=resource.Type==D3D_SIT_CBUFFER&&(std::string_view(resource.Name)=="GFD_VSCONST_SYSTEM"||std::string_view(resource.Name)=="GFDVSCONST_SYSTEM");}
        D3D11_SHADER_INPUT_BIND_DESC projectionBinding{};D3D11_SHADER_VARIABLE_DESC projectionVariable{};D3D11_SHADER_TYPE_DESC projectionType{};
        auto projection=reflect->GetConstantBufferByName("GFD_VSCONST_VIEWPROJ")->GetVariableByName("mtxViewProj");
        if(SUCCEEDED(reflect->GetResourceBindingDescByName("GFD_VSCONST_VIEWPROJ",&projectionBinding))&&projectionBinding.Type==D3D_SIT_CBUFFER&&projectionBinding.BindCount==1&&projectionBinding.BindPoint<14&&SUCCEEDED(projection->GetDesc(&projectionVariable))&&SUCCEEDED(projection->GetType()->GetDesc(&projectionType))&&(projectionVariable.uFlags&D3D_SVF_USED)&&projectionVariable.Size==64&&projectionType.Type==D3D_SVT_FLOAT&&projectionType.Class==D3D_SVC_MATRIX_COLUMNS&&projectionType.Rows==4&&projectionType.Columns==4&&!projectionType.Elements)out.clipProjection=UiProjection::ClipProjection{projectionBinding.BindPoint,projectionVariable.StartOffset};
        if(out.clipProjection){auto buffer=reflect->GetConstantBufferByName("GFD_VSCONST_VIEWPROJ");D3D11_SHADER_BUFFER_DESC cameraBuffer{};out.matrixOnlyCamera=SUCCEEDED(buffer->GetDesc(&cameraBuffer))&&out.clipProjection->offset==0;for(UINT i=0;i<cameraBuffer.Variables&&out.matrixOnlyCamera;++i){D3D11_SHADER_VARIABLE_DESC variable{};out.matrixOnlyCamera=SUCCEEDED(buffer->GetVariableByIndex(i)->GetDesc(&variable))&&(!(variable.uFlags&D3D_SVF_USED)||std::string_view(variable.Name)=="mtxViewProj");}}
        D3D11_SHADER_INPUT_BIND_DESC model{};D3D11_SHADER_VARIABLE_DESC modelVariable{};D3D11_SHADER_TYPE_DESC modelType{};auto modelMatrix=reflect->GetConstantBufferByName("GFD_VSCONST_TRANSFORM")->GetVariableByName("mtxLocalToWorld");
        out.rigidSprite=out.clipProjection&&SUCCEEDED(reflect->GetResourceBindingDescByName("GFD_VSCONST_TRANSFORM",&model))&&model.Type==D3D_SIT_CBUFFER&&model.BindPoint==1&&model.BindCount==1&&SUCCEEDED(modelMatrix->GetDesc(&modelVariable))&&modelVariable.StartOffset==0&&modelVariable.Size==64&&(modelVariable.uFlags&D3D_SVF_USED)&&SUCCEEDED(modelMatrix->GetType()->GetDesc(&modelType))&&modelType.Class==D3D_SVC_MATRIX_COLUMNS&&modelType.Rows==4&&modelType.Columns==4;
        for(UINT i=0;i<desc.BoundResources&&out.rigidSprite;++i){D3D11_SHADER_INPUT_BIND_DESC binding{};check(reflect->GetResourceBindingDesc(i,&binding),"Rigid sprite binding");const std::string_view name=binding.Name;out.rigidSprite=binding.Type==D3D_SIT_CBUFFER&&(name=="GFD_VSCONST_TRANSFORM"||name=="GFD_VSCONST_VIEWPROJ"||name=="GFD_VSCONST_COLORS"||name=="GFD_VSCONST_UV0_TRANSFORM");}
        D3D11_SHADER_INPUT_BIND_DESC camera{};if(out.ui||out.clipOnly||out.screenGenerated||SUCCEEDED(reflect->GetResourceBindingDescByName("GFD_VSCONST_VIEWPROJ",&camera)))out.code.assign(code.begin(),code.end());
        require(cache->shaders.size()<4096,"UI shader cache bound");return cache->shaders.emplace(source,std::move(out)).first->second;
    }
    ID3D11GeometryShader* geometry(Shader& shader,std::span<const unsigned char> code,UINT topology){
        UINT points{};const char* primitive{};const char* stream{};if(topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST||topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP){points=3;primitive="triangle";stream="TriangleStream";}else if(topology==D3D11_PRIMITIVE_TOPOLOGY_LINELIST||topology==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP){points=2;primitive="line";stream="LineStream";}else if(topology==D3D11_PRIMITIVE_TOPOLOGY_POINTLIST){points=1;primitive="point";stream="PointStream";}require(points!=0,"UI topology");if(auto it=shader.geometry.find(points);it!=shader.geometry.end())return it->second.Get();
        ComPtr<ID3D11ShaderReflection> reflect;check(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflect)),"UI signature reflection");D3D11_SHADER_DESC desc{};check(reflect->GetDesc(&desc),"UI signature descriptor");std::ostringstream hlsl;hlsl<<"cbuffer Panel:register(b0){float4x4 transform;float enabled;};cbuffer Clipping:register(b1){float4 bounds;};struct V{";std::string position;
        for(UINT i=0;i<desc.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC p{};check(reflect->GetOutputParameterDesc(i,&p),"UI output signature");require(p.Stream==0&&p.SemanticName&&p.Mask,"UI stream/output");for(const char* s=p.SemanticName;*s;++s)require(std::isalnum(static_cast<unsigned char>(*s))||*s=='_',"UI semantic identifier");UINT count{};for(UINT mask=p.Mask;mask;mask>>=1)count+=mask&1u;require(count<=4,"UI output component count");const char* type=p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32?"float":p.ComponentType==D3D_REGISTER_COMPONENT_UINT32?"uint":"int";hlsl<<(p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32?"":"nointerpolation ")<<type<<count<<" v"<<i<<":"<<p.SemanticName<<p.SemanticIndex<<";";if(p.SystemValueType==D3D_NAME_POSITION){require(p.ComponentType==D3D_REGISTER_COMPONENT_FLOAT32&&count==4,"UI position signature");position="v"+std::to_string(i);}require(p.SystemValueType!=D3D_NAME_CLIP_DISTANCE&&p.SystemValueType!=D3D_NAME_CULL_DISTANCE,"UI existing clip/cull distances");}
        require(!position.empty(),"UI position output");hlsl<<"float4 clipping:SV_ClipDistance0;};[maxvertexcount("<<points<<")]void gs("<<primitive<<" V input["<<points<<"],inout "<<stream<<"<V> output){[unroll]for(uint i=0;i<"<<points<<";++i){V o=input[i];float4 p=o."<<position<<";o.clipping=float4(p.x-bounds.x*p.w,bounds.y*p.w-p.x,p.y-bounds.z*p.w,bounds.w*p.w-p.y);if(enabled>.5){o."<<position<<"=mul(float4(p.xy/p.w,0,1),transform);o."<<position<<".z=p.z/p.w*o."<<position<<".w;}output.Append(o);}}";
        auto source=hlsl.str();ComPtr<ID3DBlob> blob,error;const auto hr=D3DCompile(source.data(),source.size(),nullptr,nullptr,nullptr,"gs","gs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error);if(FAILED(hr))throw std::runtime_error(error?static_cast<const char*>(error->GetBufferPointer()):"UI GS compile");ComPtr<ID3D11GeometryShader> gs;check(device->CreateGeometryShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&gs),"UI projection GS");return shader.geometry.emplace(points,std::move(gs)).first->second.Get();
    }
};
UiProjection::UiProjection(ID3D11Device* device,ID3D11Resource* target,bool cacheStates,bool stableDepth):state_(std::make_unique<State>()){require(device!=nullptr,"UI device");state_->cacheStates=cacheStates;state_->stableDepth=stableDepth;state_->device=device;state_->target=target;state_->cache=shader_cache(device);}UiProjection::~UiProjection()=default;
void UiProjection::track(ID3D11DeviceContext* c,std::span<const unsigned char> code,DrawSnapshot& draw,ID3D11VertexShader* verifiedBoundShader,bool canvasOperation,bool forceProjection,std::span<const unsigned char> pixelCode,ID3D11Resource* canvas){
    auto& s=*state_;std::lock_guard shaderLock(s.cache->mutex);ComPtr<ID3D11VertexShader> retained;auto* vertex=verifiedBoundShader;if(!vertex){c->VSGetShader(&retained,nullptr,nullptr);vertex=retained.Get();}if(!vertex)return;auto& shader=s.shader(vertex,code);if(auto pixel=draw.native_state().pixel){auto& known=shader.pixels[pixel];known.owner=pixel;if(!pixelCode.empty()&&known.code.empty())known.code.assign(pixelCode.begin(),pixelCode.end());}if(!shader.ui&&!canvasOperation&&!forceProjection){if(shader.clipOnly){const auto native=draw.native_state();D3D11_BLEND_DESC blend{};if(native.blend)native.blend->GetDesc(&blend);else blend.RenderTarget[0].RenderTargetWriteMask=15;if(native.color&&!(blend.RenderTarget[0].RenderTargetWriteMask&7)&&(native.depthView||(blend.RenderTarget[0].RenderTargetWriteMask&D3D11_COLOR_WRITE_ENABLE_ALPHA)))s.canvasCandidates.push_back({&draw,vertex});}return;}
    const auto native=draw.native_state();require(native.color!=nullptr,"UI color output");if(native.pixel){auto& known=shader.pixels[native.pixel];known.owner=native.pixel;if(!pixelCode.empty()&&known.code.empty())known.code.assign(pixelCode.begin(),pixelCode.end());}ComPtr<ID3D11Resource> resource=canvas?canvas:native.color;auto* depthView=native.depthView;if(s.target&&s.target.Get()!=resource.Get())return;auto it=s.groups.find(resource.Get());if(it==s.groups.end())it=s.groups.emplace(resource.Get(),State::Group{resource,s.constant(MatrixData{gfd::identity()})}).first;++it->second.draws;
    D3D11_RASTERIZER_DESC raster{};if(native.raster)native.raster->GetDesc(&raster);else{raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_BACK;raster.DepthClipEnable=TRUE;}
    D3D11_DEPTH_STENCIL_DESC depth{};if(native.depth)native.depth->GetDesc(&depth);else{depth.DepthEnable=TRUE;depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;depth.DepthFunc=D3D11_COMPARISON_LESS;}
    auto nontrivial=[](const D3D11_DEPTH_STENCILOP_DESC& face){return face.StencilFunc!=D3D11_COMPARISON_ALWAYS||face.StencilFailOp!=D3D11_STENCIL_OP_KEEP||face.StencilDepthFailOp!=D3D11_STENCIL_OP_KEEP||face.StencilPassOp!=D3D11_STENCIL_OP_KEEP;};
    const bool activeStencil=depthView&&depth.StencilEnable&&(nontrivial(depth.FrontFace)||nontrivial(depth.BackFace));it->second.stencil|=activeStencil;
    std::array<float,4> bounds{-1,1,-1,1};if(raster.ScissorEnable){require(native.viewportCount==1&&native.viewports[0].Width>0&&native.viewports[0].Height>0,"UI viewport");const auto& viewport=native.viewports[0];require(native.scissorCount<=1,"UI multiple scissors");if(native.scissorCount){const auto& rect=native.scissors[0];bounds={2*(rect.left-viewport.TopLeftX)/viewport.Width-1,2*(rect.right-viewport.TopLeftX)/viewport.Width-1,1-2*(rect.bottom-viewport.TopLeftY)/viewport.Height,1-2*(rect.top-viewport.TopLeftY)/viewport.Height};}else bounds={1,-1,1,-1};}
    raster.ScissorEnable=FALSE;raster.MultisampleEnable=TRUE;ComPtr<ID3D11RasterizerState> privateRaster;ComPtr<ID3D11DepthStencilState> privateDepth;
    const auto rasterKey=descriptor_key(raster);const auto depthKey=descriptor_key(depth);
    if(s.cacheStates){if(auto found=s.cache->raster.find(rasterKey);found!=s.cache->raster.end()){privateRaster=found->second;++s.stats.immutableHits;}if(auto found=s.cache->depth.find(depthKey);found!=s.cache->depth.end()){privateDepth=found->second;++s.stats.immutableHits;}}
    if(!privateRaster){check(s.device->CreateRasterizerState(&raster,&privateRaster),"UI raster state");++s.stats.rasterCreates;if(s.cacheStates&&s.cache->raster.size()<512)s.cache->raster.emplace(rasterKey,privateRaster);}
    if(!privateDepth){check(s.device->CreateDepthStencilState(&depth,&privateDepth),"UI depth state");++s.stats.depthCreates;if(s.cacheStates&&s.cache->depth.size()<512)s.cache->depth.emplace(depthKey,privateDepth);}
    auto& clips=s.cacheStates&&s.cache->clips.size()<512?s.cache->clips:s.clips;auto clip=clips.find(bounds);if(clip==clips.end()){clip=clips.emplace(bounds,s.constant(bounds)).first;++s.stats.clipCreates;}else ++s.stats.immutableHits;D3D11_BLEND_DESC blend{};if(native.blend)native.blend->GetDesc(&blend);else blend.RenderTarget[0].RenderTargetWriteMask=15;ID3D11Buffer* matrix=it->second.matrix.Get();
    if(const auto source=draw.battle_hud_anchor();source&&source->valid){auto& anchors=it->second.anchors;auto found=std::find_if(anchors.begin(),anchors.end(),[&](const auto& a){return a.source==*source;});if(found==anchors.end()){anchors.push_back(State::Anchor{*source,s.constant(MatrixData{gfd::identity()})});found=std::prev(anchors.end());}matrix=found->matrix.Get();}
    draw.override_ui(s.geometry(shader,code,native.topology),matrix,clip->second.Get(),privateRaster.Get(),privateDepth.Get(),canvasOperation||!(blend.RenderTarget[0].RenderTargetWriteMask&7));if(s.stableDepth&&native.pixel){auto& known=shader.pixels[native.pixel];if(!known.code.empty()){auto program=known.programs.find(native.topology);if(program==known.programs.end())program=known.programs.emplace(native.topology,UiDepthProgram::create(s.device.Get(),code,known.code,native.topology)).first;if(program->second.pixel){const auto ui=draw.ui_state();draw.override_ui(program->second.geometry.Get(),ui.matrix,ui.clip,ui.raster,ui.depth,ui.canvasOperation);draw.override_ui_pixel(program->second.pixel.Get());}}}
    if(canvas)draw.override_ui_canvas(canvas);
    it->second.references.push_back({&draw,depthView});
}
std::optional<UiProjection::ClipProjection> UiProjection::clip_projection(const DrawSnapshot& draw)const{auto& s=*state_;std::lock_guard lock(s.cache->mutex);auto it=s.cache->shaders.find(draw.native_state().vertex);return it==s.cache->shaders.end()?std::nullopt:it->second.clipProjection;}
void UiProjection::project_to_canvas(DrawSnapshot& draw,ID3D11Resource* canvas){auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto native=draw.native_state();auto it=s.cache->shaders.find(native.vertex);require(it!=s.cache->shaders.end()&&!it->second.code.empty(),"Connected UI shader ownership");track(nullptr,it->second.code,draw,native.vertex,draw.ui_state().canvasOperation,true,{},canvas);}
void UiProjection::project_affine_camera(DrawSnapshot& draw){auto& s=*state_;const auto native=draw.native_state();std::lock_guard lock(s.cache->mutex);auto it=s.cache->shaders.find(native.vertex);require(it!=s.cache->shaders.end()&&!it->second.code.empty(),"Affine UI shader ownership");track(nullptr,it->second.code,draw,native.vertex,false,true);}
bool UiProjection::video_content(const DrawSnapshot& draw)const{
    auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto native=draw.native_state();auto vs=s.cache->shaders.find(native.vertex);if(vs==s.cache->shaders.end()||!(vs->second.resourceFreePosition||vs->second.ui||vs->second.screenGenerated))return false;
    auto ps=vs->second.pixels.find(native.pixel);if(ps==vs->second.pixels.end())return false;auto& shader=ps->second;if(!shader.videoChecked){shader.video=video_plane_bindings(shader.code);shader.videoChecked=true;}if(!shader.video)return false;
    if(native.depthResource){D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;if(native.depth)native.depth->GetDesc(&depth);if(depth.DepthEnable&&depth.DepthFunc!=D3D11_COMPARISON_ALWAYS)return false;}
    const auto& slots=*shader.video;D3D11_TEXTURE2D_DESC y{},u{},v{};if(!video_plane_shape(draw.captured_pixel_resource(slots.y),1,y)||!video_plane_shape(draw.captured_pixel_resource(slots.u),slots.interleaved?2u:1u,u))return false;
    if(!slots.interleaved&&(!video_plane_shape(draw.captured_pixel_resource(slots.v),1,v)||u.Width!=v.Width||u.Height!=v.Height))return false;
    return u.Width<=y.Width&&u.Height<=y.Height;
}
bool UiProjection::canvas_shader(const DrawSnapshot& draw)const{
    const auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto native=draw.native_state();const auto found=s.cache->shaders.find(native.vertex);if(found==s.cache->shaders.end())return false;
    if(found->second.ui||found->second.screenGenerated)return true;

    if(found->second.clipOnly&&native.blend){D3D11_BLEND_DESC blend{};native.blend->GetDesc(&blend);return !(blend.RenderTarget[0].RenderTargetWriteMask&7);}return false;
}
bool UiProjection::authored_canvas_shader(const DrawSnapshot& draw)const{
    const auto& s=*state_;std::lock_guard lock(s.cache->mutex);
    const auto found=s.cache->shaders.find(draw.native_state().vertex);
    return found!=s.cache->shaders.end()&&found->second.ui;
}
bool UiProjection::project_screen_image(DrawSnapshot& draw,UINT sourceSlot){
    if(sourceSlot!=0)return false;
    auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto native=draw.native_state();
    auto shader=s.cache->shaders.find(native.vertex);if(shader==s.cache->shaders.end())return false;
    auto pixel=shader->second.pixels.find(native.pixel);if(pixel==shader->second.pixels.end()||pixel->second.code.empty())return false;
    auto& programs=pixel->second.programs;const UINT key=UINT(native.topology)|0x10000u;
    auto program=programs.find(key);if(program==programs.end())program=programs.emplace(key,UiDepthProgram::create(s.device.Get(),shader->second.code,pixel->second.code,native.topology,true)).first;
    if(!program->second.pixel)return false;
    const auto ui=draw.ui_state();if(!ui.geometry||ui.canvasOperation)return false;
    draw.override_ui(program->second.geometry.Get(),ui.matrix,ui.clip,ui.raster,ui.depth,false);
    draw.override_ui_pixel(program->second.pixel.Get());return true;
}
std::optional<UINT> UiProjection::screen_image_source(const DrawSnapshot& draw)const{
    const auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto native=draw.native_state();
    auto shader=s.cache->shaders.find(native.vertex);if(shader==s.cache->shaders.end()||!shader->second.screenGenerated)return std::nullopt;
    auto pixel=shader->second.pixels.find(native.pixel);if(pixel==shader->second.pixels.end())return std::nullopt;auto& program=pixel->second;
    if(!program.imageChecked){
        program.imageChecked=true;ComPtr<ID3D11ShaderReflection> reflection;
        if(SUCCEEDED(D3DReflect(program.code.data(),program.code.size(),IID_PPV_ARGS(&reflection)))){
            D3D11_SHADER_DESC desc{};D3D11_SIGNATURE_PARAMETER_DESC output{};
            if(SUCCEEDED(reflection->GetDesc(&desc))&&desc.OutputParameters==1&&SUCCEEDED(reflection->GetOutputParameterDesc(0,&output))&&output.SystemValueType==D3D_NAME_TARGET&&output.Register==0&&output.Mask==15){
                fullscreen::CanvasCopy candidate;bool valid=true,texture{},sampler{};

                for(UINT i=0;i<desc.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC input{};if(FAILED(reflection->GetInputParameterDesc(i,&input))){valid=false;break;}if(input.ReadWriteMask&&(input.SystemValueType!=D3D_NAME_UNDEFINED||std::string_view(input.SemanticName)!="TEXCOORD"||input.SemanticIndex!=0))valid=false;}
                for(UINT i=0;i<desc.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};if(FAILED(reflection->GetResourceBindingDesc(i,&b))||b.BindCount!=1){valid=false;break;}
                    if(b.Type==D3D_SIT_TEXTURE&&!texture&&b.Dimension==D3D_SRV_DIMENSION_TEXTURE2D){texture=true;candidate.texture=b.BindPoint;}
                    else if(b.Type==D3D_SIT_SAMPLER&&!sampler){sampler=true;candidate.sampler=b.BindPoint;}
                    else if(b.Type!=D3D_SIT_CBUFFER){valid=false;break;}
                }
                if(valid&&texture&&sampler){candidate.vertices=fullscreen::resource_free_quad(shader->second.code)?4u:3u;program.imageSource=candidate;}
            }
        }
    }
    if(!program.imageSource||!draw.canvas_copy_state(program.imageSource->texture,program.imageSource->sampler,program.imageSource->vertices,true))return std::nullopt;
    return program.imageSource->texture;
}
std::optional<UINT> UiProjection::canvas_copy_source(const DrawSnapshot& draw)const{
    auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto n=draw.native_state();auto vertex=s.cache->shaders.find(n.vertex);if(vertex==s.cache->shaders.end()||!vertex->second.screenGenerated)return std::nullopt;
    auto pixel=vertex->second.pixels.find(n.pixel);if(pixel==vertex->second.pixels.end())return std::nullopt;auto& known=pixel->second;
    if(!known.copyChecked){known.copy=fullscreen::canvas_copy(vertex->second.code,known.code);known.copyChecked=true;}
    if(!known.copy||!draw.canvas_copy_state(known.copy->texture,known.copy->sampler,known.copy->vertices))return std::nullopt;
    return known.copy->texture;
}
bool UiProjection::simple_camera_sprite(const DrawSnapshot& draw,bool allowMrt)const{
    auto& s=*state_;std::lock_guard lock(s.cache->mutex);const auto n=draw.native_state();auto shader=s.cache->shaders.find(n.vertex);if(shader==s.cache->shaders.end()||!shader->second.rigidSprite)return false;
    auto pixel=shader->second.pixels.find(n.pixel);if(pixel==shader->second.pixels.end())return false;

    auto& known=pixel->second;if(!known.spriteChecked){known.simpleSprite=UiDepthProgram::camera_independent_sprite(known.code);known.canvasSprite=UiDepthProgram::camera_independent_sprite(known.code,true);known.spriteChecked=true;}return allowMrt?known.canvasSprite:known.simpleSprite;
}
bool UiProjection::matrix_only_camera(const DrawSnapshot& draw)const{
    auto& s=*state_;std::lock_guard lock(s.cache->mutex);auto shader=s.cache->shaders.find(draw.native_state().vertex);return shader!=s.cache->shaders.end()&&shader->second.matrixOnlyCamera;
}
bool UiProjection::has_content(ID3D11Resource* target)const{const auto found=state_->groups.find(target);return found!=state_->groups.end()&&found->second.draws!=0;}
void UiProjection::prepare_canvas_operations(ID3D11Resource* finalColor){auto& s=*state_;if(!s.groups.contains(finalColor))return;

    for(const auto& candidate:s.canvasCandidates){const auto native=candidate.draw->native_state();if(native.color!=finalColor)continue;D3D11_BLEND_DESC blend{};if(native.blend)native.blend->GetDesc(&blend);if(!native.depthResource&&!(blend.RenderTarget[0].RenderTargetWriteMask&D3D11_COLOR_WRITE_ENABLE_ALPHA))continue;const auto shader=s.cache->shaders.find(candidate.vertex.Get());require(shader!=s.cache->shaders.end()&&shader->second.clipOnly,"Canvas operation shader ownership");track(nullptr,shader->second.code,*candidate.draw,candidate.vertex.Get(),true);}
    s.canvasCandidates.clear();
}
UINT UiProjection::select(ID3D11Resource* finalColor,uint64_t budget,Extent presentation,TextureAllocator allocator,void* allocatorState,UINT samples){prepare_canvas_operations(finalColor);auto& s=*state_;require(!s.target||s.target.Get()==finalColor,"UI target changed during capture");s.selected=finalColor;const auto it=s.groups.find(finalColor);if(it==s.groups.end())return 0;auto& group=it->second;
    for(const auto& reference:group.references)if(reference.view){ComPtr<ID3D11Resource> original;reference.view->GetResource(&original);D3D11_DEPTH_STENCIL_VIEW_DESC view{};reference.view->GetDesc(&view);if(samples>1)view.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DMS;auto found=group.depths.find(original.Get());if(found==group.depths.end()){ComPtr<ID3D11Resource> image;if(presentation.width&&presentation.height){ComPtr<ID3D11Texture2D> source;check(original.As(&source),"UI depth texture");D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);require(desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1,"UI presentation depth shape");desc.Width=presentation.width;desc.Height=presentation.height;desc.SampleDesc.Count=samples;desc.SampleDesc.Quality=0;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;const auto bytes=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(desc.Format)*desc.SampleDesc.Count;require(bytes&&bytes<=budget-s.used,"UI presentation depth budget");if(allocator)image=allocator(allocatorState,desc,s.used,budget);else{ComPtr<ID3D11Texture2D> created;check(s.device->CreateTexture2D(&desc,nullptr,&created),"UI presentation depth allocation");image=created;s.used+=bytes;}}else image=clone_snapshot_resource(s.device.Get(),original.Get(),s.used,budget);auto writable=view;writable.Flags=0;ComPtr<ID3D11DepthStencilView> clear;check(s.device->CreateDepthStencilView(image.Get(),&writable,&clear),"UI canvas depth/stencil");const UINT flags=D3D11_CLEAR_DEPTH|((view.Format==DXGI_FORMAT_D24_UNORM_S8_UINT||view.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT)?D3D11_CLEAR_STENCIL:0);found=group.depths.emplace(original.Get(),State::Depth{image,clear,flags}).first;}ComPtr<ID3D11DepthStencilView> drawView;auto& views=found->second.views;const auto key=descriptor_key(view);if(s.cacheStates){if(auto prior=views.find(key);prior!=views.end()){drawView=prior->second;++s.stats.depthViewHits;}}
        if(!drawView){check(s.device->CreateDepthStencilView(found->second.image.Get(),&view,&drawView),"UI canvas depth view");++s.stats.depthViewCreates;if(s.cacheStates)views.emplace(key,drawView);}reference.draw->override_ui_depth(drawView.Get());}
    for(auto& [_,value]:s.groups)value.references.clear();return group.draws;
}
UiProjection::Stats UiProjection::stats()const{return state_->stats;}
uint64_t UiProjection::bytes()const{return state_->used;}
ID3D11Resource* UiProjection::mirrored_depth(ID3D11Resource* original)const{const auto& s=*state_;const auto group=s.groups.find(s.selected);if(group==s.groups.end())return nullptr;const auto image=group->second.depths.find(original);return image==group->second.depths.end()?nullptr:image->second.image.Get();}
void UiProjection::mirror_clear(ID3D11DeviceContext* c,ID3D11Resource* original,UINT flags,float depth,UINT8 stencil,ID3D11Resource* uiTarget){auto& s=*state_;if(!uiTarget||uiTarget!=s.selected)return;const auto group=s.groups.find(s.selected);if(group==s.groups.end())return;const auto image=group->second.depths.find(original);if(image!=group->second.depths.end())c->ClearDepthStencilView(image->second.clear.Get(),flags&image->second.clearFlags,depth,stencil);}
void UiProjection::battle_hud_head(const gfd::Rows& view,Fov fov){state_->hudHead=view;state_->hudFov=fov;}
void UiProjection::update(ID3D11DeviceContext* c,const gfd::Rows* projection,const gfd::Rows* eyeDelta,const Fov* eyeFov){
    auto& s=*state_;for(const auto& [key,group]:s.groups){const bool active=projection&&key==s.selected;
        MatrixData data{active?*projection:gfd::identity(),active?1.f:0.f};c->UpdateSubresource(group.matrix.Get(),0,nullptr,&data,0,0);
        for(const auto& anchor:group.anchors){auto value=data;
            if(active&&eyeDelta&&eyeFov)if(const auto model=battle_hud_model(anchor.source,s.hudHead,s.hudFov))value.matrix=battle_hud_eye(*model,*eyeDelta,*eyeFov);
            c->UpdateSubresource(anchor.matrix.Get(),0,nullptr,&value,0,0);
        }
        if(active)for(const auto& [_,image]:group.depths)c->ClearDepthStencilView(image.clear.Get(),image.clearFlags,1,0);
    }
}
}
