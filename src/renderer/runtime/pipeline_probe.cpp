#include "src/frame_generation/frame_generation_resource_error.h"
#ifdef P5R_FRAME_FG_RUNTIME
#include "src/frame_generation/fg_render_session.h"
#ifdef P5R_FRAME_FG_DEVELOPMENT
#include "src/frame_generation/shared/fg_input_capture.h"
#endif
#endif
#ifdef P5R_FRAME_FG_NATIVE_HISTORY
#include "src/frame_generation/fg_native_observer.h"
#include <iomanip>
#endif
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
#include "src/frame_generation/fg_endpoint_store.h"
#endif
#include "src/frame_generation/experimental_frame_generation.h"
#ifdef P5R_FRAME_FG_RUNTIME
#include "src/game/native_frame_rate.h"
#include "src/frame_generation/frame_generation_delivery.h"
#include "src/frame_generation/frame_generation_source_continuity.h"
#include "src/frame_generation/frame_generation_history_admission.h"
#endif
#include "src/renderer/shared/gpu_phase_audit.h"
#include "src/renderer/shared/hook_retirement_guard.h"
#include "src/renderer/shared/debug_performance_options.h"
#include "src/settings/debug_render_settings.h"
#include "src/frame_generation/fg_workspace_budget.h"
#include "src/input/controller_runtime_config.h"
#include "src/settings/live_render_settings.h"
#include "src/renderer/shared/snapshot_texture.h"
#include "src/renderer/shared/color_error.h"
#include "src/renderer/shared/deferred_context_pool.h"
#include "src/renderer/shared/immediate_context_batch.h"
#include "src/renderer/shared/frame_replay.h"
#include "src/openxr/vr_recenter.h"
#ifdef P5R_FRAME_USER_SETTINGS
#include "src/settings/render_preferences.h"
#endif
#ifdef P5R_FRAME_FSR
#include "src/upscaling/fsr_replay.h"
#include "src/upscaling/fsr_settings.h"
#endif
#ifdef P5R_FRAME_TEMPORAL_DATA
#include "src/renderer/shared/p5r_temporal_shaders.h"
#ifdef P5R_FRAME_DLSS
#include "src/upscaling/dlss_replay.h"
#ifdef P5R_FRAME_SUPERRESOLUTION
#include "src/upscaling/dlss_settings.h"
#endif
#endif
#endif
#include "src/renderer/shared/frame_prepare_worker.h"
#include "src/renderer/shared/render_timing.h"
#include "src/renderer/shared/live_scene_continuity.h"
#include "src/renderer/shared/live_scene_limits.h"
#include "src/renderer/shared/frame_input_cache.h"
#include "src/renderer/shared/frame_index_cache.h"
#ifdef P5R_FRAME_LAYOUT_CAPTURE
#include "src/renderer/runtime/layout_capture.h"
#endif
#include "src/renderer/shared/diagnostics.h"
#include "src/host/shader_capture.h"
#include "src/host/render_trace.h"
#include "src/renderer/shared/synthetic_scene.h"
#include "src/game/runtime/exact_guard.h"
#include "src/renderer/runtime/api.h"
#include "src/renderer/runtime/context_methods.h"
#include "src/renderer/shared/native_d3d11.h"
#include "src/game/camera/api.h"
#include "src/renderer/shared/source_camera.h"
#ifdef P5R_FRAME_DYNAMIC_CAMERA
#include "src/renderer/shared/live_camera_source.h"
#include "src/game/native_camera_patch.h"
#endif
#include "src/renderer/shared/frame_resource_pool.h"
#include "src/renderer/shared/perf_scope.h"
#include "src/renderer/shared/desktop_present_policy.h"
#include "src/game/background_mode.h"
#ifdef P5R_FRAME_XR
#include "src/openxr/xr_runtime.h"
#include "src/openxr/tracked_camera.h"
#include "src/renderer/shared/texture_blit.h"
#include "src/renderer/shared/ui_projection.h"
#endif
#include "third_party/minhook/include/MinHook.h"
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <fstream>
#include <set>
#include <deque>
#ifndef P5R_RETAINED_POOL_MAX
#define P5R_RETAINED_POOL_MAX (2ull*1024*1024*1024)
#endif
#ifndef P5R_BENCH_SCENES
#define P5R_BENCH_SCENES 16
#endif
using namespace p5rvr;using Microsoft::WRL::ComPtr;
#ifdef P5R_FRAME_UI_MOTION
#include "src/renderer/runtime/ui_motion_audit.h"
bool p5r_motion_capture_active(){return ui_motion::remaining.load()!=0;}
#endif
#ifndef P5R_FRAME_SETTINGS
#define P5R_FRAME_SETTINGS L"frame-probe.ini"
#define P5R_FRAME_OUTPUT L"frame-probe"
#endif
namespace {
#ifdef P5R_FRAME_FG_NATIVE_HISTORY
std::atomic<bool> fgHistoryArm{},fgHistoryActive{};
std::atomic<std::shared_ptr<FgNativeObserver>> fgNativeObserver;
ULONGLONG fgHistoryStarted{};
uint64_t fgHistoryGeneration{};
#define FG_NATIVE(action) do{if(fgHistoryActive.load(std::memory_order_relaxed))if(auto observer=fgNativeObserver.load())observer->action;}while(0)
#else
#define FG_NATIVE(action) ((void)0)
#endif

#ifdef P5R_FRAME_NO_GPU_TIMERS
constexpr bool gpuDiagnostics=false;
#else
bool gpuDiagnostics{};
#endif
void require(bool,const char*);
HMODULE self{};std::atomic<bool> started{},rearm{};enum class Stage{Boundary,Recording,Execute,Submitted,AbortExecute,AbortSubmitted,VR,Done,Failed};std::atomic<Stage> stage{Stage::Boundary};std::recursive_mutex mutex,recordingMutex;std::atomic<bool> activeRecording{};unsigned focusedFrames{};
ID3D11Device* device{};ID3D11DeviceContext* immediate{};std::atomic<ID3D11DeviceContext*> source{};DWORD thread{};std::unique_ptr<FrameReplay> frame;
LiveSceneContinuity sceneContinuity;
std::vector<HookFootprint> installedHookEntries;bool hookEntriesKnown{},hooksRetired{};
struct PendingFrame {std::unique_ptr<FrameReplay> graph;ID3D11CommandList* native{};ULONGLONG started{};bool submitted{},cancelled{};uint64_t recording{},presentation{};
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
    std::vector<FrameReplay::EndpointDraw> fgDraws;FgNativeObserver::Execution fgExecution;uint64_t fgGeneration{};bool fgResolved{};
#endif
};
std::deque<PendingFrame> pending;
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
std::atomic<bool> fgEndpointEnabled{};
std::atomic<bool> fgEndpointDraining{};
std::unique_ptr<FgEndpointStore> fgEndpointStore;
std::shared_ptr<const FgEndpointStore::Snapshot> fgEndpointPrevious;
uint64_t fgEndpointSequence{},fgEndpointJoined{},fgEndpointRejected{},fgEndpointPairs{},fgEndpointDraws{},fgEndpointPositions{},fgEndpointPeak{};
uint64_t fgEndpointInvalidDraws{},fgEndpointMatchedDraws{};
std::string fgEndpointReason;
#endif
LiveRenderSettings appliedUserSettings;
std::atomic<bool> settingsPauseCaptures{};
controllers::Settings appliedControllerSettings;
bool haveControllerSettings{};
#ifdef P5R_FRAME_FG_RUNTIME
#ifdef P5R_FRAME_FG_DEVELOPMENT
std::unique_ptr<FgInputCapture> fgInputCapture;std::atomic<bool> fgInputCaptureArm{};
#endif
FrameGenerationBackend fgBackend{FrameGenerationBackend::DLSS};bool fgProofCapture{};bool fgFeatureRequested{};uint32_t fgRequestedMultiplier{2};std::atomic<bool> fgFeatureFault{};
std::unique_ptr<FgRenderSession> fgRender;std::array<ComPtr<ID3D11Texture2D>,2> fgComposed;
bool fgDirectShared{true};
bool fgAsynchronous{true};
bool fgPrefetch{true};
bool fgBatchGeometry{true};
std::unique_ptr<NativeFrameRate> fgLimiter;bool fgAutomaticCap{true};uint64_t fgRetryAfter{},fgDeadlineMisses{},fgReusedPairs{};int64_t fgDisplayPeriod{},fgObservedPeriod{};
FrameGenerationDelivery fgDelivery;bool fgUsingRealFallback{},fgWasRendering{};
FrameGenerationSourceContinuity fgSourceContinuity;bool fgSourceSuspended{};
FrameGenerationHistoryRecovery fgHistoryRecovery,fgRuntimeRecovery;
std::string fgRuntimeReason{"NOT_INITIALIZED"};
bool fgHadCompletePair{};uint64_t fgWorldEyeRenders{},fgDuplicatePairs{};
void fg_restore_limit();
bool fgFrameReady{},fgTrackingDone{};Extent fgEyeSize{},fgWorldSize{};uint64_t fgResolutionGeneration{};FgRenderSession::Endpoint fgRendered;
#endif

std::deque<std::unique_ptr<FrameReplay>> retiring;
std::deque<std::future<std::unique_ptr<FrameReplay>>> releasing;
struct PreparingFrame {std::future<std::unique_ptr<FrameReplay>> result;camera_driver::Applied camera;ULONGLONG started{};unsigned cameras{};uint64_t recording{},presentation{};};
std::deque<PreparingFrame> preparing;
std::unique_ptr<FramePrepareWorker> preparer,retirementWorker;
uint64_t captureStartedQpc{},captureOrdinal{};
UINT mappedConstantByteLimit{},geometrySnapshotPageBytes{};bool sceneBoundaryXrSubmit{},benchmarkNoOverwriteGeometry{};uint64_t earlyXrPresentation{UINT64_MAX};ULONGLONG displayedStarted{};
#ifdef P5R_FRAME_XR
void scene_boundary_xr_tick();
#endif
std::atomic<uint64_t> nativePresentation{};uint64_t sourceFinishSerial{};
void complete_pending();
void failed(const char*,SceneFailureKind kind=SceneFailureKind::TransientSnapshot);
ComPtr<ID3D11Resource> presentedInput;
#ifdef P5R_FRAME_XR
#ifdef P5R_FRAME_PRESENTATION_SIZE
void world_size_release();
#endif
float openxrRenderScale{1};bool uiHeadLocked{};
#ifdef P5R_FRAME_FSR
FsrPreferences fsrPreferences;std::unique_ptr<FsrReplay> fsrReconstruction;bool fsrNativeFallback{};ULONGLONG nextFsrAttempt{};std::string fsrFallbackReason;
#endif
#ifdef P5R_FRAME_SUPERRESOLUTION
DlssPreferences upscalingPreferences;
#endif
std::unique_ptr<XrRuntime> xr;std::unique_ptr<TextureBlit> blit;ComPtr<ID3D11Texture2D> xrSource;struct OutputLease{ComPtr<ID3D11Texture2D> image;};std::atomic<std::shared_ptr<const OutputLease>> outputLease;
std::unique_ptr<XrRuntimeDiscovery> xrDiscovery;uint64_t lastDiscoveryAttempt{};
std::shared_ptr<FrameResourcePool> resourcePool;std::unique_ptr<ImmediateContextBatch> immediateBatch;
std::atomic<std::shared_ptr<FrameInputCache>> inputCache;std::shared_ptr<FrameIndexCache> indexCache;std::shared_ptr<DeferredContextPool> recordingContexts;
std::unique_ptr<FrameReplay> displayed;camera_driver::Applied displayedCamera;uint64_t displayedRecording{},displayedPresentation{};
std::unique_ptr<FrameReplay> pendingWorld;camera_driver::Applied pendingWorldCamera;uint64_t pendingWorldRecording{},pendingWorldPresentation{};ComPtr<ID3D11Texture2D> pendingWorldOutput;
bool displayedWorldQualified{};std::unique_ptr<FrameReplay> menuWorld;camera_driver::Applied menuWorldCamera;uint64_t menuWorldRecording{},menuWorldPresentation{};ComPtr<ID3D11Texture2D> menuWorldOutput;
#ifdef P5R_FRAME_DLSS
std::unique_ptr<DlssReplay> reconstruction;bool dlssNativeFallback{};ULONGLONG nextDlssAttempt{};std::string dlssFallbackReason;uint64_t lastReconstructionWall{};std::array<uint64_t,2> lastDlssXrSequence{};std::array<int64_t,2> lastDlssPrediction{};float dlssXrFrameMs{13.8889f};
#endif
    camera_driver::Set setCamera{},setVisibility{};camera_driver::Get getCamera{};camera_driver::Find findCamera{};
std::atomic<bool> stopRequested{},captureRequested{};
bool liveHeadset{};std::atomic<bool> uiTraceClaimed{};
uint64_t benchmarkMinimumMs{5000},benchmarkWarmupScenes{5};
Pose anchor;UINT benchmarkUiSamples{1};UINT benchmarkTileBegin{},benchmarkTileEnd{UINT32_MAX};bool benchmarkConstantAudit{};UINT benchmarkTileStride{1};UINT benchmarkTileMode{3};std::atomic<UINT> operationHint{};bool benchmarkFusedComposite{},benchmarkConditionalProof{},benchmarkLegacyConstants{},benchmarkForeignWrites{},benchmarkFullGeometry{},benchmarkBatchCopies{},benchmarkSelectiveConstants{},benchmarkCpuArena{},benchmarkReserveOperations{},benchmarkShaderCache{},benchmarkVerifyCpu{},benchmarkDrawTiles{},benchmarkHashViews{},benchmarkNativeTextures{true},benchmarkNativeBuffers{true},benchmarkFencedReference{true},benchmarkAuditRepeat{},benchmarkDiscardOutputs{},benchmarkArenaHandles{},benchmarkSeparateRetirement{},benchmarkPruneUnused{},benchmarkContextPool{},benchmarkBatchState{},benchmarkConstantRanges{},benchmarkGeometryCache{},benchmarkSparseRanges{},benchmarkAsyncRetirement{},benchmarkCaptureMetadata{true},benchmarkCompactMotion{true},benchmarkPackPixel{},benchmarkTrimOutputs{},benchmarkPackVertex{},benchmarkBatchLogs{true},benchmarkNativeReuse{},benchmarkDedupNative{},benchmarkCacheUi{true},benchmarkLeanSeeds{},benchmarkBorrowResources{},benchmarkDirectReconstruction{},benchmarkQuiet{true},benchmarkFlushPairs{true},benchmarkPreciseTimers{},benchmarkRetainPoolMetadata{true},benchmarkCachePoolViews{true},benchmarkPipelineChecks{},benchmarkStableCpuMetadata{},benchmarkFlushSourceCopies{},benchmarkDirectOutput{},benchmarkNonblockingMirror{};uint64_t mirrorAttempts{},mirrorBusy{},mirrorOccluded{};thread_local unsigned vrMirrorDepth{},ownedMirrorDepth{};std::unique_ptr<RenderTiming> renderTiming;bool alternateEyeRendering{},alternateEyeBlackFrames{true},pendingRecenter{};uint64_t lastVrCameraSource{},lastXrStats{};uint32_t recenterKey{VK_F2},monoStereoToggleKey{VK_F3};RecenterPress recenterPress,monoStereoPress;RuntimeRecenter runtimeRecenter;int64_t cullingDisplayPeriod{13888889};bool monoscopicRendering{};ULONGLONG nextXrAttempt{};bool captureScheduled{};std::atomic<bool> anchored{},ending{};ULONGLONG xrStart{};uint64_t sceneFrames{},captureEyeSequence{};ULONGLONG captureStarted{};ULONGLONG nextEyeCapture{};unsigned capturedPairs{};
#ifdef P5R_FRAME_DYNAMIC_CAMERA
ComPtr<ID3D11Texture2D> fallbackImage;ULONGLONG lastVerifiedScene{};bool fallbackMode{};
void capture_fallback(IDXGISwapChain* chain,UINT flags)noexcept{
    if(!liveHeadset||!anchored||ending||GetCurrentThreadId()!=thread||(flags&DXGI_PRESENT_TEST)||(displayed&&!sceneContinuity.needs_panel(GetTickCount64(),lastVerifiedScene)))return;
    try{frame_api::Scope guard(immediate);ComPtr<ID3D11Texture2D> image;if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&image))))return;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);
        if(!d.Width||!d.Height||d.Width>8192||d.Height>8192||d.SampleDesc.Count!=1||d.ArraySize!=1||d.MipLevels!=1)return;
        if(d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM&&d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB&&d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM&&d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB&&d.Format!=DXGI_FORMAT_R10G10B10A2_UNORM)return;
        D3D11_TEXTURE2D_DESC old{};if(fallbackImage)fallbackImage->GetDesc(&old);if(old.Width!=d.Width||old.Height!=d.Height||old.Format!=d.Format){d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.CPUAccessFlags=d.MiscFlags=0;ComPtr<ID3D11Texture2D> fresh;if(FAILED(device->CreateTexture2D(&d,nullptr,&fresh)))return;fallbackImage=std::move(fresh);}immediate->CopyResource(fallbackImage.Get(),image.Get());
    }catch(...){}
}
#endif
struct CameraSelection{unsigned candidates{},matched{};};
bool identify_camera(const gfd::Source& candidate,camera_driver::Applied& result){
    camera_driver::Lookup lookup;lookup.view=candidate.view;if(findCamera(&lookup)==0&&lookup.result.valid){result=lookup.result;return true;}
#ifdef P5R_FRAME_DYNAMIC_CAMERA

    try{uintptr_t node{},source{};
        if(!safe_copy(&node,reinterpret_cast<void*>(game_base+0x252e3b0),8)||!node||!safe_copy(&source,reinterpret_cast<void*>(node+0x10),8)||!source)return false;
        std::array<unsigned char,NativeCameraPatch::sourceBytes> snapshot{},stable{};
        if(!safe_copy(snapshot.data(),reinterpret_cast<void*>(source),snapshot.size()))return false;
        const auto parent=read_camera_parent(snapshot);float roll{};memcpy(&roll,snapshot.data()+0x1b0,4);
        const auto effective=effective_camera_view(camera_rows(snapshot.data()+0x20),parent?&*parent:nullptr,roll);
        GameCameraInputs inputs{};memcpy(&inputs,snapshot.data()+0x1a0,sizeof(inputs));
        if(!safe_copy(stable.data(),reinterpret_cast<void*>(source),stable.size())||snapshot!=stable||!untracked_game_camera(candidate,effective,inputs))return false;
        result={};result.valid=1;result.sourceRestored=1;result.source=source;result.thread=GetCurrentThreadId();result.baseView=result.view=candidate.view;result.projection=candidate.projection;result.headViewDelta=gfd::identity();result.nearZ=inputs.nearZ;result.farZ=inputs.farZ;LARGE_INTEGER now{};QueryPerformanceCounter(&now);result.qpc=now.QuadPart;return true;
    }catch(...){return false;}
#else
    camera_driver::Applied latest;if(getCamera(&latest)!=0||!latest.valid||!latest.sourceRestored)return false;
    uintptr_t node{},activeSource{};if(!safe_copy(&node,reinterpret_cast<void*>(game_base+0x252e3b0),8)||!node||!safe_copy(&activeSource,reinterpret_cast<void*>(node+0x10),8)||activeSource!=latest.source)return false;
    LARGE_INTEGER now{},frequency{};QueryPerformanceCounter(&now);QueryPerformanceFrequency(&frequency);if(latest.qpc>static_cast<uint64_t>(now.QuadPart)||static_cast<uint64_t>(now.QuadPart)-latest.qpc>2*static_cast<uint64_t>(frequency.QuadPart))return false;
    GameCameraInputs inputs{};if(!safe_copy(&inputs,reinterpret_cast<void*>(latest.source+0x1a0),sizeof(inputs))||!untracked_game_camera(candidate,latest.baseView,inputs))return false;

    result=latest;result.view=candidate.view;result.baseView=candidate.view;result.projection=candidate.projection;result.headViewDelta=gfd::identity();return true;
#endif
}
bool select_tracked_camera(void* state,const gfd::Source& candidate){auto& selection=*static_cast<CameraSelection*>(state);++selection.candidates;camera_driver::Applied camera;const bool valid=identify_camera(candidate,camera);if(valid)++selection.matched;return valid;}
void disable_camera(){if(setVisibility){camera_driver::Request off;(void)setVisibility(&off);}if(setCamera){camera_driver::Request off;(void)setCamera(&off);}}
#ifdef P5R_FRAME_OFFSCREEN_XR
std::array<ComPtr<ID3D11Texture2D>,2> offscreenEyes;
#endif
void xr_cleanup(){
    xrDiscovery.reset();lastDiscoveryAttempt=0;
#ifdef P5R_FRAME_FG_RUNTIME
    fg_restore_limit();fgDelivery.reset();fgSourceContinuity.reset();fgSourceSuspended=false;fgWasRendering=false;fgRetryAfter=0;fgDisplayPeriod=fgObservedPeriod=0;fgHistoryRecovery.reset();fgRuntimeRecovery.reset();
#endif
#ifdef P5R_FRAME_FG_RUNTIME
    fgRender.reset();for(auto& image:fgComposed)image.Reset();fgFrameReady=false;fgResolutionGeneration=0;
#endif

#ifdef P5R_FRAME_OFFSCREEN_XR
for(auto& image:offscreenEyes)image.Reset();
#endif

#ifdef P5R_FRAME_FSR
if(fsrReconstruction){const auto status=fsrReconstruction->status();log("FSR_FINISHED evaluations=%llu,%llu resets=%llu,%llu fault=%u",static_cast<unsigned long long>(status.evaluations[0]),static_cast<unsigned long long>(status.evaluations[1]),static_cast<unsigned long long>(status.resets[0]),static_cast<unsigned long long>(status.resets[1]),unsigned(status.fault));}fsrReconstruction.reset();
#endif

#ifdef P5R_FRAME_DLSS
if(reconstruction){const auto status=reconstruction->status();log("DLSS_FINISHED evaluations=%llu,%llu resets=%llu,%llu fault=%u",static_cast<unsigned long long>(status.evaluations[0]),static_cast<unsigned long long>(status.evaluations[1]),static_cast<unsigned long long>(status.resets[0]),static_cast<unsigned long long>(status.resets[1]),unsigned(status.fault));}if(reconstruction){const auto copies=reconstruction->input_copies();log("DLSS_INPUT copies=%llu skipped=%llu",static_cast<unsigned long long>(copies.submitted),static_cast<unsigned long long>(copies.skipped));}reconstruction.reset();lastReconstructionWall=0;lastDlssXrSequence={};lastDlssPrediction={};
#endif
recordingContexts.reset();indexCache.reset();inputCache.store({});disable_camera();
#ifdef P5R_FRAME_PRESENTATION_SIZE
world_size_release();
#endif
#ifdef P5R_FRAME_DYNAMIC_CAMERA
fallbackImage.Reset();lastVerifiedScene=0;fallbackMode=false;
#endif
displayedWorldQualified=false;xr.reset();outputLease.store({},std::memory_order_release);xrSource.Reset();blit.reset();displayed.reset();pendingWorld.reset();pendingWorldOutput.Reset();menuWorld.reset();menuWorldOutput.Reset();resourcePool.reset();immediateBatch.reset();renderTiming.reset();sceneContinuity.reset();anchored=false;recenterPress.reset();runtimeRecenter.reset();pendingRecenter=false;lastVrCameraSource=lastXrStats=0;}
#ifdef P5R_FRAME_RETAINED_DIAGNOSTICS
void save_retained_debug(const char* phase){
    if(!menuWorld)return;
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    const auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"retained-debug";std::filesystem::create_directories(folder);
    auto save=[&](ID3D11Texture2D* image,const char* name){if(!image)return;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);log("RETAINED_DEBUG phase=%s name=%s resource=%p width=%u height=%u format=%u",phase,name,image,d.Width,d.Height,unsigned(d.Format));if(d.Format==DXGI_FORMAT_R8G8B8A8_UNORM||d.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS||d.Format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)synthetic::save_png(device,image,DXGI_FORMAT_R8G8B8A8_UNORM,folder/(std::string(phase)+"-"+name+".png"));};
    save(menuWorldOutput.Get(),"output");save(menuWorld->temporal_inputs().color,"world-input");save(menuWorld->texture(menuWorld->final_color()),"final-working");
    for(const auto& r:menuWorld->resolution_audit())log("RETAINED_AUDIT phase=%s native=%llu size=%u,%u format=%u draws=%u world=%u ui=%u",phase,static_cast<unsigned long long>(r.resource),r.width,r.height,r.format,r.draws,r.worldDraws,r.uiDraws);
    if(SUCCEEDED(com))CoUninitialize();
}
#endif
void xr_render_world(const XrRuntime::Frame& tracked,UINT eye,ID3D11Texture2D* output,DXGI_FORMAT format,FrameReplay& scene,const camera_driver::Applied& camera,uint64_t recording,uint64_t presentation,ID3D11Texture2D* sceneOutput,bool overlayCanvas=false,bool backdropOnly=false){
    timeline::Scope eyeTime("Render XR eye");
    if(!overlayCanvas)vrperf::scene(recording,presentation,displayedStarted?GetTickCount64()-displayedStarted:0,scene.draws(),scene.bytes());
    scene.set_battle_hud_view(tracked_view_delta(tracked.head,anchor,100),{std::min(tracked.views[0].fov.left,tracked.views[1].fov.left),std::max(tracked.views[0].fov.right,tracked.views[1].fov.right),std::min(tracked.views[0].fov.down,tracked.views[1].fov.down),std::max(tracked.views[0].fov.up,tracked.views[1].fov.up)});
    scene.set_unmodified_camera_delta(tracked_view_delta(tracked.views[eye].pose,anchor,100));
    const auto& view=tracked.views[eye];const auto delta=gfd::multiply(tracked_view_delta(view.pose,anchor,100),gfd::inverse(camera.headViewDelta));
    const auto canvas=scene.ui_canvas_extent();const auto hud=hud_projection(view.pose,uiHeadLocked?tracked.head:anchor,view.fov,float(canvas.width)/canvas.height);
    if(overlayCanvas){

        scene.render_eye(immediate,eye,delta,sceneOutput,&view.fov,&hud,nullptr,nullptr,nullptr,true);
        scene.composite_perspective_canvas(immediate,sceneOutput,output,format,hud);
        return;
    }
#ifdef P5R_FRAME_DLSS
const double eyeMs=double(tracked.predictedTime-lastDlssPrediction[eye])*1e-6;const uint64_t allowedStep=tracked.alternating?2u:1u;if(lastDlssPrediction[eye]&&(tracked.sequence<=lastDlssXrSequence[eye]||tracked.sequence-lastDlssXrSequence[eye]>allowedStep||eyeMs<=0||eyeMs>250)){if(reconstruction)reconstruction->invalidate_eye_history(eye);
#ifdef P5R_FRAME_FSR
if(fsrReconstruction)fsrReconstruction->invalidate_eye_history(eye);
#endif
}dlssXrFrameMs=lastDlssPrediction[eye]?float(std::clamp(eyeMs,1.,250.)):13.8889f;lastDlssPrediction[eye]=tracked.predictedTime;lastDlssXrSequence[eye]=tracked.sequence;
#endif
#ifdef P5R_FRAME_FSR
if(fsrPreferences.enabled){if(!fsrReconstruction||fsrNativeFallback){scene.render_eye(immediate,eye,delta,sceneOutput,&view.fov,&hud,nullptr,nullptr,nullptr,!backdropOnly);}else{TemporalHistory::Source stamp;stamp.recording=recording;stamp.presentation=presentation;stamp.camera=camera.source;stamp.baseView=camera.baseView;stamp.sampleSequence=tracked.alternating?(tracked.sequence+1)/2:tracked.sequence;fsrReconstruction->set_fused_composite(benchmarkFusedComposite);const bool evaluated=fsrReconstruction->render(scene,immediate,eye,delta,sceneOutput,view.fov,hud,stamp,dlssXrFrameMs,{camera.nearZ,camera.farZ,100},!backdropOnly);const auto status=fsrReconstruction->status();if(status.fault&&tracked.lastEye&&tracked.sequence%120==0)log("LIVE_FSR fallback=NATIVE_STEREO reason=%s",status.reason.c_str());if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_FSR evaluated=%u left=%llu right=%llu reason=%s",unsigned(evaluated),static_cast<unsigned long long>(status.evaluations[0]),static_cast<unsigned long long>(status.evaluations[1]),status.reason.c_str());}}else
#endif

#ifdef P5R_FRAME_DLSS
#ifdef P5R_FRAME_SUPERRESOLUTION
if(!upscalingPreferences.enabled||dlssNativeFallback||!reconstruction)scene.render_eye(immediate,eye,delta,sceneOutput,&view.fov,&hud,nullptr,nullptr,nullptr,!backdropOnly);else{
#endif
if(!reconstruction)reconstruction=std::make_unique<DlssReplay>(device,std::filesystem::exists(module_dir()/L"dlss"/L"nvngx_dlss.dll")?module_dir()/L"dlss":std::filesystem::path(P5R_DLSS_RUNTIME),std::filesystem::absolute(module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"ngx"));

TemporalHistory::Source nativeSource;nativeSource.recording=recording;nativeSource.presentation=presentation;nativeSource.camera=camera.source;nativeSource.baseView=camera.baseView;nativeSource.sampleSequence=tracked.alternating?(tracked.sequence+1)/2:tracked.sequence;
reconstruction->set_fused_composite(benchmarkFusedComposite);const bool dlssEvaluated=reconstruction->render(scene,immediate,eye,delta,sceneOutput,view.fov,hud,nativeSource,dlssXrFrameMs,!backdropOnly);
const auto dlssStatus=reconstruction->status();if(dlssStatus.fault&&tracked.lastEye&&tracked.sequence%120==0)log("LIVE_DLSS fallback=NATIVE_STEREO reason=%s",dlssStatus.reason.c_str());if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_DLSS mode=CONFIGURED evaluated=%u left=%llu right=%llu resets=%llu,%llu reason=%s",unsigned(dlssEvaluated),static_cast<unsigned long long>(dlssStatus.evaluations[0]),static_cast<unsigned long long>(dlssStatus.evaluations[1]),static_cast<unsigned long long>(dlssStatus.resets[0]),static_cast<unsigned long long>(dlssStatus.resets[1]),dlssStatus.reason.c_str());
#ifdef P5R_FRAME_SUPERRESOLUTION
}
#endif
#else
scene.render_eye(immediate,eye,delta,sceneOutput,&view.fov,&hud,nullptr,nullptr,nullptr,!backdropOnly);
#endif
gpu_phase::mark(immediate,"XR_color_transfer");
{timeline::Scope transferTime("XR color transfer");if(overlayCanvas)scene.composite_perspective_canvas(immediate,sceneOutput,output,format,hud);else blit->render(immediate,sceneOutput,output,format,false,TextureBlit::ColorTarget::LinearCompositor);}
#ifdef P5R_FRAME_UI_TRACE
    if(tracked.lastEye){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(scene.save_presentation_trace(immediate,module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"ui-trace"))log("UI_TRACE captured current scene=%llu",static_cast<unsigned long long>(sceneFrames));if(SUCCEEDED(com))CoUninitialize();}
#endif
    if(tracked.lastEye&&!backdropOnly&&displayed.get()==&scene&&displayedWorldQualified)scene.queue_backdrop_quality(immediate);
    if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_XR stereo xr_sequence=%llu refreshed_scenes=%llu native_camera_sequence=%llu render_mask=%u source=LIVE_GAME_SNAPSHOT",static_cast<unsigned long long>(tracked.sequence),static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(camera.sequence),tracked.renderMask);
    if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_LIGHTING deferred_lights=%u update=PER_EYE",scene.deferred_lights());
    if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_XR secondary_perspective_cameras=%u head_delta=ABSOLUTE primary_delta=NATIVE_COMPENSATED",scene.secondary_cameras());
}
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
struct LiveGpuAudit {
    ComPtr<ID3D11Query> disjoint,end;std::unique_ptr<gpu_phase::Audit> audit;bool pending{};
    void begin(const XrRuntime::Frame& frame){
        if(pending){D3D11_QUERY_DATA_TIMESTAMP_DISJOINT f{};UINT64 last{};if(immediate->GetData(disjoint.Get(),&f,sizeof(f),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK&&immediate->GetData(end.Get(),&last,sizeof(last),D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK){if(!f.Disjoint)audit->dump(immediate,f.Frequency,last);audit.reset();pending=false;}}
        if(audit||frame.sequence%24)return;
        if(!disjoint){D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};require(SUCCEEDED(device->CreateQuery(&q,&disjoint)),"Live audit disjoint");q.Query=D3D11_QUERY_TIMESTAMP;require(SUCCEEDED(device->CreateQuery(&q,&end)),"Live audit end");}
        audit=std::make_unique<gpu_phase::Audit>(device,"live_stereo",frame.sequence);immediate->Begin(disjoint.Get());audit->mark(immediate,"pair_begin");
    }
    void finish(){if(audit&&!pending){immediate->End(end.Get());immediate->End(disjoint.Get());pending=true;}}
} liveGpuAudit;
#endif
void track_xr_frame(const XrRuntime::Frame& tracked){
#ifdef P5R_FRAME_FG_RUNTIME
    fgObservedPeriod=tracked.predictedPeriod;
#endif
    if(!anchored){anchor=tracked.head;anchored=true;log("LIVE_XR anchor world_scale=100 source=REFRESHED_NATIVE_RECORDINGS");}
    const bool nativeRecenter=tracked.firstEye&&runtimeRecenter.update(tracked.referenceSpaceGeneration);
    if(tracked.firstEye&&(pendingRecenter||nativeRecenter)){const bool keyboardRecenter=pendingRecenter;pendingRecenter=false;

        anchor=recentered_anchor(tracked.head,nativeRecenter?Pose{}:anchor);
#ifdef P5R_FRAME_FG_RUNTIME
        if(fgRender)fgRender->invalidate();
#endif
#ifdef P5R_FRAME_DLSS
        if(reconstruction)reconstruction->invalidate_history();
#endif
#ifdef P5R_FRAME_FSR
        if(fsrReconstruction)fsrReconstruction->invalidate_history();
#endif
        log("LIVE_XR recentered source=%s key=0x%02X reference_generation=%llu position=RESET heading=RESET horizon=LEVEL session=UNCHANGED",nativeRecenter?(keyboardRecenter?"HEADSET_AND_KEYBOARD":"HEADSET_RUNTIME"):"KEYBOARD",recenterKey,static_cast<unsigned long long>(tracked.referenceSpaceGeneration));
    }
    if(tracked.firstEye){cullingDisplayPeriod=tracked.predictedPeriod>0?tracked.predictedPeriod:cullingDisplayPeriod;lastVrCameraSource=displayedCamera.source;camera_driver::Request request;request.enabled=1;request.sequence=tracked.sequence;request.headViewDelta=tracked_view_delta(tracked.head,anchor,100);request.stereo=1;request.head=tracked.head;for(unsigned i=0;i<2;++i){const auto& view=tracked.cullingViewsKnown?tracked.cullingViews[i]:tracked.views[i];request.eyes[i]={view.pose,view.fov};}request.angularGuard=.20943951f;request.translationGuardMeters=.04f;
if(tracked.nextViewsKnown){request.predicted=1;request.predictedHead=tracked.nextHead;for(unsigned i=0;i<2;++i)request.predictedEyes[i]={tracked.nextViews[i].pose,tracked.nextViews[i].fov};}
require(setVisibility(&request)==0,"tracked visibility request rejected");require(setCamera(&request)==0,"tracked native camera request rejected");
if(tracked.sequence%120==0)log("CULLING_FORECAST sequence=%llu predicted=%u horizon_ms=%.2f angular_guard_deg=12 translation_guard_m=.04 base=ACTIVE_GAME_OR_FIRST_PERSON",static_cast<unsigned long long>(tracked.sequence),request.predicted,tracked.nextViewsKnown?double(tracked.nextPredictedTime-tracked.predictedTime)*1e-6:0);}
}
void xr_render(void*,const XrRuntime::Frame& tracked,UINT eye,ID3D11Texture2D* output,DXGI_FORMAT format){
    if(tracked.firstEye){const auto stamp=timeline::now();timeline::span("XR scene used",stamp,stamp,displayedRecording);if(displayedStarted)timeline::span("XR source age ms",stamp,stamp,GetTickCount64()-displayedStarted);}
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
    if(tracked.firstEye)liveGpuAudit.begin(tracked);
    gpu_phase::Scope auditScope(liveGpuAudit.pending?nullptr:liveGpuAudit.audit.get());
    struct EndAudit{bool last;~EndAudit(){if(last)liveGpuAudit.finish();}}endAudit{tracked.lastEye};
#endif
#ifdef P5R_FRAME_FG_RUNTIME
    if(!fgTrackingDone)track_xr_frame(tracked);
#else
    track_xr_frame(tracked);
#endif
#ifdef P5R_FRAME_DYNAMIC_CAMERA
    const bool panel=tracked.firstEye?bool(fallbackImage&&(!displayed||sceneContinuity.needs_panel(GetTickCount64(),lastVerifiedScene))):fallbackMode;
    if(tracked.firstEye&&panel!=fallbackMode){fallbackMode=panel;log("LIVE_XR camera_mode=%s session=KEPT_ALIVE",panel?"LIVE_IMAGE_PANEL":displayed&&displayed->ui_only()?"NATIVE_UI_PLANE":"TRACKED_STEREO");if(reconstruction)reconstruction->invalidate_history();if(fsrReconstruction)fsrReconstruction->invalidate_history();}
    if(panel){D3D11_TEXTURE2D_DESC image{};fallbackImage->GetDesc(&image);D3D11_RENDER_TARGET_VIEW_DESC targetDesc{};targetDesc.Format=format;targetDesc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> target;require(SUCCEEDED(device->CreateRenderTargetView(output,&targetDesc,&target)),"Fallback panel target");if(menuWorld)xr_render_world(tracked,eye,output,format,*menuWorld,menuWorldCamera,menuWorldRecording,menuWorldPresentation,menuWorldOutput.Get(),false,true);else{const float black[]{0,0,0,1};immediate->ClearRenderTargetView(target.Get(),black);}const auto panelProjection=hud_projection(tracked.views[eye].pose,uiHeadLocked?tracked.head:anchor,tracked.views[eye].fov,float(image.Width)/image.Height);blit->render(immediate,fallbackImage.Get(),output,format,false,TextureBlit::ColorTarget::LinearCompositor,&panelProjection);if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_XR panel xr_sequence=%llu source=LIVE_PRESENTED_IMAGE session=KEPT_ALIVE retained_world=%u",static_cast<unsigned long long>(tracked.sequence),unsigned(bool(menuWorld)));return;}
#endif
    if(!displayed){D3D11_RENDER_TARGET_VIEW_DESC desc{};desc.Format=format;desc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> target;require(SUCCEEDED(device->CreateRenderTargetView(output,&desc,&target)),"XR warmup target");const float black[]{0,0,0,1};immediate->ClearRenderTargetView(target.Get(),black);return;}
    if(displayed->ui_only()){
        if(menuWorld)xr_render_world(tracked,eye,output,format,*menuWorld,menuWorldCamera,menuWorldRecording,menuWorldPresentation,menuWorldOutput.Get(),false,true);
        else{D3D11_RENDER_TARGET_VIEW_DESC desc{};desc.Format=format;desc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> target;require(SUCCEEDED(device->CreateRenderTargetView(output,&desc,&target)),"Menu warmup backdrop");const float black[]{0,0,0,1};immediate->ClearRenderTargetView(target.Get(),black);}
        const auto canvas=displayed->ui_canvas_extent();const auto hud=hud_projection(tracked.views[eye].pose,uiHeadLocked?tracked.head:anchor,tracked.views[eye].fov,float(canvas.width)/canvas.height);
        displayed->composite_ui(immediate,eye,output,format,hud);
        if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_XR ui_canvas=HEADSET_NATIVE camera_mode=UI_PLANE stereo_world=%s upscaling=UI_BYPASSED raster=%u,%u",menuWorld?"RETAINED_TRACKED_SCENE":"NOT_YET_AVAILABLE",displayed->presentation_extent().width,displayed->presentation_extent().height);return;
    }
    if(displayed->perspective_canvas()&&menuWorld){xr_render_world(tracked,eye,output,format,*menuWorld,menuWorldCamera,menuWorldRecording,menuWorldPresentation,menuWorldOutput.Get(),false,true);xr_render_world(tracked,eye,output,format,*displayed,displayedCamera,displayedRecording,displayedPresentation,xrSource.Get(),true);if(tracked.lastEye&&tracked.sequence%120==0)log("LIVE_XR perspective_canvas=STEREO ui=HEADSET_NATIVE world=RETAINED_TRACKED_SCENE");return;}
    xr_render_world(tracked,eye,output,format,*displayed,displayedCamera,displayedRecording,displayedPresentation,xrSource.Get());
}
#ifdef P5R_FRAME_FG_RUNTIME
#include "src/renderer/runtime/experimental_fg_runtime.inl"
XrRuntime::RenderedView xr_render_fg(void*,const XrRuntime::Frame& tracked,UINT eye,ID3D11Texture2D* output,DXGI_FORMAT format){
    if(tracked.firstEye){
        const bool previousSuspension=fgSourceSuspended;
        fgSourceSuspended=false;fgFrameReady=false;fgUsingRealFallback=false;fgHadCompletePair=false;track_xr_frame(tracked);
        try{
            const bool panel=fallbackImage&&(!displayed||sceneContinuity.needs_panel(GetTickCount64(),lastVerifiedScene));
            const auto source=fg_scene_view(panel);
            fgComposingRetained=source.frozen;fgComposingPanel=panel;
            const bool prepared=fg_prepare_runtime(tracked,source);
            const bool regular=prepared&&!pendingRecenter&&source.graph&&!tracked.monoscopic&&!tracked.alternating&&tracked.renderMask==3;
            const bool sourceReady=regular&&source.ready();
            if(!sourceReady){
                fgSourceSuspended=regular&&fgRender&&fgSourceContinuity.suspend(GetTickCount64(),source.camera.source,tracked.resolutionGeneration,tracked.predictedPeriod,fgRender->status().multiplier);
                if(!fgSourceSuspended)fg_leave_mode();
                else if(!previousSuspension){

                    if(reconstruction)reconstruction->invalidate_history();
                    if(fsrReconstruction)fsrReconstruction->invalidate_history();
                    log("FG_SOURCE transient_gap=ORDINARY_STEREO history=PRESERVED native_cap=PRESERVED");
                }
                if(tracked.sequence%120==0)log("FG_SESSION unavailable panel=%u graph=%u ui_only=%u canvas=%u late_ui=%u source=%u joined=%llu rejected=%llu motion_reason=%s ui_reason=%s",unsigned(panel),unsigned(bool(displayed)),unsigned(displayed&&displayed->ui_only()),unsigned(displayed&&displayed->perspective_canvas()),unsigned(displayed&&displayed->late_ui_available()),unsigned(displayed&&bool(displayed->fg_source())),static_cast<unsigned long long>(fgEndpointJoined),static_cast<unsigned long long>(fgEndpointRejected),fgEndpointReason.c_str(),displayed?displayed->late_ui_reason().c_str():"No graph");
            }else{
                if(previousSuspension){if(reconstruction)reconstruction->invalidate_history();if(fsrReconstruction)fsrReconstruction->invalidate_history();}
                fgSourceContinuity.accept(GetTickCount64(),source.camera.source,tracked.resolutionGeneration);
                FgRenderSession::Endpoint current;current.sequence=tracked.sequence;current.time=tracked.predictedTime;current.period=tracked.predictedPeriod;current.resolution=tracked.resolutionGeneration;
                for(UINT i=0;i<2;++i)current.views[i]={tracked.views[i].pose,tracked.views[i].fov};
                std::optional<FgRenderSession::Endpoint> future;if(tracked.generationViewsKnown){future=current;future->time=tracked.generationTime;for(UINT i=0;i<2;++i)future->views[i]={tracked.generationViews[i].pose,tracked.generationViews[i].fov};}
                FgRenderSession::Scene scene;scene.graph=source.graph;scene.camera=source.camera.source;scene.recording=source.recording;scene.presentation=source.presentation;scene.baseView=source.camera.baseView;scene.nativeHead=source.camera.headViewDelta;scene.anchor=anchor;scene.nearZ=source.camera.nearZ;scene.farZ=source.camera.farZ;scene.frozenWorld=source.frozen;
                struct Real {const XrRuntime::Frame* tracked;FrameReplay* scene;camera_driver::Applied camera;uint64_t recording,presentation;ID3D11Texture2D* retainedRaster;} real{&tracked,source.graph,source.camera,source.recording,source.presentation,source.frozen?menuWorldOutput.Get():nullptr};
                fgFrameReady=fgRender->render_pair(immediate,scene,current,future,&real,+[](void* user,const FgRenderSession::EyeRequest& request,ID3D11Texture2D* destination){
                    ++fgWorldEyeRenders;auto& real=*static_cast<Real*>(user);const auto& view=request.endpoint.views[request.eye];const auto canvas=real.scene->ui_canvas_extent();
                    auto rasterTarget=destination;
                    if(real.retainedRaster){D3D11_TEXTURE2D_DESC a{},b{};real.retainedRaster->GetDesc(&a);destination->GetDesc(&b);if(a.Width!=b.Width||a.Height!=b.Height)rasterTarget=real.retainedRaster;}
                    const auto render=[&]()->bool{
                    const auto hud=hud_projection(view.pose,uiHeadLocked?real.tracked->head:anchor,view.fov,float(canvas.width)/canvas.height);
                    real.scene->set_unmodified_camera_delta(tracked_view_delta(view.pose,anchor,100));
                    TemporalHistory::Source stamp;stamp.recording=real.recording;stamp.presentation=real.presentation;stamp.camera=real.camera.source;stamp.baseView=real.camera.baseView;stamp.motionRecording=request.motionRecording;stamp.motionPresentation=request.motionPresentation;
#ifdef P5R_FRAME_FSR
                    if(fsrPreferences.enabled){if(!fsrReconstruction)return false;return fsrReconstruction->render(*real.scene,immediate,request.eye,request.delta,rasterTarget,view.fov,hud,stamp,float(std::clamp(double(request.sourceInterval)*1e-6,1.,250.)),{real.camera.nearZ,real.camera.farZ,100},false,&request.fg);}
#endif
#ifdef P5R_FRAME_DLSS
                    if(upscalingPreferences.enabled){if(!reconstruction)return false;return reconstruction->render(*real.scene,immediate,request.eye,request.delta,rasterTarget,view.fov,hud,stamp,float(std::clamp(double(request.sourceInterval)*1e-6,1.,250.)),false,&request.fg);}
#endif
                    real.scene->render_eye(immediate,request.eye,request.delta,rasterTarget,&view.fov,&hud,nullptr,nullptr,nullptr,false,&request.fg);return true;
                    };
                    const bool rendered=render();
                    if(rendered&&rasterTarget!=destination)blit->render(immediate,rasterTarget,destination,DXGI_FORMAT_R8G8B8A8_UNORM,false,TextureBlit::ColorTarget::DisplayEncoded);
                    return rendered;
                });
                if(!fgFrameReady&&!fgRender->status().fault){

                    fgRetryAfter=GetTickCount64()+2000;fgRuntimeReason="SOURCE_RENDER_RETRY";
                    log("FG_SESSION source_retry_ms=2000 reason=%s",fgRender->status().reason.c_str());
                }
                fgHadCompletePair=fgFrameReady;
                if(fgFrameReady)fgRendered=fgRender->rendered();
                fg_finish_render(tracked);
                if(fgFrameReady)displayed->set_battle_hud_view(tracked_view_delta(tracked.head,anchor,100),{std::min(fgRendered.views[0].fov.left,fgRendered.views[1].fov.left),std::max(fgRendered.views[0].fov.right,fgRendered.views[1].fov.right),std::min(fgRendered.views[0].fov.down,fgRendered.views[1].fov.down),std::max(fgRendered.views[0].fov.up,fgRendered.views[1].fov.up)});if(fgFrameReady)for(UINT i=0;i<2;++i){const auto& view=fgRendered.views[i];const auto canvas=displayed->ui_canvas_extent();const auto hud=hud_projection(view.pose,uiHeadLocked?tracked.head:anchor,view.fov,float(canvas.width)/canvas.height);const auto hudEye=tracked_view_delta(view.pose,anchor,100);if(source.frozen){blit->render_rgb_alpha(immediate,fgRender->world(i),fgRender->real_alpha(i),fgComposed[i].Get());}else if(!displayed->composite_frame_ui(immediate,i,fgRender->world(i),fgRender->real_alpha(i),fgComposed[i].Get(),hud,&hudEye,&view.fov)){fgRuntimeReason="UI_COMPOSITION_REJECTED";fgFrameReady=false;}}
                const auto status=fgRender->status();if(status.fault){fgRuntimeReason="PROVIDER_FAULT";fgFeatureFault.store(true);}
                if(tracked.sequence%120==0)log("FG_SESSION evaluated=%llu generated=%llu scheduled_generated=%llu scheduled_real=%llu bypassed=%llu ready=%u reason=%s",static_cast<unsigned long long>(status.evaluated),static_cast<unsigned long long>(status.generated),static_cast<unsigned long long>(status.generatedPresentations),static_cast<unsigned long long>(status.realPresentations),static_cast<unsigned long long>(status.bypassed),unsigned(fgFrameReady),status.reason.c_str());
                if(!fgFrameReady)fg_leave_mode();
            }
        }catch(const std::exception& error){fgFrameReady=false;fgRuntimeReason="RUNTIME_EXCEPTION";fg_leave_mode();log("FG_SESSION bypass reason=%s ordinary_stereo=ACTIVE",error.what());if(fgRender){fgRender->invalidate();fgRetryAfter=GetTickCount64()+2000;}
            else if(!fg_retryable_initialization(error,SUCCEEDED(device->GetDeviceRemovedReason())))fgFeatureFault.store(true);
            else{fgRuntimeReason="STARTUP_RESOURCE_RETRY";const auto now=GetTickCount64();const auto delay=fgRuntimeRecovery.failed(now);fgRetryAfter=now>UINT64_MAX-delay?UINT64_MAX:now+delay;log("FG_SESSION initialization_retry_ms=%llu backend=%s reason=%s",static_cast<unsigned long long>(delay),fgBackend==FrameGenerationBackend::FSR31?"AMD_FSR31":"NVIDIA_DLSS",error.what());}}
    }
    if(tracked.firstEye&&!fgFrameReady&&!fgSourceSuspended)fg_leave_mode();
    if(fgFrameReady){
        blit->render(immediate,fgComposed[eye].Get(),output,format,false,TextureBlit::ColorTarget::LinearCompositor);
        if(fgComposingRetained){

            auto shown=tracked;for(UINT i=0;i<2;++i){shown.views[i].pose=fgRendered.views[i].pose;shown.views[i].fov=fgRendered.views[i].fov;}
            shown.predictedTime=fgRendered.time;

            if(fgComposingPanel&&fallbackImage){D3D11_TEXTURE2D_DESC image{};fallbackImage->GetDesc(&image);const auto hud=hud_projection(shown.views[eye].pose,uiHeadLocked?shown.head:anchor,shown.views[eye].fov,float(image.Width)/image.Height);blit->render(immediate,fallbackImage.Get(),output,format,false,TextureBlit::ColorTarget::LinearCompositor,&hud);}
            else if(displayed&&displayed->ui_only()){const auto canvas=displayed->ui_canvas_extent();const auto hud=hud_projection(shown.views[eye].pose,uiHeadLocked?shown.head:anchor,shown.views[eye].fov,float(canvas.width)/canvas.height);displayed->composite_ui(immediate,eye,output,format,hud);}
            else if(displayed&&displayed->perspective_canvas())xr_render_world(shown,eye,output,format,*displayed,displayedCamera,displayedRecording,displayedPresentation,xrSource.Get(),true);
        }
        return {fgRendered.views[eye].pose,fgRendered.views[eye].fov,std::max(tracked.predictedTime,fgRendered.time)};
    }
    if(tracked.firstEye&&fgHadCompletePair)++fgDuplicatePairs;
    struct Tracked{Tracked(){fgTrackingDone=true;}~Tracked(){fgTrackingDone=false;}}guard;xr_render(nullptr,tracked,eye,output,format);return {tracked.views[eye].pose,tracked.views[eye].fov};
}
#endif
void xr_observe(void*,const XrRuntime::Frame& tracked,UINT eye,ID3D11Texture2D* output,DXGI_FORMAT format){
#ifdef P5R_FRAME_DYNAMIC_CAMERA
    const bool capturePanel=fallbackMode
        ;
#else
    constexpr bool capturePanel=false;
#endif
    if(tracked.renderMask!=3&&!tracked.blackMask&&!tracked.monoscopic)return;
    try{
    if(tracked.firstEye&&captureRequested.exchange(false)){
#ifdef P5R_FRAME_UI_MOTION
        ui_motion::arm();captureScheduled=false;log("UI_MOTION armed next 40 native-oracle source frames");
#else
        capturedPairs=0;nextEyeCapture=0;captureScheduled=true;
#endif
    }
#ifdef P5R_FRAME_UI_MOTION
    if(tracked.lastEye&&displayed)ui_motion::capture(device,immediate,*displayed,output,sceneFrames,tracked.sequence,module_dir()/L"logs"/P5R_FRAME_OUTPUT);
#endif
    unsigned captureLimit=liveHeadset?1u:4u;
#ifdef P5R_FRAME_AUTOSTART
    if(captureScheduled)
#endif
    if(tracked.firstEye&&capturedPairs<captureLimit&&GetTickCount64()>=nextEyeCapture)captureEyeSequence=tracked.sequence;
    if(tracked.sequence==captureEyeSequence){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);require(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE,"headset capture COM");auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT;std::filesystem::create_directories(folder);synthetic::save_png(device,output,format,folder/(eye?L"headset-right.png":L"headset-left.png"),format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB&&format!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
#ifdef P5R_FRAME_RETAINED_DIAGNOSTICS
if(tracked.firstEye)save_retained_debug("captured");
#endif
if(SUCCEEDED(com))CoUninitialize();std::ofstream meta(folder/(eye?L"headset-right.json":L"headset-left.json"));meta<<"{\"world_width\":"<<(displayed?displayed->render_extent().width:0)<<",\"world_height\":"<<(displayed?displayed->render_extent().height:0)<<",\"render_mask\":"<<tracked.renderMask<<" ,\"black_mask\":"<<tracked.blackMask<<",\"alternate_eye_rendering\":"<<unsigned(tracked.alternating)<<",\"monoscopic\":"<<unsigned(tracked.monoscopic)<<",\"submitted_width\":"<<tracked.views[eye].extent.width<<",\"submitted_height\":"<<tracked.views[eye].extent.height<<",\"recommended_width\":"<<xr->recommended(eye).width<<",\"recommended_height\":"<<xr->recommended(eye).height<<",\"xr_sequence\":"<<tracked.sequence<<",\"scene_sequence\":"<<sceneFrames<<",\"native_camera_sequence\":"<<displayedCamera.sequence<<",\"base_restored\":"<<displayedCamera.sourceRestored<<",\"visibility_changed\":"<<displayedCamera.visibilityChanged<<",\"swapchain_format\":"<<unsigned(format)<<",\"retained_world\":"<<unsigned(bool(menuWorld))<<",\"submission_color\":\"linear_compositor\",\"content_mode\":\""<<(capturePanel?"live_image_panel":displayed&&displayed->ui_only()?"native_ui_canvas":tracked.monoscopic?"world_mono":"world_stereo")<<"\",\"ui_near_overlays\":"<<(displayed?displayed->near_overlay_draws():0)<<",\"ui_raster_width\":"<<(displayed?displayed->presentation_extent().width:0)<<",\"ui_raster_height\":"<<(displayed?displayed->presentation_extent().height:0)<<",\"logical_ui_width\":"<<(displayed?displayed->ui_canvas_extent().width:0)<<",\"logical_ui_height\":"<<(displayed?displayed->ui_canvas_extent().height:0)
<<"}";log("LIVE_XR captured eye=%u xr_sequence=%llu scene=%llu",eye,static_cast<unsigned long long>(tracked.sequence),static_cast<unsigned long long>(sceneFrames));if(tracked.lastEye){nextEyeCapture=GetTickCount64()+30000;++capturedPairs;}}
    }catch(const std::exception& error){captureScheduled=false;capturedPairs=4;log("LIVE_XR capture_failed reason=%s",error.what());}
}

#endif
ShaderFacts(*facts)(ID3D11DeviceChild*){};std::filesystem::path shaderFolder;std::unordered_map<std::string,std::vector<unsigned char>> code;
uint64_t(*contextId)(ID3D11DeviceChild*){};std::atomic<uint64_t> sourceId{};ComPtr<ID3D11DeviceContext> discoveredSource;std::unordered_map<ID3D11DeviceContext*,unsigned> discoveryDraws;BackgroundStatus(*coreBackground)(){};std::unordered_map<uintptr_t,uint64_t> drawContexts;
using Finish=HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,BOOL,ID3D11CommandList**);Finish originalFinish{};
using Begin=ExecutionToken(*)(ID3D11DeviceContext*,ID3D11CommandList*,BOOL);Begin originalBegin{};
using End=void(*)(ID3D11DeviceContext*,BOOL,ExecutionToken);End originalEnd{};
using PresentEnd=void(*)(const Presentation&,HRESULT);PresentEnd originalPresentEnd{};
using PresentBegin=Presentation(*)(IDXGISwapChain*,uint64_t,UINT);PresentBegin originalPresentBegin{};
thread_local uint64_t nativePresentStarted{};uint64_t presentOrdinal{};
Presentation present_begin(IDXGISwapChain* chain,uint64_t count,UINT flags){
    auto result=originalPresentBegin(chain,count,flags);if(GetCurrentThreadId()==thread&&!(flags&DXGI_PRESENT_TEST))nativePresentStarted=timeline::now();return result;
}
#ifdef P5R_FRAME_PRESENT_MODE
using ProxyPresent=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);ProxyPresent originalProxy{};
using ProxyPresent1=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*,UINT,UINT,const DXGI_PRESENT_PARAMETERS*);ProxyPresent1 originalProxy1{};
thread_local unsigned proxyDepth{};
UINT desktop_sync(UINT sync,UINT flags){
#ifdef P5R_BENCH_UNSYNC
    return vr_desktop_sync(sync,flags,anchored&&!ending);
#else
    return sync;
#endif
}
bool vr_mirror_active();
struct MirrorScope {bool active,owned;MirrorScope(bool vr,bool owns):active(vr),owned(owns){vrMirrorDepth+=active;ownedMirrorDepth+=owned;}~MirrorScope(){vrMirrorDepth-=active;ownedMirrorDepth-=owned;}};
struct ProxyScope{explicit ProxyScope(UINT requested,UINT effective){if(proxyDepth++==0&&GetCurrentThreadId()==thread){const auto time=timeline::now();timeline::span("Desktop sync interval",time,time,effective);timeline::span("Desktop requested sync",time,time,requested);}}~ProxyScope(){--proxyDepth;}};
#ifdef P5R_FRAME_MENU_CENSUS
void menu_census_present();
#endif
HRESULT STDMETHODCALLTYPE proxy_present(IDXGISwapChain* chain,UINT sync,UINT flags){const auto effective=desktop_sync(sync,flags);ProxyScope scope(sync,effective);const auto plan=vr_mirror_present(effective,flags,GetCurrentThreadId()==thread&&vr_mirror_active(),benchmarkNonblockingMirror);MirrorScope mirror(plan.vrActive,plan.ownsBusy||(ownedMirrorDepth&&(flags&DXGI_PRESENT_DO_NOT_WAIT)));
#ifdef P5R_FRAME_DYNAMIC_CAMERA
if(proxyDepth==1)capture_fallback(chain,flags);
#ifdef P5R_FRAME_MENU_CENSUS
if(proxyDepth==1)menu_census_present();
#endif
#endif
const auto result=originalProxy(chain,effective,plan.flags);return vr_mirror_result(result,vrMirrorDepth!=0,ownedMirrorDepth!=0);}
HRESULT STDMETHODCALLTYPE proxy_present1(IDXGISwapChain1* chain,UINT sync,UINT flags,const DXGI_PRESENT_PARAMETERS* parameters){const auto effective=desktop_sync(sync,flags);ProxyScope scope(sync,effective);const auto plan=vr_mirror_present(effective,flags,GetCurrentThreadId()==thread&&vr_mirror_active(),benchmarkNonblockingMirror);MirrorScope mirror(plan.vrActive,plan.ownsBusy||(ownedMirrorDepth&&(flags&DXGI_PRESENT_DO_NOT_WAIT)));
#ifdef P5R_FRAME_DYNAMIC_CAMERA
if(proxyDepth==1)capture_fallback(chain,flags);
#ifdef P5R_FRAME_MENU_CENSUS
if(proxyDepth==1)menu_census_present();
#endif
#endif
const auto result=originalProxy1(chain,effective,plan.flags,parameters);return vr_mirror_result(result,vrMirrorDepth!=0,ownedMirrorDepth!=0);}
#endif
struct Execution{ID3D11DeviceContext* context{};ID3D11CommandList* list{};BOOL restore{};ExecutionToken token{};std::unique_ptr<NativeSnapshotExecution> snapshot;};thread_local std::vector<Execution> executions;
std::wstring setting(const std::wstring& key){wchar_t text[32768]{};GetPrivateProfileStringW(L"Bridge",key.c_str(),L"",text,32768,(module_dir()/P5R_FRAME_SETTINGS).c_str());return text;}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
uintptr_t symbol(const std::wstring& key){static std::unordered_map<HMODULE,std::wstring> hashes;const auto module=GetModuleHandleW(setting(key+L"Module").c_str());if(!module)return 0;if(!hashes.contains(module)){wchar_t path[32768]{};if(!GetModuleFileNameW(module,path,32768))return 0;hashes[module]=exact_guard::sha(path);}if(hashes[module]!=setting(key+L"Sha256"))return 0;const auto rva=exact_guard::integer(setting(key+L"Rva"));const auto address=reinterpret_cast<uintptr_t>(module)+rva;return rva&&exact_guard::matches(module,address,setting(key+L"Prefix"))?address:0;}
bool matches(ID3D11DeviceContext* c){if(!source||!c)return false;if(c==source)return true;
    struct Alias{ComPtr<ID3D11DeviceContext> owner;bool same;};thread_local std::unordered_map<ID3D11DeviceContext*,Alias> aliases;
    if(auto known=aliases.find(c);known!=aliases.end())return known->second.same;
    if(contextId&&sourceId){const bool same=contextId(c)==sourceId;if(aliases.size()<32)aliases.emplace(c,Alias{c,same});return same;}ComPtr<ID3D11DeviceContext> base,expected;return c&&SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&base)))&&SUCCEEDED(source.load()->QueryInterface(IID_PPV_ARGS(&expected)))&&base.Get()==expected.Get();}
