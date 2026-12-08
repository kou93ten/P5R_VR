#include "src/frame_generation/fsr_frame_generation.h"
#include "api/include/dx12/ffx_api_dx12.h"
#include "api/include/ffx_api_loader.h"
#include "src/renderer/shared/device_identity_cache.h"
#include "src/frame_generation/fg_transport.h"
#include "src/frame_generation/frame_generation_resource_error.h"
#include "framegeneration/include/ffx_framegeneration.h"
#include <algorithm>
#include <bcrypt.h>
#include <cmath>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <fstream>
#include <softpub.h>
#include <sstream>
#include <stdexcept>
#include <wintrust.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#ifdef P5R_FSR_FG_PROFILER
extern "C" __declspec(dllexport) const char* P5RVRFsrFgProfileMarker(){
  return "P5R_VR_FSR_FG_GPU_PROFILER_DO_NOT_SHIP";
}
#endif
namespace p5rvr {
namespace {
void require(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}
void check(HRESULT h, const char *why) {
  if(h==E_OUTOFMEMORY)throw FrameGenerationResourceUnavailable(why);
  if (FAILED(h))
    throw std::runtime_error(why);
}
void ffx(ffxReturnCode_t r, const char *why) {
  if (r) {
    std::ostringstream s;
    s << why << " FFX=" << r;
    if(r==FFX_API_RETURN_ERROR_MEMORY)throw FrameGenerationResourceUnavailable(s.str());
    throw std::runtime_error(s.str());
  }
}

void verify(const std::filesystem::path &path, const char *expected) {
  std::ifstream file(path, std::ios::binary);
  require(bool(file), "AMD runtime missing");
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), {});
  BCRYPT_ALG_HANDLE algorithm{};
  BCRYPT_HASH_HANDLE hash{};
  require(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                      nullptr, 0) == 0,
          "AMD hash algorithm");
  std::array<unsigned char, 32> digest{};
  auto result = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
  if (!result)
    result = BCryptHashData(hash, bytes.data(), ULONG(bytes.size()), 0);
  if (!result)
    result = BCryptFinishHash(hash, digest.data(), ULONG(digest.size()), 0);
  if (hash)
    BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(algorithm, 0);
  require(result == 0, "AMD hash calculation");
  std::string actual;
  for (auto b : digest) {
    actual += "0123456789abcdef"[b >> 4];
    actual += "0123456789abcdef"[b & 15];
  }
  require(actual == expected, "AMD SDK binary hash mismatch");
  WINTRUST_FILE_INFO info{sizeof(info)};
  info.pcwszFilePath = path.c_str();
  WINTRUST_DATA data{sizeof(data)};
  data.dwUIChoice = WTD_UI_NONE;
  data.fdwRevocationChecks = WTD_REVOKE_NONE;
  data.dwUnionChoice = WTD_CHOICE_FILE;
  data.pFile = &info;
  data.dwStateAction = WTD_STATEACTION_VERIFY;
  data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  auto trust = WinVerifyTrust(nullptr, &action, &data);
  data.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(nullptr, &action, &data);
  require(trust == ERROR_SUCCESS, "AMD SDK signature invalid");
}
bool camera_valid(const DlssFrameGeneration::Camera &c) {
  if (!(std::isfinite(c.nearZ) && std::isfinite(c.farZ) && c.nearZ > 0 &&
        c.farZ > c.nearZ && std::isfinite(c.verticalFov) && c.verticalFov > 0 &&
        c.verticalFov < 3.1415926f && std::isfinite(c.aspect) && c.aspect > 0 &&
        std::isfinite(c.jitterX) && std::isfinite(c.jitterY)))
    return false;
  for (auto v : {c.position, c.up, c.right, c.forward})
    for (auto x : v)
      if (!std::isfinite(x))
        return false;
  for (auto v : {c.up, c.right, c.forward}) {
    double n{};
    for (auto x : v)
      n += x * x;
    if (std::abs(n - 1) > .01)
      return false;
  }
  for (auto v : {c.up, c.right}) {
    double dot{};
    for (UINT i = 0; i < 3; ++i)
      dot += v[i] * c.forward[i];
    if (std::abs(dot) > .01)
      return false;
  }
  double dot{};
  for (UINT i = 0; i < 3; ++i)
    dot += c.up[i] * c.right[i];
  return std::abs(dot) < .01;
}
}
struct FsrFrameGeneration::State {
  Config config;
  Status status;
  DWORD owner{GetCurrentThreadId()};
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> immediate, deferred;
  DeviceIdentityCache identities;
  std::unique_ptr<FgTransport> transport;
  HMODULE library{}, loader{};
  ffxFunctions api{};
  uint64_t version{}, memory{}, allowance{};
  std::array<ffxContext, 2> contexts{};

