#pragma once
#include "src/renderer/shared/vr_math.h"
#include <d3d11.h>
#include <filesystem>
#include <memory>
#include <string>

namespace p5rvr {

class DlssFrameGeneration {
public:
  struct Camera {

    std::array<float, 16> projection{}, inverseProjection{}, clipToPrevious{},
        previousToClip{};
    std::array<float, 3> position{}, up{0, 1, 0}, right{1, 0, 0},
        forward{0, 0, 1};
    float nearZ{.1f}, farZ{100}, verticalFov{1.5707963f}, aspect{1};

    float jitterX{}, jitterY{};
    bool invertedDepth{};
  };
  struct Eye {
    ID3D11Texture2D *color{}, *depth{}, *motion{};
    Camera camera;
  };
  struct Pair {
    std::array<Eye, 2> eyes;

    uint64_t sequence{}, epoch{}, motionFromSequence{};
    bool reset{}, worldOnly{}, motionValid{};

    float frameTimeMs{};
  };
  struct Config {
    std::array<Extent, 2> color{}, guides{};
    bool debug{}, gpuChain{};
    uint32_t requestedMultiplier{2};
    bool directShared{};
  };
  enum class Result { Generated, RealStereoRequired, Fault, Pending };
  struct Status {
    uint64_t evaluatedPairs{}, generatedPairs{}, resetPairs{};
    bool fault{};
    uint32_t result{};
    uint32_t requestedMultiplier{2}, supportedMultiplier{1},
        effectiveMultiplier{1};
    std::string reason;
  };
  DlssFrameGeneration(ID3D11Device *, Config,
                      const std::filesystem::path &runtime,
                      const std::filesystem::path &logs);
  ~DlssFrameGeneration();
  DlssFrameGeneration(const DlssFrameGeneration &) = delete;
  DlssFrameGeneration &operator=(const DlssFrameGeneration &) = delete;

  Result evaluate(const Pair &);

  Result enqueue(const Pair &);
  Result poll(bool wait = false);

  ID3D11Texture2D *output(UINT eye, UINT generatedIndex = 1) const;

  ID3D11Texture2D *capture_target(UINT eye, UINT kind) const;
  Status status() const;

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
