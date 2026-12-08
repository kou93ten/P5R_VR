#pragma once
#include "src/frame_generation/fg_endpoint_store.h"
#include "src/frame_generation/fg_stereo_inputs.h"
#include "src/frame_generation/frame_generation_schedule.h"
#include "src/frame_generation/frame_generation_backend.h"
#include <filesystem>

namespace p5rvr {

class FgRenderSession {
public:
  using Endpoint=FrameGenerationSchedule::Endpoint;
  struct EndpointInspection {
    const DlssFrameGeneration::Pair& inputs;
    const FgEndpointStore::Batch& geometry;
    const std::array<gfd::Rows,2>& currentViewProjection;
    const std::array<gfd::Rows,2>& previousViewProjection;
    FrameGenerationBackend backend;
    int64_t imageTime{};
    std::array<std::array<float,2>,2> rasterJitter{};
  };
  using InspectEndpoint=void(*)(void*,ID3D11DeviceContext*,const EndpointInspection&);
  struct Config {
    DlssFrameGeneration::Config provider;
    uint64_t budgetBytes{};
    std::filesystem::path runtime,logs;
    bool asynchronous{};
    bool prefetch{true};
    bool batchGeometry{true};
    FrameGenerationBackend backend{FrameGenerationBackend::DLSS};

    InspectEndpoint inspectEndpoint{};
    void* inspectionUser{};
  };
  struct Scene {
    FrameReplay* graph{};
    uint64_t camera{},recording{},presentation{};
    gfd::Rows baseView{gfd::identity()},nativeHead{gfd::identity()};
    Pose anchor;
    float nearZ{},farZ{};

    bool frozenWorld{};
  };
  struct EyeRequest {
    UINT eye{};
    uint64_t motionRecording{},motionPresentation{};
    Endpoint endpoint;
    gfd::Rows delta{};
    FrameReplay::TemporalView fg;
    int64_t sourceInterval{};
  };

  using RenderReal=bool(*)(void*,const EyeRequest&,ID3D11Texture2D*);
  struct Status {
    uint64_t evaluated{},generated{},realPresentations{},generatedPresentations{},reusedRealPresentations{},bypassed{},epoch{};
    uint64_t cpuHistoryPages{},gpuHistoryPatches{},positionDispatches{};
    uint64_t repeatedPresentations{};
    int64_t sourceInterval{};
    int64_t deliveryInterval{};
    uint32_t multiplier{1},phase{};
    FrameGenerationSchedule::Work work{FrameGenerationSchedule::Work::Real};
    bool fault{},pending{},repeated{};
    std::string reason;
  };
  FgRenderSession(ID3D11Device*,Config);
  ~FgRenderSession();
  bool render_pair(ID3D11DeviceContext*,const Scene&,const Endpoint& current,
                   const std::optional<Endpoint>& future,void*,RenderReal);
  Endpoint rendered()const;

  bool select_real_fallback();
  ID3D11Texture2D* world(UINT eye)const;
  ID3D11Texture2D* real_alpha(UINT eye)const;
  void invalidate();
  Status status()const;
  DlssFrameGeneration::Status provider_status()const;
private:
  bool render_pair_async(ID3D11DeviceContext*,const Scene&,const Endpoint&,
                         const std::optional<Endpoint>&,void*,RenderReal);
  struct State;std::unique_ptr<State> state_;
};
}