  std::array<ffxCreateContextDescFrameGeneration, 2> creation{};
  std::array<ffxCreateBackendDX12Desc, 2> backend{};
  std::array<ffxOverrideVersion, 2> overrides{};
  std::array<ffxCreateContextDescFrameGenerationVersion, 2> apiVersion{};
  std::array<ComPtr<ID3D11Texture2D>, 2> motion, outputs;
  std::array<ComPtr<ID3D11UnorderedAccessView>, 2> motionUav;
  ComPtr<ID3D11ComputeShader> convert;
#ifdef P5R_FSR_FG_PROFILER
  ComPtr<ID3D12QueryHeap> timingQueries;
  ComPtr<ID3D12Resource> timingReadback;
  uint64_t timingFrequency{};
  GpuTimings timings;
#endif
  void stamp(UINT index) {
#ifdef P5R_FSR_FG_PROFILER
    if (timingQueries)
      transport->commands12()->EndQuery(timingQueries.Get(),
                                        D3D12_QUERY_TYPE_TIMESTAMP, index);
#endif
  }
  bool history{}, pending{}, pendingReset{}, valid{}, inverted{};
  uint64_t sequence{}, epoch{}, frameId{}, pendingSequence{}, pendingEpoch{};
  void own() const {
    require(owner == GetCurrentThreadId(), "AMD FG immediate owner");
  }
  void destroy_contexts() {
    for (auto &c : contexts)
      if (c) {
        ffx(api.DestroyContext(&c, nullptr), "AMD destroy");
        c = nullptr;
      }
  }
  ~State() {
    try {
      if (transport)
        transport->submit(2000);
      destroy_contexts();
    } catch (...) {
      return;
    }
    if (loader)
      FreeLibrary(loader);
    if (library)
      FreeLibrary(library);
  }
  void create_contexts(bool depthInverted) {
    destroy_contexts();
    memory = 0;
    inverted = depthInverted;

    uint64_t estimated{};
    for (UINT eye = 0; eye < 2; ++eye) {
      ffxOverrideVersion override{{FFX_API_DESC_TYPE_OVERRIDE_VERSION, nullptr},
                                  version};
      FfxApiEffectMemoryUsage usage{};
      ffxQueryDescFrameGenerationGetGPUMemoryUsageV2 q{};
      q.header = {FFX_API_QUERY_DESC_TYPE_FRAMEGENERATION_GPU_MEMORY_USAGE_V2,
                  &override.header};
      q.device = transport->device12();
      q.maxRenderSize = {config.guides[eye].width, config.guides[eye].height};
      q.displaySize = {config.color[eye].width, config.color[eye].height};
      q.backBufferFormat = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
      q.createFlags =
          depthInverted ? FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED : 0;
      q.dispatchFlags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
      q.gpuMemoryUsageFrameGeneration = &usage;
      ffx(api.Query(nullptr, &q.header), "AMD memory estimate");
      require(usage.totalUsageInBytes > 0, "AMD memory estimate unavailable");
      estimated += usage.totalUsageInBytes;
    }
    fg_resource_budget(!allowance || estimated <= allowance,
            "AMD paired history exceeds retained-resource allowance");
    ComPtr<IDXGIDevice> dxgi;
    check(device.As(&dxgi), "AMD budget device");
    ComPtr<IDXGIAdapter> adapter;
    check(dxgi->GetAdapter(&adapter), "AMD budget adapter");
    ComPtr<IDXGIAdapter3> adapter3;
    check(adapter.As(&adapter3), "AMD memory budget support");
    DXGI_QUERY_VIDEO_MEMORY_INFO budget{};
    check(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL,
                                         &budget),
          "AMD memory budget query");
    fg_resource_budget(budget.CurrentUsage < budget.Budget &&
                estimated <= budget.Budget - budget.CurrentUsage,
            "AMD paired history exceeds local GPU memory budget");
    for (UINT eye = 0; eye < 2; ++eye) {
      auto &b = backend[eye];
      b = {{FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12, nullptr},
           transport->device12()};
      auto &v = overrides[eye];
      v = {{FFX_API_DESC_TYPE_OVERRIDE_VERSION, &b.header}, version};
      auto &a = apiVersion[eye];
      a = {
          {FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION, &v.header},
          FFX_FRAMEGENERATION_VERSION};
      auto &c = creation[eye];
      c = {};
      c.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, &a.header};
      c.displaySize = {config.color[eye].width, config.color[eye].height};
      c.maxRenderSize = {config.guides[eye].width, config.guides[eye].height};
      c.backBufferFormat = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
      if (inverted)
        c.flags |= FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
      if (config.debug)
        c.flags |= FFX_FRAMEGENERATION_ENABLE_DEBUG_CHECKING;
      ffx(api.CreateContext(&contexts[eye], &c.header, nullptr),
          "AMD create eye");
      require(contexts[eye] && (eye == 0 || contexts[0] != contexts[1]),
              "AMD eye histories alias");
      ffxQueryGetProviderVersion provider{
          {FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION, nullptr}};
      ffx(api.Query(&contexts[eye], &provider.header), "AMD context version");
      require(provider.versionId == version,
              "AMD context selected wrong algorithm");
      FfxApiEffectMemoryUsage usage{};
      ffxQueryDescFrameGenerationGetGPUMemoryUsage query{
          {FFX_API_QUERY_DESC_TYPE_FRAMEGENERATION_GPU_MEMORY_USAGE, nullptr},
          &usage};
      ffx(api.Query(&contexts[eye], &query.header), "AMD memory query");
      memory += usage.totalUsageInBytes;
      ffxConfigureDescFrameGeneration cfg{};
      cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
      cfg.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
      cfg.frameGenerationEnabled = true;
      ffx(api.Configure(&contexts[eye], &cfg.header),
          "AMD configure owned outputs");
    }
  }
  ComPtr<ID3D11Texture2D> image(Extent e, DXGI_FORMAT format) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = e.width;
    desc.Height = e.height;
    desc.Format = format;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> result;
    check(device->CreateTexture2D(&desc, nullptr, &result),
          "AMD image allocation");
    return result;
  }
  void input(ID3D11Texture2D *texture, Extent e, DXGI_FORMAT format) {
    require(texture, "AMD input missing");
    ComPtr<ID3D11Device> actual;
    texture->GetDevice(&actual);
    require(identities.same(actual.Get(), device.Get()),
            "AMD input device mismatch");
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    require(d.Width == e.width && d.Height == e.height && d.Format == format &&
                d.MipLevels == 1 && d.ArraySize == 1 && d.SampleDesc.Count == 1,
            "AMD input dimensions/format");
  }
};
FsrFrameGeneration::FsrFrameGeneration(ID3D11Device *device, Config config,
                                       const std::filesystem::path &runtime,
                                       const std::filesystem::path &logs,
                                       uint64_t historyBudget)
    : state_(std::make_unique<State>()) {
  require(device && config.requestedMultiplier >= 2, "AMD FG configuration");
  auto &s = *state_;
  s.device = device;
  s.config = config;
  s.allowance = historyBudget;
  for (UINT eye = 0; eye < 2; ++eye) {
    auto c = config.color[eye], g = config.guides[eye];
    require(c.width && c.height && g.width && g.height && g.width <= c.width &&
                g.height <= c.height,
            "AMD FG dimensions");
    require(std::abs(double(c.width) / c.height - double(g.width) / g.height) <
                .002,
            "AMD world/display aspect mismatch");
  }
  const auto dir = std::filesystem::canonical(runtime);
  auto provider = dir / L"amd_fidelityfx_framegeneration_dx12.dll",
       loader = dir / L"amd_fidelityfx_loader_dx12.dll";
  verify(provider,
         "8deaf970b84dac8f761fefa546e73517e02b34a6bb05a590a74e7faea03baa4a");
  verify(loader,
         "d98c027fbd4cc074a1c48574eecd58ded2bc9e4cb6bfc5c28d6595ab5037d371");
  s.library = LoadLibraryExW(provider.c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                 LOAD_LIBRARY_SEARCH_SYSTEM32);
  require(s.library, "AMD provider load");
  s.loader = LoadLibraryExW(loader.c_str(), nullptr,
                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                LOAD_LIBRARY_SEARCH_SYSTEM32);
  require(s.loader, "AMD loader load");
  ffxLoadFunctions(&s.api, s.loader);
  require(s.api.CreateContext && s.api.DestroyContext && s.api.Configure &&
              s.api.Query && s.api.Dispatch,
          "AMD API exports");
  s.transport = std::make_unique<FgTransport>(
      device, std::span<const FgTransport::Surface>{}, config.debug,
      config.gpuChain, config.directShared);
  D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{D3D_SHADER_MODEL_6_2};
  check(s.transport->device12()->CheckFeatureSupport(
            D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel)),
        "AMD shader-model query");
  require(shaderModel.HighestShaderModel >= D3D_SHADER_MODEL_6_2,
          "AMD FG requires shader model 6.2");
  D3D12_FEATURE_DATA_FORMAT_SUPPORT typed{DXGI_FORMAT_R16G16B16A16_UNORM};
  check(s.transport->device12()->CheckFeatureSupport(
            D3D12_FEATURE_FORMAT_SUPPORT, &typed, sizeof(typed)),
        "AMD typed-UAV query");
  require((typed.Support2 & (D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD |
                             D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE)) ==
              (D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD |
               D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE),
          "AMD FG requires RGBA16 UNORM typed UAV loads/stores");
  uint64_t count{};
  ffxQueryDescGetVersions versions{
      {FFX_API_QUERY_DESC_TYPE_GET_VERSIONS, nullptr},
      FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION,
      s.transport->device12(),
      &count};
  ffx(s.api.Query(nullptr, &versions.header), "AMD provider count");
  require(count > 0 && count < 64, "AMD provider enumeration count");
  std::vector<uint64_t> ids(count);
  std::vector<const char *> names(count);
  versions.versionIds = ids.data();
  versions.versionNames = names.data();
  ffx(s.api.Query(nullptr, &versions.header), "AMD providers");
  for (size_t i = 0; i < count; ++i)
    if (names[i] && std::string(names[i]) == "3.1.6" &&
        (ids[i] >> 32) == 0xf6000000)
      s.version = ids[i];
  require(s.version,
          "AMD analytical FSR 3.1.6 unavailable (ML provider not substituted)");

  s.status.requestedMultiplier = config.requestedMultiplier;
  s.status.supportedMultiplier = 2;
  s.status.effectiveMultiplier = 2;
  std::vector<FgTransport::Surface> surfaces;
  for (UINT eye = 0; eye < 2; ++eye) {
    auto c = config.color[eye], g = config.guides[eye];
    surfaces.push_back({c.width, c.height, DXGI_FORMAT_R8G8B8A8_UNORM, false});
    surfaces.push_back({g.width, g.height, DXGI_FORMAT_R32_FLOAT, false});
    surfaces.push_back({g.width, g.height, DXGI_FORMAT_R16G16_FLOAT, false});
  }
  for (auto c : config.color)
    surfaces.push_back({c.width, c.height, DXGI_FORMAT_R8G8B8A8_UNORM, true});
  s.transport->configure_surfaces(surfaces);
  device->GetImmediateContext(&s.immediate);
  check(device->CreateDeferredContext(0, &s.deferred), "AMD motion context");
  for (UINT eye = 0; eye < 2; ++eye) {
    s.motion[eye] = config.directShared
                        ? s.transport->shared_image11(eye * 3 + 2)
                        : s.image(config.guides[eye], DXGI_FORMAT_R16G16_FLOAT);
    s.outputs[eye] = config.directShared ? s.transport->shared_image11(6 + eye)
                                         : s.image(config.color[eye],
                                                   DXGI_FORMAT_R8G8B8A8_UNORM);
    check(device->CreateUnorderedAccessView(s.motion[eye].Get(), nullptr,
                                            &s.motionUav[eye]),
          "AMD motion UAV");
  }

  constexpr char shader[] =
      "Texture2D<float2> input:register(t0);RWTexture2D<float2> "
      "output:register(u0);[numthreads(8,8,1)]void main(uint3 "
      "p:SV_DispatchThreadID){uint "
      "w,h;output.GetDimensions(w,h);if(p.x<w&&p.y<h){float2 "
      "v=input.Load(int3(p.xy,0));output[p.xy]=all(isfinite(v))&&all(abs(v)<"
      "65504)?v:0;}}";
  ComPtr<ID3DBlob> code, errors;
  check(D3DCompile(shader, sizeof(shader) - 1, "amd-motion", nullptr, nullptr,
                   "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code,
                   &errors),
        "AMD motion compile");
  check(device->CreateComputeShader(code->GetBufferPointer(),
                                    code->GetBufferSize(), nullptr, &s.convert),
        "AMD motion shader");
