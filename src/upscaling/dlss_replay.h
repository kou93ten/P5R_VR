#pragma once
#include "src/upscaling/dlss_d3d11.h"
#include "src/renderer/shared/frame_replay.h"
#include "src/renderer/shared/temporal_history.h"
#include "src/renderer/shared/texture_blit.h"
namespace p5rvr {

class DlssReplay {
public:
  DlssReplay(ID3D11Device *, const std::filesystem::path &runtime,
             const std::filesystem::path &logs);
  bool render(FrameReplay &, ID3D11DeviceContext *, UINT eye,
              const gfd::Rows &delta, ID3D11Texture2D *output, const Fov &,
              const gfd::Rows &hud, TemporalHistory::Source source,
              float frameTimeMs,bool compositeUi=true,
              const FrameReplay::TemporalView* fgTemporal=nullptr);
  DlssD3D11::Optimal input_dimensions(Extent output,DlssD3D11::Options options){options_=options;if(!optimal_.render.width||optimal_.output.width!=output.width||optimal_.output.height!=output.height||optimalQuality_!=options.quality){optimal_=provider_.optimal(output,options.quality);optimalQuality_=options.quality;}return optimal_;}
  DlssD3D11::Status status()const{auto value=provider_.status();if(awaitingWorldSize_)value.reason="World resize pending; native tracked stereo";if(!resourceFailure_.empty())value.reason=resourceFailure_;return value;}
  struct InputCopies {uint64_t submitted{},skipped{};};
  InputCopies input_copies()const noexcept{return inputCopies_;}
  bool shutdown();
  void invalidate_history(){history_.invalidate();}
  void invalidate_eye_history(UINT eye){history_.invalidate(eye);}

    void set_fused_composite(bool enabled)noexcept{fusedComposite_=enabled;}

private:
  InputCopies inputCopies_;
  bool fusedComposite_{},awaitingWorldSize_{};
  uint64_t nextResourceAttempt_{};
  std::string resourceFailure_;
  struct Evaluation;
  static bool reconstruct(void *, ID3D11DeviceContext *, UINT,
                          const FrameReplay::TemporalInputs &,
                          ID3D11Texture2D *);
  Microsoft::WRL::ComPtr<ID3D11Device> device_;
  std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 2> resolved_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> typedColor_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> composited_;
  Microsoft::WRL::ComPtr<ID3D11Query> compositeFence_;
  bool compositePending_{};
  std::unique_ptr<TextureBlit> composite_;
  DlssD3D11 provider_;
  TemporalHistory history_;
  Extent extent_{},inputExtent_{};
  DlssD3D11::Options options_{DlssD3D11::Quality::DLAA};
  DlssD3D11::Optimal optimal_{};
  DlssD3D11::Quality optimalQuality_{DlssD3D11::Quality::DLAA};
};
}
