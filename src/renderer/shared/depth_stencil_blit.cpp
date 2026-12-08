#include "src/renderer/shared/depth_stencil_blit.h"
#include <array>
#include <cstring>
#include <d3dcompiler.h>
#include <map>
#include <mutex>
#include <stdexcept>
namespace p5rvr {
using Microsoft::WRL::ComPtr;
namespace {
void require(bool ok, const char *why) {
  if (!ok)
    throw std::runtime_error(why);
}
void check(HRESULT hr, const char *why) { require(SUCCEEDED(hr), why); }
struct Formats {
  DXGI_FORMAT resource, depth, stencil, dsv;
  UINT bytes;
};
Formats formats(DXGI_FORMAT f) {
  switch (f) {
  case DXGI_FORMAT_D24_UNORM_S8_UINT:
  case DXGI_FORMAT_R24G8_TYPELESS:
    return {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
            DXGI_FORMAT_X24_TYPELESS_G8_UINT, DXGI_FORMAT_D24_UNORM_S8_UINT, 4};
  case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
  case DXGI_FORMAT_R32G8X24_TYPELESS:
    return {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,
            DXGI_FORMAT_X32_TYPELESS_G8X24_UINT,
            DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 8};
  case DXGI_FORMAT_D16_UNORM:
  case DXGI_FORMAT_R16_TYPELESS:
    return {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM,
            DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_D16_UNORM, 2};
  case DXGI_FORMAT_D32_FLOAT:
  case DXGI_FORMAT_R32_TYPELESS:
    return {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT,
            DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_D32_FLOAT, 4};
  default:
    throw std::runtime_error("Unsupported UI depth/stencil resize format");
  }
}
}
struct DepthStencilBlit::Programs {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11VertexShader> vertex;
  ComPtr<ID3D11PixelShader> depth, stencil;
  ComPtr<ID3D11RasterizerState> raster;
  ComPtr<ID3D11DepthStencilState> depthState;
  std::array<ComPtr<ID3D11DepthStencilState>, 8> stencilState;
};
std::shared_ptr<DepthStencilBlit::Programs>
DepthStencilBlit::programs(ID3D11Device *device) {
  static std::mutex mutex;
  static std::map<ID3D11Device *, std::weak_ptr<Programs>> cache;
  std::lock_guard lock(mutex);
  if (auto existing = cache[device].lock())
    return existing;
  auto p = std::make_shared<Programs>();
  p->device = device;
  const char *hlsl = R"(
cbuffer Parameters:register(b0){uint2 sourceSize;uint bitMask;uint padding;};
Texture2D<float> depthImage:register(t0);

Texture2D<uint2> stencilImage:register(t1);
struct V{float4 position:SV_Position;float2 uv:TEXCOORD0;};
V vertex(uint id:SV_VertexID){V v;v.uv=float2((id<<1)&2,id&2);v.position=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;}
uint2 sourcePixel(V v){return min(uint2(saturate(v.uv)*sourceSize),sourceSize-1);}
float depth(V v):SV_Depth{return depthImage.Load(int3(sourcePixel(v),0));}
void stencil(V v){if((stencilImage.Load(int3(sourcePixel(v),0)).y&bitMask)==0)discard;}
)";
  auto compile = [&](const char *entry, const char *profile) {
    ComPtr<ID3DBlob> code, error;
    const auto hr =
        D3DCompile(hlsl, strlen(hlsl), nullptr, nullptr, nullptr, entry,
                   profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
    if (FAILED(hr))
      throw std::runtime_error(
          error ? static_cast<char *>(error->GetBufferPointer())
                : "Depth/stencil blit shader");
    return code;
  };
  auto vs = compile("vertex", "vs_5_0"), depth = compile("depth", "ps_5_0"),
       stencil = compile("stencil", "ps_5_0");
  check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(),
                                   nullptr, &p->vertex),
        "Depth resize VS");
  check(device->CreatePixelShader(depth->GetBufferPointer(),
                                  depth->GetBufferSize(), nullptr, &p->depth),
        "Depth resize PS");
  check(device->CreatePixelShader(stencil->GetBufferPointer(),
                                  stencil->GetBufferSize(), nullptr,
                                  &p->stencil),
        "Stencil resize PS");
  D3D11_RASTERIZER_DESC raster{};
  raster.FillMode = D3D11_FILL_SOLID;
  raster.CullMode = D3D11_CULL_NONE;
  raster.DepthClipEnable = TRUE;
  check(device->CreateRasterizerState(&raster, &p->raster),
        "Depth resize raster");
  D3D11_DEPTH_STENCIL_DESC ds{};
  ds.DepthEnable = TRUE;
  ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
  check(device->CreateDepthStencilState(&ds, &p->depthState),
        "Depth resize state");
  ds.DepthEnable = FALSE;
  ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  ds.StencilEnable = TRUE;
  ds.StencilReadMask = 255;
  ds.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
                  D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  ds.BackFace = ds.FrontFace;
  for (UINT bit = 0; bit < 8; ++bit) {
    ds.StencilWriteMask = UINT8(1u << bit);
    check(device->CreateDepthStencilState(&ds, &p->stencilState[bit]),
          "Stencil resize bit state");
  }
  cache[device] = p;
  return p;
}
struct DepthStencilBlit::State {
  std::shared_ptr<Programs> programs;
  ComPtr<ID3D11Buffer> parameters;
  struct Input {
    ComPtr<ID3D11Texture2D> source, readable;
    ComPtr<ID3D11ShaderResourceView> depth, stencil;
  };
  std::map<ID3D11Texture2D *, Input> inputs;
  std::map<ID3D11Texture2D *, ComPtr<ID3D11DepthStencilView>> outputs;
};
DepthStencilBlit::DepthStencilBlit(ID3D11Device *device)
    : state_(std::make_unique<State>()) {
  require(device != nullptr, "Depth resize device");
  state_->programs = programs(device);
  const D3D11_BUFFER_DESC desc{16, D3D11_USAGE_DEFAULT,
                               D3D11_BIND_CONSTANT_BUFFER};
  check(device->CreateBuffer(&desc, nullptr, &state_->parameters),
        "Depth resize parameters");
}
DepthStencilBlit::~DepthStencilBlit() = default;
void DepthStencilBlit::record(ID3D11DeviceContext *c, ID3D11Texture2D *source,
                              ID3D11Texture2D *destination, uint64_t &used,
                              uint64_t budget, Allocate allocate, void *owner) {
  require(c && source && destination && source != destination &&
              c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED,
          "Depth resize recording");
  auto &s = *state_;
  auto &p = *s.programs;
  D3D11_TEXTURE2D_DESC src{}, dst{};
  source->GetDesc(&src);
  destination->GetDesc(&dst);
  const auto f = formats(src.Format);
  require(formats(dst.Format).resource == f.resource && src.MipLevels == 1 &&
              dst.MipLevels == 1 && src.ArraySize == 1 && dst.ArraySize == 1 &&
              src.SampleDesc.Count == 1 && dst.SampleDesc.Count == 1,
          "Depth resize shape/family");
  auto found = s.inputs.find(source);
  if (found == s.inputs.end()) {
    State::Input input;
    input.source = source;

    if ((src.BindFlags & D3D11_BIND_SHADER_RESOURCE) &&
        src.Format == f.resource)
      input.readable = source;
    else {
      auto desc = src;
      desc.Format = f.resource;
      desc.Usage = D3D11_USAGE_DEFAULT;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      desc.CPUAccessFlags = desc.MiscFlags = 0;
      const auto count = uint64_t(desc.Width) * desc.Height * f.bytes;
      require(used <= budget && count <= budget - used,
              "UI depth seed memory budget");
      if (allocate) {
        auto resource = allocate(owner, desc, used, budget);
        check(resource.As(&input.readable), "UI readable depth allocation");
      } else {
        check(p.device->CreateTexture2D(&desc, nullptr, &input.readable),
              "UI readable depth texture");
        used += count;
      }
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    view.Format = f.depth;
    check(p.device->CreateShaderResourceView(input.readable.Get(), &view,
                                             &input.depth),
          "Depth seed SRV");
    if (f.stencil != DXGI_FORMAT_UNKNOWN) {
      view.Format = f.stencil;
      check(p.device->CreateShaderResourceView(input.readable.Get(), &view,
                                               &input.stencil),
            "Stencil seed SRV");
    }
    found = s.inputs.emplace(source, std::move(input)).first;
  }
  auto &input = found->second;
  auto &output = s.outputs[destination];
  if (!output) {
    D3D11_DEPTH_STENCIL_VIEW_DESC desc{};
    desc.Format = f.dsv;
    desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    check(p.device->CreateDepthStencilView(destination, &desc, &output),
          "Depth resize destination DSV");
  }
  c->ClearState();
  if (input.readable.Get() != source)
    c->CopyResource(input.readable.Get(), source);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->VSSetShader(p.vertex.Get(), nullptr, 0);
  c->RSSetState(p.raster.Get());
  const D3D11_VIEWPORT viewport{0, 0, float(dst.Width), float(dst.Height),
                                0, 1};
  c->RSSetViewports(1, &viewport);
  c->OMSetRenderTargets(0, nullptr, output.Get());
  ID3D11ShaderResourceView *views[]{input.depth.Get(), input.stencil.Get()};
  c->PSSetShaderResources(0, 2, views);
  auto cb = s.parameters.Get();
  c->PSSetConstantBuffers(0, 1, &cb);
  std::array<UINT, 4> parameters{src.Width, src.Height, 0, 0};
  c->UpdateSubresource(cb, 0, nullptr, parameters.data(), 0, 0);
  c->OMSetDepthStencilState(p.depthState.Get(), 0);
  c->PSSetShader(p.depth.Get(), nullptr, 0);
  c->Draw(3, 0);
  if (input.stencil) {
    c->ClearDepthStencilView(output.Get(), D3D11_CLEAR_STENCIL, 0, 0);
    c->PSSetShader(p.stencil.Get(), nullptr, 0);
    for (UINT bit = 0; bit < 8; ++bit) {
      parameters[2] = 1u << bit;
      c->UpdateSubresource(cb, 0, nullptr, parameters.data(), 0, 0);
      c->OMSetDepthStencilState(p.stencilState[bit].Get(), parameters[2]);
      c->Draw(3, 0);
    }
  }
}
}
