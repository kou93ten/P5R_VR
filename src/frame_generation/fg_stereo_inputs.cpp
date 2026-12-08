#include "src/frame_generation/fg_stereo_inputs.h"
#include "src/renderer/shared/device_identity_cache.h"
#include "src/frame_generation/frame_generation_resource_error.h"
#include <stdexcept>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool value, const char *why) {
  if (!value)
    throw std::invalid_argument(why);
}
uint64_t size(Extent e, UINT pixel) {
  require(e.width && e.height &&
              e.width <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
              e.height <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION,
          "FG stereo input extent");
  return (uint64_t(e.width) * pixel + 255) / 256 * 256 * e.height;
}
}
struct FgStereoInputs::State {
  ComPtr<ID3D11Device> device;
  DeviceIdentityCache identities;
  Config config;
  uint64_t used{};
  DWORD owner{GetCurrentThreadId()};
  UINT mask{};
  bool failed{};
  DlssFrameGeneration::Pair current;
  struct Images {
    ComPtr<ID3D11Texture2D> color, depth, motion;
  };
  std::array<Images, 2> images;
  ComPtr<ID3D11Texture2D> create(Extent e, DXGI_FORMAT format) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = e.width;
    d.Height = e.height;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = format;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> output;
    const auto result=device->CreateTexture2D(&d, nullptr, &output);
    if(result==E_OUTOFMEMORY)throw FrameGenerationResourceUnavailable("FG private stereo input allocation");
    if (FAILED(result))
      throw std::runtime_error("FG private stereo input allocation");
    return output;
  }
  bool valid(ID3D11Texture2D *texture, Extent e, DXGI_FORMAT format,
             bool color) {
    if (!texture)
      return false;
    ComPtr<ID3D11Device> actual;
    texture->GetDevice(&actual);
    if (!identities.same(actual.Get(),device.Get()))
      return false;
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    const bool compatible =
        d.Format == format ||
        (color && (d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                   d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS));
    return compatible && d.Width == e.width && d.Height == e.height &&
           d.ArraySize == 1 && d.MipLevels == 1 && d.SampleDesc.Count == 1;
  }
};
FgStereoInputs::FgStereoInputs(ID3D11Device *device, Config config,CaptureTargets targets)
    : state_(std::make_unique<State>()) {
  require(device!=nullptr, "FG stereo input device");fg_resource_budget(config.budgetBytes!=0,"FG stereo input budget");
  auto &s = *state_;
  s.device = device;
  s.config = config;
  for (UINT eye = 0; eye < 2; ++eye)
    s.used += size(config.color[eye], 4) + size(config.guides[eye], 4) +
              size(config.guides[eye], 8);
  fg_resource_budget(s.used <= config.budgetBytes, "FG stereo input byte budget");
  for (UINT eye = 0; eye < 2; ++eye){
    if(targets[eye][0])require(s.valid(targets[eye][0],config.color[eye],DXGI_FORMAT_R8G8B8A8_UNORM,false),"FG retained color capture shape");
    if(targets[eye][1])require(s.valid(targets[eye][1],config.guides[eye],DXGI_FORMAT_R32_FLOAT,false),"FG retained depth capture shape");
    s.images[eye] = {targets[eye][0]?ComPtr<ID3D11Texture2D>(targets[eye][0]):s.create(config.color[eye],DXGI_FORMAT_R8G8B8A8_UNORM),
                     targets[eye][1]?ComPtr<ID3D11Texture2D>(targets[eye][1]):s.create(config.guides[eye],DXGI_FORMAT_R32_FLOAT),
                     s.create(config.guides[eye], DXGI_FORMAT_R32G32_FLOAT)};
  }
  require(s.images[0].color!=s.images[1].color&&s.images[0].depth!=s.images[1].depth,
          "FG capture eyes must not alias");
}
FgStereoInputs::~FgStereoInputs() = default;
void FgStereoInputs::begin(uint64_t sequence, uint64_t epoch,
                           uint64_t motionFrom, bool reset, bool encodedWorld,
                           bool verified, float frameTimeMs) {
  auto &s = *state_;
  require(s.owner == GetCurrentThreadId() && sequence,
          "FG stereo input begin owner/sequence");
  s.mask = 0;
  s.failed = false;
  s.current = {};
  s.current.sequence = sequence;
  s.current.epoch = epoch;
  s.current.motionFromSequence = motionFrom;
  s.current.reset = reset;
  s.current.worldOnly = encodedWorld;
  s.current.motionValid = verified;
  s.current.frameTimeMs = frameTimeMs;
}
bool FgStereoInputs::capture(ID3D11DeviceContext *context, UINT eye,
                             const DlssFrameGeneration::Eye &source) {
  auto &s = *state_;
  require(s.owner == GetCurrentThreadId() && context &&
              context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE,
          "FG stereo capture owner");
  if (eye >= 2 || !s.current.sequence || s.failed || (s.mask & (1u << eye))) {
    s.failed = true;
    s.mask = 0;
    return false;
  }
  ComPtr<ID3D11Device> actual;
  context->GetDevice(&actual);
  if (!s.identities.same(actual.Get(),s.device.Get()) ||
      !s.valid(source.color, s.config.color[eye], DXGI_FORMAT_R8G8B8A8_UNORM,
               true) ||
      !s.valid(source.depth, s.config.guides[eye], DXGI_FORMAT_R32_FLOAT,
               false) ||
      !s.valid(source.motion, s.config.guides[eye], DXGI_FORMAT_R32G32_FLOAT,
               false)) {
    s.failed = true;
    s.mask = 0;
    return false;
  }
  auto &target = s.images[eye];
  if(target.color.Get()!=source.color)context->CopyResource(target.color.Get(), source.color);
  if(target.depth.Get()!=source.depth)context->CopyResource(target.depth.Get(), source.depth);
  context->CopyResource(target.motion.Get(), source.motion);
  s.current.eyes[eye] = {target.color.Get(), target.depth.Get(),
                         target.motion.Get(), source.camera};
  s.mask |= 1u << eye;
  return true;
}
DlssFrameGeneration::Pair FgStereoInputs::pair() const {
  auto &s = *state_;
  require(s.owner == GetCurrentThreadId(), "FG stereo pair owner");
  auto result = s.current;
  if (s.failed || s.mask != 3)
    result.motionValid = false;
  return result;
}
uint64_t FgStereoInputs::bytes() const { return state_->used; }
}