bool benchmarkBaseline{},benchmarkRequireForeground{},benchmarkArena{},benchmarkDisableInputCache{},benchmarkReuseViews{true};unsigned captureWarmupFrames{3},capturePipelineDepth{2};
bool vr_mirror_active(){return anchored&&!ending&&(liveHeadset?bool(xr)&&!xr->stopped():bool(resourcePool)&&!benchmarkBaseline);}

#ifdef P5R_FRAME_PRESENTATION_SIZE
Extent requestedWorld{},requestedPresentation{},benchmarkWorld{},benchmarkPresentation{};
using WorldSizeSet=DWORD(WINAPI*)(void*);WorldSizeSet worldSizeSet{},worldSizeStop{};
void world_size_request(Extent world,Extent presentation){
    require(worldSizeSet&&worldSizeStop&&world.width&&world.height&&presentation.width&&presentation.height,"Native world size driver unavailable");
    struct Request{uint32_t bytes,width,height,leaseMs;}request{16,world.width,world.height,30000};require(worldSizeSet(&request)==0,"Native world size request rejected");
    if(world.width!=requestedWorld.width||world.height!=requestedWorld.height||presentation.width!=requestedPresentation.width||presentation.height!=requestedPresentation.height)log("RESOLUTION_PLAN world=%u,%u presentation=%u,%u ui=HEADSET_NATIVE layout=NATIVE_CANVAS",world.width,world.height,presentation.width,presentation.height);
    requestedWorld=world;requestedPresentation=presentation;
}
void world_size_release(){if(worldSizeStop)worldSizeStop(nullptr);requestedWorld=requestedPresentation={};}
#ifdef P5R_FRAME_SUPERRESOLUTION
Extent world_input_for(Extent output){
#ifdef P5R_FRAME_FSR
    if(fsrPreferences.enabled){
        const auto now=GetTickCount64();if(fsrNativeFallback&&now<nextFsrAttempt)return output;
        try{
            if(!fsrReconstruction||fsrNativeFallback||!fsrReconstruction->status().supported||fsrReconstruction->status().fault){
                if(fsrReconstruction){if(!fsrReconstruction->shutdown())return output;fsrReconstruction.reset();}
                fsrReconstruction=std::make_unique<FsrReplay>(device);
            }
            require(fsrReconstruction->status().supported,fsrReconstruction->status().reason.c_str());
            const auto input=fsrReconstruction->input_dimensions(output,fsrPreferences.options);
            if(fsrNativeFallback)log("LIVE_FSR recovered world=%u,%u output=%u,%u requested_quality=PRESERVED",input.width,input.height,output.width,output.height);
            fsrNativeFallback=false;fsrFallbackReason.clear();return input;
        }catch(const std::exception& e){
            if(!fsrNativeFallback||fsrFallbackReason!=e.what())log("LIVE_FSR fallback=NATIVE_STEREO retry_ms=2000 VR=KEPT_ACTIVE reason=%s",e.what());
            fsrNativeFallback=true;fsrFallbackReason=e.what();nextFsrAttempt=now+2000;return output;
        }
    }
#endif

    if(!upscalingPreferences.enabled)return output;
    const auto now=GetTickCount64();if(dlssNativeFallback&&now<nextDlssAttempt)return output;
    try{
      if(!reconstruction||dlssNativeFallback||!reconstruction->status().supported||reconstruction->status().fault){
        if(reconstruction){if(!reconstruction->shutdown())return output;reconstruction.reset();}
        reconstruction=std::make_unique<DlssReplay>(device,std::filesystem::exists(module_dir()/L"dlss"/L"nvngx_dlss.dll")?module_dir()/L"dlss":std::filesystem::path(P5R_DLSS_RUNTIME),std::filesystem::absolute(module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"ngx"));
      }
      require(reconstruction->status().supported,reconstruction->status().reason.c_str());
      const auto input=reconstruction->input_dimensions(output,upscalingPreferences.options).render;
      if(dlssNativeFallback)log("LIVE_DLSS recovered world=%u,%u output=%u,%u requested_quality=PRESERVED",input.width,input.height,output.width,output.height);
      dlssNativeFallback=false;dlssFallbackReason.clear();return input;
    }catch(const std::exception& error){
      if(!dlssNativeFallback||dlssFallbackReason!=error.what())log("LIVE_DLSS fallback=NATIVE_STEREO retry_ms=2000 VR=KEPT_ACTIVE reason=%s",error.what());
      dlssNativeFallback=true;dlssFallbackReason=error.what();nextDlssAttempt=now+2000;return output;
    }
}
#endif

