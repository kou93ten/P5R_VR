#include "src/frame_generation/dlss_frame_generation.h"
#include "src/renderer/shared/device_identity_cache.h"
#include "src/frame_generation/fg_transport.h"
#include "src/frame_generation/frame_generation_settings.h"
#include "src/frame_generation/frame_generation_resource_error.h"
#include <cmath>
#include <cstring>
#include <d3dcompiler.h>
#include <limits>
#include <nvsdk_ngx_helpers_dlssg_d3d.h>
#include <softpub.h>
#include <sstream>
#include <stdexcept>
#include <wintrust.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void check(HRESULT r, const char *what) {
  if (FAILED(r)) {
    std::ostringstream s;
    s << what << " HRESULT 0x" << std::hex << uint32_t(r);
    if(r==E_OUTOFMEMORY)throw FrameGenerationResourceUnavailable(s.str());
    throw std::runtime_error(s.str());
  }
}
void require(bool ok, const char *why) {
  if (!ok)
    throw std::invalid_argument(why);
}
void ngx(NVSDK_NGX_Result r, const char *what) {
  if (NVSDK_NGX_FAILED(r)) {
    std::ostringstream s;
    s << what << " NGX 0x" << std::hex << uint32_t(r);
    if(r==NVSDK_NGX_Result_FAIL_OutOfGPUMemory)throw FrameGenerationResourceUnavailable(s.str());
    throw std::runtime_error(s.str());
  }
}
void NVSDK_CONV discard_log(const char *, NVSDK_NGX_Logging_Level,
                            NVSDK_NGX_Feature) {}
