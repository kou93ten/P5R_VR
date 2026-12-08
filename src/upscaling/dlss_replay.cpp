#include "src/renderer/shared/gpu_phase_audit.h"
#include "src/upscaling/dlss_replay.h"
#include "src/upscaling/dlss_replay_images.h"
namespace p5rvr {
namespace {
void require(bool ok, const char *reason) {
  if (!ok)
    throw std::runtime_error(reason);
}
}
struct DlssReplay::Evaluation {
  DlssReplay *self{};
  TemporalHistory::Source source;
  TemporalHistory::Step step;
  gfd::Rows viewProjection;
  float jitterX{}, jitterY{}, frameTimeMs{};
  bool evaluated{};
};
DlssReplay::DlssReplay(ID3D11Device *device,
                       const std::filesystem::path &runtime,
                       const std::filesystem::path &logs)
    : device_(device) {
  require(device != nullptr, "DLSS replay device");
  composite_ = std::make_unique<TextureBlit>(device);
  provider_.initialize(device, runtime, logs);
}
bool DlssReplay::reconstruct(void *user, ID3D11DeviceContext *, UINT eye,
                             const FrameReplay::TemporalInputs &input,
                             ID3D11Texture2D *output) {
  auto &evaluation = *static_cast<Evaluation *>(user);
  auto &self = *evaluation.self;
  require(input.hudSeparated && input.color && input.depth && input.motion &&
              input.bias,
          "DLSS requires world-only temporal inputs");
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
  self.device_->GetImmediateContext(&context);
  D3D11_TEXTURE2D_DESC sourceDesc{};input.color->GetDesc(&sourceDesc);

  const bool directInput=sourceDesc.Format==DXGI_FORMAT_R8G8B8A8_UNORM&&
      sourceDesc.Width==self.inputExtent_.width&&sourceDesc.Height==self.inputExtent_.height&&
      sourceDesc.MipLevels==1&&sourceDesc.ArraySize==1&&sourceDesc.SampleDesc.Count==1&&
      !sourceDesc.SampleDesc.Quality&&sourceDesc.Usage==D3D11_USAGE_DEFAULT&&
      (sourceDesc.BindFlags&D3D11_BIND_SHADER_RESOURCE);
  if(directInput)++self.inputCopies_.skipped;
  else{++self.inputCopies_.submitted;if(sourceDesc.Width==self.inputExtent_.width&&sourceDesc.Height==self.inputExtent_.height)context->CopyResource(self.typedColor_.Get(),input.color);else self.composite_->render(context.Get(),input.color,self.typedColor_.Get(),DXGI_FORMAT_R8G8B8A8_UNORM);}
  DlssD3D11::Frame frame;
  frame.color = directInput?input.color:self.typedColor_.Get();
  frame.depth = input.depth;
  frame.motion = input.motion;
  frame.biasCurrentColor = input.bias;
  frame.output = self.resolved_[eye].Get();
  frame.sequence = evaluation.step.sequence;
  frame.historyEpoch = evaluation.step.epoch;
  frame.reset = evaluation.step.reset;

  const auto sdkJitter=reconstruction_jitter({evaluation.jitterX,evaluation.jitterY});
  frame.jitterX = sdkJitter[0];
  frame.jitterY = sdkJitter[1];
  frame.frameTimeMs = evaluation.frameTimeMs;
  gpu_phase::mark(context.Get(),"DLAA_evaluate");
  if (!vrperf::call("Upscaler / DLSS evaluate",[&]{return self.provider_.evaluate(eye, frame);}))
    return false;
  gpu_phase::mark(context.Get(),"DLAA_alpha_composite");

  D3D11_TEXTURE2D_DESC destination{};output->GetDesc(&destination);
  const bool direct=output!=input.color&&(destination.BindFlags&D3D11_BIND_RENDER_TARGET)&&(destination.Format==DXGI_FORMAT_R8G8B8A8_UNORM||destination.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS);
  auto* composed=direct?output:self.composited_.Get();
  if(self.fusedComposite_)self.composite_->render_rgb_alpha(context.Get(),frame.output,input.color,composed);
  else{
  if(self.inputExtent_.width==self.extent_.width&&self.inputExtent_.height==self.extent_.height)context->CopyResource(composed,input.color);
  else self.composite_->render(context.Get(),input.color,composed,DXGI_FORMAT_R8G8B8A8_UNORM);
  self.composite_->render(context.Get(), frame.output, composed,
                          DXGI_FORMAT_R8G8B8A8_UNORM, true);
  }
  if(!direct)context->CopyResource(output, self.composited_.Get());
  context->End(self.compositeFence_.Get());
  self.compositePending_=true;
  self.history_.commit(eye, evaluation.source, evaluation.viewProjection,
                       evaluation.step);
  evaluation.evaluated = true;
  return true;
}
bool DlssReplay::render(FrameReplay &graph, ID3D11DeviceContext *context,
                        UINT eye, const gfd::Rows &delta,
                        ID3D11Texture2D *output, const Fov &fov,
                        const gfd::Rows &hud, TemporalHistory::Source source,
                        float frameTimeMs,bool compositeUi,
                        const FrameReplay::TemporalView* fgTemporal) {
  require(eye < 2 && output && context, "DLSS replay eye");
  awaitingWorldSize_ = false;
  auto native = [&] {
    history_.invalidate(eye);
    graph.render_eye(context, eye, delta, output, &fov, &hud,nullptr,nullptr,nullptr,compositeUi,fgTemporal);
    return false;
  };
  if (!source.recording || !source.presentation || !source.camera)
    return native();
  if (!provider_.status().supported || provider_.status().fault ||
      !graph.temporal_inputs().hudSeparated)
    return native();
  D3D11_TEXTURE2D_DESC desc{};
  output->GetDesc(&desc);
  const Extent extent{desc.Width, desc.Height};
  require((desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
           desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
           desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) &&
              desc.ArraySize == 1 && desc.MipLevels == 1 &&
              desc.SampleDesc.Count == 1,
          "DLSS replay requires single-sample RGBA8 color");
  try{if(!provider_.configure({extent,extent},options_))return native();}
  catch(const std::exception&){return native();}
  const auto expectedInput=provider_.dimensions(eye).render;
  const auto actualInput=graph.render_extent();

  if(expectedInput.width!=actualInput.width||expectedInput.height!=actualInput.height){
    awaitingWorldSize_=true;
    return native();
  }
  if (extent_.width != extent.width || extent_.height != extent.height||inputExtent_.width!=expectedInput.width||inputExtent_.height!=expectedInput.height) {
    if(GetTickCount64()<nextResourceAttempt_)return native();
    if(compositePending_){BOOL done{};const auto result=context->GetData(compositeFence_.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);require(SUCCEEDED(result),"DLSS resize composite fence");if(result!=S_OK||!done)return native();compositePending_=false;}
    try{
      auto replacement=create_dlss_replay_images(extent,expectedInput,
        [&](const D3D11_TEXTURE2D_DESC& d,ID3D11Texture2D** out){return device_->CreateTexture2D(&d,nullptr,out);},
        [&](const D3D11_QUERY_DESC& q,ID3D11Query** out){return device_->CreateQuery(&q,out);});
      resolved_=std::move(replacement.resolved);typedColor_=std::move(replacement.typedColor);composited_=std::move(replacement.composited);compositeFence_=std::move(replacement.fence);
    }catch(const DlssReplayAllocationError& error){
      const auto removed=device_->GetDeviceRemovedReason();std::ostringstream reason;reason<<error.what()<<" device_reason=0x"<<std::hex<<static_cast<unsigned long>(removed);

      if(FAILED(removed))throw std::runtime_error(reason.str());
      resourceFailure_=reason.str()+"; native tracked stereo; retry_ms=2000";nextResourceAttempt_=GetTickCount64()+2000;return native();
    }
    resourceFailure_.clear();nextResourceAttempt_=0;
    extent_ = extent;inputExtent_=expectedInput;
    history_.invalidate();
  }
  source.generation = provider_.status().generation;
  source.projection = gfd::with_fov(graph.main_camera().projection,fov);
  const auto current =
      gfd::multiply(gfd::with_fov(graph.main_camera().projection, fov),
                    gfd::multiply(delta, graph.main_camera().view));
  if(fgTemporal&&fgTemporal->endpointSr&&fgTemporal->endpointReset)history_.invalidate(eye);const auto step = history_.begin(eye, source, current);
  const auto phases=UINT(std::clamp(std::ceil(8.0*extent.width*extent.height/(double(expectedInput.width)*expectedInput.height)),8.,128.));
  const auto jitter = DlssD3D11::jitter(step.sampleSequence, phases);
  FrameReplay::TemporalView temporal{step.previous, jitter[0], jitter[1],
                                     step.sameSnapshot};
  Evaluation evaluation{this,      source,    step,       current,
                        jitter[0], jitter[1], frameTimeMs};
  graph.render_eye(context, eye, delta, output, &fov, &hud, &temporal,
                   &reconstruct, &evaluation,compositeUi,fgTemporal);
  if (!evaluation.evaluated)
    history_.invalidate(eye);
  return evaluation.evaluated;
}
bool DlssReplay::shutdown() {
  provider_.request_shutdown();
  if(compositePending_){Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;device_->GetImmediateContext(&context);BOOL done{};const auto hr=context->GetData(compositeFence_.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);require(SUCCEEDED(hr),"DLSS composite retirement");if(hr!=S_OK||!done)return false;compositePending_=false;}
  return provider_.shutdown();
}
}
