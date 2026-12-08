#include "src/frame_generation/fg_endpoint_geometry.h"
#include "src/renderer/shared/device_identity_cache.h"
#include <algorithm>
#include <array>
#include <d3dcompiler.h>
#include <stdexcept>
#include <map>

using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool value, const char *why) {
  if (!value)
    throw std::invalid_argument(why);
}
void check(HRESULT result, const char *why) {
  if (FAILED(result))
    throw std::runtime_error(why);
}
constexpr char shader[] = R"(
ByteAddressBuffer vertices:register(t0);
ByteAddressBuffer model:register(t1);
RWByteAddressBuffer result:register(u0);
cbuffer Params:register(b0){uint stride,offset,count,modelOffset;uint groupsX,destinationOffset;uint2 padding;};
[numthreads(64,1,1)] void positions(uint3 group:SV_GroupID,uint local:SV_GroupIndex){
  uint i=(group.y*groupsX+group.x)*64+local;if(i>=count)return;
  float4 p=float4(asfloat(vertices.Load3(offset+i*stride)),1);
  float4 world;
  world.x=dot(asfloat(model.Load4(modelOffset)),p);
  world.y=dot(asfloat(model.Load4(modelOffset+16)),p);
  world.z=dot(asfloat(model.Load4(modelOffset+32)),p);
  world.w=dot(asfloat(model.Load4(modelOffset+48)),p);
  result.Store4(i*16,asuint(world));
}
[numthreads(16,1,1)] void rigid(uint i:SV_GroupIndex){
  result.Store(destinationOffset+i*4,model.Load(modelOffset+i*4));
}
)";
}
struct FgEndpointGeometry::State {
  ComPtr<ID3D11Device> device;
  DeviceIdentityCache identities;
  ComPtr<ID3D11DeviceContext> recording;
  ComPtr<ID3D11ComputeShader> positionShader, rigidShader;
  bool faulted{};
  bool batching{};ID3D11DeviceContext* batchContext{};uint64_t batchStart{};
  FgEndpointGeometry::Stats stats;

