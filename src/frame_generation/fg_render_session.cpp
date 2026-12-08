#include "src/frame_generation/fg_render_session.h"
#include "src/frame_generation/fg_camera.h"
#include "src/openxr/tracked_camera.h"
#include "src/frame_generation/frame_generation_provider.h"
#include "src/frame_generation/fg_projection_history.h"
#include "src/frame_generation/fg_camera_continuity.h"
#include "src/frame_generation/frame_generation_resource_error.h"
#include "src/frame_generation/fg_workspace_budget.h"
#include "src/renderer/shared/live_scene_limits.h"
#include <cmath>
#include <limits>
#include <fstream>
#include <iomanip>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool v,const char* why){if(!v)throw std::invalid_argument(why);}
void check(HRESULT hr,const char* why){if(hr==E_OUTOFMEMORY)throw FrameGenerationResourceUnavailable(why);if(FAILED(hr))throw std::runtime_error(why);}
}
struct FgRenderSession::State {
  ComPtr<ID3D11Device> device;Config config;DWORD owner{GetCurrentThreadId()};
  FrameGenerationProvider provider;std::unique_ptr<FgStereoInputs> inputs;std::unique_ptr<FgEndpointStore> geometry;
  std::shared_ptr<const FgEndpointStore::Snapshot> previous;
  std::array<gfd::Rows,2> previousVp{gfd::identity(),gfd::identity()};
  std::array<ComPtr<ID3D11Texture2D>,2> real;
  std::array<ID3D11Texture2D*,2> selected{};
  FrameGenerationSchedule schedule;Endpoint shown,realEndpoint;Status status;
  uint64_t sequence{},epoch{1},camera{},recording{},presentation{};gfd::Rows base{gfd::identity()};FgRenderProjections renderProjection{gfd::identity(),gfd::identity()};bool ready{},frozenWorld{};FrameReplay* frozenGraph{};
  State(ID3D11Device* d,Config c):device(d),config(c),provider(d,c.provider,c.runtime,c.logs,c.backend){
    fg_resource_budget(c.budgetBytes!=0,"FG render memory allowance");
    status.multiplier=provider.status().effectiveMultiplier;schedule.set_multiplier(status.multiplier);
    schedule.allow_late_delivery(false);
    schedule.use_runtime_pacing(true);
    if(status.multiplier<=1)return;

    const auto available=std::min(c.budgetBytes,live_scene_memory(d).captureBytes);
    const auto workspace=fg_workspace_budget(c.provider.color,c.provider.guides,c.asynchronous,c.prefetch,available);
    fg_resource_budget(workspace.fits,"FG capture/presentation workspace exceeds available device memory");
    geometry=std::make_unique<FgEndpointStore>(d,std::make_shared<FgEndpointStore::Budget>(workspace.geometryBytes));
    uint64_t bytes{};FgStereoInputs::CaptureTargets targets{};
    for(UINT eye=0;eye<2;++eye){const auto e=c.provider.color[eye];bytes+=uint64_t(e.width)*e.height*4;
      fg_resource_budget(bytes<=available,"FG render image budget");D3D11_TEXTURE2D_DESC desc{};
      desc.Width=e.width;desc.Height=e.height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
      desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
      if(auto* shared=provider.capture_target(eye,0))real[eye]=shared;
      else check(d->CreateTexture2D(&desc,nullptr,&real[eye]),"FG real endpoint image");
      if(c.asynchronous){bytes+=uint64_t(e.width)*e.height*4;check(d->CreateTexture2D(&desc,nullptr,&stableReal[eye]),"FG retained real presentation");}
      if(c.asynchronous&&c.prefetch){bytes+=uint64_t(e.width)*e.height*4;check(d->CreateTexture2D(&desc,nullptr,&stableGenerated[eye]),"FG retained generated presentation");}
      targets[eye]={real[eye].Get(),provider.capture_target(eye,1)};
    }
    inputs=std::make_unique<FgStereoInputs>(d,FgStereoInputs::Config{c.provider.color,c.provider.guides,workspace.inputBytes},targets);
    fg_resource_budget(bytes+inputs->bytes()<=available,"FG render image budget");
  }