#ifdef P5R_FSR_FG_PROFILER
  if (config.debug) {
    D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 8, 0};
    check(s.transport->device12()->CreateQueryHeap(
              &queries, IID_PPV_ARGS(&s.timingQueries)),
          "AMD timing queries");
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC readback{};
    readback.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readback.Width = 8 * sizeof(uint64_t);
    readback.Height = readback.DepthOrArraySize = readback.MipLevels = 1;
    readback.SampleDesc.Count = 1;
    readback.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    check(s.transport->device12()->CreateCommittedResource(
              &heap, D3D12_HEAP_FLAG_NONE, &readback,
              D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
              IID_PPV_ARGS(&s.timingReadback)),
          "AMD timing readback");
    s.timingFrequency = s.transport->timestamp_frequency();
    require(s.timingFrequency != 0, "AMD GPU timestamp clock unavailable");
  }
#endif
  s.create_contexts(false);
  s.transport->submit(2000);
  if (config.debug)
    s.transport->validate_debug_messages();
  std::filesystem::create_directories(logs);
  std::ofstream report(logs / L"amd-provider.json");
  report << "{\"algorithm\":\"AMD analytical FSR "
            "3.1.6\",\"independent_contexts\":true,\"swapchain\":false,"
            "\"supported_multiplier\":2,\"effective_multiplier\":2,\"requested_"
            "multiplier\":"
         << config.requestedMultiplier << ",\"gpu_memory_bytes\":" << s.memory
         << "}\n";
}
FsrFrameGeneration::~FsrFrameGeneration() {
  if (!state_)
    return;
  try {
    state_->own();
    state_->transport->submit(2000);
  } catch (...) {
    state_.release();
  }
}
FsrFrameGeneration::Result FsrFrameGeneration::evaluate(const Pair &pair) {
  auto r = enqueue(pair);
  return r == Result::Pending ? poll(true) : r;
}
FsrFrameGeneration::Result FsrFrameGeneration::enqueue(const Pair &pair) {
  auto &s = *state_;
  s.own();
  require(!s.pending, "AMD evaluation already in flight");
  s.valid = false;
  if (s.status.fault)
    return Result::Fault;
  if (!pair.worldOnly || !pair.motionValid || !pair.sequence ||
      !std::isfinite(pair.frameTimeMs) || pair.frameTimeMs <= 0 ||
      !camera_valid(pair.eyes[0].camera) ||
      !camera_valid(pair.eyes[1].camera) ||
      pair.eyes[0].camera.invertedDepth != pair.eyes[1].camera.invertedDepth) {
    s.history = false;
    s.status.reason = "Real stereo: AMD endpoint/timing/camera unavailable";
    return Result::RealStereoRequired;
  }
  bool reset = pair.reset || !s.history || pair.epoch != s.epoch ||
               pair.sequence != s.sequence + 1;
  if (!reset && pair.motionFromSequence != s.sequence) {
    s.history = false;
    s.status.reason = "Real stereo: AMD motion endpoint mismatch";
    return Result::RealStereoRequired;
  }
  try {

    for (UINT eye = 0; eye < 2; ++eye) {
      const auto &in = pair.eyes[eye];
      s.input(in.color, s.config.color[eye], DXGI_FORMAT_R8G8B8A8_UNORM);
      s.input(in.depth, s.config.guides[eye], DXGI_FORMAT_R32_FLOAT);
      s.input(in.motion, s.config.guides[eye], DXGI_FORMAT_R32G32_FLOAT);
    }
    if (s.inverted != pair.eyes[0].camera.invertedDepth) {
      s.transport->submit(2000);
      s.create_contexts(pair.eyes[0].camera.invertedDepth);
      reset = true;
    }
    for (UINT eye = 0; eye < 2; ++eye) {
      ComPtr<ID3D11ShaderResourceView> srv;
      check(s.device->CreateShaderResourceView(pair.eyes[eye].motion, nullptr,
                                               &srv),
            "AMD motion SRV");
      auto *input = srv.Get();
      auto *output = s.motionUav[eye].Get();
      s.deferred->CSSetShader(s.convert.Get(), nullptr, 0);
      s.deferred->CSSetShaderResources(0, 1, &input);
      s.deferred->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
      s.deferred->Dispatch((s.config.guides[eye].width + 7) / 8,
                           (s.config.guides[eye].height + 7) / 8, 1);
      s.deferred->ClearState();
    }
    ComPtr<ID3D11CommandList> conversion;
    check(s.deferred->FinishCommandList(FALSE, &conversion), "AMD motion list");
    s.immediate->ExecuteCommandList(conversion.Get(), TRUE);
    std::array<ID3D11Texture2D *, 6> images{
        pair.eyes[0].color, pair.eyes[0].depth, s.motion[0].Get(),
        pair.eyes[1].color, pair.eyes[1].depth, s.motion[1].Get()};
    s.transport->upload(images);
    const uint64_t frame = ++s.frameId;
    for (UINT eye = 0; eye < 2; ++eye) {
      const auto &c = pair.eyes[eye].camera;
      auto size = s.config.color[eye], guides = s.config.guides[eye];
      ffxConfigureDescFrameGeneration cfg{};
      cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
      cfg.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
      cfg.frameGenerationEnabled = true;
      cfg.frameID = frame;
      cfg.generationRect = {0, 0, int32_t(size.width), int32_t(size.height)};
      ffx(s.api.Configure(&s.contexts[eye], &cfg.header),
          "AMD configure frame");
      ffxDispatchDescFrameGenerationPrepareV2 prepare{};
      prepare.header.type =
          FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
      prepare.frameID = frame;
      prepare.commandList = s.transport->commands12();
      prepare.renderSize = {guides.width, guides.height};
      prepare.jitterOffset = {c.jitterX, c.jitterY};
      prepare.motionVectorScale = {1, 1};
      prepare.frameTimeDelta = pair.frameTimeMs;
      prepare.reset = reset;
      prepare.cameraNear = c.nearZ;
      prepare.cameraFar = c.farZ;
      prepare.cameraFovAngleVertical = c.verticalFov;
      prepare.viewSpaceToMetersFactor = .01f;
      prepare.depth =
          ffxApiGetResourceDX12(s.transport->private_image(eye * 3 + 1));
      prepare.motionVectors =
          ffxApiGetResourceDX12(s.transport->private_image(eye * 3 + 2));
      std::copy(c.position.begin(), c.position.end(), prepare.cameraPosition);
      std::copy(c.up.begin(), c.up.end(), prepare.cameraUp);
      std::copy(c.right.begin(), c.right.end(), prepare.cameraRight);
      std::copy(c.forward.begin(), c.forward.end(), prepare.cameraForward);
      s.stamp(eye * 4);
      ffx(s.api.Dispatch(&s.contexts[eye], &prepare.header), "AMD prepare eye");
      s.stamp(eye * 4 + 1);
      ffxDispatchDescFrameGeneration dispatch{};
      dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION;
      dispatch.commandList = s.transport->commands12();
      dispatch.frameID = frame;
      dispatch.reset = reset;
      dispatch.presentColor =
          ffxApiGetResourceDX12(s.transport->private_image(eye * 3));
      dispatch.outputs[0] =
          ffxApiGetResourceDX12(s.transport->private_image(6 + eye),
                                FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
      dispatch.numGeneratedFrames = 1;
      dispatch.backbufferTransferFunction =
          FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
      dispatch.minMaxLuminance[1] = 100;
      dispatch.generationRect = {0, 0, int32_t(size.width),
                                 int32_t(size.height)};
      s.stamp(eye * 4 + 2);
      ffx(s.api.Dispatch(&s.contexts[eye], &dispatch.header),
          "AMD interpolate eye");
      s.stamp(eye * 4 + 3);
    }
#ifdef P5R_FSR_FG_PROFILER
    if (s.timingQueries)
      s.transport->commands12()->ResolveQueryData(s.timingQueries.Get(),
                                                  D3D12_QUERY_TYPE_TIMESTAMP, 0,
                                                  8, s.timingReadback.Get(), 0);
#endif
    std::array<ID3D11Texture2D *, 2> outputs{s.outputs[0].Get(),
                                             s.outputs[1].Get()};
    s.transport->download_async(outputs);
    s.pending = true;
    s.pendingReset = reset;
    s.pendingSequence = pair.sequence;
    s.pendingEpoch = pair.epoch;
    return Result::Pending;
  } catch (const std::exception &e) {
    s.history = false;
    s.status.fault = true;
    s.status.reason = e.what();
    return Result::Fault;
  }
}
FsrFrameGeneration::Result FsrFrameGeneration::poll(bool wait) {
  auto &s = *state_;
  s.own();
  if (s.status.fault)
    return Result::Fault;
  require(s.pending, "AMD poll without evaluation");
  try {
    if (!s.transport->poll_download(wait))
      return Result::Pending;
    if (s.config.debug)
      s.transport->validate_debug_messages();
#ifdef P5R_FSR_FG_PROFILER
    if (s.timingQueries) {
      D3D12_RANGE range{0, 8 * sizeof(uint64_t)};
      uint64_t *values{};
      check(
          s.timingReadback->Map(0, &range, reinterpret_cast<void **>(&values)),
          "AMD GPU timing map");
      const auto ticks =
          std::array<uint64_t, 8>{values[0], values[1], values[2], values[3],
                                  values[4], values[5], values[6], values[7]};
      D3D12_RANGE written{0, 0};
      s.timingReadback->Unmap(0, &written);
      for (UINT eye = 0; eye < 2; ++eye) {
        require(ticks[eye * 4 + 1] >= ticks[eye * 4] &&
                    ticks[eye * 4 + 3] >= ticks[eye * 4 + 2],
                "AMD GPU timestamps nonmonotonic");
        s.timings.prepareMs[eye] = double(ticks[eye * 4 + 1] - ticks[eye * 4]) *
                                   1000 / s.timingFrequency;
        s.timings.interpolateMs[eye] =
            double(ticks[eye * 4 + 3] - ticks[eye * 4 + 2]) * 1000 /
            s.timingFrequency;
      }
      ++s.timings.samples;
    }
#endif
    s.pending = false;
    s.sequence = s.pendingSequence;
    s.epoch = s.pendingEpoch;
    s.history = true;
    ++s.status.evaluatedPairs;
    if (s.pendingReset) {
      ++s.status.resetPairs;
      s.status.reason = "Real stereo: AMD reset/priming pair";
      return Result::RealStereoRequired;
    }
    s.valid = true;
    ++s.status.generatedPairs;
    s.status.reason = "AMD generated stereo pair; OpenXR scheduling required";
    return Result::Generated;
  } catch (const std::exception &e) {
    s.history = s.valid = false;
    s.status.fault = true;
    s.status.reason = e.what();
    return Result::Fault;
  }
}
ID3D11Texture2D *FsrFrameGeneration::output(UINT eye, UINT index) const {
  const auto &s = *state_;
  s.own();
  return eye < 2 && index == 1 && s.valid && !s.pending && !s.status.fault
             ? s.outputs[eye].Get()
             : nullptr;
}
ID3D11Texture2D *FsrFrameGeneration::capture_target(UINT eye, UINT kind) const {
  const auto &s = *state_;
  s.own();
  return eye < 2 && kind < 2 && s.config.directShared
             ? s.transport->shared_image11(eye * 3 + kind)
             : nullptr;
}
FsrFrameGeneration::Status FsrFrameGeneration::status() const {
  state_->own();
  return state_->status;
}
uint64_t FsrFrameGeneration::memory_bytes() const {
  state_->own();
  return state_->memory;
}
FsrFrameGeneration::GpuTimings FsrFrameGeneration::diagnostic_timings() const {
  state_->own();
#ifdef P5R_FSR_FG_PROFILER
  return state_->timings;
#else
  return {};
#endif
}
}
