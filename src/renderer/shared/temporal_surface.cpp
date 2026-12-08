#include "src/renderer/shared/temporal_surface.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <map>
#include <mutex>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool good, const char *why) {
  if (!good)
    throw std::runtime_error(why);
}
void check(HRESULT hr, const char *why) { require(SUCCEEDED(hr), why); }
ComPtr<ID3DBlob> compile(const char *source, const char *entry,
                         const char *profile) {
  ComPtr<ID3DBlob> code, errors;
  if (FAILED(D3DCompile(source, strlen(source), "p5r-temporal-surface", nullptr,
                        nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS,
                        0, &code, &errors)))
    throw std::runtime_error(
        errors ? static_cast<const char *>(errors->GetBufferPointer())
               : "Temporal shader compilation");
  return code;
}
const char *shaders = R"(
cbuffer Temporal : register(b13){row_major float4x4 currentVP,inverseCurrentVP,previousVP;float4 sizeJitter;uint sameSnapshot;uint3 padding;};
float4 full(uint id:SV_VertexID):SV_Position{return float4(float2((id<<1)&2,id&2)*float2(2,-2)+float2(-1,1),0,1);}
Texture2D<float> sourceDepth:register(t0);Texture2D<float> coverageImage:register(t1);
struct Base{float depth:SV_Target0;float2 motion:SV_Target1;float valid:SV_Target2;};
Base begin(float4 pixel:SV_Position){Base output;output.depth=sourceDepth.Load(int3(pixel.xy,0));float2 ndc=pixel.xy/sizeJitter.xy*float2(2,-2)+float2(-1,1);float4 world=mul(inverseCurrentVP,float4(ndc,output.depth,1));float4 old=mul(previousVP,world);float2 nowUnjittered=pixel.xy+sizeJitter.zw;output.motion=old.w>1e-6?(old.xy/old.w*float2(.5,-.5)+.5)*sizeJitter.xy-nowUnjittered:0;output.valid=output.depth>=1?1:0;return output;}
Base frozen(float4 pixel:SV_Position){
  Base output;output.depth=sourceDepth.Load(int3(pixel.xy,0));
  float2 ndc=pixel.xy/sizeJitter.xy*float2(2,-2)+float2(-1,1);
  float4 world=mul(inverseCurrentVP,float4(ndc,output.depth,1));
  float4 old=mul(previousVP,world);
  float2 motion=(old.xy/old.w*float2(.5,-.5)+.5)*sizeJitter.xy-(pixel.xy+sizeJitter.zw);
  output.valid=old.w>1e-6&&all(isfinite(motion))&&isfinite(output.depth);
  output.motion=output.valid?motion:float2(65504,65504);
  return output;
}
struct World {float4 position:SV_Position;float4 currentWorld:TEXCOORD8;float4 previousWorld:TEXCOORD7;};
struct Geometry{float2 motion:SV_Target0;float valid:SV_Target1;};
Geometry geometry(World input){float4 now=mul(currentVP,input.currentWorld);float4 old=mul(previousVP,sameSnapshot?input.currentWorld:input.previousWorld);Geometry output;output.valid=old.w>1e-6&&now.w>1e-6;output.motion=output.valid?(old.xy/old.w-now.xy/now.w)*sizeJitter.xy*float2(.5,-.5):0;return output;}
float finalize(float4 pixel:SV_Position):SV_Target{return sourceDepth.Load(int3(pixel.xy,0))<1&&coverageImage.Load(int3(pixel.xy,0))<.5?1:0;})";
struct TemporalPrograms {ComPtr<ID3D11Device> device;ComPtr<ID3D11VertexShader> full;ComPtr<ID3D11PixelShader> begin,frozen,finalize,invalid,sanitize;ComPtr<ID3D11ComputeShader> rejectUnknown;std::mutex compileMutex;ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11DepthStencilState> equal;};
std::shared_ptr<TemporalPrograms> temporal_programs(ID3D11Device* device){
    static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<TemporalPrograms>> cache;std::lock_guard lock(mutex);
    for(auto i=cache.begin();i!=cache.end();)if(i->second.expired())i=cache.erase(i);else ++i;
    if(auto i=cache.find(device);i!=cache.end())if(auto existing=i->second.lock())return existing;
    auto programs=std::make_shared<TemporalPrograms>();programs->device=device;
  auto vertex = compile(shaders, "full", "vs_5_0"),
       base = compile(shaders, "begin", "ps_5_0"),

       finalize = compile(shaders, "finalize", "ps_5_0");
  check(device->CreateVertexShader(vertex->GetBufferPointer(),
                                   vertex->GetBufferSize(), nullptr, &programs->full),
        "Temporal full VS");
  check(device->CreatePixelShader(base->GetBufferPointer(),
                                  base->GetBufferSize(), nullptr, &programs->begin),
        "Temporal base PS");

  check(device->CreatePixelShader(finalize->GetBufferPointer(),
                                  finalize->GetBufferSize(), nullptr,
                                  &programs->finalize),
        "Temporal validity PS");
  auto frozenCode=compile(shaders,"frozen","ps_5_0");
  check(device->CreatePixelShader(frozenCode->GetBufferPointer(),frozenCode->GetBufferSize(),nullptr,&programs->frozen),"Frozen world camera motion PS");
  D3D11_RASTERIZER_DESC raster{};
  raster.FillMode = D3D11_FILL_SOLID;
  raster.CullMode = D3D11_CULL_NONE;
  raster.DepthClipEnable = TRUE;
  check(device->CreateRasterizerState(&raster, &programs->raster),
        "Temporal fullscreen raster");
  D3D11_DEPTH_STENCIL_DESC depth{};
  depth.DepthEnable = TRUE;
  depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  depth.DepthFunc = D3D11_COMPARISON_EQUAL;
  check(device->CreateDepthStencilState(&depth, &programs->equal),
        "Temporal visible-surface depth equality");    cache[device]=programs;return programs;
}
}
struct TemporalSurface::State {
  std::shared_ptr<TemporalPrograms> programs;
  ComPtr<ID3D11Device> device;
  Extent extent{};
  ComPtr<ID3D11Texture2D> source, depth, motion, coverage, bias,srMotion,srBias;
  ComPtr<ID3D11ShaderResourceView> sourceView, depthView, coverageView,motionView,biasView;
  ComPtr<ID3D11RenderTargetView> depthTarget, motionTarget, coverageTarget,
      biasTarget,srMotionTarget,srBiasTarget;
  ComPtr<ID3D11DepthStencilView> readOnly;
  ComPtr<ID3D11DepthStencilState> equal;
  ComPtr<ID3D11VertexShader> full;
  ComPtr<ID3D11PixelShader> begin, finalize;
  ComPtr<ID3D11UnorderedAccessView> motionUav;
  ComPtr<ID3D11Buffer> constants;
  ComPtr<ID3D11RasterizerState> raster;
  void context(ID3D11DeviceContext *c) const {
    require(c, "Temporal context");
    ComPtr<ID3D11Device> actual;
    c->GetDevice(&actual);
    require(actual == device, "Temporal context device mismatch");
  }
  void setup(ID3D11DeviceContext *c) {
    c->ClearState();
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(full.Get(), nullptr, 0);
    c->RSSetState(raster.Get());
    const D3D11_VIEWPORT viewport{
        0, 0, float(extent.width), float(extent.height), 0, 1};
    c->RSSetViewports(1, &viewport);
    auto buffer = constants.Get();
    c->PSSetConstantBuffers(13, 1, &buffer);
  }
};
TemporalSurface::TemporalSurface(ID3D11Device *device, ID3D11Texture2D *source,
                                 DXGI_FORMAT dsvFormat,TextureAllocator allocator,void* allocatorState,uint64_t* used,uint64_t budget,bool fgMotion,bool endpointSr)
    : state_(std::make_unique<State>()) {
  auto &s = *state_;
  require(device && source, "Temporal depth source");
  s.device = device;
  s.source = source;
  D3D11_TEXTURE2D_DESC desc{};
  source->GetDesc(&desc);
  require(desc.Width && desc.Height && desc.MipLevels == 1 &&
              desc.ArraySize == 1 && desc.SampleDesc.Count == 1 &&
              (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) &&
              (desc.BindFlags & D3D11_BIND_DEPTH_STENCIL),
          "Temporal world depth shape");
  s.extent = {desc.Width, desc.Height};
  DXGI_FORMAT sampled = DXGI_FORMAT_UNKNOWN;
  if (desc.Format == DXGI_FORMAT_R32_TYPELESS &&
      dsvFormat == DXGI_FORMAT_D32_FLOAT)
    sampled = DXGI_FORMAT_R32_FLOAT;
  if (desc.Format == DXGI_FORMAT_R24G8_TYPELESS &&
      dsvFormat == DXGI_FORMAT_D24_UNORM_S8_UINT)
    sampled = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
  if (desc.Format == DXGI_FORMAT_R32G8X24_TYPELESS &&
      dsvFormat == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
    sampled = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  require(sampled != DXGI_FORMAT_UNKNOWN, "Temporal depth format mapping");
  D3D11_SHADER_RESOURCE_VIEW_DESC view{};
  view.Format = sampled;
  view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  view.Texture2D.MipLevels = 1;
  check(device->CreateShaderResourceView(source, &view, &s.sourceView),
        "Temporal native depth SRV");
  D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
  dsv.Format = dsvFormat;
  dsv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  dsv.Flags = D3D11_DSV_READ_ONLY_DEPTH;
  if (dsvFormat != DXGI_FORMAT_D32_FLOAT)
    dsv.Flags |= D3D11_DSV_READ_ONLY_STENCIL;
  check(device->CreateDepthStencilView(source, &dsv, &s.readOnly),
        "Temporal read-only native depth");
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  desc.MiscFlags = desc.CPUAccessFlags = 0;
  desc.Usage = D3D11_USAGE_DEFAULT;
  auto create = [&](DXGI_FORMAT format, ComPtr<ID3D11Texture2D> &image,
                    ComPtr<ID3D11RenderTargetView> &target) {
    desc.Format = format;
    if(allocator){require(used!=nullptr,"Temporal allocator accounting");auto resource=allocator(allocatorState,desc,*used,budget);check(resource.As(&image),"Temporal pooled texture type");}else{check(device->CreateTexture2D(&desc,nullptr,&image),"Temporal input allocation");}
    check(device->CreateRenderTargetView(image.Get(), nullptr, &target),
          "Temporal input RTV");
  };
  create(DXGI_FORMAT_R32_FLOAT, s.depth, s.depthTarget);
  if(fgMotion)desc.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
  create(DXGI_FORMAT_R32G32_FLOAT, s.motion, s.motionTarget);
  desc.BindFlags&=~D3D11_BIND_UNORDERED_ACCESS;
  if(fgMotion)check(device->CreateUnorderedAccessView(s.motion.Get(),nullptr,&s.motionUav),"FG motion rejection UAV");
  create(DXGI_FORMAT_R8_UNORM, s.coverage, s.coverageTarget);
  create(DXGI_FORMAT_R8_UNORM, s.bias, s.biasTarget);
  require(!endpointSr||fgMotion,"Endpoint SR requires explicit FG history");
  if(endpointSr){create(DXGI_FORMAT_R32G32_FLOAT,s.srMotion,s.srMotionTarget);create(DXGI_FORMAT_R8_UNORM,s.srBias,s.srBiasTarget);
    check(device->CreateShaderResourceView(s.motion.Get(),nullptr,&s.motionView),"Endpoint motion SRV");check(device->CreateShaderResourceView(s.bias.Get(),nullptr,&s.biasView),"Endpoint bias SRV");}
  check(device->CreateShaderResourceView(s.depth.Get(), nullptr, &s.depthView),
        "Temporal typed depth SRV");
  check(device->CreateShaderResourceView(s.coverage.Get(), nullptr,
                                         &s.coverageView),
        "Temporal coverage SRV");
  s.programs=temporal_programs(device);s.full=s.programs->full;s.begin=s.programs->begin;s.finalize=s.programs->finalize;s.raster=s.programs->raster;s.equal=s.programs->equal;
  if(fgMotion){std::lock_guard lock(s.programs->compileMutex);if(!s.programs->rejectUnknown){
    const auto code=compile(R"(Texture2D<float> depth:register(t0);Texture2D<float> coverage:register(t1);RWTexture2D<float2> motion:register(u0);
      [numthreads(8,8,1)] void main(uint3 pixel:SV_DispatchThreadID){uint w,h;motion.GetDimensions(w,h);if(pixel.x<w&&pixel.y<h&&depth.Load(int3(pixel.xy,0))<1&&coverage.Load(int3(pixel.xy,0))<.5)motion[pixel.xy]=float2(65504,65504);})","main","cs_5_0");
    check(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&s.programs->rejectUnknown),"FG uncovered motion rejection shader");}}
  if(endpointSr){std::lock_guard lock(s.programs->compileMutex);if(!s.programs->sanitize){
    const auto code=compile(R"(Texture2D<float2> flow:register(t0);Texture2D<float> bias:register(t1);struct Output{float2 motion:SV_Target0;float reject:SV_Target1;};
      Output main(float4 pixel:SV_Position){float2 v=flow.Load(int3(pixel.xy,0));bool valid=all(isfinite(v))&&all(abs(v)<65504);Output o;o.motion=valid?v:0;o.reject=valid?bias.Load(int3(pixel.xy,0)):1;return o;})","main","ps_5_0");
    check(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&s.programs->sanitize),"Endpoint SR rejection shader");}}
  D3D11_BUFFER_DESC buffer{};
  buffer.ByteWidth = 3 * 64 + 32;
  buffer.Usage = D3D11_USAGE_DEFAULT;
  buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  check(device->CreateBuffer(&buffer, nullptr, &s.constants),
        "Temporal camera constants");

}
ComPtr<ID3D11PixelShader>
TemporalSurface::motion_shader(ID3D11Device *device,
                               std::span<const unsigned char> vertexCode) {
  ComPtr<ID3D11ShaderReflection> vertex;
  check(D3DReflect(vertexCode.data(), vertexCode.size(), IID_PPV_ARGS(&vertex)),
        "Motion VS reflection");
  D3D11_SHADER_DESC desc{};
  check(vertex->GetDesc(&desc), "Motion VS descriptor");
  require((desc.Version >> 16) == 1, "Motion input is not a vertex shader");
  std::vector<D3D11_SIGNATURE_PARAMETER_DESC> fields;
  for (UINT index = 0; index < desc.OutputParameters; ++index) {
    D3D11_SIGNATURE_PARAMETER_DESC field{};
    check(vertex->GetOutputParameterDesc(index, &field), "Motion VS output");
    fields.push_back(field);
  }
  std::sort(fields.begin(), fields.end(), [](const auto &a, const auto &b) {
    return a.Register != b.Register ? a.Register < b.Register : a.Mask < b.Mask;
  });
  std::ostringstream declaration;
  declaration << "struct World {";
  UINT current = UINT32_MAX, previous = UINT32_MAX, expected{}, occupied{},
       ordinal{};
  for (const auto &field : fields) {
    if (occupied && field.Register == expected + 1) {
      ++expected;
      occupied = 0;
    }
    UINT shifted = field.Mask;
    while (shifted && !(shifted & 1))
      shifted >>= 1;
    require(field.Stream == 0 && field.Register == expected &&
                !(occupied & field.Mask) && field.Mask &&
                field.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32 &&
                (shifted == 1 || shifted == 3 || shifted == 7 || shifted == 15),
            "Unsupported motion varying register layout");
    occupied |= field.Mask;
    const auto semantic = std::string_view(field.SemanticName);
    const bool cur = semantic == "TEXCOORD" && field.SemanticIndex == 8,
               old = semantic == "TEXCOORD" && field.SemanticIndex == 7;
    if (cur || old)
      require(field.Mask == 15, "World position is not float4");
    if (cur)
      current = field.Register;
    if (old)
      previous = field.Register;
    const UINT components = shifted == 15  ? 4
                            : shifted == 7 ? 3
                            : shifted == 3 ? 2
                                           : 1;
    declaration << "float" << components << ' '
                << (cur   ? "currentWorld"
                    : old ? "previousWorld"
                          : ("unused" + std::to_string(ordinal)))
                << ':' << field.SemanticName << field.SemanticIndex << ';';
    ++ordinal;
  }
  declaration << "};";
  require(current != UINT32_MAX && previous != UINT32_MAX,
          "Missing verified world-position outputs");
  std::string source = shaders;
  const auto begin = source.find("struct World {"),
             end = source.find("};", begin) + 2;
  require(begin != std::string::npos && end > begin, "Motion shader template");
  source.replace(begin, end - begin, declaration.str());
  auto code = compile(source.c_str(), "geometry", "ps_5_0");
  ComPtr<ID3D11ShaderReflection> pixel;
  check(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(),
                   IID_PPV_ARGS(&pixel)),
        "Motion PS reflection");
  D3D11_SHADER_DESC pixelDesc{};
  check(pixel->GetDesc(&pixelDesc), "Motion PS descriptor");
  bool currentLinked{}, previousLinked{};
  for (UINT index = 0; index < pixelDesc.InputParameters; ++index) {
    D3D11_SIGNATURE_PARAMETER_DESC field{};
    check(pixel->GetInputParameterDesc(index, &field), "Motion PS input");
    if (std::string_view(field.SemanticName) == "TEXCOORD" &&
        field.SemanticIndex == 8)
      currentLinked = field.Register == current && field.Mask == 15;
    if (std::string_view(field.SemanticName) == "TEXCOORD" &&
        field.SemanticIndex == 7)
      previousLinked = field.Register == previous && field.Mask == 15;
  }
  require(currentLinked && previousLinked,
          "Motion pixel/vertex registers do not match");
  ComPtr<ID3D11PixelShader> result;
  check(device->CreatePixelShader(code->GetBufferPointer(),
                                  code->GetBufferSize(), nullptr, &result),
        "Verified motion pixel shader");
  return result;
}
TemporalSurface::~TemporalSurface() = default;
ID3D11PixelShader *TemporalSurface::invalid_motion_shader() const {
  auto &programs=*state_->programs;
  std::lock_guard lock(programs.compileMutex);
  if(!programs.invalid){
    constexpr char source[]="struct Out{float2 motion:SV_Target0;float valid:SV_Target1;};Out main(){Out v;v.motion=float2(65504,65504);v.valid=0;return v;}";
    auto code=compile(source,"main","ps_5_0");
    check(programs.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&programs.invalid),"FG invalid motion pixel shader");
  }
  return programs.invalid.Get();
}
void TemporalSurface::update(ID3D11DeviceContext *c, const Camera &camera) {
  auto &s = *state_;
  s.context(c);
  require(c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE &&
              camera.extent.width == s.extent.width &&
              camera.extent.height == s.extent.height &&
              std::isfinite(camera.jitterX) && std::isfinite(camera.jitterY),
          "Temporal camera dimensions/owner");
  for (const auto *m :
       {&camera.current, &camera.inverseCurrent, &camera.previous})
    for (float v : *m)
      require(std::isfinite(v), "Temporal camera matrix");
  struct Data {
    gfd::Rows current, inverse, previous;
    float sizeJitter[4];
    UINT same, padding[3];
  };
  static_assert(sizeof(Data) == 224);
  Data data{camera.current,
            camera.inverseCurrent,
            camera.previous,
            {float(s.extent.width), float(s.extent.height), camera.jitterX,
             camera.jitterY},
            UINT(camera.sameSnapshot),
            {}};
  c->UpdateSubresource(s.constants.Get(), 0, nullptr, &data, 0, 0);
}
void TemporalSurface::record_begin(ID3D11DeviceContext *c,bool frozenWorld) {
  auto &s = *state_;
  s.context(c);
  s.setup(c);
  ID3D11RenderTargetView *targets[] = {
      s.depthTarget.Get(), s.motionTarget.Get(), s.coverageTarget.Get()};
  c->OMSetRenderTargets(3, targets, nullptr);
  auto source = s.sourceView.Get();
  c->PSSetShaderResources(0, 1, &source);
  c->PSSetShader(frozenWorld?s.programs->frozen.Get():s.begin.Get(), nullptr, 0);
  c->Draw(3, 0);
  c->ClearState();
}
void TemporalSurface::record_finalize(ID3D11DeviceContext *c) {
  auto &s = *state_;
  s.context(c);
  s.setup(c);
  auto target = s.biasTarget.Get();
  c->OMSetRenderTargets(1, &target, nullptr);
  ID3D11ShaderResourceView *inputs[] = {s.depthView.Get(),
                                        s.coverageView.Get()};
  c->PSSetShaderResources(0, 2, inputs);
  c->PSSetShader(s.finalize.Get(), nullptr, 0);
  c->Draw(3, 0);
  c->ClearState();
  if(s.motionUav){auto target=s.motionUav.Get();c->CSSetShader(s.programs->rejectUnknown.Get(),nullptr,0);c->CSSetShaderResources(0,2,inputs);c->CSSetUnorderedAccessViews(0,1,&target,nullptr);c->Dispatch((s.extent.width+7)/8,(s.extent.height+7)/8,1);c->ClearState();}
  if(s.srMotion){s.setup(c);ID3D11RenderTargetView* outputs[]{s.srMotionTarget.Get(),s.srBiasTarget.Get()};ID3D11ShaderResourceView* sources[]{s.motionView.Get(),s.biasView.Get()};c->OMSetRenderTargets(2,outputs,nullptr);c->PSSetShaderResources(0,2,sources);c->PSSetShader(s.programs->sanitize.Get(),nullptr,0);c->Draw(3,0);c->ClearState();}
}
ID3D11Texture2D* TemporalSurface::sr_motion()const{return state_->srMotion.Get();}
ID3D11Texture2D* TemporalSurface::sr_bias()const{return state_->srBias.Get();}
ID3D11Texture2D *TemporalSurface::depth() const { return state_->depth.Get(); }
ID3D11Texture2D *TemporalSurface::motion() const {
  return state_->motion.Get();
}
ID3D11Texture2D *TemporalSurface::bias() const { return state_->bias.Get(); }
ID3D11DepthStencilView *TemporalSurface::read_only_depth() const {
  return state_->readOnly.Get();
}
ID3D11DepthStencilState *TemporalSurface::equal_depth_state() const {
  return state_->equal.Get();
}

