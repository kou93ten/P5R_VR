#include "src/upscaling/dlss_d3d11.h"
#include "src/renderer/shared/device_identity_cache.h"
#include <cmath>
#include <d3d11_1.h>
#include <deque>
#include <mutex>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_d3d.h>
#include <set>
#include <softpub.h>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <wintrust.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool good, const char *why) {
  if (!good)
    throw std::runtime_error(why);
}
void check(HRESULT hr, const char *why) { require(SUCCEEDED(hr), why); }
void NVSDK_CONV discard_log(const char *, NVSDK_NGX_Logging_Level,
                            NVSDK_NGX_Feature) {}
std::mutex registryMutex;
std::set<ID3D11Device *> registered;
NVSDK_NGX_PerfQuality_Value quality(DlssD3D11::Quality q) {
  switch (q) {
  case DlssD3D11::Quality::Quality:
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
  case DlssD3D11::Quality::Balanced:
    return NVSDK_NGX_PerfQuality_Value_Balanced;
  case DlssD3D11::Quality::Performance:
    return NVSDK_NGX_PerfQuality_Value_MaxPerf;
  case DlssD3D11::Quality::UltraPerformance:
    return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
  case DlssD3D11::Quality::DLAA:
    return NVSDK_NGX_PerfQuality_Value_DLAA;
  }
  throw std::invalid_argument("DLSS quality");
}
NVSDK_NGX_DLSS_Hint_Render_Preset preset(DlssD3D11::Preset p) {
  switch (p) {
  case DlssD3D11::Preset::Default:
    return NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
  case DlssD3D11::Preset::J:
    return NVSDK_NGX_DLSS_Hint_Render_Preset_J;
  case DlssD3D11::Preset::K:
    return NVSDK_NGX_DLSS_Hint_Render_Preset_K;
  case DlssD3D11::Preset::L:
    return NVSDK_NGX_DLSS_Hint_Render_Preset_L;
  case DlssD3D11::Preset::M:
    return NVSDK_NGX_DLSS_Hint_Render_Preset_M;
  }
  throw std::invalid_argument("DLSS model preset");
}
bool same(Extent a, Extent b) {
  return a.width == b.width && a.height == b.height;
}
void extent(Extent size) {
  require(size.width && size.height &&
              size.width <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
              size.height <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION,
          "DLSS extent");
}
void signed_runtime(const std::filesystem::path &path) {
  WINTRUST_FILE_INFO file{sizeof(file)};
  file.pcwszFilePath = path.c_str();
  WINTRUST_DATA data{sizeof(data)};
  data.dwUIChoice = WTD_UI_NONE;
  data.fdwRevocationChecks = WTD_REVOKE_NONE;
  data.dwUnionChoice = WTD_CHOICE_FILE;
  data.pFile = &file;
  data.dwStateAction = WTD_STATEACTION_VERIFY;
  data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  const auto result = WinVerifyTrust(nullptr, &action, &data);
  data.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(nullptr, &action, &data);
  require(result == ERROR_SUCCESS, "DLSS runtime signature validation failed");
}
struct ContextScope {
  ID3D11DeviceContext1 *context;
  ComPtr<ID3DDeviceContextState> previous;
  ContextScope(ID3D11DeviceContext1 *c, ID3DDeviceContextState *privateState)
      : context(c) {
    context->SwapDeviceContextState(privateState, &previous);
  }
  ~ContextScope() {
    context->ClearState();
    context->SwapDeviceContextState(previous.Get(), nullptr);
  }
};
}
struct DlssD3D11::State {
  DWORD owner{GetCurrentThreadId()};
  struct RuntimeLease {HMODULE handle{};~RuntimeLease(){if(handle)FreeLibrary(handle);}void reset(){if(handle)FreeLibrary(handle);handle=nullptr;}} runtime;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext1> context;
  ComPtr<ID3DDeviceContextState> privateState;
  DeviceIdentityCache deviceIdentities;
  bool initialized{}, registered{};
  Status status;
  Options options;
  NVSDK_NGX_Parameter *capabilities{};
  struct Eye {
    NVSDK_NGX_Parameter *parameters{};
    NVSDK_NGX_Handle *handle{};
    Optimal size;
    uint64_t sequence{}, epoch{};
  };
  std::array<Eye, 2> eyes;
  struct Pending {
    ComPtr<ID3D11Query> fence;
    std::vector<ComPtr<ID3D11Texture2D>> textures;
  };
  std::deque<Pending> pending;
  void thread() const {
    require(GetCurrentThreadId() == owner,
            "DLSS immediate owner thread mismatch");
  }
  bool result(NVSDK_NGX_Result value, const char *where) {
    status.result = uint32_t(value);
    if (NVSDK_NGX_SUCCEED(value))
      return true;
    std::ostringstream message;
    message << where << " NGX=0x" << std::hex << status.result;
    status.reason = message.str();
    return false;
  }
  void ngx(NVSDK_NGX_Result value, const char *where) {
    if (!result(value, where))
      throw std::runtime_error(status.reason);
  }
  void release_eyes() {
    for (auto &eye : eyes) {
      if (eye.handle) {
        NVSDK_NGX_D3D11_ReleaseFeature(eye.handle);
        eye.handle = nullptr;
      }
      if (eye.parameters) {
        NVSDK_NGX_D3D11_DestroyParameters(eye.parameters);
        eye.parameters = nullptr;
      }
      eye.sequence = eye.epoch = 0;
    }
    status.configured = false;
  }
  ComPtr<ID3D11Query>
  begin_submission(std::vector<ComPtr<ID3D11Texture2D>> textures = {}) {
    ComPtr<ID3D11Query> fence;
    const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
    check(device->CreateQuery(&desc, &fence), "DLSS retirement fence");
    pending.push_back({fence, std::move(textures)});
    return fence;
  }
  D3D11_TEXTURE2D_DESC texture(ID3D11Texture2D *value, Extent expected,
                               UINT flags) {
    require(value, "DLSS missing texture");
    ComPtr<ID3D11Device> actual;
    value->GetDevice(&actual);
    require(deviceIdentities.same(actual.Get(), device.Get()), "DLSS foreign texture device");
    D3D11_TEXTURE2D_DESC desc{};
    value->GetDesc(&desc);
    require(desc.Width == expected.width && desc.Height == expected.height &&
                desc.MipLevels == 1 && desc.ArraySize == 1 &&
                desc.SampleDesc.Count == 1 &&
                desc.Usage == D3D11_USAGE_DEFAULT &&
                (desc.BindFlags & flags) == flags && !desc.CPUAccessFlags,
            "DLSS texture shape/access");
    return desc;
  }
};
DlssD3D11::DlssD3D11() : state_(std::make_unique<State>()) {}
DlssD3D11::~DlssD3D11() {
  if (!state_)
    return;
  if (GetCurrentThreadId() != state_->owner || !state_->pending.empty()) {
    state_.release();
    return;
  }
  try {
    shutdown();
  } catch (...) {
    state_.release();
  }
}
bool DlssD3D11::initialize(ID3D11Device *device,
                           const std::filesystem::path &runtimeDirectory,
                           const std::filesystem::path &logDirectory) {
  auto &s = *state_;
  s.thread();
  require(!s.device && device, "DLSS initialization identity");
  s.status = {};
  s.device = device;
  try {
    require(!(device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED),
            "DLSS needs a multithread-capable device");
    const auto runtime = std::filesystem::canonical(runtimeDirectory);
    require(runtime.is_absolute(), "DLSS runtime directory");
    const auto library=runtime/L"nvngx_dlss.dll";
    signed_runtime(library);

    s.runtime.handle=LoadLibraryExW(library.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    check(s.runtime.handle?S_OK:HRESULT_FROM_WIN32(GetLastError()),"Load signed DLSS runtime");
    std::filesystem::create_directories(logDirectory);
    const auto logs = std::filesystem::canonical(logDirectory);
    {
      std::lock_guard lock(registryMutex);
      require(!registered.contains(device),
              "DLSS provider already owns this device");
      registered.insert(device);
      s.registered = true;
    }
    ComPtr<ID3D11DeviceContext> immediate;
    device->GetImmediateContext(&immediate);
    check(immediate.As(&s.context), "DLSS Context1");
    ComPtr<ID3D11Device1> device1;
    check(device->QueryInterface(IID_PPV_ARGS(&device1)), "DLSS Device1");
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                        D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL chosen{};
    check(device1->CreateDeviceContextState(0, levels, 2, D3D11_SDK_VERSION,
                                            __uuidof(ID3D11Device), &chosen,
                                            &s.privateState),
          "DLSS isolated native context state");
    const wchar_t *paths[] = {runtime.c_str()};
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo = {paths, 1};
    info.LoggingInfo.LoggingCallback = &discard_log;
    info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
    info.LoggingInfo.DisableOtherLoggingSinks = true;

    if (!s.result(NVSDK_NGX_D3D11_Init_with_ProjectID(
                      "68ef3f59-989d-45b4-99f2-713be630935a",
                      NVSDK_NGX_ENGINE_TYPE_CUSTOM, "0.11.2", logs.c_str(),
                      device, &info),
                  "Initialize NGX DX11"))
      return false;
    s.initialized = true;
    if (!s.result(NVSDK_NGX_D3D11_GetCapabilityParameters(&s.capabilities),
                  "Query DLSS capabilities"))
      return false;
    int available{};
    if (!s.result(s.capabilities->Get(
                      NVSDK_NGX_Parameter_SuperSampling_Available, &available),
                  "Query DLSS support") ||
        !available) {
      s.status.reason =
          "DLSS Super Resolution unavailable on this device/driver";
      return false;
    }
    void* optimalCallback{};s.capabilities->Get(NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback,&optimalCallback);
    if(!optimalCallback){
      NVSDK_NGX_D3D11_DestroyParameters(s.capabilities);s.capabilities=nullptr;
      if(!s.result(NVSDK_NGX_D3D11_GetCapabilityParameters(&s.capabilities),"Refresh DLSS capabilities"))return false;
      s.capabilities->Get(NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback,&optimalCallback);
      if(!optimalCallback){s.status.reason="DLSS optimal-settings callback not ready; retry initialization";return false;}
    }
    s.status.supported = true;
    s.status.reason = "DLSS Super Resolution available (native DX11)";
    return true;
  } catch (const std::exception &error) {
    s.status.reason = error.what();
    return false;
  }
}
DlssD3D11::Optimal DlssD3D11::optimal(Extent output, Quality mode) {
  auto &s = *state_;
  s.thread();
  require(s.status.supported && !s.status.draining && !s.status.fault,
          "DLSS provider unavailable");
  extent(output);
  Optimal result;
  result.output = output;
  float unusedSharpness{};
  if(!s.result(NGX_DLSS_GET_OPTIMAL_SETTINGS(
            s.capabilities, output.width, output.height, quality(mode),
            &result.render.width, &result.render.height, &result.maximum.width,
            &result.maximum.height, &result.minimum.width,
            &result.minimum.height, &unusedSharpness),
        "DLSS optimal input extent")){s.status.fault=true;throw std::runtime_error(s.status.reason);}
  extent(result.render);
  require(result.render.width <= output.width &&
              result.render.height <= output.height,
          "DLSS invalid recommended input extent");
  return result;
}
bool DlssD3D11::configure(const std::array<Extent, 2> &output,
                          Options options) {
  auto &s = *state_;
  s.thread();
  require(s.status.supported && !s.status.draining && !s.status.fault,
          "DLSS configuration unavailable");
  (void)preset(options.preset);
  if (s.status.configured && options == s.options &&
      same(output[0], s.eyes[0].size.output) &&
      same(output[1], s.eyes[1].size.output))
    return true;
  if (!poll())
    return false;
  std::array<Optimal, 2> sizes{optimal(output[0], options.quality),
                               optimal(output[1], options.quality)};
  ContextScope guard(s.context.Get(), s.privateState.Get());
  s.release_eyes();
  s.options = options;
  auto fence = s.begin_submission();
  struct End {
    State &s;
    ID3D11Query *fence;
    ~End() { s.context->End(fence); }
  } end{s, fence.Get()};
  try {
    for (UINT i = 0; i < 2; ++i) {
      auto &eye = s.eyes[i];
      eye.size = sizes[i];
      s.ngx(NVSDK_NGX_D3D11_AllocateParameters(&eye.parameters),
            "Allocate eye parameters");
      const auto selected = preset(options.preset);
      for (const auto *key :
           {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA,
            NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
            NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced,
            NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
            NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance})
        eye.parameters->Set(key, int(selected));
      NVSDK_NGX_DLSS_Create_Params create{};
      create.Feature.InWidth = eye.size.render.width;
      create.Feature.InHeight = eye.size.render.height;
      create.Feature.InTargetWidth = output[i].width;
      create.Feature.InTargetHeight = output[i].height;
      create.Feature.InPerfQualityValue = quality(options.quality);
      create.InFeatureCreateFlags =
          NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
          (options.hdr ? NVSDK_NGX_DLSS_Feature_Flags_IsHDR : 0) |
          (options.depthInverted ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted
                                 : 0) |
          (options.autoExposure ? NVSDK_NGX_DLSS_Feature_Flags_AutoExposure
                                : 0);
      s.ngx(NGX_D3D11_CREATE_DLSS_EXT(s.context.Get(), &eye.handle,
                                      eye.parameters, &create),
            "Create independent DLSS eye");
      require(eye.handle, "DLSS empty eye handle");
    }
    require(s.eyes[0].handle != s.eyes[1].handle,
            "DLSS returned a shared stereo history handle");
    s.status.configured = true;
    ++s.status.generation;
    s.status.reason = "Independent native DX11 DLSS eyes ready";
    return true;
  } catch (const std::exception &error) {
    s.status.fault = true;
    s.status.reason = error.what();
    return false;
  }
}
bool DlssD3D11::evaluate(UINT index, const Frame &frame) {
  auto &s = *state_;
  s.thread();
  require(index < 2 && s.status.configured && !s.status.draining &&
              !s.status.fault,
          "DLSS evaluation unavailable");
  auto &eye = s.eyes[index];
  require(frame.sequence > eye.sequence && std::isfinite(frame.jitterX) &&
              std::isfinite(frame.jitterY) && std::abs(frame.jitterX) <= 1 &&
              std::abs(frame.jitterY) <= 1 &&
              std::isfinite(frame.frameTimeMs) && frame.frameTimeMs > 0 &&
              std::isfinite(frame.preExposure) && frame.preExposure > 0 &&
              std::isfinite(frame.exposureScale) && frame.exposureScale > 0,
          "DLSS temporal frame metadata");
  const auto color = s.texture(frame.color, eye.size.render,
                               D3D11_BIND_SHADER_RESOURCE),
             depth = s.texture(frame.depth, eye.size.render,
                               D3D11_BIND_SHADER_RESOURCE),
             motion = s.texture(frame.motion, eye.size.render,
                                D3D11_BIND_SHADER_RESOURCE),
             output = s.texture(frame.output, eye.size.output,
                                D3D11_BIND_UNORDERED_ACCESS);
  require((color.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
           color.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
           color.Format == DXGI_FORMAT_R11G11B10_FLOAT) &&
              depth.Format == DXGI_FORMAT_R32_FLOAT &&
              (motion.Format == DXGI_FORMAT_R16G16_FLOAT ||
               motion.Format == DXGI_FORMAT_R32G32_FLOAT) &&
              (output.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
               output.Format == DXGI_FORMAT_R16G16B16A16_FLOAT),
          "DLSS color/depth/motion/output formats");
  require(frame.color != frame.output && frame.depth != frame.output &&
              frame.motion != frame.output,
          "DLSS output aliases input");
  std::vector<ComPtr<ID3D11Texture2D>> textures{frame.color, frame.depth,
                                                frame.motion, frame.output};
  if (frame.exposure) {
    const auto desc =
        s.texture(frame.exposure, {1, 1}, D3D11_BIND_SHADER_RESOURCE);
    require(desc.Format == DXGI_FORMAT_R32_FLOAT, "DLSS exposure format");
    textures.emplace_back(frame.exposure);
  }
  if (frame.biasCurrentColor) {
    const auto desc = s.texture(frame.biasCurrentColor, eye.size.render,
                                D3D11_BIND_SHADER_RESOURCE);
    require(desc.Format == DXGI_FORMAT_R8_UNORM, "DLSS history bias format");
    textures.emplace_back(frame.biasCurrentColor);
  }
  poll();
  if (s.pending.size() >= 4) {
    s.status.reason = "DLSS GPU retirement backpressure";
    return false;
  }
  auto fence = s.begin_submission(std::move(textures));
  ContextScope guard(s.context.Get(), s.privateState.Get());
  struct End {
    State &s;
    ID3D11Query *fence;
    ~End() { s.context->End(fence); }
  } end{s, fence.Get()};
  const bool reset =
      frame.reset || !eye.sequence || eye.epoch != frame.historyEpoch;
  NVSDK_NGX_D3D11_DLSS_Eval_Params values{};
  values.Feature.pInColor = frame.color;
  values.Feature.pInOutput = frame.output;
  values.pInDepth = frame.depth;
  values.pInMotionVectors = frame.motion;
  values.pInExposureTexture = frame.exposure;
  values.pInBiasCurrentColorMask = frame.biasCurrentColor;
  values.InRenderSubrectDimensions = {eye.size.render.width,
                                      eye.size.render.height};
  values.InJitterOffsetX = frame.jitterX;
  values.InJitterOffsetY = frame.jitterY;
  values.InReset = reset;
  values.InMVScaleX = values.InMVScaleY = 1;
  values.InPreExposure = frame.preExposure;
  values.InExposureScale = frame.exposureScale;
  values.InFrameTimeDeltaInMsec = frame.frameTimeMs;
  if (!s.result(NGX_D3D11_EVALUATE_DLSS_EXT(s.context.Get(), eye.handle,
                                            eye.parameters, &values),
                "Evaluate DLSS eye")) {
    s.status.fault = true;
    return false;
  }
  eye.sequence = frame.sequence;
  eye.epoch = frame.historyEpoch;
  ++s.status.evaluations[index];
  s.status.resets[index] += reset;
  s.status.reason = "DLSS eye submitted";
  return true;
}
bool DlssD3D11::poll() {
  auto &s = *state_;
  s.thread();
  while (!s.pending.empty()) {
    const auto result =
        s.context->GetData(s.pending.front().fence.Get(), nullptr, 0,
                           D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (result == S_FALSE)
      break;
    if (FAILED(result)) {
      s.status.fault = true;
      s.status.reason = "DLSS GPU completion failed; resources retained";
      return false;
    }
    s.pending.pop_front();
  }
  return s.pending.empty();
}
void DlssD3D11::request_shutdown() {
  state_->thread();
  state_->status.draining = true;
}
bool DlssD3D11::shutdown() {
  auto &s = *state_;
  s.thread();
  s.status.draining = true;
  if (!poll())
    return false;
  s.release_eyes();
  if (s.capabilities) {
    NVSDK_NGX_D3D11_DestroyParameters(s.capabilities);
    s.capabilities = nullptr;
  }
  if (s.initialized) {
    NVSDK_NGX_D3D11_Shutdown1(s.device.Get());
    s.initialized = false;
  }
  if (s.registered) {
    std::lock_guard lock(registryMutex);
    registered.erase(s.device.Get());
    s.registered = false;
  }
  s.status.supported = false;
  s.privateState.Reset();
  s.context.Reset();
  s.device.Reset();
  s.runtime.reset();
  s.status.reason = "DLSS shut down after GPU retirement";
  return true;
}
DlssD3D11::Status DlssD3D11::status() const {
  state_->thread();
  return state_->status;
}
DlssD3D11::Optimal DlssD3D11::dimensions(UINT eye) const {
  state_->thread();
  require(eye < 2 && state_->status.configured,
          "DLSS eye dimensions unavailable");
  return state_->eyes[eye].size;
}
const char *DlssD3D11::name(Quality quality) {
  switch (quality) {
  case Quality::Quality:
    return "Quality";
  case Quality::Balanced:
    return "Balanced";
  case Quality::Performance:
    return "Performance";
  case Quality::UltraPerformance:
    return "UltraPerformance";
  case Quality::DLAA:
    return "DLAA";
  }
  return "Invalid";
}
std::array<float, 2> DlssD3D11::jitter(uint64_t sequence, UINT phases) {
  require(phases && phases <= 1024 && sequence,
          "DLSS jitter phase count/sequence");
  auto halton = [](UINT index, UINT base) {
    float result{}, fraction = 1;
    while (index) {
      fraction /= base;
      result += float(index % base) * fraction;
      index /= base;
    }
    return result;
  };
  const auto index = UINT((sequence - 1) % phases) + 1;
  return {halton(index, 2) - .5f, halton(index, 3) - .5f};
}
}
