#pragma once
#include "src/frame_generation/dlss_frame_generation.h"
#include <memory>

namespace p5rvr {

class FgStereoInputs {
public:
  struct Config {
    std::array<Extent, 2> color{}, guides{};
    uint64_t budgetBytes{};
  };
  using CaptureTargets=std::array<std::array<ID3D11Texture2D*,2>,2>;

  FgStereoInputs(ID3D11Device *, Config, CaptureTargets = {});
  ~FgStereoInputs();
  FgStereoInputs(const FgStereoInputs &) = delete;
  FgStereoInputs &operator=(const FgStereoInputs &) = delete;

  void begin(uint64_t sequence, uint64_t epoch, uint64_t motionFromSequence,
             bool reset, bool encodedSdrWorldOnly, bool endpointMotionVerified,
             float frameTimeMs = 0);
  bool capture(ID3D11DeviceContext *, UINT eye,
               const DlssFrameGeneration::Eye &);
  DlssFrameGeneration::Pair pair() const;
  uint64_t bytes() const;

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
