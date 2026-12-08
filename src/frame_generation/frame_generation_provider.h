#pragma once
#include "src/frame_generation/dlss_frame_generation.h"
#include "src/frame_generation/frame_generation_backend.h"
#ifdef P5R_FSR_FRAME_GENERATION
#include "src/frame_generation/fsr_frame_generation.h"
#endif
#include <stdexcept>
#include <type_traits>
namespace p5rvr {

class FrameGenerationProvider {
  std::unique_ptr<DlssFrameGeneration> dlss_;
#ifdef P5R_FSR_FRAME_GENERATION
  std::unique_ptr<FsrFrameGeneration> fsr_;
#endif
  template <class F> decltype(auto) call(F &&f) const {
#ifdef P5R_FSR_FRAME_GENERATION
    if (fsr_)
      return f(*fsr_);
#endif
    return f(*dlss_);
  }

public:
  FrameGenerationProvider(ID3D11Device *device,
                          DlssFrameGeneration::Config config,
                          const std::filesystem::path &runtime,
                          const std::filesystem::path &logs,
                          FrameGenerationBackend backend,
                          uint64_t historyBudget = 0) {
    if (backend == FrameGenerationBackend::DLSS)
      dlss_ =
          std::make_unique<DlssFrameGeneration>(device, config, runtime, logs);
    else {
#ifdef P5R_FSR_FRAME_GENERATION
      fsr_ = std::make_unique<FsrFrameGeneration>(device, config, runtime, logs,
                                                  historyBudget);
#else
      throw std::invalid_argument(
          "AMD FG provider is not built into this diagnostic image");
#endif
    }
  }
  auto evaluate(const DlssFrameGeneration::Pair &pair) {
    return call([&](auto &p) { return p.evaluate(pair); });
  }
  auto enqueue(const DlssFrameGeneration::Pair &pair) {
    return call([&](auto &p) { return p.enqueue(pair); });
  }
  auto poll(bool wait = false) {
    return call([&](auto &p) { return p.poll(wait); });
  }
  auto output(UINT eye, UINT index = 1) const {
    return call([&](auto &p) { return p.output(eye, index); });
  }
  auto capture_target(UINT eye, UINT kind) const {
    return call([&](auto &p) { return p.capture_target(eye, kind); });
  }
  auto status() const {
    return call([](auto &p) { return p.status(); });
  }
  uint64_t memory_bytes() const {
#ifdef P5R_FSR_FRAME_GENERATION
    if (fsr_)
      return fsr_->memory_bytes();
#endif
    return 0;
  }
};
}