#endif

std::set<void*> observedStateTargets;
bool state_checks_observed(ID3D11DeviceContext* context){
    if(!context)return false;
    const auto covered=[&](IUnknown* alias){auto table=*reinterpret_cast<void***>(alias);for(UINT slot:{23u,60u,64u,30u,37u,34u,110u,43u,44u,45u,35u,36u,7u,16u,119u,123u,26u,10u})if(!observedStateTargets.contains(table[slot]))return false;if(benchmarkShaderCache)for(UINT slot:{9u,11u})if(!observedStateTargets.contains(table[slot]))return false;return true;};
    if(!covered(context))return false;
    ComPtr<ID3D11DeviceContext1> one;if(FAILED(context->QueryInterface(IID_PPV_ARGS(&one)))||!covered(one.Get()))return false;
    ComPtr<ID3D11DeviceContext2> two;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&two)))&&!covered(two.Get()))return false;
    ComPtr<ID3D11DeviceContext3> three;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&three)))&&!covered(three.Get()))return false;
    ComPtr<ID3D11DeviceContext4> four;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&four)))&&!covered(four.Get()))return false;
    return true;
}
bool resource_bindings_observed(ID3D11DeviceContext* context){
    if(!context)return false;
    const auto covered=[&](IUnknown* alias){auto table=*reinterpret_cast<void***>(alias);for(UINT slot:{8u,25u,33u,34u,37u,68u,110u,131u})if(!observedStateTargets.contains(table[slot]))return false;return true;};
    ComPtr<ID3D11DeviceContext1> one;if(FAILED(context->QueryInterface(IID_PPV_ARGS(&one)))||!covered(one.Get()))return false;
    if(!covered(context))return false;
    ComPtr<ID3D11DeviceContext2> two;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&two)))&&!covered(two.Get()))return false;
    ComPtr<ID3D11DeviceContext3> three;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&three)))&&!covered(three.Get()))return false;
    ComPtr<ID3D11DeviceContext4> four;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&four)))&&!covered(four.Get()))return false;
    return true;
}
bool input_assembler_observed(ID3D11DeviceContext* context){
    if(!resource_bindings_observed(context))return false;
    const auto covered=[&](IUnknown* alias){auto table=*reinterpret_cast<void***>(alias);for(UINT slot:{17u,18u,19u,24u})if(!observedStateTargets.contains(table[slot]))return false;return true;};
    if(!covered(context))return false;
    ComPtr<ID3D11DeviceContext1> one;if(FAILED(context->QueryInterface(IID_PPV_ARGS(&one)))||!covered(one.Get()))return false;
    ComPtr<ID3D11DeviceContext2> two;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&two)))&&!covered(two.Get()))return false;
    ComPtr<ID3D11DeviceContext3> three;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&three)))&&!covered(three.Get()))return false;
    ComPtr<ID3D11DeviceContext4> four;if(SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&four)))&&!covered(four.Get()))return false;return true;
}
struct CaptureOptions {bool connectedUi{true},exactMask{true},stableDepth{true},uiAudit{},borrowSeeds{},coalesceStaging{},prefixGeometry{},skipReference{},identityUi{},borrowDrawViews{},borrowDrawSamplers{},cacheTextureRoutes{},cacheResourceBindings{},captureInputAssembler{},cacheInputFacts{},hashIndexRanges{},arenaGraphMetadata{},shareShaderMetadata{},cacheObserverLease{},borrowFixedStates{},observeUpdatesOnce{},borrowGraphSources{},cacheResourceDescriptions{};} captureOptions;
void benchmark_settings(){
#ifdef P5R_FRAME_DLSS
    dlssNativeFallback=false;nextDlssAttempt=0;dlssFallbackReason.clear();
#endif
#ifdef P5R_FRAME_SIMULATED_XR
    monoscopicRendering=setting(L"DiagnosticMonoscopic")==L"1";
#endif
captureOptions={setting(L"DiagnosticDisableConnectedCutin")!=L"1",setting(L"DiagnosticDisableExactMask")!=L"1",setting(L"DiagnosticDisableStableUiDepth")!=L"1",setting(L"UiFilterAudit")==L"1",setting(L"BorrowSnapshotSeeds")==L"1",setting(L"CoalesceStagingCopies")==L"1",setting(L"PrefixGeometrySeeds")==L"1",setting(L"SkipReferenceValidation")==L"1",setting(L"DiagnosticIdentityUi")==L"1",setting(L"BorrowDrawViews")==L"1",setting(L"BorrowDrawSamplers")==L"1",setting(L"CacheTextureRoutes")==L"1",setting(L"CacheResourceBindings")==L"1",setting(L"CaptureInputAssembler")==L"1",setting(L"CacheInputFacts")==L"1",setting(L"HashIndexRanges")==L"1",setting(L"ArenaGraphMetadata")==L"1",setting(L"ShareShaderMetadata")==L"1",setting(L"CacheObserverLease")==L"1",setting(L"BorrowFixedStates")==L"1",setting(L"ObserveUpdatesOnce")==L"1",setting(L"BorrowGraphSources")==L"1",setting(L"CacheResourceDescriptions")==L"1"};benchmarkNoOverwriteGeometry=setting(L"PreserveNoOverwriteGeometry")!=L"0";mappedConstantByteLimit=setting(L"MappedConstantByteLimit").empty()?0u:UINT(exact_guard::integer(setting(L"MappedConstantByteLimit")));require(mappedConstantByteLimit<=65536,"Mapped constant capture size");geometrySnapshotPageBytes=setting(L"GeometrySnapshotPageBytes").empty()?0u:UINT(exact_guard::integer(setting(L"GeometrySnapshotPageBytes")));require(!geometrySnapshotPageBytes||(!(geometrySnapshotPageBytes&(geometrySnapshotPageBytes-1))&&geometrySnapshotPageBytes>=4096&&geometrySnapshotPageBytes<=1048576),"Geometry snapshot page range");sceneBoundaryXrSubmit=setting(L"SceneBoundaryXrSubmit")==L"1";earlyXrPresentation=UINT64_MAX;benchmarkMinimumMs=setting(L"BenchmarkMinimumMs").empty()?5000:exact_guard::integer(setting(L"BenchmarkMinimumMs"));benchmarkWarmupScenes=setting(L"BenchmarkWarmupScenes").empty()?5:exact_guard::integer(setting(L"BenchmarkWarmupScenes"));require(benchmarkMinimumMs>=5000&&benchmarkMinimumMs<=60000&&benchmarkWarmupScenes>=5&&benchmarkWarmupScenes<=300,"Benchmark window and warmup bounds");benchmarkConstantAudit=setting(L"AuditConstantInputs")==L"1";benchmarkTileBegin=setting(L"DrawTileBegin").empty()?0u:UINT(exact_guard::integer(setting(L"DrawTileBegin")));benchmarkTileEnd=setting(L"DrawTileEnd").empty()?UINT32_MAX:UINT(exact_guard::integer(setting(L"DrawTileEnd")));require(benchmarkTileBegin<=benchmarkTileEnd,"Draw tile audit range");benchmarkTileStride=setting(L"DrawTileStride").empty()?1u:UINT(exact_guard::integer(setting(L"DrawTileStride")));require(benchmarkTileStride>=1&&benchmarkTileStride<=1024,"Draw tile stride range");
#ifndef P5R_FRAME_NO_GPU_TIMERS
gpuDiagnostics=setting(L"DiagnosticGpuTimers")==L"1";
#ifdef P5RVR_DEBUG_VR_ANALYZER
gpuDiagnostics=GetPrivateProfileIntW(L"Performance",L"NativeGpuTimers",gpuDiagnostics,(module_dir()/L"perf-overrides.ini").c_str())!=0;
#endif
#endif
benchmarkUiSamples=setting(L"UiSamples").empty()?1u:UINT(exact_guard::integer(setting(L"UiSamples")));require(benchmarkUiSamples==1||benchmarkUiSamples==2||benchmarkUiSamples==4||benchmarkUiSamples==8,"UI sample count");benchmarkFusedComposite=setting(L"FusedUpscaleComposite")==L"1";benchmarkConditionalProof=setting(L"ProveConditionalOutputs")==L"1";benchmarkLegacyConstants=setting(L"LegacyFullConstants")==L"1";benchmarkForeignWrites=setting(L"TrackForeignWrites")==L"1";benchmarkFullGeometry=setting(L"FullGeometryCopies")==L"1";benchmarkBatchCopies=setting(L"BatchSnapshotCopies")==L"1";benchmarkSelectiveConstants=setting(L"SelectiveConstantRefs")==L"1";benchmarkCpuArena=setting(L"CaptureCpuArena")==L"1";benchmarkReserveOperations=setting(L"ReserveFrameOperations")==L"1";benchmarkShaderCache=setting(L"CacheShaderBindings")==L"1";benchmarkVerifyCpu=setting(L"VerifyCpuUpdates")==L"1";benchmarkTileMode=setting(L"DrawTileMode").empty()?3u:UINT(exact_guard::integer(setting(L"DrawTileMode")));require(benchmarkTileMode<=3,"DrawTileMode range");benchmarkDrawTiles=setting(L"AuditDrawTiles")==L"1";benchmarkHashViews=setting(L"HashViewCache")==L"1";benchmarkFencedReference=setting(L"FenceReferenceReplay")!=L"0";benchmarkNativeTextures=setting(L"NativeReuseTextures")!=L"0";benchmarkNativeBuffers=setting(L"NativeReuseBuffers")!=L"0";benchmarkAuditRepeat=setting(L"AuditReplayRepeat")==L"1";benchmarkDiscardOutputs=setting(L"DiscardFullOutputs")==L"1";benchmarkArenaHandles=setting(L"ArenaDrawHandles")==L"1";benchmarkSeparateRetirement=setting(L"SeparateRetirementWorker")==L"1";benchmarkPruneUnused=setting(L"PruneUnusedPasses")==L"1";benchmarkContextPool=setting(L"CacheRecordingContexts")==L"1";benchmarkBatchState=setting(L"BatchImmediateState")==L"1";if(benchmarkSeparateRetirement&&!retirementWorker)retirementWorker=std::make_unique<FramePrepareWorker>([](FrameReplay&){throw std::logic_error("Retirement worker received preparation");},FramePrepareWorker::Role::Retirement);benchmarkConstantRanges=setting(L"BoundConstantRanges")==L"1";benchmarkGeometryCache=setting(L"CacheDefaultGeometry")==L"1";capturePipelineDepth=setting(L"CapturePipelineDepth").empty()?2u:unsigned(exact_guard::integer(setting(L"CapturePipelineDepth")));require(capturePipelineDepth>=1&&capturePipelineDepth<=4,"CapturePipelineDepth range");benchmarkSparseRanges=setting(L"SparseBufferRanges")==L"1";benchmarkNonblockingMirror=setting(L"NonBlockingDesktopMirror")==L"1";mirrorAttempts=mirrorBusy=mirrorOccluded=0;benchmarkDirectOutput=setting(L"DirectPresentationOutput")==L"1";benchmarkFlushSourceCopies=setting(L"FlushSourceCopies")==L"1";benchmarkStableCpuMetadata=setting(L"StableCpuMetadata")==L"1";benchmarkPipelineChecks=setting(L"CachePipelineChecks")==L"1";benchmarkCachePoolViews=setting(L"CachePoolViews")!=L"0";benchmarkRetainPoolMetadata=setting(L"RetainPoolMetadata")!=L"0";benchmarkQuiet=setting(L"QuietBenchmark")!=L"0";benchmarkFlushPairs=setting(L"FlushBenchmarkPairs")!=L"0";benchmarkPreciseTimers=setting(L"PreciseTimers")==L"1";benchmarkDirectReconstruction=setting(L"DirectReconstruction")==L"1";benchmarkBorrowResources=setting(L"BorrowDrawResources")==L"1";benchmarkLeanSeeds=setting(L"LeanSeedTextures")==L"1";benchmarkCacheUi=setting(L"CacheUiStates")!=L"0";benchmarkDedupNative=setting(L"DeduplicateNativeUpdates")==L"1";benchmarkNativeReuse=setting(L"ReuseNativeInvariants")==L"1";benchmarkBatchLogs=setting(L"BatchDiagnosticLogs")!=L"0";benchmarkPackVertex=setting(L"PackVertexConstants")==L"1";benchmarkTrimOutputs=setting(L"TrimInactiveOutputs")==L"1";benchmarkPackPixel=setting(L"PackPixelConstants")==L"1";benchmarkCompactMotion=setting(L"CompactMotionBindings")!=L"0";benchmarkCaptureMetadata=setting(L"CacheCaptureMetadata")!=L"0";benchmarkAsyncRetirement=setting(L"AsyncRetirement")==L"1";alternateEyeRendering=setting(L"AlternateEyeRendering")==L"1";alternateEyeBlackFrames=setting(L"AlternateEyeBlackFrames")!=L"0";captureWarmupFrames=setting(L"CaptureWarmupFrames").empty()?3u:unsigned(exact_guard::integer(setting(L"CaptureWarmupFrames")));require(captureWarmupFrames>=3&&captureWarmupFrames<=3600,"CaptureWarmupFrames range");benchmarkBaseline=false;benchmarkReuseViews=setting(L"ReuseCompatibleViews")!=L"0";
#ifndef P5R_FRAME_USER_SETTINGS
const auto uiAnchor=setting(L"UIAnchor");require(uiAnchor.empty()||uiAnchor==L"GameCamera"||uiAnchor==L"Head","UIAnchor must be GameCamera or Head");uiHeadLocked=uiAnchor==L"Head";log("UI_PLANE anchor=%s distance_m=2 native_aspect=PRESERVED",uiHeadLocked?"HEAD":"GAME_CAMERA_BEFORE_HMD");
#endif
#ifdef P5R_BENCH_BASELINE
    benchmarkBaseline=true;
#endif
#ifdef P5R_FRAME_SUPERRESOLUTION
#ifdef P5R_FRAME_USER_SETTINGS
    const auto core=GetModuleHandleW(L"P5R_VR.dll");const auto getSettings=core?reinterpret_cast<GetLaunchRenderSettings>(GetProcAddress(core,"P5RVrGetLaunchRenderSettings")):nullptr;require(getSettings!=nullptr,"Host 0.12.6 launch settings API is required");LaunchRenderSettings userSettings;auto settingsResult=getSettings(&userSettings);
    if(settingsResult==ERROR_INVALID_PARAMETER){userSettings.size=76;userSettings.abi=9;settingsResult=getSettings(&userSettings);}
    if(settingsResult==ERROR_INVALID_PARAMETER){

        userSettings.size=56;userSettings.abi=5;settingsResult=getSettings(&userSettings);
        if(settingsResult==ERROR_SUCCESS){wchar_t path[32768]{};require(GetModuleFileNameW(core,path,32768)!=0,"Mono toggle settings module path");userSettings.monoStereoToggleKey=read_mono_stereo_toggle_key(std::filesystem::path(path).parent_path()/L"P5R_VR.ini");}
    }
    require(settingsResult==ERROR_SUCCESS,"Host launch INI snapshot unavailable; inspect P5R_VR.ini and host log");
    if(auto getLive=reinterpret_cast<GetLiveRenderSettings>(GetProcAddress(core,"P5RVrGetLiveRenderSettings"))){
        LiveRenderSettings latest;if(getLive(&latest)==ERROR_SUCCESS){userSettings=latest.rendering;benchmarkUiSamples=latest.uiSamples;appliedUserSettings=latest;}
    }
    if(auto getInput=reinterpret_cast<controllers::GetSettings>(GetProcAddress(core,"P5RVRGetControllerSettings"))){controllers::Settings input;if(getInput(&input)==ERROR_SUCCESS){appliedControllerSettings=input;haveControllerSettings=true;}}
#ifdef P5R_FRAME_FG_RUNTIME
    fgBackend=userSettings.experimentalFgBackend;fgAutomaticCap=userSettings.experimentalFgAutoGameFrameLimit!=0;fgFeatureRequested=userSettings.experimentalFgEnabled!=0;fgRequestedMultiplier=std::max(1u,userSettings.experimentalFgMultiplier);fgFeatureFault.store(false);
#ifdef P5R_FRAME_FG_DEVELOPMENT
    fgProofCapture=setting(L"FrameGenerationProofCapture")==L"1";
    if(!setting(L"FrameGenerationProofBackend").empty()){const auto name=setting(L"FrameGenerationProofBackend");require(name==L"DLSS"||name==L"FSR3.1","Invalid private FG backend");fgBackend=name==L"FSR3.1"?FrameGenerationBackend::FSR31:FrameGenerationBackend::DLSS;}
    if(!setting(L"FrameGenerationProof").empty())fgFeatureRequested=setting(L"FrameGenerationProof")==L"1";
    if(!setting(L"FrameGenerationProofMultiplier").empty())fgRequestedMultiplier=UINT(exact_guard::integer(setting(L"FrameGenerationProofMultiplier")));
#endif
    log("FRAME_GENERATION_SETTINGS enabled=%u requested_multiplier=%u source=HOST_LAUNCH_SNAPSHOT",unsigned(fgFeatureRequested),fgRequestedMultiplier);
#endif

#ifdef P5R_FRAME_BENCHMARK_INI
    const auto benchmarkIni=setting(L"BenchmarkUserIni");
    if(!benchmarkIni.empty()){
        require(setting(L"LiveHeadset")==L"0","Explicit benchmark settings require offscreen rendering");
        require(std::filesystem::is_regular_file(benchmarkIni),"Explicit benchmark INI is missing");
        const auto selected=read_launch_render_settings(benchmarkIni);

        userSettings.upscaler=selected.upscaler;userSettings.dlssQuality=selected.dlssQuality;userSettings.dlssPreset=selected.dlssPreset;
        userSettings.fsrQuality=selected.fsrQuality;userSettings.fsrSharpening=selected.fsrSharpening;userSettings.fsrSharpness=selected.fsrSharpness;
        log("BENCH_USER_SETTINGS source=%ls quality=FILE output_percent=%u launch_ini=UNCHANGED",benchmarkIni.c_str(),userSettings.openxrRenderPercent);
    }
#endif
    require(userSettings.vrEnabled||setting(L"LiveHeadset")==L"0","VR.Enabled is false in the launch INI");
    fsrPreferences=fsr_preferences(userSettings);upscalingPreferences=dlss_preferences(userSettings);uiHeadLocked=userSettings.uiAnchor==RenderUiAnchor::Head;alternateEyeRendering=userSettings.alternateEyeRendering!=0;alternateEyeBlackFrames=userSettings.alternateEyeBlackFrames!=0;recenterKey=userSettings.recenterKey;monoStereoToggleKey=userSettings.monoStereoToggleKey;monoStereoPress.reset();recenterPress.reset();log("RECENTER_SETTINGS virtual_key=0x%02X loaded=HOST_STARTUP",recenterKey);const auto percent=userSettings.openxrRenderPercent;openxrRenderScale=float(percent)/100;
    wchar_t hostPath[32768]{};require(GetModuleFileNameW(core,hostPath,32768)!=0,"User settings module path");log("USER_RENDER_SETTINGS source=%ls loaded=HOST_SNAPSHOT updates=NATIVE_OK",(std::filesystem::path(hostPath).parent_path()/L"P5R_VR.ini").c_str());log("UI_PLANE anchor=%s distance_m=2 native_aspect=PRESERVED",uiHeadLocked?"HEAD":"GAME_CAMERA_BEFORE_HMD");
    if(fsrPreferences.enabled)log("FSR_SETTINGS version=3.1.2 backend=NATIVE_DX11 quality=%s sharpening=%u sharpness=%.3f",FsrD3D11::name(fsrPreferences.options.quality),unsigned(fsrPreferences.options.sharpening),fsrPreferences.options.sharpness);
#else
#ifdef P5R_FRAME_FSR
    fsrPreferences=read_fsr_preferences(module_dir()/P5R_FRAME_SETTINGS);if(fsrPreferences.enabled){upscalingPreferences={};log("FSR_SETTINGS version=3.1.2 backend=NATIVE_DX11 quality=%s sharpening=%u sharpness=%.3f",FsrD3D11::name(fsrPreferences.options.quality),unsigned(fsrPreferences.options.sharpening),fsrPreferences.options.sharpness);}else
#endif
    upscalingPreferences=read_dlss_preferences(module_dir()/P5R_FRAME_SETTINGS);const auto percent=setting(L"OpenXRRenderPercent").empty()?100:exact_guard::integer(setting(L"OpenXRRenderPercent"));require(percent>=10&&percent<=200,"OpenXR rendering percentage range");openxrRenderScale=float(percent)/100;
#endif
    log("UPSCALING_SETTINGS enabled=%u quality=%s openxr_dimension_percent=%llu ui=OUTPUT_RESOLUTION_AFTER_RECONSTRUCTION",unsigned(upscalingPreferences.enabled),DlssD3D11::name(upscalingPreferences.options.quality),static_cast<unsigned long long>(percent));
#endif
    if(!setting(L"BaselineOnly").empty())benchmarkBaseline=exact_guard::integer(setting(L"BaselineOnly"))!=0;
    liveHeadset=exact_guard::integer(setting(L"LiveHeadset"))!=0;
#ifdef P5R_FRAME_PRESENTATION_SIZE
    if(!liveHeadset){benchmarkPresentation={UINT(exact_guard::integer(setting(L"PresentationWidth"))),UINT(exact_guard::integer(setting(L"PresentationHeight")))};benchmarkWorld={UINT(exact_guard::integer(setting(L"WorldWidth"))),UINT(exact_guard::integer(setting(L"WorldHeight")))};require(benchmarkPresentation.width&&benchmarkPresentation.height,"Benchmark presentation dimensions");}
#endif
log("REFERENCE_VALIDATION policy=%s",liveHeadset?"DESKTOP_TEST_ONLY_LIVE_READBACKS_DISABLED":"STRICT_NATIVE_AND_PROJECTED_COMPARISONS");require(!liveHeadset||!benchmarkBaseline,"headset and baseline modes are mutually exclusive");
    const auto cacheSetting=setting(L"DisableInputCache");benchmarkDisableInputCache=!cacheSetting.empty()&&exact_guard::integer(cacheSetting)!=0;log("INPUT_CACHE_POLICY enabled=%u",unsigned(!benchmarkDisableInputCache));benchmarkRequireForeground=exact_guard::integer(setting(L"WaitForForeground"))!=0;benchmarkArena=exact_guard::integer(setting(L"ArenaDrawStorage"))!=0;
    log("BENCH foreground_required=%u baseline_only=%u arena_draw_storage=%u sustained_minimum_ms=5000 warmup_scenes=5",unsigned(benchmarkRequireForeground),unsigned(benchmarkBaseline),unsigned(benchmarkArena));}