  struct BatchInput{ComPtr<ID3D11Buffer> source,copy;};
  std::map<ID3D11Buffer*,BatchInput> batchInputs;
  std::map<ID3D11Buffer*,ComPtr<ID3D11ShaderResourceView>> batchViews;
  void clear_batch(){batchInputs.clear();batchViews.clear();}
  void discard()noexcept{
    ComPtr<ID3D11CommandList> commands;
    if(FAILED(recording->FinishCommandList(FALSE,&commands)))faulted=true;
    batching=false;batchContext=nullptr;
    clear_batch();
  }
  struct Transaction {
    State &state;
    bool committed{};
    ~Transaction() {
      if (committed)
        return;

      state.discard();
    }
  };
  explicit State(ID3D11Device *value) : device(value) {
    require(value != nullptr, "FG endpoint device");
    check(device->CreateDeferredContext(0, &recording),
          "FG endpoint recording");
    for (auto entry : {"positions", "rigid"}) {
      ComPtr<ID3DBlob> code;
      check(D3DCompile(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr,
                       entry, "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code,
                       nullptr),
            "FG endpoint shader compile");
      check(device->CreateComputeShader(
                code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                entry[0] == 'p' ? &positionShader : &rigidShader),
            "FG endpoint shader create");
    }
  }
  D3D11_BUFFER_DESC description(ID3D11Buffer *input) {
    require(input != nullptr, "FG endpoint buffer");
    ComPtr<ID3D11Device> owner;
    input->GetDevice(&owner);
    require(identities.same(owner.Get(), device.Get()), "FG endpoint buffer device");
    D3D11_BUFFER_DESC desc{};
    input->GetDesc(&desc);
    return desc;
  }
  void owner(ID3D11DeviceContext *context) {
    require(!faulted, "FG endpoint recorder faulted");
    require(context && context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE,
            "FG endpoint immediate owner");
    ComPtr<ID3D11Device> actual;
    context->GetDevice(&actual);
    require(identities.same(actual.Get(), device.Get()), "FG endpoint context device");
    require(!batching||batchContext==context,"FG endpoint batch owner changed");
    recording->ClearState();
  }
  ComPtr<ID3D11Buffer> raw(UINT bytes, UINT flags) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = bytes;
    desc.BindFlags = flags;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    ComPtr<ID3D11Buffer> result;
    check(device->CreateBuffer(&desc, nullptr, &result),
          "FG endpoint raw buffer");
    return result;
  }
  ComPtr<ID3D11ShaderResourceView> view(ID3D11Buffer *buffer) {
    if(batching)if(auto found=batchViews.find(buffer);found!=batchViews.end())return found->second;
    D3D11_BUFFER_DESC desc{};
    buffer->GetDesc(&desc);
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R32_TYPELESS;
    srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    srv.BufferEx.NumElements = desc.ByteWidth / 4;
    srv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    ComPtr<ID3D11ShaderResourceView> result;
    check(device->CreateShaderResourceView(buffer, &srv, &result),
          "FG endpoint raw SRV");
    if(batching)batchViews.emplace(buffer,result);
    return result;
  }
  ComPtr<ID3D11Buffer> position_input(ID3D11Buffer* source,UINT bytes){
    if(batching)if(auto found=batchInputs.find(source);found!=batchInputs.end())return found->second.copy;
    auto target=raw(bytes,D3D11_BIND_SHADER_RESOURCE);recording->CopyResource(target.Get(),source);++stats.positionSourceCopies;
    if(batching)batchInputs.emplace(source,BatchInput{source,target});return target;
  }
  void dispatch(ID3D11Buffer *vertices, ID3D11Buffer *model,
                ID3D11Buffer *output, const std::array<UINT, 8> &params,
                bool rigid) {
    auto source =
        vertices ? view(vertices) : ComPtr<ID3D11ShaderResourceView>{};
    auto matrix = view(model);
    D3D11_BUFFER_DESC desc{};
    output->GetDesc(&desc);
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = DXGI_FORMAT_R32_TYPELESS;
    uav.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uav.Buffer.NumElements = desc.ByteWidth / 4;
    uav.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    ComPtr<ID3D11UnorderedAccessView> result;
    check(device->CreateUnorderedAccessView(output, &uav, &result),
          "FG endpoint raw UAV");
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(params);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{params.data()};
    ComPtr<ID3D11Buffer> constants;
    check(device->CreateBuffer(&cb, &data, &constants),
          "FG endpoint constants");
    ID3D11ShaderResourceView *inputs[]{source.Get(), matrix.Get()};
    recording->CSSetShaderResources(0, 2, inputs);
    auto target = result.Get();
    recording->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    auto values = constants.Get();
    recording->CSSetConstantBuffers(0, 1, &values);
    recording->CSSetShader(rigid ? rigidShader.Get() : positionShader.Get(),
                           nullptr, 0);
    const UINT groups = rigid ? 1 : (params[2] + 63) / 64;
    recording->Dispatch(rigid ? 1 : params[4],
                        rigid ? 1 : (groups + params[4] - 1) / params[4], 1);
    ++stats.dispatches;
    recording->ClearState();
  }
  void execute(ID3D11DeviceContext *context) {
    if(batching)return;
    ComPtr<ID3D11CommandList> list;
    check(recording->FinishCommandList(FALSE, &list), "FG endpoint finish");
    context->ExecuteCommandList(list.Get(), TRUE);
    ++stats.submissions;
  }
};
FgEndpointGeometry::FgEndpointGeometry(ID3D11Device *device)
    : state_(std::make_unique<State>(device)) {}