  struct Prepared {
    std::shared_ptr<FgEndpointStore::Batch> batch;
    std::array<gfd::Rows,2> nextVp;
    Endpoint endpoint;
    uint64_t camera{},recording{},presentation{};
    gfd::Rows base;FgRenderProjections renderProjection;
    ULONGLONG started{};bool frozenWorld{};FrameReplay* graph{};
  };
  std::optional<Prepared> inFlight;
  struct Phase {Endpoint endpoint;uint32_t index{};};
  std::deque<Phase> phases;
  std::array<ComPtr<ID3D11Texture2D>,2> stableReal;
  std::array<ComPtr<ID3D11Texture2D>,2> stableGenerated;
  Endpoint stableEndpoint;
  uint64_t deliveredRealIndex{};
  Prepared prepare_endpoint(ID3D11DeviceContext* context,const Scene& scene,
                            const Endpoint& endpoint,void* user,RenderReal render){
    const auto source=scene.graph->fg_source();

    status.sourceInterval=realEndpoint.time&&endpoint.time>realEndpoint.time?endpoint.time-realEndpoint.time:endpoint.period*status.multiplier;
    std::shared_ptr<FgEndpointStore::Batch> batch;
    bool reset{};
    if(scene.frozenWorld){
      reset=!realEndpoint.time;
      require(scene.graph->prepare_frozen_fg_motion(context),"Frozen world guide compilation unavailable");
    }else{
      batch=geometry->prepare(*scene.graph,context,*source,sequence+1,epoch,previous,true,config.batchGeometry);
      status.cpuHistoryPages+=batch->cpuRigidPages;status.gpuHistoryPatches+=batch->rigidDispatches;status.positionDispatches+=batch->positionDispatches;
      reset=!previous||!batch->motionValid;
      auto bindings=batch->bindings;
      if(reset){bindings.clear();for(const auto& d:source->draws){FrameReplay::EndpointBinding b;b.operation=d.snapshot.operation;b.endpoint.invalid=true;bindings.push_back(b);}}
      require(scene.graph->prepare_fg_motion(context,bindings,batch,true),"Selected FG guide compilation unavailable");
    }
    inputs->begin(sequence+1,epoch,scene.frozenWorld?sequence:previous?previous->sequence:0,reset,true,true,float(status.sourceInterval/1000000.));
    std::array<gfd::Rows,2> nextVp{};FgRenderProjections nextProjection{};std::array<std::array<float,2>,2> guideJitter{};
    for(UINT eye=0;eye<2;++eye){
      EyeRequest request;request.eye=eye;request.endpoint=endpoint;request.sourceInterval=status.sourceInterval;
      request.delta=gfd::multiply(tracked_view_delta(endpoint.views[eye].pose,scene.anchor,100),gfd::inverse(scene.nativeHead));
      const auto view=gfd::multiply(request.delta,scene.graph->main_camera().view);
      const auto projection=gfd::with_fov(scene.graph->main_camera().projection,endpoint.views[eye].fov);
      nextProjection[eye]=projection;
      nextVp[eye]=gfd::multiply(projection,view);request.fg.previousViewProjection=reset?nextVp[eye]:previousVp[eye];request.fg.endpointSr=true;request.fg.endpointReset=reset;request.fg.sameSnapshot=scene.frozenWorld;
      if(!reset){request.motionRecording=recording;request.motionPresentation=presentation;}
      require(render(user,request,real[eye].Get()),"World reconstruction not ready for FG");
      const auto guides=scene.graph->fg_temporal_inputs();guideJitter[eye]={guides.rasterJitterX,guides.rasterJitterY};require(guides.depth&&guides.motion,"Selected eye FG guides missing");
      const auto camera=[&]{try{return fg_camera(view,projection,request.fg.previousViewProjection,endpoint.views[eye].fov,scene.nearZ,scene.farZ,guides.rasterJitterX,guides.rasterJitterY);}catch(...){
        const auto path=config.logs/L"camera-rejected.json";if(!std::filesystem::exists(path)){std::filesystem::create_directories(config.logs);std::ofstream out(path);out<<std::setprecision(9)<<"{\"near\":"<<scene.nearZ<<",\"far\":"<<scene.farZ;
          auto matrix=[&](const char* name,const auto& rows){out<<",\""<<name<<"\":[";for(size_t i=0;i<16;++i)out<<(i?",":"")<<rows[i];out<<"]";};matrix("view",view);matrix("projection",projection);matrix("previous",request.fg.previousViewProjection);out<<"}\n";}throw;}}();
      struct Copy {FgStereoInputs* inputs;UINT eye;DlssFrameGeneration::Eye source;bool good{};} copy{inputs.get(),eye,{real[eye].Get(),guides.depth,guides.motion,camera}};
      scene.graph->read_snapshot_inputs(context,+[](void* user,ID3D11DeviceContext* c){auto& copy=*static_cast<Copy*>(user);copy.good=copy.inputs->capture(c,copy.eye,copy.source);},&copy);
      require(copy.good,"FG stereo guide ownership rejected");
    }
    if(config.inspectEndpoint&&!scene.frozenWorld){const auto pair=inputs->pair();config.inspectEndpoint(config.inspectionUser,context,{pair,*batch,nextVp,reset?nextVp:previousVp,config.backend,endpoint.time,guideJitter});}
    return {std::move(batch),nextVp,endpoint,scene.camera,scene.recording,
            scene.presentation,scene.baseView,nextProjection,
            GetTickCount64(),scene.frozenWorld,scene.graph};
  }
  void commit(const Prepared& p,DlssFrameGeneration::Result result){
    ++sequence;previous=p.batch?p.batch->current:nullptr;frozenWorld=p.frozenWorld;frozenGraph=p.frozenWorld?p.graph:nullptr;previousVp=p.nextVp;camera=p.camera;
    recording=p.recording;presentation=p.presentation;base=p.base;renderProjection=p.renderProjection;
    realEndpoint=p.endpoint;++status.evaluated;
    status.generated+=result==DlssFrameGeneration::Result::Generated;
    status.epoch=epoch;status.reason=provider.status().reason;
  }
  void own(){require(owner==GetCurrentThreadId(),"FG render immediate owner");}
  ~State(){if(inFlight)provider.poll(true);}
  void reset(){
    if(inFlight){provider.poll(true);inFlight.reset();}
    phases.clear();stableEndpoint={};deliveredRealIndex=0;status.pending=status.repeated=false;
    schedule.invalidate();previous.reset();frozenGraph=nullptr;frozenWorld=false;selected={};ready=false;realEndpoint={};status.sourceInterval=status.deliveryInterval=0;camera=0;++epoch;status.epoch=epoch;
  }
  bool cut(const Scene& s,const Endpoint& endpoint){

    if(inFlight){const auto& p=*inFlight;
      if(fg_view_cut(p.base,s.baseView)||p.frozenWorld!=s.frozenWorld||
         fg_projection_changed(p.renderProjection,fg_render_projections(s.graph->main_camera().projection,{endpoint.views[0].fov,endpoint.views[1].fov})))return true;
      if(s.frozenWorld&&(p.graph!=s.graph||p.recording!=s.recording))return true;
      if(!s.frozenWorld&&p.batch&&p.batch->current){const auto source=s.graph->fg_source();
        if(!source||source->authority!=p.batch->current->authority||source->epoch!=p.batch->current->nativeEpoch)return true;}
    }
    return camera&&(fg_view_cut(base,s.baseView)||frozenWorld!=s.frozenWorld||
      (s.frozenWorld&&(frozenGraph!=s.graph||recording!=s.recording)));
  }
  bool projection_cut(const Scene& scene,const Endpoint& endpoint)const{

    return fg_projection_changed(renderProjection,fg_render_projections(scene.graph->main_camera().projection,{endpoint.views[0].fov,endpoint.views[1].fov}));
  }
};
FgRenderSession::FgRenderSession(ID3D11Device* d,Config c):state_(std::make_unique<State>(d,std::move(c))){}
FgRenderSession::~FgRenderSession()=default;
void FgRenderSession::invalidate(){auto& s=*state_;s.own();s.reset();}
bool FgRenderSession::render_pair(ID3D11DeviceContext* context,const Scene& scene,
    const Endpoint& requested,const std::optional<Endpoint>& predicted,void* user,RenderReal render){
  if(state_->config.asynchronous)return render_pair_async(context,scene,requested,predicted,user,render);
  auto& s=*state_;s.own();s.ready=false;s.selected={};s.status.phase=0;bool planning{};
  try{
    if(s.geometry)s.geometry->poll(context);
    if(s.status.multiplier<=1||s.status.fault||!scene.graph||!render||!scene.camera||
       (scene.frozenWorld?!scene.graph->frozen_world_available():(!scene.graph->late_ui_available()||!scene.graph->fg_source()))){
      ++s.status.bypassed;s.reset();s.status.reason="Ordinary stereo: no complete FG source/UI contract";return false;}
    bool cut=s.cut(scene,requested);if(scene.frozenWorld&&s.realEndpoint.time)cut|=s.projection_cut(scene,requested);
    if(s.realEndpoint.time&&requested.time>s.realEndpoint.time){const auto gap=static_cast<long double>(requested.time)-s.realEndpoint.time;const auto continuity=std::max(static_cast<long double>(s.status.sourceInterval)*4,static_cast<long double>(requested.period)*s.status.multiplier*8);cut|=gap>continuity;}
    if(s.previous&&!scene.frozenWorld){auto source=scene.graph->fg_source();cut|=source->authority!=s.previous->authority||source->epoch!=s.previous->nativeEpoch;
      cut|=s.projection_cut(scene,requested);}
    if(cut)s.reset();
    auto current=requested;current.epoch=s.epoch;auto future=predicted;if(future)future->epoch=s.epoch;
    const auto plan=s.schedule.begin(current,future);planning=true;
    s.status.work=plan.work;
    using Work=FrameGenerationSchedule::Work;
    if(plan.work==Work::HoldGenerated||plan.work==Work::HoldReal){
      for(UINT eye=0;eye<2;++eye)s.selected[eye]=plan.work==Work::HoldReal?s.real[eye].Get():s.provider.output(eye,plan.generatedIndex);
      require(s.selected[0]&&s.selected[1],"FG pending stereo images unavailable");
      s.status.phase=plan.work==Work::HoldGenerated?plan.generatedIndex:0;
      s.shown=s.schedule.complete(true);planning=false;s.ready=true;
      if(plan.work==Work::HoldReal)++s.status.realPresentations;else ++s.status.generatedPresentations;
      return true;
    }
    auto prepared=s.prepare_endpoint(context,scene,plan.render,user,render);
    const auto before=s.provider.status().evaluatedPairs;
    const auto result=s.provider.evaluate(s.inputs->pair());const auto provider=s.provider.status();
    if(result==DlssFrameGeneration::Result::Fault){s.status.fault=true;throw std::runtime_error(provider.reason);}
    require(provider.evaluatedPairs==before+1,"FG provider did not accept the endpoint pair");

    s.commit(prepared,result);
    const bool generated=plan.work==Work::Generate&&result==DlssFrameGeneration::Result::Generated;
    for(UINT eye=0;eye<2;++eye)s.selected[eye]=generated?s.provider.output(eye):s.real[eye].Get();
    require(s.selected[0]&&s.selected[1],"FG completed stereo images unavailable");
    s.status.phase=generated?plan.generatedIndex:0;
    s.shown=s.schedule.complete(generated);planning=false;s.ready=true;s.status.epoch=s.epoch;s.status.reason=provider.reason;
    if(generated)++s.status.generatedPresentations;else ++s.status.realPresentations;
    return true;
  }catch(const std::exception& error){if(planning)s.schedule.complete(false);++s.status.bypassed;s.reset();s.status.reason=error.what();return false;}
}
bool FgRenderSession::render_pair_async(ID3D11DeviceContext* context,const Scene& scene,
    const Endpoint& requested,const std::optional<Endpoint>& predicted,void* user,RenderReal render){
  auto& s=*state_;s.own();s.ready=false;s.selected={};s.status.phase=0;s.status.repeated=false;
  using Result=DlssFrameGeneration::Result;using Work=FrameGenerationSchedule::Work;
  try{
    if(s.geometry)s.geometry->poll(context);
    if(s.status.multiplier<=1||s.status.fault||!scene.graph||!render||!scene.camera||
       (scene.frozenWorld?!scene.graph->frozen_world_available():(!scene.graph->late_ui_available()||!scene.graph->fg_source()))){
      ++s.status.bypassed;s.reset();s.status.reason="Ordinary stereo: asynchronous FG source unavailable";return false;
    }
    bool cut=s.cut(scene,requested);if(scene.frozenWorld&&s.realEndpoint.time)cut|=s.projection_cut(scene,requested);
    if(s.previous&&!scene.frozenWorld){const auto source=scene.graph->fg_source();cut|=source->authority!=s.previous->authority||source->epoch!=s.previous->nativeEpoch;
      cut|=s.projection_cut(scene,requested);}
    if(s.realEndpoint.time&&requested.time>s.realEndpoint.time){
      const auto continuity=std::max(static_cast<long double>(s.status.sourceInterval)*4,static_cast<long double>(requested.period)*s.status.multiplier*8);
      cut|=static_cast<long double>(requested.time)-s.realEndpoint.time>continuity;
    }
    if(cut)s.reset();

    if(s.inFlight&&s.phases.empty()){
      const auto result=s.provider.poll();
      if(result==Result::Fault){s.status.fault=true;throw std::runtime_error(s.provider.status().reason);}
      if(result!=Result::Pending){
        auto completed=std::move(*s.inFlight);s.inFlight.reset();
        const auto previous=s.realEndpoint;s.commit(completed,result);
        s.status.deliveryInterval=s.status.sourceInterval+int64_t(GetTickCount64()-completed.started)*1000000+requested.period*(s.status.multiplier-1);
        for(UINT eye=0;eye<2;++eye)context->CopyResource(s.stableReal[eye].Get(),s.real[eye].Get());
        s.stableEndpoint=completed.endpoint;
        if(result==Result::Generated&&previous.time&&completed.endpoint.time>previous.time){
          for(uint32_t phase=1;phase<s.status.multiplier;++phase)
            s.phases.push_back({FrameGenerationSchedule::interpolate(previous,completed.endpoint,phase,s.status.multiplier),phase});
        }
        if(!s.phases.empty()||s.deliveredRealIndex!=s.sequence)s.phases.push_back({completed.endpoint,0});
      }
    }
    if(!s.phases.empty()){
      const auto phase=s.phases.front();s.phases.pop_front();s.shown=phase.endpoint;s.status.phase=phase.index;
      s.status.work=phase.index?(phase.index==1?Work::Generate:Work::HoldGenerated):Work::HoldReal;
      for(UINT eye=0;eye<2;++eye)s.selected[eye]=phase.index?s.provider.output(eye,phase.index):s.stableReal[eye].Get();
      require(s.selected[0]&&s.selected[1],"Asynchronous paired FG output unavailable");
      if(phase.index)++s.status.generatedPresentations;
      else{++s.status.realPresentations;s.deliveredRealIndex=s.sequence;}
      s.ready=true;
    }

    const bool prefetch=s.config.prefetch&&!s.inFlight&&s.ready&&s.status.phase&&s.phases.size()==1&&s.phases.front().index==0;
    if(prefetch){

      for(UINT eye=0;eye<2;++eye){context->CopyResource(s.stableGenerated[eye].Get(),s.selected[eye]);s.selected[eye]=s.stableGenerated[eye].Get();}
    }
    if(!s.inFlight&&(s.phases.empty()||prefetch)){
      auto endpoint=predicted.value_or(requested);endpoint.epoch=s.epoch;
      require(!s.realEndpoint.time||endpoint.time>s.realEndpoint.time,"Asynchronous FG endpoint order");
      auto prepared=s.prepare_endpoint(context,scene,endpoint,user,render);
      const bool prime=!s.stableEndpoint.sequence;
      if(prime){
        for(UINT eye=0;eye<2;++eye)context->CopyResource(s.stableReal[eye].Get(),s.real[eye].Get());
        s.stableEndpoint=endpoint;s.shown=endpoint;s.status.work=Work::Real;
        s.deliveredRealIndex=s.sequence+1;++s.status.realPresentations;
        for(UINT eye=0;eye<2;++eye)s.selected[eye]=s.stableReal[eye].Get();s.ready=true;
        s.status.deliveryInterval=s.status.sourceInterval+requested.period*s.status.multiplier;
      }
      const auto result=s.provider.enqueue(s.inputs->pair());
      if(result!=Result::Pending){s.status.fault=result==Result::Fault;throw std::runtime_error(s.provider.status().reason);}
      s.inFlight=std::move(prepared);
    }
    if(!s.ready){
      require(s.stableEndpoint.sequence,"Asynchronous FG has no retained real endpoint");
      s.shown=s.stableEndpoint;s.status.phase=0;s.status.work=Work::HoldReal;
      s.status.repeated=true;++s.status.repeatedPresentations;
      for(UINT eye=0;eye<2;++eye)s.selected[eye]=s.stableReal[eye].Get();s.ready=true;
    }
    s.status.pending=bool(s.inFlight);s.shown.sequence=requested.sequence;
    return true;
  }catch(const std::exception& error){++s.status.bypassed;s.reset();s.status.reason=error.what();return false;}
}
FgRenderSession::Endpoint FgRenderSession::rendered()const{require(state_->ready,"FG presentation unavailable");return state_->shown;}
bool FgRenderSession::select_real_fallback(){
  auto& s=*state_;s.own();
  if(s.config.asynchronous){
    if(!s.ready||!s.stableEndpoint.sequence)return false;
    s.phases.clear();s.shown=s.stableEndpoint;
    for(UINT eye=0;eye<2;++eye)s.selected[eye]=s.stableReal[eye].Get();
    s.status.phase=0;s.status.repeated=true;++s.status.reusedRealPresentations;return true;
  }
  if(!s.ready||!s.realEndpoint.sequence||!s.real[0]||!s.real[1])return false;
  s.schedule.invalidate();s.shown=s.realEndpoint;
  for(UINT eye=0;eye<2;++eye)s.selected[eye]=s.real[eye].Get();
  s.status.phase=0;++s.status.reusedRealPresentations;
  return true;
}
ID3D11Texture2D* FgRenderSession::world(UINT eye)const{require(eye<2&&state_->ready,"FG presentation eye");return state_->selected[eye];}
ID3D11Texture2D* FgRenderSession::real_alpha(UINT eye)const{require(eye<2&&state_->ready,"FG alpha eye");return state_->config.asynchronous?state_->stableReal[eye].Get():state_->real[eye].Get();}
FgRenderSession::Status FgRenderSession::status()const{return state_->status;}
DlssFrameGeneration::Status FgRenderSession::provider_status()const{return state_->provider.status();}
}