#ifdef P5R_FRAME_FG_NATIVE_HISTORY
void fg_native_execute(ID3D11DeviceContext* context,ID3D11CommandList* list)noexcept{
    if(!fgHistoryActive.load(std::memory_order_relaxed))return;
    if(auto observer=fgNativeObserver.load()){
        const auto execution=observer->execute(context,list);
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
        if(context==immediate&&GetCurrentThreadId()==thread){std::lock_guard lock(mutex);for(auto& item:pending)if(!item.submitted&&item.native==list){item.fgExecution=execution;item.fgGeneration=fgHistoryGeneration;break;}}
#endif
    }
}
void fg_history_present(uint64_t sequence)noexcept{
    try{
#ifdef P5R_FRAME_FG_RUNTIME
        if(fgFeatureFault.load()){fgHistoryActive.store(false);fgNativeObserver.store({});fgEndpointEnabled.store(false);}
#endif
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
        std::lock_guard endpointLock(mutex);
        if(fgEndpointStore&&!fgHistoryActive.load()&&fgEndpointStore->poll(immediate)){fgEndpointPrevious.reset();fgEndpointStore.reset();fgEndpointDraining.store(false);}
#endif
        if(auto observer=fgNativeObserver.load()){
            const auto native=observer->present(sequence,fgHistoryGeneration);
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
            if(fgEndpointEnabled.load())for(auto& item:pending)if(item.submitted&&!item.fgDraws.empty()&&!item.fgResolved){
                item.fgResolved=true;
                try{
                    frame_api::Scope privateScope(immediate);
                    const auto joined=FgEndpointJoin::resolve(native,item.fgExecution.serial,item.fgExecution.list,item.fgDraws,item.fgGeneration);
                    if(!joined.valid){++fgEndpointRejected;fgEndpointPrevious.reset();fgEndpointReason=joined.reason;continue;}
                    #ifdef P5R_FRAME_FG_RUNTIME
                    if(fgFeatureRequested&&!fgFeatureFault.load()){item.graph->attach_fg_source(std::make_shared<FgEndpointJoin>(joined));++fgEndpointJoined;fgEndpointDraws+=joined.draws.size();item.fgDraws.clear();continue;}
#endif
                    auto batch=fgEndpointStore->prepare(*item.graph,immediate,joined,++fgEndpointSequence,1,fgEndpointPrevious,true);
                    fgEndpointInvalidDraws+=batch->invalidDraws;fgEndpointMatchedDraws+=batch->matchedDraws;
                    fgEndpointPrevious=batch->current;++fgEndpointJoined;fgEndpointPairs+=batch->motionValid;fgEndpointDraws+=joined.draws.size();fgEndpointPositions+=batch->positionDispatches;
                    fgEndpointPeak=std::max(fgEndpointPeak,fgEndpointStore->used_bytes());if(!batch->motionValid)fgEndpointReason=batch->reason;

                }catch(const std::exception& error){++fgEndpointRejected;fgEndpointPrevious.reset();fgEndpointReason=error.what();}
                item.fgDraws.clear();
            }
            if(fgEndpointStore){frame_api::Scope privateScope(immediate);fgEndpointStore->poll(immediate);}
#endif
            const auto stats=observer->stats();
            bool finishAudit=GetTickCount64()-fgHistoryStarted>=6000;
#ifdef P5R_FRAME_FG_RUNTIME
            if(fgFeatureRequested)finishAudit=false;
            if(stats.fault&&fgFeatureRequested){const auto delay=fgHistoryRecovery.failed(GetTickCount64());fg_restore_limit();log("FG_NATIVE_HISTORY retry_ms=%llu reason=%s permanent_feature_fault=NO",static_cast<unsigned long long>(delay),stats.reason.c_str());}
            else if(!stats.fault)fgHistoryRecovery.healthy(stats.completeFrames);
#endif
            if(stats.fault||finishAudit){
                fgHistoryActive.store(false);fgNativeObserver.store({});
                const auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT;
                std::filesystem::create_directories(folder);std::ofstream out(folder/L"fg-native-history.json");
                out<<"{\n  \"elapsedMs\": "<<GetTickCount64()-fgHistoryStarted<<",\n  \"nativeFrames\": "<<stats.frames
                   <<",\n  \"completeFrames\": "<<stats.completeFrames<<",\n  \"incompleteFrames\": "<<stats.incompleteFrames
                   <<",\n  \"observedDraws\": "<<stats.draws<<",\n  \"worldDraws\": "<<stats.worldDraws
                   <<",\n  \"knownModels\": "<<stats.knownModels<<",\n  \"missingModels\": "<<stats.missingModels
                   <<",\n  \"missingDeclarations\": "<<stats.missingDeclarations<<",\n  \"lists\": "<<stats.lists
                   <<",\n  \"executions\": "<<stats.executions<<",\n  \"observedGeometryWrites\": "<<stats.geometryWrites
                   <<",\n  \"fullBufferCopies\": "<<stats.fullBufferCopies
                   <<",\n  \"rigidContinued\": "<<stats.rigidContinued<<",\n  \"skinContinued\": "<<stats.skinContinued
                   <<",\n  \"freshObjects\": "<<stats.freshObjects<<",\n  \"estimatedBytes\": "<<stats.estimatedBytes
                   <<",\n  \"fault\": "<<(stats.fault?"true":"false")<<",\n  \"reason\": "<<std::quoted(stats.reason)
                   <<",\n  \"observerGpuCommands\": 0,\n  \"frameGenerationActive\": false,\n  \"diagnosticDisabled\": true\n}\n";
                log("FG_NATIVE_HISTORY complete frames=%llu valid=%llu rigid=%llu skin=%llu fault=%u normal_renderer=UNCHANGED",static_cast<unsigned long long>(stats.frames),static_cast<unsigned long long>(stats.completeFrames),static_cast<unsigned long long>(stats.rigidContinued),static_cast<unsigned long long>(stats.skinContinued),unsigned(stats.fault));
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
                std::ofstream endpointOut(folder/L"fg-endpoint-ownership.json");
                endpointOut<<"{\n  \"joined\": "<<fgEndpointJoined<<",\n  \"rejected\": "<<fgEndpointRejected<<",\n  \"eligibleMotionPairs\": "<<fgEndpointPairs<<",\n  \"matchedDraws\": "<<fgEndpointMatchedDraws<<",\n  \"invalidMotionDraws\": "<<fgEndpointInvalidDraws<<",\n  \"worldDraws\": "<<fgEndpointDraws<<",\n  \"positionDispatches\": "<<fgEndpointPositions<<",\n  \"peakOwnedBytes\": "<<fgEndpointPeak<<",\n  \"lastBypassReason\": "<<std::quoted(fgEndpointReason)<<",\n  \"frameGenerationActive\": false,\n  \"motionOverridesApplied\": false\n}\n";
                fgEndpointEnabled.store(false);fgEndpointPrevious.reset();
#endif
            }
        }
        bool arm=fgHistoryArm.exchange(false);
#ifdef P5R_FRAME_FG_RUNTIME
        const FrameGenerationHistoryAdmission historyAdmission{fgFeatureRequested,fgFeatureFault.load(),bool(xr),anchored,monoscopicRendering,alternateEyeRendering,fallbackMode,ending,stopRequested.load(),fgRequestedMultiplier};
        if(historyAdmission.enabled()&&fgHistoryRecovery.ready(GetTickCount64()))arm=true;
        if(fgFeatureRequested&&!historyAdmission.enabled()){fgHistoryActive.store(false);fgNativeObserver.store({});fgEndpointEnabled.store(false);}
#endif
        if(arm&&!fgNativeObserver.load()){
            MEMORYSTATUSEX memory{sizeof(memory)};require(GlobalMemoryStatusEx(&memory)!=0,"FG native history memory policy");
            const auto policy=FrameResourcePool::memory_policy(device,P5R_RETAINED_POOL_MAX);
            const auto budget=std::min<uint64_t>(memory.ullAvailPhys/16,policy.retainedLimit);
            auto nextObserver=std::make_shared<FgNativeObserver>(budget,nullptr,+[](ID3D11DeviceContext* context){return contextId?contextId(context):0;});require(fgHistoryGeneration!=UINT64_MAX,"FG observer generation exhaustion");++fgHistoryGeneration;fgNativeObserver.store(std::move(nextObserver));fgHistoryStarted=GetTickCount64();fgHistoryActive.store(true);
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
            fgEndpointEnabled.store(setting(L"FgEndpointAudit")==L"1");
#ifdef P5R_FRAME_FG_RUNTIME
            if(fgFeatureRequested){fgEndpointEnabled.store(true);fgEndpointSequence=fgEndpointJoined=fgEndpointRejected=fgEndpointPairs=fgEndpointDraws=fgEndpointPositions=fgEndpointPeak=0;fgEndpointReason.clear();}
#endif
            if(fgEndpointEnabled.load()
#ifdef P5R_FRAME_FG_RUNTIME
               &&!fgFeatureRequested
#endif
            ){
                require(!captureOptions.borrowSeeds,"FG endpoint audit requires detached snapshot seeds");
                fgEndpointStore=std::make_unique<FgEndpointStore>(device,std::make_shared<FgEndpointStore::Budget>(policy.retainedLimit/4));
                fgEndpointDraining.store(true);
                fgEndpointPrevious.reset();fgEndpointSequence=fgEndpointJoined=fgEndpointRejected=fgEndpointPairs=fgEndpointDraws=fgEndpointPositions=fgEndpointPeak=0;fgEndpointReason.clear();
                fgEndpointInvalidDraws=fgEndpointMatchedDraws=0;
            }
#endif
            log("FG_NATIVE_HISTORY armed duration_ms=6000 budget=%llu gpu_commands=NONE generation=%llu renderer_bootstrap=INDEPENDENT",static_cast<unsigned long long>(budget),static_cast<unsigned long long>(fgHistoryGeneration));
        }
    }catch(const std::exception& error){fgHistoryActive.store(false);fgNativeObserver.store({});
#ifdef P5R_FRAME_FG_RUNTIME
        fgEndpointEnabled.store(false);const auto delay=fgHistoryRecovery.failed(GetTickCount64());fg_restore_limit();log("FG_NATIVE_HISTORY retry_ms=%llu reason=%s permanent_feature_fault=NO",static_cast<unsigned long long>(delay),error.what());
#else
        log("FG_NATIVE_HISTORY disabled reason=%s normal_renderer=UNCHANGED",error.what());
#endif
    }
}
#else
void fg_native_execute(ID3D11DeviceContext*,ID3D11CommandList*)noexcept{}
#endif
bool active(ID3D11DeviceContext* c){return !benchmarkBaseline&&stage.load()==Stage::Recording&&matches(c);}
bool actual_foreground(){DWORD pid{};const auto window=GetForegroundWindow();return window&&GetWindowThreadProcessId(window,&pid)&&pid==GetCurrentProcessId();}
bool focused(){
    if(benchmarkRequireForeground)return actual_foreground();
#ifdef P5R_FRAME_BACKGROUND
    if(coreBackground){const auto status=coreBackground();if(status.installed&&status.enabled)return true;}
    auto module=GetModuleHandleW(L"P5R_Background2.dll");if(!module)module=GetModuleHandleW(L"P5R_Background.dll");if(module){const auto running=reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(module,"P5RBackgroundEnabled"));if(running&&running(nullptr))return true;}
#endif
    DWORD pid{};const auto window=GetForegroundWindow();return window&&GetWindowThreadProcessId(window,&pid)&&pid==GetCurrentProcessId();}
void hard_failed(const char* why){std::lock_guard recordingLock(recordingMutex);stage.store(Stage::Failed);ending=true;disable_camera();log("FRAME_PROBE FAIL reason=%s source_draws=%u private_bytes=%llu unconfirmed=RETAINED original_calls=FORWARDED",why,frame?frame->draws():0,static_cast<unsigned long long>(frame?frame->bytes():0));}
void failed(const char* why,SceneFailureKind kind){
    std::lock_guard recordingLock(recordingMutex);
    if(liveHeadset&&!ending&&device&&SUCCEEDED(device->GetDeviceRemovedReason())){
        const bool memoryPressure=std::string_view(why).find("budget")!=std::string_view::npos||std::string_view(why).find("bad allocation")!=std::string_view::npos;
        const auto recovery=memoryPressure?SceneFailureKind::TransientSnapshot:kind;
        const auto now=GetTickCount64();sceneContinuity.reject(now,recovery);stage.store(Stage::Failed);
        log("LIVE_XR scene_capture_failed reason=%s action=%s retry_ms=%llu session=KEPT_ALIVE source_draws=%u private_bytes=%llu",why,recovery==SceneFailureKind::TransientSnapshot?"HOLD_TRACKED_STEREO":"LIVE_IMAGE_PANEL",static_cast<unsigned long long>(sceneContinuity.retry_delay(now)),frame?frame->draws():0,static_cast<unsigned long long>(frame?frame->bytes():0));
        return;
    }
    hard_failed(why);
}
template<class F>void capture(ID3D11DeviceContext* c,F&& callback)noexcept{if(!active(c))return;try{std::lock_guard lock(recordingMutex);if(active(c))callback();}catch(const std::exception& error){failed(error.what(),SceneFailureKind::SourceUnavailable);}catch(...){failed("capture exception",SceneFailureKind::SourceUnavailable);}}
struct ShaderCode{ComPtr<ID3D11DeviceChild> object;const std::vector<unsigned char>* bytes{};};
std::unordered_map<ID3D11DeviceChild*,ShaderCode> shaderObjects;
std::span<const unsigned char> bytecode(ID3D11DeviceChild* shader,bool conservativeCompute=false){if(!shader)return {};if(const auto known=shaderObjects.find(shader);known!=shaderObjects.end())return *known->second.bytes;require(shaderObjects.size()<4096,"shader object cache bound");const auto info=facts(shader);if(conservativeCompute&&(info.runtimeEntry!=1||info.conflict)){static std::unordered_map<ID3D11DeviceChild*,ComPtr<ID3D11DeviceChild>> unknown;if(unknown.size()>=64&&!unknown.contains(shader))throw std::runtime_error("unreflected compute shader bound");if(unknown.emplace(shader,shader).second)log("COMPUTE_METADATA native_object=%p mode=ALL_BOUND_INPUTS_AND_UAVS original_shader=RETAINED code=UNAVAILABLE",shader);return {};}if(info.runtimeEntry!=1||info.conflict){std::string hash;constexpr char digits[]="0123456789abcdef";for(auto b:info.hash){hash+=digits[b>>4];hash+=digits[b&15];}ComPtr<ID3D11Device> owner;shader->GetDevice(&owner);log("SHADER_METADATA rejected object=%p magic=%llu stage=%u native=%u conflict=%u hash=%s device=%p",shader,static_cast<unsigned long long>(info.magic),info.stage,info.runtimeEntry,info.conflict,hash.c_str(),owner.Get());throw std::runtime_error("native shader provenance");}std::string key;constexpr char hex[]="0123456789abcdef";for(auto b:info.hash){key+=hex[b>>4];key+=hex[b&15];}const auto found=code.find(key);if(found!=code.end()){shaderObjects.emplace(shader,ShaderCode{shader,&found->second});return found->second;}
    UINT memorySize{};const auto memoryStatus=shader->GetPrivateData(shaderBytecodeGuid,&memorySize,nullptr);if((SUCCEEDED(memoryStatus)||memoryStatus==DXGI_ERROR_MORE_DATA)&&memorySize&&memorySize<=8*1024*1024){std::vector<unsigned char> data(memorySize);require(SUCCEEDED(shader->GetPrivateData(shaderBytecodeGuid,&memorySize,data.data())),"Native shader memory snapshot");data.resize(memorySize);const auto& bytes=code.emplace(key,std::move(data)).first->second;shaderObjects.emplace(shader,ShaderCode{shader,&bytes});return bytes;}
    const auto path=shaderFolder/(key+".dxbc");require(exact_guard::sha(path.c_str())==std::wstring(key.begin(),key.end()),"native shader archive SHA");std::ifstream file(path,std::ios::binary|std::ios::ate);const auto size=file.tellg();require(file&&size>0&&size<=8*1024*1024,"native shader archive");std::vector<unsigned char> data(static_cast<size_t>(size));file.seekg(0);file.read(reinterpret_cast<char*>(data.data()),size);require(file.good(),"shader read");const auto& bytes=code.emplace(key,std::move(data)).first->second;shaderObjects.emplace(shader,ShaderCode{shader,&bytes});return bytes;}
#ifdef P5R_FRAME_MENU_CENSUS
std::mutex menuCensusMutex;struct MenuCensus{unsigned draws{};uintptr_t lastColor{};};std::unordered_map<ID3D11DeviceContext*,MenuCensus> menuCensus;ULONGLONG menuCensusEnd{};
void menu_census_draw(ID3D11DeviceContext* c){std::lock_guard lock(menuCensusMutex);const auto now=GetTickCount64();if(!menuCensusEnd)menuCensusEnd=now+5000;if(now>menuCensusEnd)return;auto& row=menuCensus[c];++row.draws;ComPtr<ID3D11RenderTargetView> view;c->OMGetRenderTargets(1,&view,nullptr);if(view){ComPtr<ID3D11Resource> image;view->GetResource(&image);row.lastColor=reinterpret_cast<uintptr_t>(image.Get());}}
void menu_census_present(){std::lock_guard lock(menuCensusMutex);if(!menuCensusEnd||GetTickCount64()>menuCensusEnd)return;for(auto& [context,row]:menuCensus)if(row.draws&&context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE){log("MENU_IMMEDIATE context=%p configured=%u id=%llu draws=%u last_color=%llu presentation=%llu",context,unsigned(context==immediate),static_cast<unsigned long long>(contextId?contextId(context):0),row.draws,static_cast<unsigned long long>(row.lastColor),static_cast<unsigned long long>(nativePresentation.load()));row={};}}
void menu_census_finish(ID3D11DeviceContext* c,ID3D11CommandList* list){std::lock_guard lock(menuCensusMutex);if(!menuCensusEnd||GetTickCount64()>menuCensusEnd)return;const auto row=menuCensus[c];menuCensus[c]={};log("MENU_RECORDING context=%p id=%llu source=%u list=%p draws=%u last_color=%llu presentation=%llu",c,static_cast<unsigned long long>(contextId?contextId(c):0),unsigned(matches(c)),list,row.draws,static_cast<unsigned long long>(row.lastColor),static_cast<unsigned long long>(nativePresentation.load()));}
#endif
void draw(ID3D11DeviceContext* c,DrawSnapshot::Args args){if(!args.count||!args.instances)return;FG_NATIVE(draw(c,args));
#ifdef P5R_FRAME_MENU_CENSUS
    menu_census_draw(c);
#endif
    if(!source){if(c->GetType()!=D3D11_DEVICE_CONTEXT_DEFERRED)return;std::unique_lock lock(mutex,std::try_to_lock);if(!lock.owns_lock())return;if(discoveryDraws.size()<32||discoveryDraws.contains(c))++discoveryDraws[c];return;}
#ifndef P5R_FRAME_FAST
    timeline::Scope timed("Draw callback");
#endif
#ifdef P5R_FRAME_FINAL_UI
    if(c==immediate){ComPtr<ID3D11ShaderResourceView> input;c->PSGetShaderResources(0,1,&input);if(input){ComPtr<ID3D11Resource> r;input->GetResource(&r);ComPtr<ID3D11Texture2D> image;if(SUCCEEDED(r.As(&image))){D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);if(desc.Width>=640&&desc.Height>=360){std::lock_guard lock(mutex);presentedInput=r;}}}}
#endif
    capture(c,[&]{auto bindings=frame->bound_shaders();frame->draw(args,bytecode(bindings.vertex.Get()),bytecode(bindings.pixel.Get()),&bindings);});}
#ifdef P5R_FRAME_NESTED_AUDIT
void audit_nested_call(ID3D11DeviceContext* c,unsigned parent,unsigned child)noexcept{try{if(!active(c))return;static std::atomic<unsigned> remaining{64};auto n=remaining.load();while(n&&!remaining.compare_exchange_weak(n,n-1)){}if(n)log("NESTED_API parent=%u child=%u context=%p",parent,child,c);}catch(...){}}
#endif
void after_draw(ID3D11DeviceContext* c){capture(c,[&]{frame->after_draw();});}
template<class F>void cache_event(F&& action)noexcept{auto cache=inputCache.load();if(!cache)return;try{action(*cache);}catch(...){cache->disable();}}
void mapped(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub,D3D11_MAP type,UINT flags,D3D11_MAPPED_SUBRESOURCE* out,HRESULT hr){FG_NATIVE(mapped(c,r,sub,type,out,hr));
    capture(c,[&]{frame->observe_geometry_map(r,sub,type,hr);frame->observe_mapped_constant(r,sub,type,out,hr);});
#ifdef P5R_FRAME_GEOMETRY_MAP_AUDIT

    static std::atomic<unsigned> logged{};
    if(logged.load(std::memory_order_relaxed)>=64||!source||FAILED(hr)||sub||!out||!out->pData)return;
    ComPtr<ID3D11Buffer> buffer;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&buffer))))return;
    D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);if(desc.ByteWidth<1024*1024||logged.fetch_add(1)>=64)return;
    MEMORY_BASIC_INFORMATION memory{};VirtualQuery(out->pData,&memory,sizeof(memory));
    log("GEOMETRY_MAP resource=%p bytes=%u bind=%u usage=%u type=%u flags=%u protection=%lu row_pitch=%u",r,desc.ByteWidth,desc.BindFlags,desc.Usage,unsigned(type),flags,memory.Protect,out->RowPitch);
#else
    (void)flags;