ID3D11Buffer *TemporalSurface::constants() const {
  return state_->constants.Get();
}
ID3D11RenderTargetView *TemporalSurface::motion_target() const {
  return state_->motionTarget.Get();
}
ID3D11RenderTargetView *TemporalSurface::coverage_target() const {
  return state_->coverageTarget.Get();
}
TemporalSurface::Coverage
TemporalSurface::read_coverage(ID3D11DeviceContext *c) const {
  auto &s = *state_;
  s.context(c);
  Coverage result;
  auto read = [&](ID3D11Texture2D *source) {
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const UINT pixel = desc.Format == DXGI_FORMAT_R32_FLOAT ? 4 : 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(s.device->CreateTexture2D(&desc, nullptr, &staging),
          "Temporal audit staging");
    c->CopyResource(staging.Get(), source);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(c->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped),
          "Temporal audit readback");
    std::vector<unsigned char> bytes(size_t(desc.Width) * desc.Height * pixel);
    for (UINT y = 0; y < desc.Height; ++y)
      memcpy(bytes.data() + size_t(y) * desc.Width * pixel,
             static_cast<const unsigned char *>(mapped.pData) +
                 size_t(y) * mapped.RowPitch,
             size_t(desc.Width) * pixel);
    c->Unmap(staging.Get(), 0);
    return bytes;
  };
  const auto depth = read(s.depth.Get()), bias = read(s.bias.Get());
  for (size_t i = 0; i < bias.size(); ++i) {
    float z{};
    memcpy(&z, depth.data() + i * 4, 4);
    if (z < 1) {
      ++result.world;
      result.missing += bias[i] > 127;
    }
  }
  return result;
}
}
