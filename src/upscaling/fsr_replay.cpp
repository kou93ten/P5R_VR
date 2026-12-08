#include "src/upscaling/fsr_replay.h"
#include "src/renderer/shared/gpu_phase_audit.h"
#include "src/upscaling/dlss_replay_images.h"
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}void check(HRESULT r,const char* why){require(SUCCEEDED(r),why);}bool same(Extent a,Extent b){return a.width==b.width&&a.height==b.height;}}
struct FsrReplay::Evaluation {FsrReplay* self;TemporalHistory::Source source;TemporalHistory::Step step;gfd::Rows viewProjection;std::array<float,2> jitter;float frameMs;Fov fov;Clip clip;bool evaluated{};};
FsrReplay::FsrReplay(ID3D11Device* device):device_(device),blit_(device){provider_.initialize(device);}
Extent FsrReplay::input_dimensions(Extent output,FsrD3D11::Options options){options_=options;return FsrD3D11::input_extent(output,options.quality);}
bool FsrReplay::reconstruct(void* user,ID3D11DeviceContext* context,UINT eye,const FrameReplay::TemporalInputs& in,ID3D11Texture2D* output){auto& e=*static_cast<Evaluation*>(user);auto& self=*e.self;require(in.hudSeparated&&in.color&&in.depth&&in.motion&&in.bias,"FSR world-only temporal inputs unavailable");D3D11_TEXTURE2D_DESC sourceDesc{};in.color->GetDesc(&sourceDesc);if(sourceDesc.Width==self.inputExtent_.width&&sourceDesc.Height==self.inputExtent_.height)context->CopyResource(self.input_.Get(),in.color);else self.blit_.render(context,in.color,self.input_.Get(),DXGI_FORMAT_R8G8B8A8_UNORM);FsrD3D11::Frame frame;frame.color=self.input_.Get();frame.depth=in.depth;frame.motion=in.motion;frame.reactive=in.bias;frame.output=self.resolved_[eye].Get();frame.sequence=e.step.sequence;frame.historyEpoch=e.step.epoch;frame.reset=e.step.reset;const auto sdkJitter=reconstruction_jitter(e.jitter);frame.jitterX=sdkJitter[0];frame.jitterY=sdkJitter[1];frame.frameTimeMs=e.frameMs;frame.nearZ=e.clip.nearZ;frame.farZ=e.clip.farZ;frame.unitsPerMeter=e.clip.unitsPerMeter;frame.verticalFov=e.fov.up-e.fov.down;
    gpu_phase::mark(context,"FSR_evaluate");if(!vrperf::call("Upscaler / FSR evaluate",[&]{return self.provider_.evaluate(eye,frame);}))return false;gpu_phase::mark(context,"FSR_alpha_composite");
    D3D11_TEXTURE2D_DESC destination{};output->GetDesc(&destination);const bool direct=output!=in.color&&(destination.BindFlags&D3D11_BIND_RENDER_TARGET)&&(destination.Format==DXGI_FORMAT_R8G8B8A8_UNORM||destination.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS);auto* composed=direct?output:self.composite_.Get();
    if(self.fusedComposite_)self.blit_.render_rgb_alpha(context,frame.output,in.color,composed);else{if(same(self.inputExtent_,self.outputExtent_))context->CopyResource(composed,in.color);else self.blit_.render(context,in.color,composed,DXGI_FORMAT_R8G8B8A8_UNORM);
    self.blit_.render(context,frame.output,composed,DXGI_FORMAT_R8G8B8A8_UNORM,true);}if(!direct)context->CopyResource(output,self.composite_.Get());context->End(self.fence_.Get());self.pending_=true;self.history_.commit(eye,e.source,e.viewProjection,e.step);e.evaluated=true;return true;
}
bool FsrReplay::render(FrameReplay& graph,ID3D11DeviceContext* context,UINT eye,const gfd::Rows& delta,ID3D11Texture2D* output,Fov fov,const gfd::Rows& hud,TemporalHistory::Source source,float frameMs,Clip clip,bool compositeUi,const FrameReplay::TemporalView* fgTemporal){
    require(context&&output&&eye<2,"FSR graph render admission");awaitingWorldSize_=false;auto native=[&]{history_.invalidate(eye);graph.render_eye(context,eye,delta,output,&fov,&hud,nullptr,nullptr,nullptr,compositeUi,fgTemporal);return false;};const auto status=provider_.status();if(!source.camera||!source.recording||!source.presentation||!status.supported||status.fault||!graph.temporal_inputs().hudSeparated)return native();
    D3D11_TEXTURE2D_DESC desc{};output->GetDesc(&desc);require((desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM||desc.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS||desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)&&desc.ArraySize==1&&desc.MipLevels==1&&desc.SampleDesc.Count==1,"FSR graph output format/shape");Extent out{desc.Width,desc.Height};if(!provider_.configure({out,out},options_))return native();const auto input=provider_.input(eye);if(!same(graph.render_extent(),input)){awaitingWorldSize_=true;return native();}
    if(!same(input,inputExtent_)||!same(out,outputExtent_)){
        if(pending_){BOOL done{};const auto r=context->GetData(fence_.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(r,"FSR composite retirement");if(r!=S_OK||!done)return native();pending_=false;}
        if(GetTickCount64()<nextResourceAttempt_)return native();
        try{
            auto replacement=create_dlss_replay_images(out,input,
                [&](const D3D11_TEXTURE2D_DESC& d,ID3D11Texture2D** image){return device_->CreateTexture2D(&d,nullptr,image);},
                [&](const D3D11_QUERY_DESC& q,ID3D11Query** query){return device_->CreateQuery(&q,query);},"FSR");
            resolved_=std::move(replacement.resolved);input_=std::move(replacement.typedColor);composite_=std::move(replacement.composited);fence_=std::move(replacement.fence);
        }catch(const DlssReplayAllocationError& e){
            if(FAILED(device_->GetDeviceRemovedReason()))throw;
            resourceFailure_=std::string(e.what())+"; native tracked stereo; retry_ms=2000";nextResourceAttempt_=GetTickCount64()+2000;return native();
        }
        resourceFailure_.clear();nextResourceAttempt_=0;inputExtent_=input;outputExtent_=out;history_.invalidate();
    }
    source.generation=provider_.status().generation;source.projection=gfd::with_fov(graph.main_camera().projection,fov);const auto current=gfd::multiply(source.projection,gfd::multiply(delta,graph.main_camera().view));if(fgTemporal&&fgTemporal->endpointSr&&fgTemporal->endpointReset)history_.invalidate(eye);const auto step=history_.begin(eye,source,current);const auto jitter=FsrD3D11::jitter(step.sampleSequence,input,out);FrameReplay::TemporalView temporal{step.previous,jitter[0],jitter[1],step.sameSnapshot};Evaluation e{this,source,step,current,jitter,frameMs,fov,clip};graph.render_eye(context,eye,delta,output,&fov,&hud,&temporal,&reconstruct,&e,compositeUi,fgTemporal);if(!e.evaluated)history_.invalidate(eye);return e.evaluated;
}
bool FsrReplay::shutdown(){provider_.request_shutdown();if(pending_){ComPtr<ID3D11DeviceContext> context;device_->GetImmediateContext(&context);BOOL done{};const auto result=context->GetData(fence_.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(result,"FSR composite retirement");if(result!=S_OK||!done)return false;pending_=false;}return provider_.shutdown();}
}