#endif
}
void observe_write(ID3D11DeviceContext*,ID3D11Resource*,bool committed=false)noexcept;
bool redundant_update(ID3D11DeviceContext* c,ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data)noexcept{
    if(!benchmarkDedupNative||!active(c))return false;try{std::lock_guard lock(recordingMutex);return active(c)&&frame&&frame->redundant_cpu_update(resource,sub,box,data);}catch(...){return false;}
}
void update(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub,const D3D11_BOX* box,const void* bytes){FG_NATIVE(update(c,r,sub,box,bytes));observe_write(c,r);capture(c,[&]{frame->prepare_cpu_update(r,sub,box,bytes);});}
void observe_write(ID3D11DeviceContext* c,ID3D11Resource* r,bool committed)noexcept{cache_event([&](FrameInputCache& cache){cache.observe_write(c,r);});
#ifdef P5R_FRAME_FOREIGN_AUDIT
    if(!committed||stage.load()!=Stage::Recording||matches(c))return;try{std::lock_guard lock(recordingMutex);if(stage.load()==Stage::Recording&&frame&&frame->notify_external_write(r,benchmarkForeignWrites)){static std::atomic<unsigned> remaining{64};auto n=remaining.load();while(n&&!remaining.compare_exchange_weak(n,n-1)){}if(n)log("FOREIGN_RESOURCE_WRITE context=%p source=%p resource=%p after_draw=%u invalidated=%u",c,source.load(),r,frame->draws(),unsigned(benchmarkForeignWrites));}}catch(...){ }
#endif
}
void before_map(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub,D3D11_MAP type){capture(c,[&]{frame->before_geometry_map(r,sub,type);});}
void before_unmap(ID3D11DeviceContext* c,ID3D11Resource* r,UINT sub){FG_NATIVE(before_unmap(c,r,sub));capture(c,[&]{frame->snapshot_before_unmap(r,sub);});}
void write(ID3D11DeviceContext* c,ID3D11Resource* r){FG_NATIVE(committed_write(c,r));observe_write(c,r,true);capture(c,[&]{frame->cpu_write(r);});}
void committed_update(ID3D11DeviceContext* c,ID3D11Resource* r){
#ifndef P5R_FRAME_FOREIGN_AUDIT
    if(!captureOptions.observeUpdatesOnce)observe_write(c,r,true);
#else
    observe_write(c,r,true);
#endif
    capture(c,[&]{frame->cpu_write(r);});
}
void copy(ID3D11DeviceContext* c,ID3D11Resource* d,ID3D11Resource* s){FG_NATIVE(copy(c,d,s));observe_write(c,d);capture(c,[&]{frame->copy(d,s);});}
void region(ID3D11DeviceContext* c,ID3D11Resource* d,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* s,UINT ss,const D3D11_BOX* box){FG_NATIVE(copy_region(c,d,sub,x,y,z,s,ss,box));observe_write(c,d);capture(c,[&]{frame->copy_region(d,sub,x,y,z,s,ss,box);});}
void color(ID3D11DeviceContext* c,ID3D11RenderTargetView* v,const float* value){capture(c,[&]{frame->clear(v,value);});}
void depth(ID3D11DeviceContext* c,ID3D11DepthStencilView* v,UINT flags,float d,UINT8 s){capture(c,[&]{frame->clear(v,flags,d,s);});}
void mips(ID3D11DeviceContext* c,ID3D11ShaderResourceView* v){ComPtr<ID3D11Resource> r;v->GetResource(&r);observe_write(c,r.Get());capture(c,[&]{frame->generate_mips(v);});}
void dispatch(ID3D11DeviceContext* c,UINT x,UINT y,UINT z){if(!x||!y||!z)return;FG_NATIVE(dispatch(c));capture(c,[&]{ComPtr<ID3D11ComputeShader> shader;c->CSGetShader(&shader,nullptr,nullptr);frame->dispatch(x,y,z,bytecode(shader.Get(),true));});}
void uint_clear(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* v,const UINT* values){FG_NATIVE(clear(c,v));capture(c,[&]{frame->clear(v,values);});}
void float_clear(ID3D11DeviceContext* c,ID3D11UnorderedAccessView* v,const float* values){FG_NATIVE(clear(c,v));capture(c,[&]{frame->clear(v,values);});}
void unsupported(ID3D11DeviceContext* c,const char* why){FG_NATIVE(unknown(c));if(auto cache=inputCache.load())cache->disable();capture(c,[&]{throw std::runtime_error(why);});}

void before_execute(ID3D11DeviceContext* c,ID3D11CommandList* list)noexcept{
    fg_native_execute(c,list);

    cache_event([&](FrameInputCache& cache){cache.before_execute(list);});
    if(c!=immediate||GetCurrentThreadId()!=thread)return;
    try{std::lock_guard lock(mutex);for(auto& item:pending)if(!item.submitted&&item.native==list){item.graph->begin_source(c,list);item.cancelled|=item.graph->cancelled();break;}}catch(const std::exception& error){failed(error.what());}
}
thread_local ID3D11CommandList* completedSceneList{};
void executed(ID3D11DeviceContext* c,ID3D11CommandList* list)noexcept{
    if(c!=immediate)return;
    try{std::lock_guard lock(mutex);frame_api::Scope scope(c);
        for(auto& item:pending)if(!item.submitted&&item.native==list){
            require(item.graph->execute(c,list),"pending source execution identity");item.submitted=true;item.cancelled|=item.graph->cancelled();
            if((!liveHeadset&&!benchmarkQuiet)||captureOrdinal<=5||captureOrdinal%120==0)log("PIPELINE submitted list=%p cancelled=%u pending=%llu",list,item.cancelled,static_cast<unsigned long long>(pending.size()));completedSceneList=list;return;
        }
    }catch(const std::exception& error){failed(error.what());}
}
void after_native_execution(ID3D11DeviceContext* c,ID3D11CommandList* list){
    if(c!=immediate||GetCurrentThreadId()!=thread||completedSceneList!=list)return;
    completedSceneList=nullptr;
#ifdef P5R_FRAME_XR
    scene_boundary_xr_tick();
#endif
}
HRESULT STDMETHODCALLTYPE finish(ID3D11DeviceContext* c,BOOL restore,ID3D11CommandList** list){
    frame_api::Scope scope(c);if(scope.outer)capture(c,[&]{frame->flush_geometry_snapshots();});const auto hr=originalFinish(c,restore,list);if(scope.outer){FG_NATIVE(finish(c,list&&*list?*list:nullptr,hr));}if(scope.outer&&SUCCEEDED(hr)&&list&&*list)cache_event([&](FrameInputCache& cache){cache.finish(c,*list);});if(!source&&SUCCEEDED(hr)&&list&&*list){if(c->GetType()!=D3D11_DEVICE_CONTEXT_DEFERRED)return hr;std::unique_lock lock(mutex,std::try_to_lock);if(!lock.owns_lock()||source)return hr;const auto count=discoveryDraws[c];discoveryDraws[c]=0;if(count>=100&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED){ComPtr<ID3D11Device> owner;c->GetDevice(&owner);if(owner.Get()==device){discoveredSource=c;sourceId=contextId?contextId(c):0;source.store(c);log("SOURCE_DISCOVERED context=%p id=%llu draws=%u thread=%lu",c,static_cast<unsigned long long>(sourceId),count,GetCurrentThreadId());}}}
#ifdef P5R_FRAME_MENU_CENSUS
    if(SUCCEEDED(hr)&&list&&*list)menu_census_finish(c,*list);
#endif
    if(!matches(c)||FAILED(hr)||!list||!*list)return hr;
    if(benchmarkBaseline)return hr;
    try{std::lock_guard lock(mutex);std::lock_guard recordingLock(recordingMutex);
        ++sourceFinishSerial;

        if(GetCurrentThreadId()==thread)complete_pending();
        if(frame){
            timeline::span("Source recording",captureStartedQpc,timeline::now(),captureOrdinal);
            const bool cancelled=ending||sceneContinuity.blocked()||stage.load()==Stage::Failed;
            if(cancelled)frame->cancel(*list);else{
                frame->seal(*list);const UINT count=UINT(frame->stats().operationCount);auto previous=operationHint.load();
                while(previous<count&&!operationHint.compare_exchange_weak(previous,count)){}
            }
            if((!liveHeadset&&!benchmarkQuiet)||captureOrdinal<=5||captureOrdinal%120==0)log("PIPELINE sealed list=%p draws=%u pending=%llu cancelled=%u",*list,frame->draws(),static_cast<unsigned long long>(pending.size()),cancelled);
            pending.push_back({std::move(frame),*list,captureStarted,false,cancelled,sourceFinishSerial,nativePresentation.load()});activeRecording=false;
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
            if(!cancelled&&fgEndpointEnabled.load())try{
                auto rows=pending.back().graph->endpoint_draws();
                if(!rows.empty()&&rows.front().drawPointCaptured)pending.back().fgDraws=std::move(rows);
            }catch(const std::exception& error){log("FG_ENDPOINT capture_metadata_bypassed reason=%s",error.what());}
#endif

            drawContexts.clear();stage.store(Stage::Boundary);
        }

        if(!ending&&!stopRequested.load()&&!settingsPauseCaptures.load()&&!sceneContinuity.blocked()&&pending.size()+preparing.size()+retiring.size()<(sceneFrames?capturePipelineDepth:1u)&&stage.load()==Stage::Boundary){
            if(!focused()){focusedFrames=0;return hr;}
            if(++focusedFrames<(sceneFrames?1u:captureWarmupFrames)||!anchored)return hr;
            camera_driver::Applied applied;require(getCamera(&applied)==0,"native camera status");if(!applied.valid)return hr;
            require(!restore,"frame boundary must reset source state");FrameReplay::Config config;config.borrowDrawViews=captureOptions.borrowDrawViews;config.borrowDrawSamplers=captureOptions.borrowDrawSamplers;config.cacheTextureRoutes=captureOptions.cacheTextureRoutes;config.resourceBindingsObserved=captureOptions.cacheResourceBindings?&resource_bindings_observed:nullptr;config.inputAssemblerObserved=captureOptions.captureInputAssembler?&input_assembler_observed:nullptr;config.outputBindingsObserved=&resource_bindings_observed;config.arenaGraphMetadata=captureOptions.arenaGraphMetadata;config.shareShaderMetadata=captureOptions.shareShaderMetadata;config.cacheObserverLease=captureOptions.cacheObserverLease;config.borrowFixedStates=captureOptions.borrowFixedStates;config.borrowGraphSources=captureOptions.borrowGraphSources;config.cacheResourceDescriptions=captureOptions.cacheResourceDescriptions;config.retainReference=!liveHeadset&&!captureOptions.skipReference&&(sceneFrames==0||sceneFrames==2);config.fenceReferenceReplay=benchmarkFencedReference;config.pool=resourcePool;config.measureGpu=
#if defined(P5R_FRAME_GPU_PHASE_AUDIT) || defined(P5RVR_DEBUG_VR_ANALYZER)
gpuDiagnostics;
#else
!liveHeadset&&gpuDiagnostics;
#endif
#ifdef P5RVR_DEBUG_VR_ANALYZER
config.measureGpu|=debug_performance_options(module_dir()).nativeGpuTimers;
config.diagnosticExceptionalCameraScan=debug_performance_options(module_dir()).exceptionalCameraScan;
config.cacheOutputBindings=!debug_performance_options(module_dir()).disableOutputBindingCache;
#endif

#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)
config.captureEndpointInputs=fgEndpointEnabled.load();if(config.captureEndpointInputs){config.borrowSnapshotSeeds=false;config.borrowGraphSources=false;}
#ifdef P5R_FRAME_FG_RUNTIME
config.enableLateUiCompositeProof=fgFeatureRequested&&!fgFeatureFault.load();
#endif
#endif
#ifdef P5R_FRAME_UI_MOTION

#endif
config.connectedUiProjection=captureOptions.connectedUi;config.exactUiMask=captureOptions.exactMask;config.stableUiDepth=captureOptions.stableDepth;config.inputCache=inputCache.load();config.allowUnreflectedCompute=true;config.indexCache=indexCache;config.shareInvariantPasses=true;config.compactEyeBindings=true;config.deduplicateCpuUploads=true;config.cacheInputLayouts=true;config.arenaDrawStorage=benchmarkArena;config.arenaDrawHandles=benchmarkArenaHandles;config.discardFullOutputs=benchmarkDiscardOutputs;config.hashViewCache=benchmarkHashViews;config.cacheShaderBindings=benchmarkShaderCache;config.operationReserve=benchmarkReserveOperations?operationHint.load():0;config.arenaCpuStorage=benchmarkCpuArena;config.selectiveConstantRefs=benchmarkSelectiveConstants;config.batchSnapshotCopies=benchmarkBatchCopies;config.fullGeometryCopies=benchmarkFullGeometry;config.legacyFullConstants=benchmarkLegacyConstants;config.proveConditionalOutputs=benchmarkConditionalProof;config.uiMultisampleCount=benchmarkUiSamples;config.uiFilterAudit=captureOptions.uiAudit&&sceneFrames==0;config.auditDrawTiles=benchmarkDrawTiles;config.drawTileMode=benchmarkTileMode;config.drawTileStride=benchmarkTileStride;config.drawTileBegin=benchmarkTileBegin;config.drawTileEnd=benchmarkTileEnd;config.auditConstantInputs=benchmarkConstantAudit;config.verifyCpuUpdates=benchmarkVerifyCpu;config.validateSharedPasses=config.retainReference;config.reuseCompatibleViews=benchmarkReuseViews;config.cacheCaptureMetadata=benchmarkCaptureMetadata;config.stateChecksObserved=benchmarkPipelineChecks?&state_checks_observed:nullptr;config.compactMotionBindings=benchmarkCompactMotion;config.packPixelConstants=benchmarkPackPixel;config.trimInactiveOutputs=benchmarkTrimOutputs;config.packVertexConstants=benchmarkPackVertex;config.directReconstruction=benchmarkDirectReconstruction;config.borrowDrawResources=benchmarkBorrowResources;config.borrowSnapshotSeeds=captureOptions.borrowSeeds;config.leanSeedTextures=benchmarkLeanSeeds;config.cacheUiStates=benchmarkCacheUi;config.deduplicateNativeUpdates=benchmarkDedupNative;config.reuseNativeInvariants=benchmarkNativeReuse;config.nativeReuseTextures=benchmarkNativeTextures;config.nativeReuseBuffers=benchmarkNativeBuffers;config.stableCpuMetadata=benchmarkStableCpuMetadata;config.flushSourceCopies=benchmarkFlushSourceCopies;config.sparseBufferRanges=benchmarkSparseRanges;config.boundConstantRanges=benchmarkConstantRanges;config.coalesceStagingCopies=captureOptions.coalesceStaging;config.geometrySnapshotPageBytes=geometrySnapshotPageBytes;config.mappedConstantByteLimit=mappedConstantByteLimit;config.preserveNoOverwriteGeometry=benchmarkNoOverwriteGeometry;config.prefixGeometrySeeds=captureOptions.prefixGeometry;config.contextPool=recordingContexts;config.pruneUnusedPasses=benchmarkPruneUnused;config.pixelComparisonAudit=+[](UINT mip,UINT x,UINT y,DXGI_FORMAT format,const unsigned char* a,const unsigned char* b,UINT bytes){uint64_t av{},bv{};memcpy(&av,a,std::min(bytes,8u));memcpy(&bv,b,std::min(bytes,8u));float af{},bf{};if(bytes>=4){memcpy(&af,a,4);memcpy(&bf,b,4);}log("REFERENCE_PIXEL mip=%u x=%u y=%u format=%u bytes=%u actual=%016llx expected=%016llx float_actual=%.9g float_expected=%.9g",mip,x,y,unsigned(format),bytes,static_cast<unsigned long long>(av),static_cast<unsigned long long>(bv),af,bf);};config.projectedComparisonAudit=+[](const unsigned char* a,const unsigned char* b,UINT width,UINT height,DXGI_FORMAT format){const auto bytes=snapshot_pixel_bytes(format);uint64_t different{},outside{};UINT maximum{};for(uint64_t p=0;p<uint64_t(width)*height;++p)if(memcmp(a+p*bytes,b+p*bytes,bytes)){++different;const auto error=display_color_error(a+p*bytes,b+p*bytes,format,bytes);maximum=std::max(maximum,error.maximum);outside+=!error.bounded;}log("PROJECTED_REFERENCE width=%u height=%u format=%u different=%llu outside=%llu maximum=%u",width,height,unsigned(format),static_cast<unsigned long long>(different),static_cast<unsigned long long>(outside),maximum);if(bytes!=4)return;const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);const bool initialized=SUCCEEDED(com);if(!initialized&&com!=RPC_E_CHANGED_MODE)return;try{auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"projected-mismatch";std::filesystem::create_directories(folder);D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;for(unsigned i=0;i<2;++i){const D3D11_SUBRESOURCE_DATA data{i?b:a,width*bytes,0};ComPtr<ID3D11Texture2D> image;require(SUCCEEDED(device->CreateTexture2D(&d,&data,&image)),"Comparison image allocation");synthetic::save_png(device,image.Get(),format,folder/(i?L"expected.png":L"actual.png"));}}catch(...){log("PROJECTED_REFERENCE preview_failed=1");}if(initialized)CoUninitialize();};if(benchmarkDirectOutput)if(auto output=outputLease.load(std::memory_order_acquire))config.presentationImage=output->image;config.seedAudit=+[](ID3D11Resource* resource,uint64_t bytes){ComPtr<ID3D11Texture2D> image;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&image)))){D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);log("SEED_TEXTURE resource=%p bytes=%llu width=%u height=%u mips=%u array=%u format=%u bind=%u usage=%u misc=%u eligible=%u",resource,static_cast<unsigned long long>(bytes),d.Width,d.Height,d.MipLevels,d.ArraySize,unsigned(d.Format),d.BindFlags,unsigned(d.Usage),d.MiscFlags,unsigned(FrameInputCache::eligible(resource)));}else{ComPtr<ID3D11Buffer> buffer;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&buffer)))){D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);log("SEED_BUFFER resource=%p copied_bytes=%llu allocation_bytes=%u bind=%u usage=%u cpu_access=%u misc=%u",resource,static_cast<unsigned long long>(bytes),d.ByteWidth,d.BindFlags,unsigned(d.Usage),d.CPUAccessFlags,d.MiscFlags);}}};config.nativeReuseAudit=+[](ID3D11Resource* resource,UINT shared,UINT eye,UINT reads){ComPtr<ID3D11Texture2D> image;ComPtr<ID3D11Buffer> buffer;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&image)))){D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);log("INVARIANT_TARGET resource=%p width=%u height=%u format=%u bind=%u shared_writers=%u eye_writers=%u eye_readers=%u",resource,d.Width,d.Height,unsigned(d.Format),d.BindFlags,shared,eye,reads);}else if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&buffer)))){D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);log("INVARIANT_BUFFER resource=%p bytes=%u bind=%u shared_writers=%u eye_writers=%u eye_readers=%u",resource,d.ByteWidth,d.BindFlags,shared,eye,reads);}};
#if defined(P5R_FRAME_UI_TRACE)||defined(P5R_FRAME_UI_AUDIT)
config.presentationTrace=sceneFrames>=5&&!uiTraceClaimed.exchange(true);
#endif
#ifdef P5R_FRAME_RESOLUTION_AUDIT
config.auditResolution=true;config.budgetBytes=4ull*1024*1024*1024;
#ifdef P5R_FRAME_DYNAMIC_CAMERA
config.presentationFailure=+[](const DrawSnapshot& draw,const char* reason){const auto native=draw.native_state();auto hash=[](const ShaderFacts& info){std::string text;constexpr char digits[]="0123456789abcdef";for(auto b:info.hash){text+=digits[b>>4];text+=digits[b&15];}return text;};const auto vs=facts(native.vertex),ps=facts(native.pixel);D3D11_BLEND_DESC blend{};if(native.blend)native.blend->GetDesc(&blend);else blend.RenderTarget[0].RenderTargetWriteMask=15;log("PRESENTATION_FAILURE vs=%s ps=%s color_mask=%u elements=%u topology=%u reason=%s",hash(vs).c_str(),hash(ps).c_str(),blend.RenderTarget[0].RenderTargetWriteMask,draw.elements(),unsigned(native.topology),reason);D3D11_DEPTH_STENCIL_DESC z{};z.DepthEnable=TRUE;if(native.depth)native.depth->GetDesc(&z);const auto& b=blend.RenderTarget[0];log("UI_STATE reason=%s blend=%u src=%u dst=%u op=%u srcAlpha=%u dstAlpha=%u opAlpha=%u depth=%u depthFunc=%u stencil=%u stencilFunc=%u stencilPass=%u",reason,b.BlendEnable,b.SrcBlend,b.DestBlend,b.BlendOp,b.SrcBlendAlpha,b.DestBlendAlpha,b.BlendOpAlpha,z.DepthEnable,z.DepthFunc,z.StencilEnable,z.FrontFace.StencilFunc,z.FrontFace.StencilPassOp);log("UI_RESOURCE reason=%s output=%p ui_for_own_target=%u",reason,native.color,unsigned(draw.is_projected_ui(native.color)));if(std::string_view(reason).starts_with("FULLSCREEN_PROOF")){D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_BACK;if(native.raster)native.raster->GetDesc(&raster);const auto viewport=native.viewports?native.viewports[0]:D3D11_VIEWPORT{};log("FULLSCREEN_STATE reason=%s cull=%u fill=%u scissor=%u viewports=%u viewport=%.9g,%.9g,%.9g,%.9g depth_bound=%u",reason,unsigned(raster.CullMode),unsigned(raster.FillMode),unsigned(raster.ScissorEnable),native.viewportCount,viewport.TopLeftX,viewport.TopLeftY,viewport.Width,viewport.Height,unsigned(native.depthResource!=nullptr));ComPtr<ID3D11Texture2D> image;if(native.color&&SUCCEEDED(native.color->QueryInterface(IID_PPV_ARGS(&image)))){D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);log("FULLSCREEN_TARGET reason=%s size=%u,%u mips=%u array=%u samples=%u misc=%u",reason,d.Width,d.Height,d.MipLevels,d.ArraySize,d.SampleDesc.Count,d.MiscFlags);}}if(std::string_view(reason).starts_with("UI_AUDIT")&&draw.is_projected_ui(native.color)){D3D11_RASTERIZER_DESC r{};if(native.raster)native.raster->GetDesc(&r);log("UI_VIEW reason=%s viewport_count=%u scissor_count=%u scissor_enabled=%u cull=%u depth_clip=%u dsv=%p",reason,native.viewportCount,native.scissorCount,r.ScissorEnable,r.CullMode,r.DepthClipEnable,native.depthResource);for(UINT vi=0;vi<native.viewportCount;++vi){const auto& v=native.viewports[vi];log("UI_VIEWPORT reason=%s index=%u xywh=%.9g,%.9g,%.9g,%.9g depth=%.9g,%.9g",reason,vi,v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth);}for(UINT si=0;si<native.scissorCount;++si){const auto& r=native.scissors[si];log("UI_SCISSOR reason=%s index=%u ltrb=%ld,%ld,%ld,%ld",reason,si,r.left,r.top,r.right,r.bottom);}}for(UINT slot=0;slot<8;++slot)if(auto resource=draw.pixel_resource(slot))log("UI_INPUT reason=%s slot=%u resource=%p",reason,slot,resource);};
#endif
#endif
#ifdef P5R_FRAME_PRESENTATION_SIZE
config.nativeWorldExtent=requestedWorld;config.presentationExtent=requestedPresentation;require(config.presentationExtent.width&&config.presentationExtent.height,"Presentation dimensions not supplied by runtime");config.budgetBytes=4ull*1024*1024*1024;