FgEndpointGeometry::~FgEndpointGeometry() = default;
void FgEndpointGeometry::begin_batch(ID3D11DeviceContext* context){
  auto& s=*state_;require(!s.batching,"FG endpoint nested batch");s.owner(context);
  s.batching=true;s.batchContext=context;s.batchStart=s.stats.dispatches;
}
void FgEndpointGeometry::finish_batch(ID3D11DeviceContext* context){
  auto& s=*state_;require(s.batching&&s.batchContext==context,"FG endpoint batch completion owner");
  if(s.stats.dispatches==s.batchStart){s.discard();return;}
  s.batching=false;s.batchContext=nullptr;
  try{s.execute(context);s.clear_batch();}catch(...){s.discard();throw;}
}
void FgEndpointGeometry::cancel_batch()noexcept{if(state_->batching)state_->discard();}
FgEndpointGeometry::Stats FgEndpointGeometry::stats()const{return state_->stats;}
FgEndpointGeometry::Positions FgEndpointGeometry::positions(
    ID3D11DeviceContext *context, ID3D11Buffer *vertices, UINT stride,
    UINT offset, UINT count, ID3D11Buffer *model, UINT modelOffset) {
  auto &s = *state_;
  s.owner(context);
  State::Transaction transaction{s};
  const auto vb = s.description(vertices), cb = s.description(model);
  require(stride >= 12 && !(stride % 4) && !(offset % 4) && count &&
              uint64_t(offset) + uint64_t(count - 1) * stride + 12 <=
                  vb.ByteWidth &&
              uint64_t(count) * 16 <= UINT32_MAX && !(vb.ByteWidth % 4),
          "FG endpoint position range");
  require(!(modelOffset % 4) && uint64_t(modelOffset) + 64 <= cb.ByteWidth &&
              !(cb.ByteWidth % 4),
          "FG endpoint model range");
  auto input = s.position_input(vertices,vb.ByteWidth);
  auto matrix = s.position_input(model,cb.ByteWidth);
  auto output =
      s.raw(count * 16, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_SHADER_RESOURCE |
                            D3D11_BIND_UNORDERED_ACCESS);
  std::array<UINT, 8> params{stride, offset, count, modelOffset,
                             std::min((count + 63) / 64, 65535u)};
  s.dispatch(input.Get(), matrix.Get(), output.Get(), params, false);
  s.execute(context);
  transaction.committed = true;
  return {output, count};
}
ComPtr<ID3D11Buffer> FgEndpointGeometry::rigid_constants(
    ID3D11DeviceContext *context, ID3D11Buffer *current, UINT currentOffset,
    ID3D11Buffer *previous, UINT previousOffset) {
  auto &s = *state_;
  s.owner(context);
  State::Transaction transaction{s};
  const auto now = s.description(current), old = s.description(previous);
  require((now.BindFlags & D3D11_BIND_CONSTANT_BUFFER) &&
              !(now.ByteWidth % 16) && !(currentOffset % 4) &&
              uint64_t(currentOffset) + 128 <= now.ByteWidth &&
              !(previousOffset % 4) &&
              uint64_t(previousOffset) + 64 <= old.ByteWidth &&
              !(old.ByteWidth % 4),
          "FG endpoint rigid range");
  auto output = s.raw(now.ByteWidth, D3D11_BIND_UNORDERED_ACCESS);
  auto history = s.raw(old.ByteWidth, D3D11_BIND_SHADER_RESOURCE);
  s.recording->CopyResource(output.Get(), current);
  s.recording->CopyResource(history.Get(), previous);
  std::array<UINT, 8> params{0, 0, 0, previousOffset, 1, currentOffset + 64};
  s.dispatch(nullptr, history.Get(), output.Get(), params, true);
  D3D11_BUFFER_DESC cb{};
  cb.ByteWidth = now.ByteWidth;
  cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  ComPtr<ID3D11Buffer> result;
  check(s.device->CreateBuffer(&cb, nullptr, &result), "FG endpoint rigid CB");
  s.recording->CopyResource(result.Get(), output.Get());
  s.execute(context);
  transaction.committed = true;
  return result;
}
}