void transition(ID3D12GraphicsCommandList *commands, ID3D12Resource *resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before,
                  after};
  commands->ResourceBarrier(1, &b);
}
void signature(const std::filesystem::path &path) {
  WINTRUST_FILE_INFO f{sizeof(f)};
  f.pcwszFilePath = path.c_str();
  WINTRUST_DATA data{sizeof(data)};
  data.dwUIChoice = WTD_UI_NONE;
  data.fdwRevocationChecks = WTD_REVOKE_NONE;
  data.dwUnionChoice = WTD_CHOICE_FILE;
  data.pFile = &f;
  data.dwStateAction = WTD_STATEACTION_VERIFY;
  data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  const auto result = WinVerifyTrust(nullptr, &action, &data);
  data.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(nullptr, &action, &data);
  require(result == ERROR_SUCCESS, "FG runtime signature validation");
}
bool reciprocal(const std::array<float, 16> &a,
                const std::array<float, 16> &b) {
  for (float v : a)
    if (!std::isfinite(v))
      return false;
  for (float v : b)
    if (!std::isfinite(v))
      return false;
  for (unsigned y = 0; y < 4; ++y)
    for (unsigned x = 0; x < 4; ++x) {
      double sum = 0;
      for (unsigned k = 0; k < 4; ++k)
        sum += double(a[y * 4 + k]) * b[k * 4 + x];
      if (std::abs(sum - double(x == y)) > .01)
        return false;
    }
  return true;
}
bool camera_valid(const DlssFrameGeneration::Camera &c) {
  if (!(std::isfinite(c.nearZ) && std::isfinite(c.farZ) && c.nearZ > 0 &&
        c.farZ > c.nearZ && std::isfinite(c.verticalFov) && c.verticalFov > 0 &&
        c.verticalFov < 3.1415926f && std::isfinite(c.aspect) && c.aspect > 0 &&
        std::isfinite(c.jitterX) && std::isfinite(c.jitterY)))
    return false;
  for (const auto &v : {c.position, c.up, c.right, c.forward})
    for (float f : v)
      if (!std::isfinite(f))
        return false;
  return reciprocal(c.projection, c.inverseProjection) &&
         reciprocal(c.clipToPrevious, c.previousToClip);
}
}
struct DlssFrameGeneration::State {
  Config config;
  Status status;
  DWORD owner{GetCurrentThreadId()};
  ComPtr<ID3D11Device> device;
  DeviceIdentityCache identities;
  ComPtr<ID3D11DeviceContext> immediate, deferred;
  std::unique_ptr<FgTransport> transport;
  std::array<NVSDK_NGX_Handle *, 2> handles{};
  std::array<NVSDK_NGX_Parameter *, 2> params{};
  std::vector<std::array<ComPtr<ID3D11Texture2D>, 2>> output;
  std::array<ComPtr<ID3D11Texture2D>, 2> motion;
  std::array<ComPtr<ID3D11UnorderedAccessView>, 2> motionUav;
  ComPtr<ID3D11ComputeShader> convertMotion;
  std::array<ComPtr<ID3D12Resource>, 2> disable;
  ComPtr<ID3D12Resource> disableReadback;
  bool initialized{}, history{}, outputsValid{};
  uint64_t sequence{}, epoch{};
  bool pending{},pendingReset{};uint64_t pendingSequence{},pendingEpoch{};
  ~State() {
    if (!transport || !initialized)
      return;
    try {
      transport->submit(2000);
      for (unsigned eye = 0; eye < 2; ++eye) {
        if (handles[eye])
          NVSDK_NGX_D3D12_ReleaseFeature(handles[eye]);
        if (params[eye])
          NVSDK_NGX_D3D12_DestroyParameters(params[eye]);
      }
      NVSDK_NGX_D3D12_Shutdown1(transport->device12());
    } catch (...) {

    }
  }
  ComPtr<ID3D12Resource> buffer(UINT64 size, bool readback) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = readback ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = readback ? D3D12_RESOURCE_FLAG_NONE
                          : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> result;
    check(transport->device12()->CreateCommittedResource(
              &heap, D3D12_HEAP_FLAG_NONE, &desc,
              readback ? D3D12_RESOURCE_STATE_COPY_DEST
                       : D3D12_RESOURCE_STATE_COMMON,
              nullptr, IID_PPV_ARGS(&result)),
          "FG hint buffer");
    return result;
  }
  void input(ID3D11Texture2D *image, Extent size, DXGI_FORMAT format) {
    require(image, "FG input missing");
    ComPtr<ID3D11Device> actual;
    image->GetDevice(&actual);
    require(identities.same(actual.Get(),device.Get()), "FG input device");
    D3D11_TEXTURE2D_DESC d{};
    image->GetDesc(&d);
    require(d.Width == size.width && d.Height == size.height &&
                d.Format == format && d.MipLevels == 1 && d.ArraySize == 1 &&
                d.SampleDesc.Count == 1,
            "FG input extent/format");
  }
};
DlssFrameGeneration::DlssFrameGeneration(ID3D11Device *device, Config config,
                                         const std::filesystem::path &runtime,
                                         const std::filesystem::path &logs)
    : state_(std::make_unique<State>()) {
  auto &s = *state_;
  require(device, "FG device");
  s.device = device;
  s.config = config;
  s.status.requestedMultiplier = config.requestedMultiplier;
  device->GetImmediateContext(&s.immediate);
  require(config.requestedMultiplier > 0, "FG multiplier must be positive");
  ComPtr<IDXGIDevice> dxgi;
  check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "FG source identity");
  ComPtr<IDXGIAdapter> adapter;
  check(dxgi->GetAdapter(&adapter), "FG adapter");
  DXGI_ADAPTER_DESC gpu{};
  check(adapter->GetDesc(&gpu), "FG adapter description");
  if (gpu.VendorId != 0x10de) {
    s.status.reason = "Real stereo: DLSS FG unavailable on this GPU";
    return;
  }
  signature(runtime / L"nvngx_dlssg.dll");
  std::filesystem::create_directories(logs);
  s.transport = std::make_unique<FgTransport>(
      device, std::span<const FgTransport::Surface>{}, config.debug,
      config.gpuChain, config.directShared);
  const wchar_t *paths[]{runtime.c_str()};
  NVSDK_NGX_FeatureCommonInfo common{};
  common.PathListInfo = {paths, 1};
  common.LoggingInfo.LoggingCallback = discard_log;
  common.LoggingInfo.DisableOtherLoggingSinks = true;
  common.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
  ngx(NVSDK_NGX_D3D12_Init_with_ProjectID(
          "68ef3f59-989d-45b4-99f2-713be630935a", NVSDK_NGX_ENGINE_TYPE_CUSTOM,
          "0.12.22", logs.c_str(), s.transport->device12(), &common),
      "FG initialize");
  s.initialized = true;
  NVSDK_NGX_Parameter *capabilities = nullptr;
  ngx(NVSDK_NGX_D3D12_GetCapabilityParameters(&capabilities),
      "FG capability discovery");
  int available = 0;
  unsigned maximumGenerated = 1;
  const auto availability = capabilities->Get(
      NVSDK_NGX_Parameter_FrameGeneration_Available, &available);
  if (NVSDK_NGX_FAILED(capabilities->Get(
          NVSDK_NGX_DLSSG_Parameter_MultiFrameCountMax, &maximumGenerated)))
    maximumGenerated = 1;
  NVSDK_NGX_D3D12_DestroyParameters(capabilities);
  const bool supported = NVSDK_NGX_SUCCEED(availability) && available != 0;
  s.status.supportedMultiplier =
      frame_generation_multiplier(UINT32_MAX, supported, maximumGenerated);
  s.status.effectiveMultiplier = frame_generation_multiplier(
      config.requestedMultiplier, supported, maximumGenerated);
  if (s.status.effectiveMultiplier == 1) {
    s.status.reason = "Real stereo: FG disabled or unsupported";
    return;
  }
  const auto generated = s.status.effectiveMultiplier - 1;
  require(generated < UINT32_MAX / 8, "Invalid SDK FG capability count");
  s.output.resize(generated);
  std::vector<FgTransport::Surface> surfaces(6 + generated * 2);
  check(device->CreateDeferredContext(0, &s.deferred),
        "FG motion recording context");
  for (unsigned eye = 0; eye < 2; ++eye) {
    const auto color = config.color[eye], guides = config.guides[eye];
    require(color.width && color.height && guides.width && guides.height,
            "FG dimensions");
    surfaces[eye * 3] = {color.width, color.height, DXGI_FORMAT_R8G8B8A8_UNORM,
                         false};
    surfaces[eye * 3 + 1] = {guides.width, guides.height, DXGI_FORMAT_R32_FLOAT,
                             false};
    surfaces[eye * 3 + 2] = {guides.width, guides.height,
                             DXGI_FORMAT_R16G16_FLOAT, false};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = color.width;
    desc.Height = color.height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (unsigned index = 0; index < generated; ++index) {
      surfaces[6 + index * 2 + eye] = {color.width, color.height,
                                       DXGI_FORMAT_R8G8B8A8_UNORM, true};
      if(!config.directShared)check(device->CreateTexture2D(&desc, nullptr, &s.output[index][eye]),
                                    "FG returned eye");
    }
    desc.Width = guides.width;
    desc.Height = guides.height;
    desc.Format = DXGI_FORMAT_R16G16_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if(!config.directShared)check(device->CreateTexture2D(&desc, nullptr, &s.motion[eye]),
                                  "FG packed motion");
  }
  s.transport->configure_surfaces(surfaces);
  for(unsigned eye=0;eye<2;++eye){
    if(config.directShared){
      s.motion[eye]=s.transport->shared_image11(eye*3+2);
      for(unsigned phase=0;phase<generated;++phase)
        s.output[phase][eye]=s.transport->shared_image11(6+phase*2+eye);
    }
    check(device->CreateUnorderedAccessView(s.motion[eye].Get(),nullptr,&s.motionUav[eye]),
          "FG packed motion UAV");
  }
  const char *shader =
      "Texture2D<float2> input:register(t0);RWTexture2D<float2> "
      "output:register(u0);[numthreads(8,8,1)]void main(uint3 "
      "p:SV_DispatchThreadID){uint "
      "w,h;output.GetDimensions(w,h);if(p.x<w&&p.y<h){float2 "
      "v=input.Load(int3(p.xy,0));output[p.xy]=all(isfinite(v))&&all(abs(v)<"
      "65504)?v:float2(65504,65504);}}";
  ComPtr<ID3DBlob> code, errors;
  check(D3DCompile(shader, strlen(shader), "fg-motion", nullptr, nullptr,
                   "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code,
                   &errors),
        "FG motion shader compile");
  check(device->CreateComputeShader(code->GetBufferPointer(),
                                    code->GetBufferSize(), nullptr,
                                    &s.convertMotion),
        "FG motion converter");
  for (unsigned eye = 0; eye < 2; ++eye) {
    ngx(NVSDK_NGX_D3D12_AllocateParameters(&s.params[eye]), "FG parameters");
    s.params[eye]->Set(NVSDK_NGX_DLSSG_Parameter_Width,
                       config.color[eye].width);
    s.params[eye]->Set(NVSDK_NGX_DLSSG_Parameter_Height,
                       config.color[eye].height);
    NVSDK_NGX_DLSSG_Create_Params creation{config.color[eye].width,
                                           config.color[eye].height,
                                           unsigned(DXGI_FORMAT_R8G8B8A8_UNORM),
                                           config.guides[eye].width,
                                           config.guides[eye].height,
                                           false};
    ngx(NGX_D3D12_CREATE_DLSSG(s.transport->commands12(), 1, 1, &s.handles[eye],
                               s.params[eye], &creation),
        "FG create eye");
    s.disable[eye] = s.buffer(4, false);
  }
  s.disableReadback = s.buffer(generated * 8, true);
  s.transport->submit(2000);
  if (config.debug)
    s.transport->validate_debug_messages();
}
DlssFrameGeneration::~DlssFrameGeneration() {
  if (state_ && state_->transport && state_->transport->faulted())
    state_.release();
}
DlssFrameGeneration::Result DlssFrameGeneration::evaluate(const Pair &pair) {
  const auto result=enqueue(pair);
  return result==Result::Pending?poll(true):result;
}
DlssFrameGeneration::Result DlssFrameGeneration::enqueue(const Pair &pair) {
  auto &s = *state_;
  require(!s.pending,"FG evaluation already in flight");
  s.outputsValid = false;
  if (s.status.fault)
    return Result::Fault;
  if (s.status.effectiveMultiplier == 1)
    return Result::RealStereoRequired;
  require(s.owner == GetCurrentThreadId(), "FG owner thread");
  if (!pair.worldOnly || !pair.motionValid || !pair.sequence ||
      !camera_valid(pair.eyes[0].camera) ||
      !camera_valid(pair.eyes[1].camera)) {
    s.history = false;
    s.status.reason = "Real stereo: FG temporal input unavailable";
    return Result::RealStereoRequired;
  }
  try {
    const bool reset = pair.reset || !s.history || pair.epoch != s.epoch ||
                       pair.sequence != s.sequence + 1;
    if (!reset && pair.motionFromSequence != s.sequence) {
      s.history = false;
      s.status.reason =
          "Real stereo: motion does not reference previous FG endpoint";
      return Result::RealStereoRequired;
    }
    for (unsigned eye = 0; eye < 2; ++eye) {
      const auto &input = pair.eyes[eye];
      s.input(input.color, s.config.color[eye], DXGI_FORMAT_R8G8B8A8_UNORM);
      s.input(input.depth, s.config.guides[eye], DXGI_FORMAT_R32_FLOAT);
      s.input(input.motion, s.config.guides[eye], DXGI_FORMAT_R32G32_FLOAT);
      ComPtr<ID3D11ShaderResourceView> srv;
      check(s.device->CreateShaderResourceView(input.motion, nullptr, &srv),
            "FG motion SRV");
      s.deferred->ClearState();
      s.deferred->CSSetShader(s.convertMotion.Get(), nullptr, 0);
      auto *in = srv.Get();
      auto *out = s.motionUav[eye].Get();
      s.deferred->CSSetShaderResources(0, 1, &in);
      s.deferred->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
      const auto extent = s.config.guides[eye];
      s.deferred->Dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
      ComPtr<ID3D11CommandList> commands;
      check(s.deferred->FinishCommandList(FALSE, &commands),
            "FG motion recording");
      s.immediate->ExecuteCommandList(commands.Get(), TRUE);
    }
    std::array<ID3D11Texture2D *, 6> inputs{
        pair.eyes[0].color, pair.eyes[0].depth, s.motion[0].Get(),
        pair.eyes[1].color, pair.eyes[1].depth, s.motion[1].Get()};
    s.transport->upload(inputs);
    auto *commands = s.transport->commands12();
    const auto generated = s.status.effectiveMultiplier - 1;
    for (unsigned generatedIndex = 1; generatedIndex <= generated;
         ++generatedIndex)
      for (unsigned eye = 0; eye < 2; ++eye) {
        const auto &camera = pair.eyes[eye].camera;
        NVSDK_NGX_DLSSG_Opt_Eval_Params options{};
        memcpy(options.cameraViewToClip, camera.projection.data(), 64);
        memcpy(options.clipToCameraView, camera.inverseProjection.data(), 64);
        memcpy(options.clipToPrevClip, camera.clipToPrevious.data(), 64);
        memcpy(options.prevClipToClip, camera.previousToClip.data(), 64);
        for (unsigned i = 0; i < 4; ++i)
          options.clipToLensClip[i][i] = 1;
        memcpy(options.cameraPos, camera.position.data(), 12);
        memcpy(options.cameraUp, camera.up.data(), 12);
        memcpy(options.cameraRight, camera.right.data(), 12);
        memcpy(options.cameraFwd, camera.forward.data(), 12);
        options.cameraNear = camera.nearZ;
        options.cameraFar = camera.farZ;
        options.cameraFOV = camera.verticalFov;
        options.cameraAspectRatio = camera.aspect;
        options.depthInverted = camera.invertedDepth;

        options.jitterOffset[0] = 2.f * camera.jitterX / s.config.guides[eye].width;
        options.jitterOffset[1] = -2.f * camera.jitterY / s.config.guides[eye].height;
        options.mvecScale[0] = options.mvecScale[1] = 1;
        options.multiFrameCount = generated;
        options.multiFrameIndex = generatedIndex;
        options.cameraMotionIncluded = true;
        options.reset = reset;
        options.motionVectorsInvalidValue = 65504.f;
        const auto color = s.config.color[eye], guides = s.config.guides[eye];
        options.backbufferSubrectSize = options.hudLessSubrectSize =
            options.outputInterpSubrectSize = {color.width, color.height};
        options.depthSubrectSize =
            options.mvecsSubrectSize = {guides.width, guides.height};
        NVSDK_NGX_D3D12_DLSSG_Eval_Params resources{};
        resources.pBackbuffer = resources.pHudless =
            s.transport->private_image(eye * 3);
        resources.pDepth = s.transport->private_image(eye * 3 + 1);
        resources.pMVecs = s.transport->private_image(eye * 3 + 2);
        resources.pOutputInterpFrame =
            s.transport->private_image(6 + (generatedIndex - 1) * 2 + eye);
        resources.pOutputDisableInterpolation = s.disable[eye].Get();
        s.params[eye]->Set(NVSDK_NGX_DLSSG_Parameter_BackbufferFrameID,
                           pair.sequence);
        transition(commands, s.disable[eye].Get(), D3D12_RESOURCE_STATE_COMMON,
                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const auto evaluated = NGX_D3D12_EVALUATE_DLSSG(
            commands, s.handles[eye], s.params[eye], &resources, &options);
        s.status.result = uint32_t(evaluated);
        ngx(evaluated, "FG evaluate eye");
        transition(commands, s.disable[eye].Get(),
                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        commands->CopyBufferRegion(s.disableReadback.Get(),
                                   ((generatedIndex - 1) * 2 + eye) * 4,
                                   s.disable[eye].Get(), 0, 4);
        transition(commands, s.disable[eye].Get(),
                   D3D12_RESOURCE_STATE_COPY_SOURCE,
                   D3D12_RESOURCE_STATE_COMMON);
      }

    std::vector<ID3D11Texture2D *> outputs;
    for (auto &phase : s.output)
      for (auto &eye : phase)
        outputs.push_back(eye.Get());
    s.transport->download_async(outputs);
    s.pendingReset=reset;s.pendingSequence=pair.sequence;s.pendingEpoch=pair.epoch;s.pending=true;
    return Result::Pending;
  } catch (const std::exception &e) {
    s.history = false;s.status.fault = true;s.status.reason = e.what();
    return Result::Fault;
  }
}
DlssFrameGeneration::Result DlssFrameGeneration::poll(bool wait){
  auto& s=*state_;
  require(s.owner==GetCurrentThreadId(),"FG completion owner thread");
  if(s.status.fault)return Result::Fault;
  require(s.pending,"FG completion without pending evaluation");
  try{
    if(!s.transport->poll_download(wait))return Result::Pending;
    s.pending=false;const bool reset=s.pendingReset;
    const auto generated=s.status.effectiveMultiplier-1;
    D3D12_RANGE range{0, SIZE_T(generated) * 8};
    void *bits = nullptr;
    check(s.disableReadback->Map(0, &range, &bits), "FG disable hint readback");
    bool disabled = false;
    for (unsigned i = 0; i < generated * 2; ++i)
      disabled |= static_cast<const unsigned char *>(bits)[i * 4] != 0;
    const D3D12_RANGE empty{};
    s.disableReadback->Unmap(0, &empty);
    ++s.status.evaluatedPairs;
    s.status.resetPairs += reset;
    s.sequence = s.pendingSequence;
    s.epoch = s.pendingEpoch;
    s.history = true;
    if (reset || disabled) {
      if (s.config.debug)
        s.transport->validate_debug_messages();
      s.status.reason = reset ? "Real stereo: FG history reset"
                              : "Real stereo: SDK disabled interpolation";
      return Result::RealStereoRequired;
    }
    if (s.config.debug)
      s.transport->validate_debug_messages();
    s.outputsValid = true;
    ++s.status.generatedPairs;
    s.status.reason = "Generated stereo pair; presentation scheduler required";
    return Result::Generated;
  } catch (const std::exception &e) {
    s.history = false;
    s.status.fault = true;
    s.status.reason = e.what();
    return Result::Fault;
  }
}
ID3D11Texture2D *DlssFrameGeneration::output(UINT eye,
                                             UINT generatedIndex) const {
  require(eye < 2, "FG eye index");
  if (!state_->outputsValid)
    return nullptr;
  require(generatedIndex >= 1 && generatedIndex <= state_->output.size(),
          "FG generated index");
  return state_->output[generatedIndex - 1][eye].Get();
}
DlssFrameGeneration::Status DlssFrameGeneration::status() const {
  return state_->status;
}
ID3D11Texture2D* DlssFrameGeneration::capture_target(UINT eye,UINT kind)const{
  require(eye<2&&kind<2,"FG capture target index");
  return state_->config.directShared&&state_->status.effectiveMultiplier>1
      ?state_->transport->shared_image11(eye*3+kind):nullptr;
}
}