#endif
#ifdef P5R_FRAME_TEMPORAL_DATA
#ifdef P5R_FRAME_FSR
if(fsrPreferences.enabled||upscalingPreferences.enabled)
#endif
config.motionVerifier=&p5r_temporal_world_shader;config.typedWorldColor=true;
#endif
#ifdef P5R_FRAME_NO_GPU_TIMERS
config.measureGpu=false;
#endif
            apply_live_scene_limits(config,device,resourcePool?resourcePool->stats().retainedBytes:0);

            if(!liveHeadset&&captureOrdinal<2)log("CAPTURE_MEMORY budget=%llu pool=%u draw_limit=%u",static_cast<unsigned long long>(config.budgetBytes),unsigned(bool(config.pool)),config.maxDraws);frame=std::make_unique<FrameReplay>(source.load(),config);activeRecording=true;captureStarted=GetTickCount64();captureStartedQpc=timeline::now();++captureOrdinal;stage.store(Stage::Recording);
            if((!liveHeadset&&!benchmarkQuiet)||captureOrdinal<=5||captureOrdinal%120==0)log("PIPELINE recording pending=%llu",static_cast<unsigned long long>(pending.size()));
        }
    }catch(const std::exception& error){std::lock_guard lock(mutex);std::lock_guard recordingLock(recordingMutex);failed(error.what());

        if(frame)try{frame->cancel(*list);pending.push_back({std::move(frame),*list,captureStarted,false,true});activeRecording=false;}catch(...){log("PIPELINE cancellation_unconfirmed=RETAINED");}
    }return hr;
}
ExecutionToken begin(ID3D11DeviceContext* c,ID3D11CommandList* list,BOOL restore){
    if(c==immediate&&GetCurrentThreadId()==thread&&!frame_api::nesting){
        try{std::lock_guard lock(mutex);frame_api::Scope scope(c);complete_pending();}catch(const std::exception& error){failed(error.what());}
    }
    if(!frame_api::nesting){fg_native_execute(c,list);cache_event([&](FrameInputCache& cache){cache.before_execute(list);});}

    if(c==immediate&&GetCurrentThreadId()==thread){std::lock_guard lock(mutex);frame_api::Scope scope(c);for(auto& item:pending)if(item.native==list&&!item.submitted){item.graph->begin_source(c,list);item.cancelled|=item.graph->cancelled();break;}}std::unique_ptr<NativeSnapshotExecution> snapshot;{frame_api::Scope privateScope(c);snapshot=std::make_unique<NativeSnapshotExecution>(c,list);}const auto token=originalBegin(c,list,restore);executions.push_back({c,list,restore,token,std::move(snapshot)});return token;
}
void end(ID3D11DeviceContext* c,BOOL restore,ExecutionToken token){originalEnd(c,restore,token);if(executions.empty())return;auto e=std::move(executions.back());executions.pop_back();{frame_api::Scope privateScope(c);e.snapshot.reset();}if(e.context==c&&e.restore==restore&&e.token.seq==token.seq&&e.token.generation==token.generation&&!frame_api::nesting){executed(c,e.list);after_native_execution(c,e.list);}}
XrRuntime::Frame fixedFrame;uint64_t benchmarkTick{};ULONGLONG benchmarkActiveStarted{};ComPtr<ID3D11Query> gpuDisjoint,gpuBegin,gpuEnd;bool gpuPending{};uint64_t gpuScene{};
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
std::unique_ptr<gpu_phase::Audit> stereoAudit;
#endif
void benchmark_poll(){if(!gpuPending)return;D3D11_QUERY_DATA_TIMESTAMP_DISJOINT frequency{};UINT64 begin{},end{};if(immediate->GetData(gpuDisjoint.Get(),&frequency,sizeof(frequency),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK||immediate->GetData(gpuBegin.Get(),&begin,sizeof(begin),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK||immediate->GetData(gpuEnd.Get(),&end,sizeof(end),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;if(!frequency.Disjoint&&frequency.Frequency)log("BENCH_GPU scene=%llu eye_pair_ms=%.6f",static_cast<unsigned long long>(gpuScene),double(end-begin)*1000/double(frequency.Frequency));
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
if(stereoAudit){if(!frequency.Disjoint)stereoAudit->dump(immediate,frequency.Frequency,end);stereoAudit.reset();}
#endif
gpuPending=false;}
void benchmark_tick(){benchmark_poll();if(ending)return;if(stopRequested.load()){ending=true;disable_camera();return;}if(benchmarkRequireForeground&&!actual_foreground()){benchmarkActiveStarted=0;return;}if(!resourcePool){if(!source)return;
#ifdef P5R_FRAME_TIGHT_CULLING
using Strategy=DWORD(WINAPI*)(const uint32_t*);const uint32_t tight=setting(L"TightCulling")!=L"0";for(auto name:{L"P5R_CameraDriver9.dll",L"P5R_VisibilityProbe4.dll"}){auto set=reinterpret_cast<Strategy>(GetProcAddress(GetModuleHandleW(name),"P5RSetCullingStrategy"));require(set&&set(&tight)==0,"culling strategy request");}log("BENCH_POLICY tight=%u reuse_views=%u pipeline_depth=%u sparse_ranges=%u",tight,unsigned(benchmarkReuseViews),capturePipelineDepth,unsigned(benchmarkSparseRanges));
#endif
ComPtr<ID3D11Device> native=device;const auto policy=FrameResourcePool::memory_policy(native.Get(),P5R_RETAINED_POOL_MAX);resourcePool=std::make_shared<FrameResourcePool>(native.Get(),policy.retainedLimit,benchmarkRetainPoolMetadata,benchmarkCachePoolViews);inputCache.store(benchmarkDisableInputCache?std::shared_ptr<FrameInputCache>{}:std::make_shared<FrameInputCache>(policy.retainedLimit/2,benchmarkGeometryCache,setting(L"CacheDynamicGeometry")==L"1",captureOptions.cacheInputFacts));indexCache=std::make_shared<FrameIndexCache>(64ull*1024*1024,captureOptions.hashIndexRanges);if(benchmarkContextPool)recordingContexts=std::make_shared<DeferredContextPool>(native.Get());log("BENCH memory_budget=%llu usage=%llu retained_limit=%llu",static_cast<unsigned long long>(policy.budget),static_cast<unsigned long long>(policy.usage),static_cast<unsigned long long>(policy.retainedLimit));if(!preparer)preparer=std::make_unique<FramePrepareWorker>([](FrameReplay& graph){frame_api::Scope scope(immediate);
#ifdef P5R_FRAME_DYNAMIC_CAMERA
graph.try_record_eye_commands();
#else
graph.record_eye_commands();
#endif
});if(benchmarkPreciseTimers&&!renderTiming)renderTiming=std::make_unique<RenderTiming>();anchor=Pose{};anchored=true;xrStart=GetTickCount64();const auto yawSetting=setting(L"BenchmarkHeadYawDegrees");const float yaw=yawSetting.empty()?90.f:std::stof(yawSetting);require(std::isfinite(yaw)&&std::abs(yaw)<=360,"Diagnostic head yaw range");const float half=yaw*3.14159265358979323846f/360.f;fixedFrame.head.orientation={0,std::sin(half),0,std::cos(half)};const auto rollText=setting(L"BenchmarkHeadRollDegrees");const float roll=rollText.empty()?0.f:std::stof(rollText);require(std::isfinite(roll)&&std::abs(roll)<=180,"Diagnostic roll range");const float hr=roll*3.14159265358979323846f/360.f;fixedFrame.head.orientation={std::sin(half)*std::sin(hr),std::sin(half)*std::cos(hr),std::cos(half)*std::sin(hr),std::cos(half)*std::cos(hr)};for(unsigned eye=0;eye<2;++eye){fixedFrame.views[eye].pose.orientation=fixedFrame.head.orientation;fixedFrame.views[eye].pose.position[0]=std::cos(half*2)*(eye?.032f:-.032f);fixedFrame.views[eye].pose.position[2]=-std::sin(half*2)*(eye?.032f:-.032f);fixedFrame.views[eye].fov={-.87f,.87f,-.87f,.87f};}log("BENCH started xr_session=NONE fixed_head_yaw=%g snapshots=%u",yaw,unsigned(P5R_BENCH_SCENES));
#ifdef P5R_FRAME_FAST
    log("BENCH profiling=COARSE_ONLY fine_counters=DISABLED");
#endif
    if(benchmarkBaseline){const auto stamp=timeline::now();timeline::span("Baseline without capture",stamp,stamp);}
}
#ifdef P5R_FRAME_PRESENTATION_SIZE
    #ifdef P5R_FRAME_SUPERRESOLUTION
    const auto target=benchmarkPresentation;world_size_request(world_input_for(target),target);
#else
    world_size_request(benchmarkWorld,benchmarkPresentation);
#endif
#endif
    camera_driver::Request request;request.enabled=request.stereo=1;request.sequence=++benchmarkTick;
    if(benchmarkBaseline){if(benchmarkTick>=5&&!benchmarkActiveStarted)benchmarkActiveStarted=GetTickCount64();if(benchmarkTick>=240&&benchmarkActiveStarted&&GetTickCount64()-benchmarkActiveStarted>=benchmarkMinimumMs){ending=true;disable_camera();log("BASELINE complete frames=%llu sustained_ms=%llu capture=OFF replay=OFF fixed_culling=SAME",static_cast<unsigned long long>(benchmarkTick),static_cast<unsigned long long>(GetTickCount64()-benchmarkActiveStarted));return;}}
request.head=fixedFrame.head;request.headViewDelta=tracked_view_delta(request.head,anchor,100);for(unsigned eye=0;eye<2;++eye)request.eyes[eye]={fixedFrame.views[eye].pose,fixedFrame.views[eye].fov};require(setCamera(&request)==0&&setVisibility(&request)==0,"benchmark camera request");if(stopRequested.load()||GetTickCount64()-xrStart>60000){ending=true;disable_camera();}}
void benchmark_render(){timeline::Scope timed("Submit stereo pair");if(benchmarkBatchState&&!immediateBatch)immediateBatch=std::make_unique<ImmediateContextBatch>(device,immediate);ImmediateContextBatch::Guard batchGuard(immediateBatch.get());
#ifndef P5R_FRAME_NO_GPU_TIMERS
if(gpuDiagnostics&&!gpuDisjoint){D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0};require(SUCCEEDED(device->CreateQuery(&d,&gpuDisjoint)),"GPU timer");d.Query=D3D11_QUERY_TIMESTAMP;require(SUCCEEDED(device->CreateQuery(&d,&gpuBegin))&&SUCCEEDED(device->CreateQuery(&d,&gpuEnd)),"GPU timestamps");}const bool measured=gpuDiagnostics&&!gpuPending;if(measured){immediate->Begin(gpuDisjoint.Get());immediate->End(gpuBegin.Get());}
#else
const bool measured=false;
#endif
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
if(measured&&sceneFrames>=6&&sceneFrames<20){stereoAudit=std::make_unique<gpu_phase::Audit>(device,"stereo",sceneFrames);stereoAudit->mark(immediate,"pair_setup");}
gpu_phase::Scope phaseScope(measured?stereoAudit.get():nullptr);
#endif
uint64_t cpuUs{};const auto pairStarted=std::chrono::steady_clock::now();
#ifdef P5R_FRAME_DLSS
const auto reconstructionWall=GetTickCount64();const float reconstructionMs=lastReconstructionWall?float(std::clamp<uint64_t>(reconstructionWall-lastReconstructionWall,1,250)):13.8889f;lastReconstructionWall=reconstructionWall;
#endif
#ifdef P5R_FRAME_OFFSCREEN_XR
    if(!blit)blit=std::make_unique<TextureBlit>(device);
    const auto offscreenPrediction=int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
    for(unsigned eye=0;eye<2;++eye){{PerfScope elapsed(cpuUs);
#ifdef P5R_FRAME_OFFSCREEN_XR
        const auto extent=displayed->presentation_extent();
        if(!offscreenEyes[eye]){D3D11_TEXTURE2D_DESC desc{};desc.Width=extent.width;desc.Height=extent.height;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&offscreenEyes[eye])),"Offscreen XR eye allocation");}
        auto simulated=fixedFrame;simulated.sequence=benchmarkTick;simulated.predictedTime=offscreenPrediction;simulated.firstEye=eye==0;simulated.lastEye=eye==1;for(auto& view:simulated.views)view.extent=extent;
        xr_render(nullptr,simulated,eye,offscreenEyes[eye].Get(),DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        if(sceneFrames==5){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);synthetic::save_png(device,offscreenEyes[eye].Get(),DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,module_dir()/L"logs"/P5R_FRAME_OUTPUT/(eye?L"offscreen-right.png":L"offscreen-left.png"),false);if(SUCCEEDED(com))CoUninitialize();log("OFFSCREEN_VR eye=%u extent=%u,%u format=29 render=PRODUCTION_XR_PATH headset_session=NONE",eye,extent.width,extent.height);}
        }
#else
const auto& view=fixedFrame.views[eye];displayed->set_battle_hud_view(tracked_view_delta(fixedFrame.head,anchor,100),{std::min(fixedFrame.views[0].fov.left,fixedFrame.views[1].fov.left),std::max(fixedFrame.views[0].fov.right,fixedFrame.views[1].fov.right),std::min(fixedFrame.views[0].fov.down,fixedFrame.views[1].fov.down),std::max(fixedFrame.views[0].fov.up,fixedFrame.views[1].fov.up)});displayed->set_unmodified_camera_delta(tracked_view_delta(view.pose,anchor,100));const auto delta=gfd::multiply(tracked_view_delta(view.pose,anchor,100),gfd::inverse(displayedCamera.headViewDelta));const auto canvas=displayed->ui_canvas_extent();auto hud=hud_projection(view.pose,uiHeadLocked?fixedFrame.head:anchor,view.fov,float(canvas.width)/canvas.height);if(captureOptions.identityUi)hud=gfd::identity();
if(displayed->reference_retained()&&benchmarkNativeReuse)displayed->render_eye(immediate,eye,delta,xrSource.Get(),&view.fov,&hud);
#ifdef P5R_FRAME_FSR
if(fsrPreferences.enabled){require(fsrReconstruction!=nullptr,"FSR benchmark plan unavailable");TemporalHistory::Source stamp;stamp.recording=displayedRecording;stamp.presentation=displayedPresentation;stamp.camera=displayedCamera.source;stamp.baseView=displayedCamera.baseView;fsrReconstruction->set_fused_composite(benchmarkFusedComposite);const bool evaluated=fsrReconstruction->render(*displayed,immediate,eye,delta,xrSource.Get(),view.fov,hud,stamp,reconstructionMs,{displayedCamera.nearZ,displayedCamera.farZ,100});const auto status=fsrReconstruction->status();require(!status.fault,"FSR game provider fault");if(sceneFrames==5||sceneFrames%120==0)log("FSR_GAME eye=%u evaluated=%u count=%llu resets=%llu reason=%s",eye,unsigned(evaluated),static_cast<unsigned long long>(status.evaluations[eye]),static_cast<unsigned long long>(status.resets[eye]),status.reason.c_str());if(sceneFrames==5){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);require(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE,"FSR capture COM");auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT;std::filesystem::create_directories(folder);synthetic::save_png(device,xrSource.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,folder/(eye?L"fsr-right.png":L"fsr-left.png"));if(SUCCEEDED(com))CoUninitialize();}}else
#endif
#ifdef P5R_FRAME_DLSS
#ifdef P5R_FRAME_SUPERRESOLUTION
if(!upscalingPreferences.enabled)displayed->render_eye(immediate,eye,delta,xrSource.Get(),&view.fov,&hud);else{
#endif
if(!reconstruction){D3D11_TEXTURE2D_DESC inputDesc{};xrSource->GetDesc(&inputDesc);log("DLSS_GAME color_format=%u extent=%u,%u fine_profiler=OFF gpu_diagnostics=%u",unsigned(inputDesc.Format),inputDesc.Width,inputDesc.Height,unsigned(gpuDiagnostics));reconstruction=std::make_unique<DlssReplay>(device,std::filesystem::exists(module_dir()/L"dlss"/L"nvngx_dlss.dll")?module_dir()/L"dlss":std::filesystem::path(P5R_DLSS_RUNTIME),std::filesystem::absolute(module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"ngx"));}
TemporalHistory::Source source;source.recording=displayedRecording;source.presentation=displayedPresentation;source.camera=displayedCamera.source;source.baseView=displayedCamera.baseView;
if(sceneFrames==5&&eye==0){displayed->render_eye(immediate,eye,delta,xrSource.Get(),&view.fov,&hud);const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);require(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE,"DLSS reference COM");synthetic::save_png(device,xrSource.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"native-left.png");if(SUCCEEDED(com))CoUninitialize();}
reconstruction->set_fused_composite(benchmarkFusedComposite);const bool evaluated=reconstruction->render(*displayed,immediate,eye,delta,xrSource.Get(),view.fov,hud,source,reconstructionMs);
const auto status=reconstruction->status();if(sceneFrames==5||sceneFrames%120==0)log("DLSS_GAME eye=%u evaluated=%u count=%llu resets=%llu source_recording=%llu source_present=%llu reason=%s",eye,unsigned(evaluated),static_cast<unsigned long long>(status.evaluations[eye]),static_cast<unsigned long long>(status.resets[eye]),static_cast<unsigned long long>(displayedRecording),static_cast<unsigned long long>(displayedPresentation),status.reason.c_str());require(!status.fault,"DLSS game provider fault");
if(sceneFrames==5){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);require(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE,"DLSS eye capture COM");auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT;std::filesystem::create_directories(folder);synthetic::save_png(device,xrSource.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,folder/(eye?L"dlss-right.png":L"dlss-left.png"));if(eye==0){unsigned n{};for(auto* image:displayed->native_ui_images())synthetic::save_png(device,image,DXGI_FORMAT_R8G8B8A8_UNORM,folder/(L"native-ui-intermediate-"+std::to_wstring(n++)+L".png"));}if(SUCCEEDED(com))CoUninitialize();}
#ifdef P5R_FRAME_SUPERRESOLUTION
}
#endif
#else
displayed->render_eye(immediate,eye,delta,xrSource.Get(),&view.fov,&hud);
#endif
#ifdef P5R_FRAME_TEMPORAL_DATA
if(sceneFrames==5
#ifdef P5R_FRAME_FSR
&&(fsrPreferences.enabled||upscalingPreferences.enabled)
#endif
){const auto input=displayed->temporal_inputs();log("TEMPORAL_PLAN eye=%u reason=%s",eye,displayed->temporal_reason().c_str());if(!input.depth||!input.motion||!input.bias||!input.hudSeparated){log("TEMPORAL_PROVIDER bypass=FRAME_NATIVE_STEREO reason=%s",displayed->temporal_reason().c_str());}else{const auto coverage=displayed->temporal_coverage(immediate);const auto stats=displayed->stats();log("TEMPORAL_COVERAGE eye=%u world_pixels=%llu missing_motion=%llu proven_draws=%llu candidates=%llu hud_separated=1",eye,static_cast<unsigned long long>(coverage[0]),static_cast<unsigned long long>(coverage[1]),static_cast<unsigned long long>(stats.temporalDraws),static_cast<unsigned long long>(stats.temporalCandidates));}}
#endif
}
#ifdef P5R_FRAME_CANVAS_OVERLAY_AUDIT
if(sceneFrames==5&&displayed->perspective_canvas()){D3D11_TEXTURE2D_DESC desc{};xrSource->GetDesc(&desc);desc.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;ComPtr<ID3D11Texture2D> backdrop;require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&backdrop)),"Canvas audit backdrop");D3D11_RENDER_TARGET_VIEW_DESC rv{};rv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;rv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> view;require(SUCCEEDED(device->CreateRenderTargetView(backdrop.Get(),&rv,&view)),"Canvas audit target");const float blue[]{.02f,.08f,.2f,1};immediate->ClearRenderTargetView(view.Get(),blue);const auto auditCanvas=displayed->ui_canvas_extent();const auto auditHud=hud_projection(fixedFrame.views[eye].pose,uiHeadLocked?fixedFrame.head:anchor,fixedFrame.views[eye].fov,float(auditCanvas.width)/auditCanvas.height);displayed->composite_perspective_canvas(immediate,xrSource.Get(),backdrop.Get(),rv.Format,auditHud);const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);synthetic::save_png(device,backdrop.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,module_dir()/L"logs"/P5R_FRAME_OUTPUT/(eye?L"canvas-overlay-right.png":L"canvas-overlay-left.png"));if(SUCCEEDED(com))CoUninitialize();log("CANVAS_OVERLAY_AUDIT eye=%u world_backdrop=BLUE real_3d_coverage=DEPTH projected_ui=FINITE",eye);}
#endif
#ifdef P5R_FRAME_UI_EDGE_TRACE
if(eye==0&&displayed->presentation_trace_pending()){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(displayed->save_presentation_trace(immediate,module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"ui-edge-trace"))log("UI_EDGE_TRACE captured scene=%llu width=1024 height=128 top_border=FIXED_POSE",static_cast<unsigned long long>(sceneFrames));if(SUCCEEDED(com))CoUninitialize();}
#endif
if((sceneFrames==2||sceneFrames==3)&&eye==0){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);require(SUCCEEDED(com)||com==RPC_E_CHANGED_MODE,"benchmark image COM");auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT;std::filesystem::create_directories(folder);synthetic::save_png(device,xrSource.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,folder/(L"buffer-check-"+std::to_wstring(sceneFrames)+L".png"));if(SUCCEEDED(com))CoUninitialize(); }
#endif
    }
    cpuUs=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-pairStarted).count());
    if(measured){immediate->End(gpuEnd.Get());immediate->End(gpuDisjoint.Get());gpuPending=true;gpuScene=sceneFrames;}if(benchmarkFlushPairs)immediate->Flush();
    if(sceneFrames==5||sceneFrames%120==0){const auto counts=immediateBatch?immediateBatch->stats():ImmediateContextBatch::Stats{};log("PRIVATE_STATE_BATCH enabled=%u scopes=%llu lists=%llu",unsigned(bool(immediateBatch)),static_cast<unsigned long long>(counts.scopes),static_cast<unsigned long long>(counts.lists));}
    if(sceneFrames==5){log("NATIVE_UI_SCREEN_IMAGES images=%llu bindings=%llu producers=%llu pruned=%llu source=EYE_RENDER_GRAPH stereo_texture=PROJECTIVE_PER_EYE",static_cast<unsigned long long>(displayed->stats().nativeUiScreenImages),static_cast<unsigned long long>(displayed->stats().nativeUiScreenBindings),static_cast<unsigned long long>(displayed->stats().nativeUiScreenReplays),static_cast<unsigned long long>(displayed->stats().nativeUiScreenPruned));log("NATIVE_UI_FILTER count=%u canvases=%u reason=%s",displayed->native_ui_filters(),displayed->native_ui_canvases(),displayed->native_ui_filter_reason().c_str());log("NATIVE_UI_MASK count=%u mode=EXACT_TEXEL_FINITE_ALPHA",displayed->native_ui_masks());}
    if(sceneFrames==5)log("BENCH_EXECUTION source_gpu_timers=%u eye_gpu_timers=%u quiet=%u flush_pairs=%u precise_timers=%u timer_requested=%u background_timer_honored=%u",unsigned(gpuDiagnostics),unsigned(gpuDiagnostics),unsigned(benchmarkQuiet),unsigned(benchmarkFlushPairs),unsigned(benchmarkPreciseTimers),unsigned(renderTiming&&renderTiming->requested()),unsigned(renderTiming&&renderTiming->background_honored()));
    if(!benchmarkQuiet||sceneFrames<=5||sceneFrames%120==0){const auto c=displayed->stats();log("BENCH_VIEWS scene=%llu draws=%u created=%llu hits=%llu",static_cast<unsigned long long>(sceneFrames),displayed->draws(),static_cast<unsigned long long>(c.viewCreations),static_cast<unsigned long long>(c.viewHits));log("BENCH_CPU scene=%llu snapshot_us=%llu allocation_us=%llu view_us=%llu shader_us=%llu ui_us=%llu record_us=%llu eyes_submit_us=%llu cb_requests=%llu other_buffers=%llu textures=%llu packet=%p retired_landings=%llu prepare_us=%llu seal_us=%llu execute_us=%llu camera_readbacks=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(c.snapshotUs),static_cast<unsigned long long>(c.allocationUs),static_cast<unsigned long long>(c.viewUs),static_cast<unsigned long long>(c.shaderUs),static_cast<unsigned long long>(c.uiUs),static_cast<unsigned long long>(c.recordUs),static_cast<unsigned long long>(cpuUs),static_cast<unsigned long long>(c.constantBuffers),static_cast<unsigned long long>(c.otherBuffers),static_cast<unsigned long long>(c.textures),reinterpret_cast<void*>(displayedCamera.packet),static_cast<unsigned long long>(resourcePool->stats().retiredLandings),static_cast<unsigned long long>(c.prepareUs),static_cast<unsigned long long>(c.sealUs),static_cast<unsigned long long>(c.executeUs),static_cast<unsigned long long>(c.cameraReadbacks));}const bool sustainedActive=!benchmarkRequireForeground||actual_foreground();if(!sustainedActive)benchmarkActiveStarted=0;if(sceneFrames>=benchmarkWarmupScenes&&sustainedActive&&!benchmarkActiveStarted)benchmarkActiveStarted=GetTickCount64();if(sceneFrames>=P5R_BENCH_SCENES&&benchmarkActiveStarted&&GetTickCount64()-benchmarkActiveStarted>=benchmarkMinimumMs){ending=true;disable_camera();log("BENCH capture_complete snapshots=%llu sustained_ms=%llu overrides=DISABLED",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(GetTickCount64()-benchmarkActiveStarted));}}
void retire_scene(std::unique_ptr<FrameReplay>& graph){
    graph->retire_recordings(immediate);
    if(benchmarkAsyncRetirement&&preparer){
        auto* cleanup=benchmarkSeparateRetirement&&retirementWorker?retirementWorker.get():preparer.get();if(auto retired=cleanup->try_retire(graph)){releasing.push_back(std::move(*retired));return;}
    }
    graph.reset();
}
void complete_pending(){
#ifdef P5R_FRAME_XR
    if(pendingWorld){if(auto quality=pendingWorld->backdrop_quality(immediate)){
        if(*quality&&!ending){if(menuWorld)retiring.push_back(std::move(menuWorld));menuWorld=std::move(pendingWorld);menuWorldCamera=pendingWorldCamera;menuWorldRecording=pendingWorldRecording;menuWorldPresentation=pendingWorldPresentation;menuWorldOutput=pendingWorldOutput;}
        else retiring.push_back(std::move(pendingWorld));pendingWorldOutput.Reset();
    }}
#endif

    while(!releasing.empty()&&releasing.front().wait_for(std::chrono::seconds(0))==std::future_status::ready){releasing.front().get();releasing.pop_front();}
    while(!retiring.empty()&&retiring.front()->retirement_ready(immediate)){const auto gpu=retiring.front()->gpu_timing(immediate);if(gpu.available)log("GPU_PIPELINE scene=0 native_ms=%.6f copies_ms=%.6f",gpu.nativeMs,gpu.copiesMs);retire_scene(retiring.front());retiring.pop_front();}
    while(!pending.empty()){
#if defined(P5R_FRAME_FG_ENDPOINT_AUDIT)||defined(P5R_FRAME_FG_RUNTIME)

        if(fgHistoryActive.load()&&!pending.front().fgDraws.empty()&&!pending.front().fgResolved&&!ending)break;
#endif

        if(!pending.front().submitted)break;const auto completed=pending.front().graph->poll(immediate);if(!completed&&(!sceneFrames||pending.front().graph->reference_retained()||pending.front().cancelled||ending||sceneContinuity.blocked()||!pending.front().graph->cpu_cameras_available()))break;
        auto item=std::move(pending.front());pending.pop_front();
        try{
        if(item.cancelled||ending||sceneContinuity.blocked()){retiring.push_back(std::move(item.graph));continue;}
        if(!liveHeadset&&!sceneFrames&&item.graph->draws()<100){log("BENCH skipped_non_scene draws=%u",item.graph->draws());retiring.push_back(std::move(item.graph));continue;}

        timeline::Scope prepareTimed("Complete snapshot");
#ifdef P5R_FRAME_FINAL_UI
        if(presentedInput){const auto selected=item.graph->select_presented_output(presentedInput.Get());if(sceneFrames<5)log("PRESENTED_OUTPUT resource=%p selected=%u frame_output=%p",presentedInput.Get(),unsigned(selected),item.graph->final_color());}
#endif
        CameraSelection selection;auto cameras=item.graph->read_cameras(immediate,&select_tracked_camera,&selection);if(!cameras)cameras=item.graph->select_output_camera();
        Extent uiNative{};if(liveHeadset&&xr)uiNative=xr->recommended(0);
#ifdef P5R_FRAME_PRESENTATION_SIZE
        else uiNative=requestedPresentation;
#endif
        if(!cameras&&item.graph->presented_video()){log("LIVE_XR source=VERIFIED_YUV_VIDEO action=LIVE_IMAGE_PANEL session=KEPT_ALIVE");if(liveHeadset)failed("verified presented YUV video",SceneFailureKind::SourceUnavailable);retiring.push_back(std::move(item.graph));continue;}
        if(!cameras&&!item.graph->prepare_ui_only(uiNative)){log("LIVE_XR snapshot_discarded candidates=%u matched=0 reason=NO_USABLE_CAMERA_OR_UI_CANVAS proof=%s",selection.candidates,item.graph->temporal_reason().c_str());if(liveHeadset)failed("recording has no usable camera or UI canvas");retiring.push_back(std::move(item.graph));continue;}
        camera_driver::Lookup lookup;
        if(!item.graph->ui_only()){
            const auto camera=item.graph->main_camera();lookup.view=camera.view;
            if(const auto identity=item.graph->snapshot_camera_id()){
                lookup.result={};lookup.result.valid=lookup.result.sourceRestored=1;lookup.result.source=identity;lookup.result.sequence=item.recording;lookup.result.thread=thread;lookup.result.view=lookup.result.baseView=camera.view;lookup.result.projection=camera.projection;lookup.result.headViewDelta=gfd::identity();lookup.result.nearZ=camera.projection[11]/camera.projection[10];lookup.result.farZ=camera.projection[11]/(camera.projection[10]+1);LARGE_INTEGER now{};QueryPerformanceCounter(&now);lookup.result.qpc=now.QuadPart;
                if(sceneFrames<5||sceneFrames%120==0)log("CAMERA_SOURCE kind=SNAPSHOT_MATRIX source=%llu draws=%u candidates=%u native_association=UNUSED output_dependency=PROVEN",static_cast<unsigned long long>(identity),item.graph->draws(),selection.candidates);
            }else require(identify_camera(camera,lookup.result),"native or unmodified game camera association");
        }
        if(!item.graph->ui_only()&&!lookup.result.valid){log("LIVE_XR snapshot_discarded native_pose_match=NONE no_unverified_pose_submitted=YES");if(liveHeadset)failed("camera association changed during snapshot");retiring.push_back(std::move(item.graph));continue;}
        require(item.graph->ui_only()||lookup.result.sourceRestored,"live base camera restoration");
        if(item.graph->reference_retained()){
#ifdef P5R_FRAME_DRAW_TILES
if(benchmarkDrawTiles){if(benchmarkConstantAudit){const auto input=item.graph->compare_constant_inputs(immediate);log("CONSTANT_INPUT_AUDIT checked=%u changed_bindings=%u different_bytes=%llu first_draw=%u stage=%u slot=%u offset=%u actual=%u expected=%u",input.checked,input.changedBindings,static_cast<unsigned long long>(input.differentBytes),input.firstDraw,input.firstStage,input.firstSlot,input.firstByte,unsigned(input.actual),unsigned(input.expected));}const auto tile=item.graph->compare_draw_tiles(immediate);log("DRAW_TILE_AUDIT mode=%u checked=%u first_draw=%u first_target=%u different=%llu outside=%llu rect=%u,%u,%u,%u shader_changes=%u target_changes=%u",benchmarkTileMode,tile.checked,tile.firstDraw,tile.firstTarget,static_cast<unsigned long long>(tile.different),static_cast<unsigned long long>(tile.outsideTolerance),tile.x,tile.y,tile.width,tile.height,tile.changedShaders,tile.changedTargets);if(tile.firstDraw){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);try{const auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"draw-tiles";std::filesystem::create_directories(folder);D3D11_TEXTURE2D_DESC desc{};tile.actual->GetDesc(&desc);desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;ComPtr<ID3D11Texture2D> preview;require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&preview)),"Draw tile preview");TextureBlit convert(device);for(unsigned side=0;side<2;++side){convert.render(immediate,side?tile.expected.Get():tile.actual.Get(),preview.Get(),desc.Format);synthetic::save_png(device,preview.Get(),desc.Format,folder/(side?L"expected.png":L"actual.png"));}}catch(const std::exception& e){log("DRAW_TILE_PREVIEW failure=%s",e.what());}if(SUCCEEDED(com))CoUninitialize();}}
#endif
const auto result=item.graph->compare(immediate);log("LIVE_XR first_frame_comparison textures=%u different=%llu outside=%llu",result.textures,static_cast<unsigned long long>(result.different),static_cast<unsigned long long>(result.outsideTolerance));for(const auto& image:result.images)if(image.different)log("REFERENCE_IMAGE resource=%p width=%u height=%u format=%u different=%llu outside=%llu maximum=%u",image.original,image.width,image.height,image.format,static_cast<unsigned long long>(image.different),static_cast<unsigned long long>(image.outsideTolerance),image.maximumColorError);if(benchmarkAuditRepeat&&(result.outsideTolerance||result.different>result.pixels/100000)){const auto repeat=item.graph->repeat_reference(immediate);log("REPEAT_REFERENCE textures=%u different=%llu",repeat.textures,static_cast<unsigned long long>(repeat.different));for(const auto& image:repeat.images)if(image.different)log("REPEAT_IMAGE resource=%p width=%u height=%u format=%u different=%llu",image.original,image.width,image.height,image.format,static_cast<unsigned long long>(image.different));const auto next=item.graph->compare(immediate);log("REPEATED_NATIVE_REFERENCE different=%llu outside=%llu",static_cast<unsigned long long>(next.different),static_cast<unsigned long long>(next.outsideTolerance));}
#ifndef P5R_FRAME_UI_MOTION
require(result.outsideTolerance==0&&result.different<=result.pixels/100000&&item.graph->draws()>100,"live source replay comparison failed");
#else
log("UI_MOTION reference different=%llu outside=%llu",static_cast<unsigned long long>(result.different),static_cast<unsigned long long>(result.outsideTolerance));
#endif
}
        preparing.push_back({preparer->submit(std::move(item.graph)),lookup.result,item.started,cameras,item.recording,item.presentation});
        }catch(...){if(item.graph)retiring.push_back(std::move(item.graph));throw;}
    }
    while(!preparing.empty()){
#ifdef P5R_FRAME_UI_TRACE
        if(displayed&&displayed->presentation_trace_pending())break;
#endif
        if(preparing.front().result.wait_for(std::chrono::seconds(0))!=std::future_status::ready)break;
        auto ready=std::move(preparing.front());preparing.pop_front();
        PendingFrame item;item.graph=ready.result.get();item.started=ready.started;
        try{
#ifdef P5R_FRAME_DYNAMIC_CAMERA
        if(!item.graph->preparation_error().empty()){if(liveHeadset)failed(item.graph->preparation_error().c_str());else log("LIVE_XR frame_fallback reason=%s session=KEPT_ALIVE",item.graph->preparation_error().c_str());retiring.push_back(std::move(item.graph));continue;}
#endif
        if(ending||sceneContinuity.blocked()){retiring.push_back(std::move(item.graph));continue;}
        const auto cameras=ready.cameras;camera_driver::Lookup lookup;lookup.result=ready.camera;

#ifdef P5R_FRAME_RESOLUTION_AUDIT
        if(sceneFrames==4){for(const auto& b:item.graph->resolution_boundary())log("RESOLUTION_BOUNDARY operation=%u slot=%u input=%llu output=%llu source=%u,%u target=%u,%u source_format=%u target_format=%u ui=%u",b.operation,b.slot,static_cast<unsigned long long>(b.input),static_cast<unsigned long long>(b.output),b.source.width,b.source.height,b.target.width,b.target.height,b.sourceFormat,b.targetFormat,unsigned(b.ui));const auto extent=item.graph->render_extent();log("RESOLUTION_MAIN world_width=%u world_height=%u",extent.width,extent.height);for(const auto& target:item.graph->resolution_audit())log("RESOLUTION_TARGET resource=%llu width=%u height=%u format=%u draws=%u tracked_world=%u ui=%u",static_cast<unsigned long long>(target.resource),target.width,target.height,target.format,target.draws,target.worldDraws,target.uiDraws);}
#endif
        if(!item.graph->ui_draws()&&(sceneFrames<5||sceneFrames%120==0))log("LIVE_XR hud=NONE_OR_UNRECOGNIZED action=CONTINUE_STEREO native_canvas=PRESERVED");
        const auto image=item.graph->texture(item.graph->final_color());require(image,"live final image");D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
#ifdef P5R_FRAME_PRESENTATION_SIZE
        const auto world=item.graph->render_extent();const auto presentation=item.graph->presentation_extent();
        const auto expectedPresentation=item.graph->ui_only()&&liveHeadset&&xr?xr->recommended(0):requestedPresentation;
        if((!item.graph->ui_only()&&!item.graph->perspective_canvas()&&!item.graph->snapshot_camera_id()&&(world.width!=requestedWorld.width||world.height!=requestedWorld.height))||presentation.width!=expectedPresentation.width||presentation.height!=expectedPresentation.height){log("RESOLUTION_WAIT world=%u,%u presentation=%u,%u expected_world=%u,%u",world.width,world.height,presentation.width,presentation.height,requestedWorld.width,requestedWorld.height);retiring.push_back(std::move(item.graph));continue;}
        desc.Width=presentation.width;desc.Height=presentation.height;
        if(sceneFrames==4){const auto canvas=item.graph->ui_canvas_extent();log("RESOLUTION_ACTUAL world=%u,%u ui_raster=%u,%u logical_canvas=%u,%u",world.width,world.height,presentation.width,presentation.height,canvas.width,canvas.height);}
#endif

#ifdef P5R_FRAME_PRESENTATION_SIZE
        const auto worldTarget=requestedWorld;
#else
        const auto worldTarget=item.graph->render_extent();
#endif
        const bool incomingWorld=item.graph->world_backdrop_candidate(worldTarget);

        if(displayed&&displayedWorldQualified&&displayed->backdrop_quality_started()&&!pendingWorld){
            pendingWorld=std::move(displayed);pendingWorldCamera=displayedCamera;pendingWorldRecording=displayedRecording;pendingWorldPresentation=displayedPresentation;pendingWorldOutput=xrSource;
        }
        if(xrSource){D3D11_TEXTURE2D_DESC previous{};xrSource->GetDesc(&previous);if(desc.Width!=previous.Width||desc.Height!=previous.Height||desc.Format!=previous.Format)xrSource.Reset();}
        if(!xrSource){desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;desc.CPUAccessFlags=desc.MiscFlags=0;require(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&xrSource)),"live XR scene output");outputLease.store(std::make_shared<const OutputLease>(OutputLease{xrSource}),std::memory_order_release);}
        if(displayed&&displayed->ui_only()!=item.graph->ui_only()){
#ifdef P5R_FRAME_DLSS
            if(reconstruction)reconstruction->invalidate_history();
#endif
#ifdef P5R_FRAME_FSR
            if(fsrReconstruction)fsrReconstruction->invalidate_history();
#endif
        }
        if(recordingContexts&&(sceneFrames<5||sceneFrames%120==0)){const auto contexts=recordingContexts->stats();log("RECORDING_CONTEXT_POOL created=%llu reused=%llu idle=%llu",static_cast<unsigned long long>(contexts.created),static_cast<unsigned long long>(contexts.reused),static_cast<unsigned long long>(contexts.idle));}
        if(displayed){if(!displayed->retirement_ready(immediate))retiring.push_back(std::move(displayed));else{const auto gpu=displayed->gpu_timing(immediate);if(gpu.available)log("GPU_PIPELINE scene=%llu native_ms=%.6f copies_ms=%.6f",static_cast<unsigned long long>(sceneFrames),gpu.nativeMs,gpu.copiesMs);retire_scene(displayed);}}displayed=std::move(item.graph);displayedWorldQualified=incomingWorld;displayedCamera=lookup.result;displayedRecording=ready.recording;displayedPresentation=ready.presentation;displayedStarted=item.started;++sceneFrames;
