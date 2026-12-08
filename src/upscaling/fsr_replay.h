#pragma once
#include "src/upscaling/fsr_d3d11.h"
#include "src/renderer/shared/frame_replay.h"
#include "src/renderer/shared/temporal_history.h"
#include "src/renderer/shared/texture_blit.h"
namespace p5rvr {
class FsrReplay {
public:
    struct Clip {float nearZ{.1f},farZ{1000},unitsPerMeter{1};};
    explicit FsrReplay(ID3D11Device*);
    Extent input_dimensions(Extent,FsrD3D11::Options);
    bool render(FrameReplay&,ID3D11DeviceContext*,UINT eye,const gfd::Rows&,ID3D11Texture2D*,Fov,const gfd::Rows& hud,TemporalHistory::Source,float frameTimeMs,Clip,bool compositeUi=true,const FrameReplay::TemporalView* fgTemporal=nullptr);
    FsrD3D11::Status status()const{auto value=provider_.status();if(awaitingWorldSize_)value.reason="World resize pending; native tracked stereo";if(!resourceFailure_.empty())value.reason=resourceFailure_;return value;}
    bool shutdown();void invalidate_history(){history_.invalidate();}
    void invalidate_eye_history(UINT eye){history_.invalidate(eye);}
    void set_fused_composite(bool enabled)noexcept{fusedComposite_=enabled;}

private:
    bool fusedComposite_{},awaitingWorldSize_{};
    uint64_t nextResourceAttempt_{};std::string resourceFailure_;
    struct Evaluation;static bool reconstruct(void*,ID3D11DeviceContext*,UINT,const FrameReplay::TemporalInputs&,ID3D11Texture2D*);
    Microsoft::WRL::ComPtr<ID3D11Device> device_;FsrD3D11 provider_;FsrD3D11::Options options_;TemporalHistory history_;TextureBlit blit_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,2> resolved_;Microsoft::WRL::ComPtr<ID3D11Texture2D> input_,composite_;Microsoft::WRL::ComPtr<ID3D11Query> fence_;bool pending_{};Extent inputExtent_{},outputExtent_{};
};
}
