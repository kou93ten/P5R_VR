#pragma once
#include "src/frame_generation/dlss_frame_generation.h"

namespace p5rvr {

class FsrFrameGeneration {
public:
  using Pair = DlssFrameGeneration::Pair;
  using Config = DlssFrameGeneration::Config;
  using Result = DlssFrameGeneration::Result;
  using Status = DlssFrameGeneration::Status;
  FsrFrameGeneration(ID3D11Device *, Config,
                     const std::filesystem::path &runtime,
                     const std::filesystem::path &logs,
                     uint64_t historyBudget = 0);
  ~FsrFrameGeneration();
  FsrFrameGeneration(const FsrFrameGeneration &) = delete;
  FsrFrameGeneration &operator=(const FsrFrameGeneration &) = delete;
  Result evaluate(const Pair &);
  Result enqueue(const Pair &);
  Result poll(bool wait = false);
  ID3D11Texture2D *output(UINT eye, UINT generatedIndex = 1) const;
  ID3D11Texture2D *capture_target(UINT eye, UINT kind) const;
  Status status() const;
  uint64_t memory_bytes() const;
  struct GpuTimings {
    std::array<double, 2> prepareMs{}, interpolateMs{};
    uint64_t samples{};
  };

  GpuTimings diagnostic_timings() const;

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