#ifdef P5R_FRAME_TIMELINE
        {const auto stamp=timeline::now();timeline::span("Scene published",stamp,stamp,sceneFrames);}
#endif
#ifdef P5R_FRAME_DYNAMIC_CAMERA
lastVerifiedScene=GetTickCount64();sceneContinuity.scene_ready();if(sceneFrames==1&&captureOptions.uiAudit){const auto audit=displayed->audit_ui_filter(immediate);log("UI_FILTER_NATIVE_PROOF available=%u extent=%u,%u rgb_different=%llu alpha_different=%llu",unsigned(audit.available),audit.width,audit.height,static_cast<unsigned long long>(audit.rgb),static_cast<unsigned long long>(audit.alpha));if(audit.available){const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);const auto folder=module_dir()/L"logs"/P5R_FRAME_OUTPUT;std::filesystem::create_directories(folder);for(unsigned i=0;i<2;++i){D3D11_TEXTURE2D_DESC d{};d.Width=audit.width;d.Height=audit.height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;const auto& bytes=i?audit.input:audit.canvas;const D3D11_SUBRESOURCE_DATA data{bytes.data(),audit.width*4,0};ComPtr<ID3D11Texture2D> image;require(SUCCEEDED(device->CreateTexture2D(&d,&data,&image)),"FXAA proof preview allocation");synthetic::save_png(device,image.Get(),d.Format,folder/(i?L"fxaa-native-input.png":L"fxaa-native-canvas.png"));}if(SUCCEEDED(com))CoUninitialize();}}
#endif
        if(!liveHeadset)benchmark_render();
        if((!liveHeadset&&!benchmarkQuiet)||sceneFrames<=5||sceneFrames%120==0){
        {const auto stats=displayed->stats();log("GEOMETRY_NO_OVERWRITE writes=%llu discards=%llu",static_cast<unsigned long long>(stats.noOverwriteGeometryWrites),static_cast<unsigned long long>(stats.geometryDiscardWrites));log("STAGING_SEED commands=%llu readers=%llu",static_cast<unsigned long long>(stats.gpuBufferSeedCommands),static_cast<unsigned long long>(stats.coalescedStagingReaders));}
        if(recordingContexts){const auto contexts=recordingContexts->stats();log("RECORDING_CONTEXT_CACHE created=%llu reused=%llu idle=%llu",static_cast<unsigned long long>(contexts.created),static_cast<unsigned long long>(contexts.reused),static_cast<unsigned long long>(contexts.idle));}const auto counters=displayed->stats();log("DESKTOP_MIRROR scene=%llu nonblocking=%u attempts=%llu busy=%llu occluded=%llu",static_cast<unsigned long long>(sceneFrames),unsigned(benchmarkNonblockingMirror),static_cast<unsigned long long>(mirrorAttempts),static_cast<unsigned long long>(mirrorBusy),static_cast<unsigned long long>(mirrorOccluded));log("DIRECT_PRESENTATION scene=%llu alias=%llu skipped_copies=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.aliasedPresentation),static_cast<unsigned long long>(counters.skippedOutputCopies));log("CPU_METADATA scene=%llu enabled=%u reuses=%llu",static_cast<unsigned long long>(sceneFrames),unsigned(benchmarkStableCpuMetadata),static_cast<unsigned long long>(counters.cpuMetadataReuses));log("ASSEMBLER_CAPTURE scene=%llu queries=%llu hits=%llu updates=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.assemblerQueries),static_cast<unsigned long long>(counters.assemblerHits),static_cast<unsigned long long>(counters.assemblerUpdates));log("TEXTURE_CAPTURE scene=%llu queries=%llu hits=%llu route_hits=%llu route_misses=%llu sampler_borrows=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.resourceQueries),static_cast<unsigned long long>(counters.resourceHits),static_cast<unsigned long long>(counters.textureRouteHits),static_cast<unsigned long long>(counters.textureRouteMisses),static_cast<unsigned long long>(counters.borrowedSamplerRefs));log("PIPELINE_CHECKS scene=%llu queries=%llu hits=%llu fixed_queries=%llu fixed_hits=%llu cb_queries=%llu cb_hits=%llu sampler_queries=%llu sampler_hits=%llu rt_queries=%llu rt_hits=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.stateQueries),static_cast<unsigned long long>(counters.stateHits),static_cast<unsigned long long>(counters.fixedQueries),static_cast<unsigned long long>(counters.fixedHits),static_cast<unsigned long long>(counters.constantQueries),static_cast<unsigned long long>(counters.constantHits),static_cast<unsigned long long>(counters.samplerQueries),static_cast<unsigned long long>(counters.samplerHits),static_cast<unsigned long long>(counters.outputQueries),static_cast<unsigned long long>(counters.outputHits));const auto poolCounters=resourcePool->stats();log("POOL_METADATA scene=%llu enabled=%u shapes=%llu identities=%llu reuses=%llu",static_cast<unsigned long long>(sceneFrames),unsigned(benchmarkRetainPoolMetadata),static_cast<unsigned long long>(poolCounters.shapeBuckets),static_cast<unsigned long long>(poolCounters.identityEntries),static_cast<unsigned long long>(poolCounters.metadataReuses));log("COMPOSITION scene=%llu direct_eyes=%llu skipped_fallback_blits=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.directReconstructionEyes),static_cast<unsigned long long>(counters.skippedFallbackBlits));log("DRAW_OWNERSHIP scene=%llu borrowed_draws=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.borrowedDraws));log("UI_CACHE scene=%llu raster_creates=%llu depth_creates=%llu clip_creates=%llu depthview_creates=%llu immutable_hits=%llu depthview_hits=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.uiRasterCreates),static_cast<unsigned long long>(counters.uiDepthCreates),static_cast<unsigned long long>(counters.uiClipCreates),static_cast<unsigned long long>(counters.uiDepthViewCreates),static_cast<unsigned long long>(counters.uiImmutableHits),static_cast<unsigned long long>(counters.uiDepthViewHits));log("NATIVE_UPDATE_DEDUP scene=%llu skipped=%llu bytes=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.nativeUpdatesSkipped),static_cast<unsigned long long>(counters.nativeUpdateBytesSaved));log("SHARED_PRUNE enabled=%u skipped_draws=%llu",unsigned(benchmarkPruneUnused),static_cast<unsigned long long>(counters.nativeInvariantSkippedDraws));log("NATIVE_INVARIANTS scene=%llu copies=%llu bytes=%llu skipped_draws=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.nativeInvariantCopies),static_cast<unsigned long long>(counters.nativeInvariantBytes),static_cast<unsigned long long>(counters.nativeInvariantSkippedDraws));log("PIXEL_PACK scene=%llu bindings=%llu pages=%llu bytes=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.pixelPackedBindings),static_cast<unsigned long long>(counters.pixelPages),static_cast<unsigned long long>(counters.pixelPackedBytes));log("CAPTURE_METADATA scene=%llu queries=%llu hits=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.metadataQueries),static_cast<unsigned long long>(counters.metadataHits));log("LAYOUT_CACHE scene=%llu hits=%llu queries=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.layoutCacheHits),static_cast<unsigned long long>(counters.layoutCacheQueries));log("PASS_SHARING scene=%llu shared_operations=%llu eye_operations=%llu shared_draws=%llu eye_draws=%llu validated_eyes=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.sharedOperations),static_cast<unsigned long long>(counters.eyeOperations),static_cast<unsigned long long>(counters.sharedDraws),static_cast<unsigned long long>(counters.eyeDraws),static_cast<unsigned long long>(counters.sharedValidatedEyes));if(indexCache){const auto status=indexCache->stats();log("INDEX_CACHE scene=%llu hits=%llu misses=%llu buffers=%llu bytes=%llu ranges=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.immutableIndexHits),static_cast<unsigned long long>(counters.immutableIndexMisses),static_cast<unsigned long long>(status.buffers),static_cast<unsigned long long>(status.bytes),static_cast<unsigned long long>(status.ranges));}log("BUFFER_RANGES scene=%llu full_bytes=%llu copied_bytes=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.rangeFullBytes),static_cast<unsigned long long>(counters.rangeCopiedBytes));log("GPU_SEED_BYTES scene=%llu buffers=%llu textures=%llu largest_buffer=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.gpuBufferSeedBytes),static_cast<unsigned long long>(counters.gpuTextureSeedBytes),static_cast<unsigned long long>(counters.largestBufferSeed));if(auto cache=inputCache.load()){const auto status=cache->stats();log("INPUT_CACHE scene=%llu hits=%llu saved_bytes=%llu retained=%llu entries=%llu volatile=%llu unknown=%llu disabled=%u overflow_volatile=%llu version_entries=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.inputCacheHits),static_cast<unsigned long long>(counters.inputCacheBytes),static_cast<unsigned long long>(status.retained),static_cast<unsigned long long>(status.entries),static_cast<unsigned long long>(status.volatileResources),static_cast<unsigned long long>(status.unknown),status.disabled,static_cast<unsigned long long>(status.overflowVolatile),static_cast<unsigned long long>(status.versionEntries));}log("FULL_OUTPUT_OVERWRITE enabled=%u discards=%llu bytes=%llu",unsigned(benchmarkDiscardOutputs),static_cast<unsigned long long>(counters.fullOutputDiscards),static_cast<unsigned long long>(counters.fullOutputBytes));log("DISCARD_INITIAL scene=%llu skipped=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.discardedInitialSnapshots));log("CPU_DEDUP scene=%llu reuses=%llu saved_bytes=%llu snapshot_reuses=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.cpuUploadReuses),static_cast<unsigned long long>(counters.cpuUploadSavedBytes),static_cast<unsigned long long>(counters.cpuSnapshotReuses));log("CPU_UPLOAD scene=%llu snapshots=%llu bytes=%llu candidates=%llu captured=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.cpuUploadSnapshots),static_cast<unsigned long long>(counters.cpuUploadBytes),static_cast<unsigned long long>(counters.cpuUpdateCandidates),static_cast<unsigned long long>(counters.cpuUpdatesCaptured));log("CPU_ARENA enabled=%u objects=%llu data_bytes=%llu",unsigned(benchmarkCpuArena),static_cast<unsigned long long>(counters.cpuArenaAllocations),static_cast<unsigned long long>(counters.cpuArenaDataBytes));log("OPERATION_STORAGE enabled=%u hint=%u count=%llu capacity=%llu growths=%llu",unsigned(benchmarkReserveOperations),operationHint.load(),static_cast<unsigned long long>(counters.operationCount),static_cast<unsigned long long>(counters.operationCapacity),static_cast<unsigned long long>(counters.operationGrowths));log("SHADER_BINDINGS enabled=%u queries=%llu hits=%llu",unsigned(benchmarkShaderCache),static_cast<unsigned long long>(counters.shaderQueries),static_cast<unsigned long long>(counters.shaderHits));log("FOREIGN_WRITES observed=%llu invalidated=%llu",static_cast<unsigned long long>(counters.foreignWrites),static_cast<unsigned long long>(counters.foreignInvalidations));log("SNAPSHOT_PROMOTION batched=%u lists=%llu",unsigned(benchmarkBatchCopies),static_cast<unsigned long long>(counters.promotionBatches));log("BORROWED_SNAPSHOTS resources=%llu bytes=%llu",static_cast<unsigned long long>(counters.borrowedSeedResources),static_cast<unsigned long long>(counters.borrowedSeedBytes));log("CONSTANT_REFS selective=%u omitted=%llu",unsigned(benchmarkSelectiveConstants),static_cast<unsigned long long>(counters.unusedConstantRefs));log("CPU_UPDATE_STABILITY verified=%u changed_during_call=%llu",unsigned(benchmarkVerifyCpu),static_cast<unsigned long long>(counters.cpuUpdateMutations));log("PROFILE_DEVICE scene=%llu checks=%llu resolutions=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.deviceIdentityChecks),static_cast<unsigned long long>(counters.deviceIdentityResolutions));log("LIVE_PERF scene=%llu creates=%llu reused=%llu reflections=%llu view_creates=%llu view_hits=%llu retained_pool_bytes=%llu refresh_wall_ms=%llu source_head_offset=%s shared_immutable=%llu",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(counters.allocations),static_cast<unsigned long long>(counters.allocationReuses),static_cast<unsigned long long>(counters.shaderReflections),static_cast<unsigned long long>(counters.viewCreations),static_cast<unsigned long long>(counters.viewHits),static_cast<unsigned long long>(resourcePool->stats().retainedBytes),static_cast<unsigned long long>(GetTickCount64()-item.started),displayed->ui_only()?"UI_ONLY_NO_WORLD_CAMERA":displayedCamera.headViewDelta==gfd::identity()?"NONE_GAME_BASE":"TRACKED_NATIVE_PACKET",static_cast<unsigned long long>(counters.sharedImmutable));
        log("LIVE_XR scene_ready scene=%llu camera=%llu cameras=%u draws=%u ui=%u ui_samples=%u native_ui_filters=%u bytes=%llu restored=%u visibility_changed=%u",static_cast<unsigned long long>(sceneFrames),static_cast<unsigned long long>(displayedCamera.sequence),cameras,displayed->draws(),displayed->ui_draws(),displayed->ui_samples(),displayed->native_ui_filters(),static_cast<unsigned long long>(displayed->bytes()),displayedCamera.sourceRestored,displayedCamera.visibilityChanged);log("NATIVE_UI_SCREEN_IMAGES images=%llu bindings=%llu producers=%llu pruned=%llu source=EYE_RENDER_GRAPH stereo_texture=PROJECTIVE_PER_EYE",static_cast<unsigned long long>(displayed->stats().nativeUiScreenImages),static_cast<unsigned long long>(displayed->stats().nativeUiScreenBindings),static_cast<unsigned long long>(displayed->stats().nativeUiScreenReplays),static_cast<unsigned long long>(displayed->stats().nativeUiScreenPruned));log("NATIVE_UI_FILTER count=%u canvases=%u reason=%s",displayed->native_ui_filters(),displayed->native_ui_canvases(),displayed->native_ui_filter_reason().c_str());log("NATIVE_UI_MASK count=%u mode=EXACT_TEXEL_FINITE_ALPHA",displayed->native_ui_masks());
        }
        }catch(...){if(item.graph)retiring.push_back(std::move(item.graph));throw;}
    }
}

