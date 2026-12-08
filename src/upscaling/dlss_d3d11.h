#pragma once
#include "src/renderer/shared/vr_math.h"
#include <d3d11.h>
#include <filesystem>
#include <memory>
#include <string>

namespace p5rvr {

class DlssD3D11 {
public:
  enum class Quality { Quality, Balanced, Performance, UltraPerformance, DLAA };
  enum class Preset { Default, J, K, L, M };
  struct Options {
    Quality quality{Quality::Quality};
    Preset preset{Preset::Default};
    bool hdr{}, depthInverted{}, autoExposure{true};
    bool operator==(const Options &) const = default;
  };
  struct Optimal {
    Extent render{}, minimum{}, maximum{}, output{};
  };
  struct Frame {
    ID3D11Texture2D *color{}, *depth{}, *motion{}, *output{}, *exposure{},
        *biasCurrentColor{};
    uint64_t sequence{}, historyEpoch{};
    float jitterX{}, jitterY{}, frameTimeMs{}, preExposure{1}, exposureScale{1};
    bool reset{};
  };
  struct Status {
    bool supported{}, configured{}, draining{}, fault{};
    uint32_t result{};
    std::string reason;
    uint64_t generation{}, evaluations[2]{}, resets[2]{};
  };
  DlssD3D11();
  ~DlssD3D11();
  DlssD3D11(const DlssD3D11 &) = delete;
  DlssD3D11 &operator=(const DlssD3D11 &) = delete;
  bool initialize(ID3D11Device *, const std::filesystem::path &runtimeDirectory,
                  const std::filesystem::path &logDirectory);
  Optimal optimal(Extent output, Quality);

  bool configure(const std::array<Extent, 2> &output, Options);

  bool evaluate(UINT eye, const Frame &);
  bool poll();
  void request_shutdown();
  bool shutdown();
  Status status() const;
  Optimal dimensions(UINT eye) const;
  static const char *name(Quality);
  static std::array<float, 2> jitter(uint64_t sequence, UINT phases);

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