void reconnect_xr(const char* reason){
    xrDiscovery.reset();lastDiscoveryAttempt=0;
#ifdef P5R_FRAME_FG_RUNTIME
    fg_restore_limit();
#endif
#ifdef P5R_FRAME_FG_RUNTIME
    fgRender.reset();for(auto& image:fgComposed)image.Reset();fgFrameReady=false;fgResolutionGeneration=0;
#endif

    disable_camera();xr.reset();renderTiming.reset();anchored=false;
    recenterPress.reset();runtimeRecenter.reset();pendingRecenter=false;lastVrCameraSource=lastXrStats=0;
#ifdef P5R_FRAME_DLSS
    if(reconstruction)reconstruction->invalidate_history();
    lastReconstructionWall=0;lastDlssXrSequence={};lastDlssPrediction={};
#endif
#ifdef P5R_FRAME_FSR
    if(fsrReconstruction)fsrReconstruction->invalidate_history();
#endif
    if(stopRequested.load()){ending=true;return;}
    nextXrAttempt=GetTickCount64()+2000;
    log("LIVE_XR waiting_for_headset retry_ms=2000 reason=%s action=RECONNECT scene=PRESERVED",reason);
}
void live_tick(){
    if(ending)return;
    if(monoStereoPress.update(monoStereoToggleKey&&(GetAsyncKeyState(int(monoStereoToggleKey))&0x8000)!=0)){
        monoscopicRendering=!monoscopicRendering;if(xr)xr->request_monoscopic(monoscopicRendering);
#ifdef P5R_FRAME_DLSS
        if(reconstruction)reconstruction->invalidate_history();
#endif
#ifdef P5R_FRAME_FSR
        if(fsrReconstruction)fsrReconstruction->invalidate_history();
#endif
        log("LIVE_XR rendering_mode=%s toggle_key=0x%02X tracking=PRESERVED resolution=UNCHANGED",monoscopicRendering?"MONO":"STEREO",monoStereoToggleKey);
    }

    if(stopRequested.load()&&!xr){xrDiscovery.reset();ending=true;disable_camera();return;}
    if(!xr){if(GetTickCount64()<nextXrAttempt)return;
#ifndef P5R_FRAME_SIMULATED_XR
        if(!xrDiscovery){
            wchar_t gamePath[32768]{};require(GetModuleFileNameW(nullptr,gamePath,32768)!=0,"Discovery loader location");
            const auto bundledLoader=module_dir()/L"openxr_loader.dll";
            const auto loader=std::filesystem::exists(bundledLoader)?bundledLoader:std::filesystem::path(gamePath).parent_path()/L"openxr_loader.dll";
            xrDiscovery=std::make_unique<XrRuntimeDiscovery>(XrRuntimeDiscovery::Config{loader});lastDiscoveryAttempt=0;
            log("LIVE_XR discovery=BACKGROUND render_thread=NONBLOCKING retry_ms=2000");
        }
        const auto discovery=xrDiscovery->snapshot();
        if(discovery.failed)throw std::runtime_error(discovery.error);
        if(!discovery.ready){
            if(discovery.attempts!=lastDiscoveryAttempt){lastDiscoveryAttempt=discovery.attempts;log("LIVE_XR waiting_for_headset retry_ms=2000 reason=%s discovery=BACKGROUND scene=PRESERVED",discovery.error.c_str());}
            return;
        }
        const auto selectedRuntime=discovery.manifest;
#endif
        try{if(!resourcePool){ComPtr<ID3D11Device> native=device;const auto policy=live_scene_memory(native.Get());resourcePool=std::make_shared<FrameResourcePool>(native.Get(),policy.retainedBytes,benchmarkRetainPoolMetadata,benchmarkCachePoolViews);inputCache.store(benchmarkDisableInputCache?std::shared_ptr<FrameInputCache>{}:std::make_shared<FrameInputCache>(policy.retainedBytes/2,benchmarkGeometryCache,setting(L"CacheDynamicGeometry")==L"1",captureOptions.cacheInputFacts));indexCache=std::make_shared<FrameIndexCache>(64ull*1024*1024,captureOptions.hashIndexRanges);log("LIVE_XR retained_limit=%llu",static_cast<unsigned long long>(policy.retainedBytes));}if(benchmarkContextPool&&!recordingContexts)recordingContexts=std::make_shared<DeferredContextPool>(device);if(!preparer)preparer=std::make_unique<FramePrepareWorker>([](FrameReplay& graph){frame_api::Scope scope(immediate);
#ifdef P5R_FRAME_DYNAMIC_CAMERA
graph.try_record_eye_commands();
#else
graph.record_eye_commands();
#endif
});xr=std::make_unique<XrRuntime>();blit=std::make_unique<TextureBlit>(device);wchar_t game[32768]{};require(GetModuleFileNameW(nullptr,game,32768)!=0,"XR loader location");const auto bundled=module_dir()/L"openxr_loader.dll";
#ifdef P5R_FRAME_SIMULATED_XR
const auto configuredSimulatedLoader=setting(L"SimulatedLoader");const auto simulatedLoader=configuredSimulatedLoader.empty()?bundled:std::filesystem::path(configuredSimulatedLoader);require(simulatedLoader.is_absolute()&&std::filesystem::is_regular_file(simulatedLoader),"Explicit simulated loader required");
XrRuntime::Config xrConfiguration{simulatedLoader,openxrRenderScale,alternateEyeRendering,alternateEyeBlackFrames,monoscopicRendering};
#ifdef P5R_FRAME_FG_RUNTIME
xrConfiguration.interpolationTiming=true;
#endif
xr->initialize(device,std::move(xrConfiguration));
#else
auto xrConfiguration=game_controller_config({std::filesystem::exists(bundled)?bundled:std::filesystem::path(game).parent_path()/L"openxr_loader.dll",openxrRenderScale,alternateEyeRendering,alternateEyeBlackFrames,monoscopicRendering});
xrConfiguration.discoverRuntimes=true;
xrConfiguration.runtimeCandidates={selectedRuntime};
#ifdef P5R_FRAME_FG_RUNTIME
xrConfiguration.interpolationTiming=true;
#endif
xr->initialize(device,std::move(xrConfiguration));
xrDiscovery.reset();log("LIVE_XR controllers=%s error=%s physical_controllers=AVAILABLE",xr->controllers_ready()?"ACTIONS_ATTACHED":"INACTIVE",xr->controller_error());
#endif
if(benchmarkPreciseTimers&&!renderTiming)renderTiming=std::make_unique<RenderTiming>();xr->set_output_observer(nullptr,&xr_observe);log("XR_RENDER_MODE alternate_eye_rendering=%u black_frames=%u held_eye_pose=IMAGE_MATCHED",unsigned(alternateEyeRendering),unsigned(alternateEyeBlackFrames));xrStart=GetTickCount64();log("XR_COLOR format=%u interpretation=LINEAR_COMPOSITOR srgb_preferred=1 source=DISPLAY_ENCODED",unsigned(xr->color_format()));log("LIVE_XR initialized runtime=%s recommended=%u,%u headset_extent=%u,%u refresh=CONTINUOUS profiler=OFF gpu_timers=OFF",xr->name(),xr->recommended(0).width,xr->recommended(0).height,xr->extent(0).width,xr->extent(0).height);}catch(const XrUnavailable& unavailable){reconnect_xr(unavailable.what());return;}}
    #ifdef P5R_FRAME_PRESENTATION_SIZE
    {const auto left=xr->extent(0),right=xr->extent(1);require(left.width==right.width&&left.height==right.height,"Native engine resize currently requires matching eye extents");
#ifdef P5R_FRAME_SUPERRESOLUTION
world_size_request(world_input_for(left),left);
#else
world_size_request(left,left);
#endif
}
#endif

    if(recenterPress.update(recenterKey&&(GetAsyncKeyState(int(recenterKey))&0x8000)!=0))pendingRecenter=true;
    bool planeMode=false;
#ifdef P5R_FRAME_DYNAMIC_CAMERA
    planeMode=fallbackImage&&(!displayed||sceneContinuity.needs_panel(GetTickCount64(),lastVerifiedScene));
#endif
    if(benchmarkBatchState&&!immediateBatch)immediateBatch=std::make_unique<ImmediateContextBatch>(device,immediate);ImmediateContextBatch::Guard batchGuard(immediateBatch.get());

    {LARGE_INTEGER now{},frequency{};QueryPerformanceCounter(&now);QueryPerformanceFrequency(&frequency);
     double ageMs=displayedCamera.qpc&&uint64_t(now.QuadPart)>=displayedCamera.qpc?double(uint64_t(now.QuadPart)-displayedCamera.qpc)*1000/frequency.QuadPart:0;
     const double periodMs=double(cullingDisplayPeriod)*1e-6;
     const auto periods=uint32_t(std::max(2.,std::ceil(std::min(120.,ageMs+periodMs*2)/periodMs)));
     xr->request_prediction_ahead(periods);
    }
    if(pendingRecenter||planeMode!=fallbackMode||(displayed&&lastVrCameraSource!=displayedCamera.source)||(captureRequested.load()&&displayed&&!planeMode))xr->request_stereo_refresh();
#ifdef P5R_FRAME_AUTOSTART
    if(stopRequested.load())xr->request_exit();

#ifdef P5R_FRAME_FG_RUNTIME
xr_tick_experimental();
#else
xr->tick(nullptr,&xr_render);
#endif

if(xr->stopped())
#else
    if(stopRequested.load()||GetTickCount64()-xrStart>600000)xr->request_exit();

#ifdef P5R_FRAME_FG_RUNTIME
xr_tick_experimental();
#else
xr->tick(nullptr,&xr_render);
#endif

if(xr->stopped()||GetTickCount64()-xrStart>605000)
#endif
{
#ifdef P5R_FRAME_AUTOSTART
    if(!stopRequested.load()){reconnect_xr("Runtime exited while VR remains enabled");return;}
#endif
    ending=true;disable_camera();log("LIVE_XR finished runtime=%s submitted_pairs=%llu refreshed_scenes=%llu",xr->name(),static_cast<unsigned long long>(xr->submitted()),static_cast<unsigned long long>(sceneFrames));}
    if(xr->submitted()&&xr->submitted()%120==0&&lastXrStats!=xr->submitted()){lastXrStats=xr->submitted();const auto counts=xr->rendered_views();const auto black=xr->black_views();log("XR_VIEW_COUNTS frames=%llu left=%llu right=%llu black_left=%llu black_right=%llu alternate=%u",static_cast<unsigned long long>(lastXrStats),static_cast<unsigned long long>(counts[0]),static_cast<unsigned long long>(counts[1]),static_cast<unsigned long long>(black[0]),static_cast<unsigned long long>(black[1]),unsigned(alternateEyeRendering));}
}
#ifdef P5R_FRAME_XR
void scene_boundary_xr_tick(){
#ifdef P5R_FRAME_FG_RUNTIME
    if(fgFeatureRequested&&!fgFeatureFault.load())return;
#endif

    static thread_local bool active{};
    if(!sceneBoundaryXrSubmit||!liveHeadset||!xr||!displayed||ending||active||frame_api::nesting||GetCurrentThreadId()!=thread||earlyXrPresentation==presentOrdinal+1)return;
    struct Guard{bool& active;Guard(bool& a):active(a){active=true;}~Guard(){active=false;}}guard(active);
    timeline::Scope timed("Scene boundary XR tick");frame_api::Scope privateApi(immediate);
    try{
        {std::lock_guard lock(mutex);complete_pending();}
        const auto before=xr->submitted();live_tick();
        if(xr&&xr->submitted()!=before)earlyXrPresentation=presentOrdinal+1;
    }catch(const XrUnavailable& error){reconnect_xr(error.what());}
    catch(const std::exception& error){hard_failed(error.what());}
}
#endif
void poll_live_user_settings(){
#if defined(P5R_FRAME_USER_SETTINGS) && defined(P5R_FRAME_XR) && defined(P5R_FRAME_SUPERRESOLUTION)
    const auto core=GetModuleHandleW(L"P5R_VR.dll");
    const auto get=core?reinterpret_cast<GetLiveRenderSettings>(GetProcAddress(core,"P5RVrGetLiveRenderSettings")):nullptr;
    if(!get)return;LiveRenderSettings next;if(get(&next)!=ERROR_SUCCESS||!next.revision)return;
#ifdef P5RVR_DEBUG_VR_ANALYZER
    static DebugRenderSettings privateSettings;
    const auto privateResult=privateSettings.apply(module_dir(),next);
    if(privateResult==DebugRenderSettings::Result::Accepted)log("PERF_RENDER_SETTINGS accepted revision=%llu percent=%u dlss=%u fg=%u backend=%u multiplier=%u",next.revision,next.rendering.openxrRenderPercent,unsigned(next.rendering.dlssQuality),next.rendering.experimentalFgEnabled,unsigned(next.rendering.experimentalFgBackend),next.rendering.experimentalFgMultiplier);
    else if(privateResult==DebugRenderSettings::Result::Rejected)log("PERF_RENDER_SETTINGS rejected: %s",privateSettings.error().c_str());
    else if(privateResult==DebugRenderSettings::Result::Removed)log("PERF_RENDER_SETTINGS removed; restoring native user settings revision=%llu",next.revision);
#endif
    if(next.revision==appliedUserSettings.revision){settingsPauseCaptures.store(false);return;}
    const auto changes=render_settings_changes(appliedUserSettings,next);const auto& settings=next.rendering;

    const bool drain=changes.history||changes.ui||changes.frameGeneration||changes.mode;
    if(drain&&(activeRecording.load()||!pending.empty()||!preparing.empty())){settingsPauseCaptures.store(true);return;}
    settingsPauseCaptures.store(false);
#ifdef P5R_FRAME_FG_RUNTIME
    if(changes.frameGeneration||changes.mode){
        fg_leave_mode();fgRender.reset();for(auto& image:fgComposed)image.Reset();
        fgFeatureFault.store(false);fgRetryAfter=0;fgHistoryRecovery.reset();fgRuntimeRecovery.reset();
#ifdef P5R_FRAME_FG_NATIVE_HISTORY
        fgHistoryActive.store(false);fgNativeObserver.store({});fgEndpointEnabled.store(false);fgEndpointPrevious.reset();
#endif
    }
    fgBackend=settings.experimentalFgBackend;fgAutomaticCap=settings.experimentalFgAutoGameFrameLimit!=0;
    fgFeatureRequested=settings.experimentalFgEnabled!=0;fgRequestedMultiplier=std::max(2u,settings.experimentalFgMultiplier);
#endif
    upscalingPreferences=dlss_preferences(settings);
#ifdef P5R_FRAME_FSR
    fsrPreferences=fsr_preferences(settings);
    if(changes.history&&fsrReconstruction)fsrReconstruction->invalidate_history();
#endif
#ifdef P5R_FRAME_DLSS
    if(changes.history&&reconstruction)reconstruction->invalidate_history();
#endif
    openxrRenderScale=float(settings.openxrRenderPercent)/100;benchmarkUiSamples=next.uiSamples;
    uiHeadLocked=settings.uiAnchor==RenderUiAnchor::Head;
    alternateEyeRendering=settings.alternateEyeRendering!=0;alternateEyeBlackFrames=settings.alternateEyeBlackFrames!=0;
    if(recenterKey!=settings.recenterKey){recenterKey=settings.recenterKey;recenterPress.reset((GetAsyncKeyState(int(recenterKey))&0x8000)!=0);}
    if(monoStereoToggleKey!=settings.monoStereoToggleKey){monoStereoToggleKey=settings.monoStereoToggleKey;monoStereoPress.reset((GetAsyncKeyState(int(monoStereoToggleKey))&0x8000)!=0);}
    if(!settings.vrEnabled){rearm.store(false);stopRequested.store(true);if(xr)xr->request_exit();}
    else if(stopRequested.load()||ending)rearm.store(true);
    const bool running=xr&&!stopRequested.load()&&!ending&&!xr->stopped();
    if(running){
        if(changes.output)xr->request_render_scale(openxrRenderScale);
        if(changes.alternating)xr->request_alternate_eye_rendering(alternateEyeRendering,alternateEyeBlackFrames);
        if(changes.history||changes.ui)xr->request_stereo_refresh();
    }
    const auto getInput=reinterpret_cast<controllers::GetSettings>(GetProcAddress(core,"P5RVRGetControllerSettings"));controllers::Settings input;
    if(getInput&&getInput(&input)==ERROR_SUCCESS){
        if(running&&(!haveControllerSettings||input!=appliedControllerSettings))xr->request_controller_settings(input);
        appliedControllerSettings=input;haveControllerSettings=true;
    }
    appliedUserSettings=next;
    log("NATIVE_GRAPHICS_SETTINGS applied revision=%llu percent=%u upscaler=%u ui_samples=%u session=%s stereo_pair=ATOMIC",next.revision,settings.openxrRenderPercent,unsigned(settings.upscaler),next.uiSamples,settings.vrEnabled?"PRESERVED":"DISABLED_BY_USER");
#endif
}
void present_end(const Presentation& p,HRESULT hr){
    if(vrMirrorDepth){++mirrorAttempts;mirrorBusy+=hr==DXGI_ERROR_WAS_STILL_DRAWING;mirrorOccluded+=hr==DXGI_STATUS_OCCLUDED;const auto stamp=timeline::now();timeline::span("Desktop mirror displayed",stamp,stamp,hr==S_OK);}
    hr=vr_mirror_result(hr,vrMirrorDepth!=0,ownedMirrorDepth!=0);originalPresentEnd(p,hr);if(hr!=S_OK||GetCurrentThreadId()!=thread)return;nativePresentation.store(presentOrdinal+1);
#ifdef P5R_FRAME_FG_NATIVE_HISTORY
    fg_history_present(presentOrdinal+1);
#endif

    LogBatch diagnosticBatch(benchmarkBatchLogs);const auto presentEnd=timeline::now();++presentOrdinal;if(nativePresentStarted&&nativePresentStarted<=presentEnd)timeline::span("Native Present",nativePresentStarted,presentEnd,presentOrdinal);nativePresentStarted=0;
    timeline::span("Frame boundary",presentEnd,presentEnd,presentOrdinal);timeline::Scope timed("Present callback");
    try{std::unique_lock lock(mutex);frame_api::Scope scope(immediate);
        poll_live_user_settings();
        if(rearm.load()&&(stage.load()==Stage::Done||stage.load()==Stage::Failed)&&!activeRecording&&pending.empty()&&preparing.empty()&&retiring.empty()&&releasing.empty()){

#ifdef P5R_FRAME_TIMELINE
            if(timeline::writerRunning)return;timeline::start();
#endif
            outside_scene_lock(lock,[]{xr_cleanup();});benchmark_settings();benchmarkTick=0;resourcePool.reset();drawContexts.clear();focusedFrames=0;sceneFrames=0;benchmarkActiveStarted=0;captureEyeSequence=0;nextEyeCapture=0;capturedPairs=0;ending=false;stopRequested.store(false);rearm.store(false);stage.store(Stage::Boundary);log("PIPELINE rearmed source_copies=DRAINED");
        }
        if(liveHeadset){
            try{complete_pending();}catch(const std::exception& error){failed(error.what());}
            {std::lock_guard recordingLock(recordingMutex);if(!ending&&sceneContinuity.resume(GetTickCount64(),!frame&&!activeRecording&&pending.empty()&&preparing.empty()&&retiring.empty()&&releasing.empty())){stage.store(Stage::Boundary);log("LIVE_XR stereo_probe=RESUMED session=UNCHANGED retained_view=UNTIL_FRESH_SNAPSHOT");}}
            try{if(earlyXrPresentation!=presentOrdinal)outside_scene_lock(lock,[]{live_tick();});}catch(const XrUnavailable& unavailable){outside_scene_lock(lock,[&]{reconnect_xr(unavailable.what());});}catch(const std::exception& error){hard_failed(error.what());}
        }else{benchmark_tick();complete_pending();}
        if(ending&&!activeRecording&&pending.empty()&&preparing.empty()&&retiring.empty()&&releasing.empty()&&(!displayed||displayed->retirement_ready(immediate))&&(!menuWorld||menuWorld->retirement_ready(immediate))&&(!pendingWorld||pendingWorld->retirement_ready(immediate))&&stage.load()!=Stage::Done
#ifdef P5R_FRAME_DLSS
&&(!reconstruction||reconstruction->shutdown())
#endif
#ifdef P5R_FRAME_FSR
&&(!fsrReconstruction||fsrReconstruction->shutdown())
#endif
){outside_scene_lock(lock,[]{xr_cleanup();});stage.store(Stage::Done);
#ifdef P5R_FRAME_TIMELINE
        timeline::save(module_dir()/L"logs"/P5R_FRAME_OUTPUT/L"timeline.json");
#endif
#ifdef P5R_FRAME_LAYOUT_CAPTURE
log("LAYOUT_CAPTURE calls=%llu attached=%llu rejected=%llu",static_cast<unsigned long long>(layout_capture::calls.load()),static_cast<unsigned long long>(layout_capture::attached.load()),static_cast<unsigned long long>(layout_capture::rejected.load()));
#endif
log("PIPELINE finished scenes=%llu pending=0 active=0",static_cast<unsigned long long>(sceneFrames));}
    }catch(const std::exception& error){failed(error.what());}
}

}
extern "C" __declspec(dllexport) DWORD WINAPI P5RDebugStart(void*){
    if(started.exchange(true))return 0;

    struct StartValidation {bool committed{};~StartValidation(){if(!committed)started.store(false);}} validation;
#ifdef P5R_FRAME_TIMELINE
    timeline::start();
#endif
if(!init_log(self)||!validated_host()||exact_guard::integer(setting(L"Pid"))!=GetCurrentProcessId())return 1;
    try{benchmark_settings();}catch(const std::exception& error){log("FRAME_PROBE settings_rejected=%s",error.what());started.store(false);return 30;}
#ifdef P5R_FRAME_PRESENTATION_SIZE
    {const auto module=GetModuleHandleW(L"P5R_RenderSizeDriver.dll");wchar_t path[32768]{};require(module&&GetModuleFileNameW(module,path,32768)&&exact_guard::sha(path)==setting(L"SizeDriverSha256"),"Exact render-size driver required");worldSizeSet=reinterpret_cast<WorldSizeSet>(GetProcAddress(module,"P5RWorldSizeSet"));worldSizeStop=reinterpret_cast<WorldSizeSet>(GetProcAddress(module,"P5RWorldSizeStop"));require(worldSizeSet&&worldSizeStop,"Render size driver exports");}
#endif

    const auto core=GetModuleHandleW(L"P5R_VR.dll");wchar_t path[32768]{};if(!core||!GetModuleFileNameW(core,path,32768)||exact_guard::sha(path)!=setting(L"CoreSha256"))return 2;shaderFolder=std::filesystem::path(path).parent_path()/L"logs"/L"shaders";
    device=reinterpret_cast<ID3D11Device*>(exact_guard::integer(setting(L"Device")));immediate=reinterpret_cast<ID3D11DeviceContext*>(exact_guard::integer(setting(L"Context")));source=reinterpret_cast<ID3D11DeviceContext*>(exact_guard::integer(setting(L"Source")));thread=DWORD(exact_guard::integer(setting(L"Thread")));if(!device||!immediate||!thread)return 3;
    const auto visibility=GetModuleHandleW(
#ifdef P5R_FRAME_TIGHT_CULLING
L"P5R_VisibilityProbe4.dll"
#elif defined(P5R_FRAME_DYNAMIC_CAMERA)
L"P5R_VisibilityProbe3.dll"
#else
L"P5R_VisibilityProbe2.dll"
#endif
);if(!visibility)return 17;setVisibility=reinterpret_cast<camera_driver::Set>(GetProcAddress(visibility,"P5RSetTrackedVisibility"));if(!setVisibility)return 18;
    auto driver=GetModuleHandleW(
#ifdef P5R_FRAME_TIGHT_CULLING
L"P5R_CameraDriver9.dll"
#elif defined(P5R_FRAME_DYNAMIC_CAMERA)
L"P5R_CameraDriver8.dll"
#else
L"P5R_CameraDriver7.dll"
#endif
);if(!driver)driver=GetModuleHandleW(L"P5R_CameraDriver6.dll");if(!driver)return 14;const auto cameraReady=reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(driver,"P5RCameraReady"));if(!cameraReady||!cameraReady(nullptr))return 15;setCamera=reinterpret_cast<camera_driver::Set>(GetProcAddress(driver,"P5RSetTrackedCamera"));getCamera=reinterpret_cast<camera_driver::Get>(GetProcAddress(driver,"P5RCameraGetApplied"));findCamera=reinterpret_cast<camera_driver::Find>(GetProcAddress(driver,"P5RCameraFindApplied"));if(!setCamera||!getCamera||!findCamera)return 16;
#ifdef P5R_FRAME_TIGHT_CULLING
    using Strategy=DWORD(WINAPI*)(const uint32_t*);const uint32_t tight=setting(L"TightCulling")!=L"0";for(auto module:{driver,visibility}){const auto set=reinterpret_cast<Strategy>(GetProcAddress(module,"P5RSetCullingStrategy"));if(!set||set(&tight)!=0)return 31;}log("CULLING_POLICY tight=%u reuse_compatible_views=%u",tight,unsigned(benchmarkReuseViews));
#endif
    facts=reinterpret_cast<decltype(facts)>(symbol(L"Facts"));if(!facts)return 4;if(!setting(L"ContextIdModule").empty()){contextId=reinterpret_cast<decltype(contextId)>(symbol(L"ContextId"));if(!contextId)return 13;sourceId=source?contextId(source.load()):0;}frame_api::events={&active,&draw,&write,&copy,&region,&color,&depth,&mips,&executed,&unsupported,&dispatch,&uint_clear,&float_clear,&update,&mapped,&before_execute,&redundant_update,&DrawSnapshot::invalidate_capture_state};frame_api::events.afterExecute=&after_native_execution;frame_api::events.beforeUnmap=&before_unmap;frame_api::events.inputLayout=&DrawSnapshot::capture_input_layout;frame_api::events.vertexBuffers=&DrawSnapshot::capture_vertex_buffers;frame_api::events.indexBuffer=&DrawSnapshot::capture_index_buffer;frame_api::events.topology=&DrawSnapshot::capture_topology;frame_api::events.beforeMap=&before_map;frame_api::events.updated=&committed_update;
#ifdef P5R_FRAME_DRAW_TILES
frame_api::events.afterDraw=&after_draw;
#endif
#ifdef P5R_FRAME_NESTED_AUDIT
frame_api::events.nestedCall=&audit_nested_call;
#endif

    if(!setting(L"BackgroundModule").empty()){coreBackground=reinterpret_cast<decltype(coreBackground)>(symbol(L"Background"));if(!coreBackground)return 22;}
    struct Hook{void* target;void* detour;void** original;};std::vector<Hook> hooks;
    const auto count=exact_guard::integer(setting(L"Count"));if(!count||count>512)return 5;std::set<void*> seen;std::set<void**> trampolineSlots;
    for(size_t i=0;i<count;++i){const auto key=L"H"+std::to_wstring(i);const auto site=frame_api::site(unsigned(exact_guard::integer(setting(key+L"Variant"))),unsigned(exact_guard::integer(setting(key+L"Slot"))));const auto address=reinterpret_cast<void*>(symbol(key));if(!site||!address||!seen.insert(address).second||!trampolineSlots.insert(site->original).second)return 6;hooks.push_back({address,site->detour,site->original});if(site->slot==17||site->slot==18||site->slot==19||site->slot==24||site->slot==8||site->slot==25||site->slot==33||site->slot==68||site->slot==131||site->slot==9||site->slot==11||site->slot==23||site->slot==60||site->slot==64||site->slot==30||site->slot==37||site->slot==34||site->slot==110||site->slot==43||site->slot==44||site->slot==45||site->slot==35||site->slot==36||site->slot==7||site->slot==16||site->slot==119||site->slot==123||site->slot==26||site->slot==10)observedStateTargets.insert(address);}

    if(setting(L"DiscoverStateVariants")!=L"0"){
        ComPtr<ID3D11Device> discoveryDevice;ComPtr<ID3D11DeviceContext> discoveryContext;
        const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
        require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,levels,2,D3D11_SDK_VERSION,&discoveryDevice,nullptr,&discoveryContext)),"State setter discovery device");
        auto nativeDevice=native_d3d11_device(discoveryDevice.Get());auto nativeContext=native_d3d11_context(discoveryContext.Get());require(nativeDevice&&nativeContext,"Native state discovery interfaces");
        const auto originalCount=hooks.size();const auto nativeModule=GetModuleHandleW(L"d3d11.dll");
        discover_renderer_contexts(nativeDevice.Get(),nativeContext.Get(),[&](ID3D11DeviceContext* context){
            auto table=*reinterpret_cast<void***>(context);
            for(unsigned slot:{17u,18u,19u,24u,8u,25u,33u,68u,131u,9u,11u,23u,60u,64u,30u,37u,34u,110u,43u,44u,45u,35u,36u,7u,16u,119u,123u,26u,10u}){
                auto address=table[slot];if(seen.contains(address)){observedStateTargets.insert(address);continue;}
                HMODULE owner{};require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(address),&owner)&&owner==nativeModule,"State setter discovery owner");
                const frame_api::Entry* entry{};for(unsigned variant=0;variant<9;++variant){const auto candidate=frame_api::site(variant,slot);if(candidate&&!trampolineSlots.contains(candidate->original)){entry=candidate;break;}}
                require(entry&&hooks.size()<512,"State setter discovery trampoline capacity");
                hooks.push_back({address,entry->detour,entry->original});seen.insert(address);trampolineSlots.insert(entry->original);observedStateTargets.insert(address);
            }
        });
        log("STATE_SETTER_DISCOVERY added=%llu source_cache_admission=ALL_ALIASES_REQUIRED device=OWNED",static_cast<unsigned long long>(hooks.size()-originalCount));
    }
    const Hook extra[]={{reinterpret_cast<void*>(symbol(L"Finish")),reinterpret_cast<void*>(&finish),reinterpret_cast<void**>(&originalFinish)},{reinterpret_cast<void*>(symbol(L"Begin")),reinterpret_cast<void*>(&begin),reinterpret_cast<void**>(&originalBegin)},{reinterpret_cast<void*>(symbol(L"End")),reinterpret_cast<void*>(&end),reinterpret_cast<void**>(&originalEnd)},{reinterpret_cast<void*>(symbol(L"PresentEnd")),reinterpret_cast<void*>(&present_end),reinterpret_cast<void**>(&originalPresentEnd)}};
    for(const auto& hook:extra){if(!hook.target||!seen.insert(hook.target).second)return 7;hooks.push_back(hook);}HMODULE pinned{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&P5RDebugStart),&pinned))return 8;if(MH_Initialize()!=MH_OK)return 9;
#ifdef P5R_FRAME_TIMELINE
    {auto site=reinterpret_cast<void*>(symbol(L"PresentBegin"));if(!site||!seen.insert(site).second)return 19;hooks.push_back({site,reinterpret_cast<void*>(&present_begin),reinterpret_cast<void**>(&originalPresentBegin)});}
#endif
#ifdef P5R_FRAME_PRESENT_MODE
    {auto first=reinterpret_cast<void*>(symbol(L"ProxyPresent")),second=reinterpret_cast<void*>(symbol(L"ProxyPresent1"));if(!first||!second||!seen.insert(first).second||!seen.insert(second).second)return 20;hooks.push_back({first,reinterpret_cast<void*>(&proxy_present),reinterpret_cast<void**>(&originalProxy)});hooks.push_back({second,reinterpret_cast<void*>(&proxy_present1),reinterpret_cast<void**>(&originalProxy1)});}
#endif
#ifdef P5R_FRAME_LAYOUT_CAPTURE
    for(unsigned i=0;i<8;++i){auto target=reinterpret_cast<void*>(symbol(L"CreateLayout"+std::to_wstring(i)));if(!target||!seen.insert(target).second)return 21;hooks.push_back({target,layout_capture::callback(i),reinterpret_cast<void**>(&layout_capture::originals[i])});}
#endif
    installedHookEntries.resize(hooks.size());for(size_t i=0;i<hooks.size();++i)installedHookEntries[i].address=hooks[i].target;
    validation.committed=true;size_t created{};for(const auto& hook:hooks){if(MH_CreateHook(hook.target,hook.detour,hook.original)!=MH_OK){for(size_t n=0;n<created;++n)MH_RemoveHook(hooks[n].target);return 10;}++created;}
    for(const auto& hook:hooks)if(MH_QueueEnableHook(hook.target)!=MH_OK)return 11;if(MH_ApplyQueued()!=MH_OK)return 12;
    hookEntriesKnown=true;for(auto& entry:installedHookEntries)hookEntriesKnown&=safe_copy(entry.bytes.data(),entry.address,entry.bytes.size());
    log("FRAME_PROBE armed output=%ls hooks=%llu filter=NONE source_context=%p source_id=%llu boundary=NEXT_COMPLETE_RECORDING private_budget=CONFIGURED_BOUNDED",P5R_FRAME_OUTPUT,static_cast<unsigned long long>(hooks.size()),source.load(),static_cast<unsigned long long>(sourceId));return 0;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){self=module;DisableThreadLibraryCalls(module);}return TRUE;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RFrameArm(void*){rearm.store(true);return 0;}
extern "C" __declspec(dllexport) DWORD WINAPI P5RFrameStop(void*){rearm.store(false);stopRequested.store(true);return 0;}

extern "C" __declspec(dllexport) DWORD WINAPI P5RFrameCapture(void*){captureRequested.store(true);return 0;}

extern "C" __declspec(dllexport) DWORD WINAPI P5RFrameRetire(void*){
    std::scoped_lock lock(mutex,recordingMutex);
#ifdef P5R_FRAME_XR

    if(stage.load()==Stage::Boundary&&stopRequested.load()&&!activeRecording&&
       !frame&&!displayed&&!menuWorld&&!xr&&!resourcePool&&pending.empty()&&
       preparing.empty()&&retiring.empty()&&releasing.empty()){
        ending=true;stage.store(Stage::Done);
    }
#endif
    if(stage.load()!=Stage::Done)return ERROR_BUSY;
    if(hooksRetired)return ERROR_SUCCESS;
    if(!hookEntriesKnown||!owns_hook_entries(installedHookEntries,[](void* address,void* bytes,size_t count){return safe_copy(bytes,address,count);})){
        log("FRAME_RETIRE rejected=HOOK_ENTRY_CHANGED preserve_external_chain=1 action=RESTART_REQUIRED");return ERROR_REVISION_MISMATCH;
    }
    const auto result=MH_DisableHook(MH_ALL_HOOKS);hooksRetired=result==MH_OK;return DWORD(result);
}

#ifdef P5R_FRAME_FG_DEVELOPMENT
extern "C" __declspec(dllexport) DWORD WINAPI P5RFrameCaptureFgInputs(void*){
    fgInputCaptureArm.store(true);return ERROR_SUCCESS;
}
#endif
