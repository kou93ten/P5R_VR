#pragma once
#include "src/renderer/shared/draw_snapshot.h"
#include "src/game/gfd_camera.h"
#include <memory>
#include <filesystem>
#include <optional>
namespace p5rvr {
class DeferredContextPool;class FrameResourcePool;class FrameInputCache;class FrameIndexCache;struct FgEndpointJoin;

class FrameReplay {
public:
    using MotionVerifier=bool(*)(std::span<const unsigned char>);

    struct Config {
#ifdef P5RVR_DEBUG_VR_ANALYZER
        bool diagnosticExceptionalCameraScan{};
#endif
Extent nativeWorldExtent{};uint64_t budgetBytes{2ull*1024*1024*1024};UINT maxDraws{4096};ID3D11Resource* uiTarget{};bool retainReference{true};bool fenceReferenceReplay{true};std::shared_ptr<FrameResourcePool> pool;bool measureGpu{};std::shared_ptr<FrameInputCache> inputCache;bool allowUnreflectedCompute{};std::shared_ptr<FrameIndexCache> indexCache;bool shareInvariantPasses{},validateSharedPasses{},compactEyeBindings{},deduplicateCpuUploads{},cacheInputLayouts{},arenaDrawStorage{};MotionVerifier motionVerifier{};bool presentationTrace{};bool auditResolution{};Extent presentationExtent{};Microsoft::WRL::ComPtr<ID3D11Texture2D> presentationImage;void(*presentationFailure)(const DrawSnapshot&,const char*){};bool reuseCompatibleViews{true};bool cacheCaptureMetadata{true};bool cacheOutputBindings{false};bool(*outputBindingsObserved)(ID3D11DeviceContext*){};bool(*stateChecksObserved)(ID3D11DeviceContext*){};bool cacheUiStates{true};bool compactMotionBindings{true};bool packPixelConstants{};bool trimInactiveOutputs{};bool packVertexConstants{};bool directReconstruction{};bool typedWorldColor{};bool borrowDrawResources{};bool borrowSnapshotSeeds{};bool leanSeedTextures{};bool deduplicateNativeUpdates{};bool reuseNativeInvariants{};bool nativeReuseTextures{true},nativeReuseBuffers{true};bool stableCpuMetadata{};bool flushSourceCopies{};bool sparseBufferRanges{};bool boundConstantRanges{};bool coalesceStagingCopies{};bool connectedUiProjection{true};bool exactUiMask{true};bool stableUiDepth{true};UINT geometrySnapshotPageBytes{};bool prefixGeometrySeeds{};UINT mappedConstantByteLimit{};bool preserveNoOverwriteGeometry{};bool pruneUnusedPasses{};bool arenaDrawHandles{};bool discardFullOutputs{};bool arenaCpuStorage{};UINT operationReserve{};bool cacheShaderBindings{};bool selectiveConstantRefs{};bool batchSnapshotCopies{};bool fullGeometryCopies{};bool legacyFullConstants{};bool proveConditionalOutputs{};UINT uiMultisampleCount{1};bool uiFilterAudit{};bool(*uiFilterVerifier)(std::span<const unsigned char>,std::span<const unsigned char>){};bool hashViewCache{};bool auditDrawTiles{};UINT drawTileMode{3};UINT drawTileStride{1};UINT drawTileBegin{},drawTileEnd{UINT32_MAX};bool auditConstantInputs{};bool verifyCpuUpdates{};std::shared_ptr<DeferredContextPool> contextPool;void(*projectedComparisonAudit)(const unsigned char*,const unsigned char*,UINT,UINT,DXGI_FORMAT){};void(*pixelComparisonAudit)(UINT,UINT,UINT,DXGI_FORMAT,const unsigned char*,const unsigned char*,UINT){};void(*nativeReuseAudit)(ID3D11Resource*,UINT,UINT,UINT){};void(*seedAudit)(ID3D11Resource*,uint64_t){};bool borrowDrawViews{};bool borrowDrawSamplers{};bool cacheTextureRoutes{};bool(*resourceBindingsObserved)(ID3D11DeviceContext*){};bool(*inputAssemblerObserved)(ID3D11DeviceContext*){};bool arenaGraphMetadata{};bool shareShaderMetadata{};bool cacheObserverLease{};bool borrowFixedStates{};bool borrowGraphSources{};bool cacheResourceDescriptions{};bool enableLateUiCompositeProof{};bool captureEndpointInputs{};bool nativeUiScreenImages{true};};
    struct ImageDifference {ID3D11Resource* original{};UINT width{},height{},format{};uint64_t different{},outsideTolerance{};UINT maximumColorError{};};
    struct Difference {uint64_t pixels{},different{},outsideTolerance{};UINT textures{},differentTextures{},maximumColorError{};std::vector<ImageDifference> images;};
    FrameReplay(ID3D11DeviceContext* source,Config);
    ~FrameReplay();
    void cpu_write(ID3D11Resource*);

    bool redundant_cpu_update(ID3D11Resource*,UINT,const D3D11_BOX*,const void*);

    void prepare_cpu_update(ID3D11Resource*,UINT subresource,const D3D11_BOX*,const void* bytes);

    void flush_geometry_snapshots();
    void before_geometry_map(ID3D11Resource*,UINT,D3D11_MAP);
    void observe_geometry_map(ID3D11Resource*,UINT,D3D11_MAP,HRESULT);
    void observe_mapped_constant(ID3D11Resource*,UINT,D3D11_MAP,const D3D11_MAPPED_SUBRESOURCE*,HRESULT);
    void snapshot_before_unmap(ID3D11Resource*,UINT);
    void draw(DrawSnapshot::Args,std::span<const unsigned char> vs,std::span<const unsigned char> ps,DrawSnapshot::BoundShaders* bindings=nullptr);

    DrawSnapshot::BoundShaders bound_shaders();
    void after_draw();
    struct DrawTileAudit{UINT checked{},firstDraw{},firstTarget{},x{},y{},width{},height{},changedShaders{},changedTargets{};uint64_t different{},outsideTolerance{};DXGI_FORMAT format{};Microsoft::WRL::ComPtr<ID3D11Texture2D> actual,expected;};
    DrawTileAudit compare_draw_tiles(ID3D11DeviceContext*);
    struct ConstantAudit{UINT checked{},firstDraw{},firstStage{},firstSlot{},firstByte{},changedBindings{};uint64_t differentBytes{};unsigned char actual{},expected{};};
    ConstantAudit compare_constant_inputs(ID3D11DeviceContext*);

    bool notify_external_write(ID3D11Resource*,bool invalidate);
    void clear(ID3D11RenderTargetView*,const float[4]);
    void clear(ID3D11DepthStencilView*,UINT flags,float depth,UINT8 stencil);
    void clear(ID3D11UnorderedAccessView*,const UINT values[4]);
    void clear(ID3D11UnorderedAccessView*,const float values[4]);
    void copy(ID3D11Resource* destination,ID3D11Resource* source);
    void copy_region(ID3D11Resource* destination,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* source,UINT sourceSub,const D3D11_BOX*);
    void generate_mips(ID3D11ShaderResourceView*);
    void dispatch(UINT x,UINT y,UINT z,std::span<const unsigned char> computeCode);
    void seal(ID3D11CommandList* exactNativeList);

    void cancel(ID3D11CommandList* exactNativeList);

    bool execute(ID3D11DeviceContext*,ID3D11CommandList*);
    void begin_source(ID3D11DeviceContext*,ID3D11CommandList*);
    struct GpuTiming{bool available{};double nativeMs{},copiesMs{};};
    GpuTiming gpu_timing(ID3D11DeviceContext*)const;
    bool poll(ID3D11DeviceContext*);

    bool retirement_ready(ID3D11DeviceContext*);

    void retire_recordings(ID3D11DeviceContext*);

    bool cpu_cameras_available()const;
    bool cancelled()const;
    bool reference_retained()const;
    Difference compare(ID3D11DeviceContext*);

    Difference repeat_reference(ID3D11DeviceContext*);

    using CameraSelector=bool(*)(void*,const gfd::Source&);

    UINT prepare_cameras(ID3D11DeviceContext*,CameraSelector=nullptr,void* user=nullptr);
    UINT read_cameras(ID3D11DeviceContext*,CameraSelector=nullptr,void* user=nullptr);

    UINT select_output_camera();
    uintptr_t snapshot_camera_id()const;

    bool prepare_ui_only(Extent headsetNative);
    bool presented_video()const;
    bool ui_only()const;

    void record_eye_commands();
    bool try_record_eye_commands()noexcept;
    std::string preparation_error()const;
    gfd::Source main_camera()const;
    Extent render_extent()const;
    Extent ui_canvas_extent()const;
    Extent presentation_extent()const;
    struct ResolutionAudit {uint64_t resource{};UINT width{},height{},format{},draws{},worldDraws{},uiDraws{};};
    std::vector<ResolutionAudit> resolution_audit()const;
    struct ResolutionBoundary {uint32_t operation{},slot{};uintptr_t input{},output{};Extent source{},target{};uint32_t sourceFormat{},targetFormat{};bool ui{};};
    std::vector<ResolutionBoundary> resolution_boundary()const;
    struct TemporalView {gfd::Rows previousViewProjection{gfd::identity()};float jitterX{},jitterY{};bool sameSnapshot{};bool endpointSr{},endpointReset{};};
    struct TemporalInputs {ID3D11Texture2D* depth{};ID3D11Texture2D* motion{};ID3D11Texture2D* bias{};gfd::Rows viewProjection{};bool hudSeparated{};ID3D11Texture2D* color{};float rasterJitterX{},rasterJitterY{};};
    TemporalInputs temporal_inputs()const;
    std::string temporal_reason()const;
    std::array<uint64_t,2> temporal_coverage(ID3D11DeviceContext*)const;
    struct EndpointDraw {
        UINT operation{};
        std::optional<DrawSnapshot::MotionGeometry> geometry;
        std::array<float,32> model{};
        UINT modelBytes{};
        uint64_t nativeDrawOrdinal{};
        bool drawPointCaptured{};
    };

    std::vector<EndpointDraw> endpoint_draws()const;

    using SnapshotRead=void(*)(void*,ID3D11DeviceContext*);
    void read_snapshot_inputs(ID3D11DeviceContext*,SnapshotRead,void* user);
    struct EndpointBinding {UINT operation{};DrawSnapshot::MotionEndpoint endpoint;};

    void set_motion_endpoints(std::span<const EndpointBinding>,std::shared_ptr<void> lifetime={});

    using Reconstruct=bool(*)(void*,ID3D11DeviceContext*,UINT,const TemporalInputs&,ID3D11Texture2D* output);
    void set_battle_hud_view(const gfd::Rows&,Fov);
    void set_unmodified_camera_delta(const gfd::Rows&);
    UINT secondary_cameras()const;
    UINT deferred_lights()const;
    void render_eye(ID3D11DeviceContext*,UINT eye,const gfd::Rows& viewDelta,ID3D11Texture2D* output,const Fov* fov=nullptr,const gfd::Rows* uiProjection=nullptr,const TemporalView* temporal=nullptr,Reconstruct=nullptr,void* reconstructionUser=nullptr,bool compositeUi=true,const TemporalView* fgTemporal=nullptr);

    TemporalInputs fg_temporal_inputs()const;
    TemporalInputs fg_sr_temporal_inputs()const;
    void attach_fg_source(std::shared_ptr<const FgEndpointJoin>);
    std::shared_ptr<const FgEndpointJoin> fg_source()const;

    std::span<const unsigned char> endpoint_constant_bytes(ID3D11Buffer*)const;
    bool prepare_fg_motion(ID3D11DeviceContext*,std::span<const EndpointBinding>,std::shared_ptr<void> lifetime={},bool endpointSr=false);

    bool frozen_world_available()const;
    bool prepare_frozen_fg_motion(ID3D11DeviceContext*);

    void composite_ui(ID3D11DeviceContext*,UINT eye,ID3D11Texture2D*,DXGI_FORMAT,const gfd::Rows&);

    bool late_ui_available()const;
    std::string late_ui_reason()const;
    UINT late_scene_draws()const;
    bool composite_frame_ui(ID3D11DeviceContext*,UINT eye,ID3D11Texture2D* worldRgb,
                            ID3D11Texture2D* nativeAlpha,ID3D11Texture2D* output,
                            const gfd::Rows& uiProjection,const gfd::Rows* eyeDelta=nullptr,const Fov* eyeFov=nullptr);
    bool perspective_canvas()const;

    bool world_backdrop_candidate(Extent requestedWorld)const;
    void queue_backdrop_quality(ID3D11DeviceContext*);
    bool backdrop_quality_started()const;
    std::optional<bool> backdrop_quality(ID3D11DeviceContext*);
    void composite_perspective_canvas(ID3D11DeviceContext*,ID3D11Texture2D* renderedScene,ID3D11Texture2D* output,DXGI_FORMAT,const gfd::Rows& panelProjection);

    bool presentation_trace_pending()const;
    bool save_presentation_trace(ID3D11DeviceContext*,const std::filesystem::path&);
    UINT ui_draws()const;
    UINT near_overlay_draws()const;
    UINT ui_samples()const;
    UINT native_ui_filters()const;
    UINT native_ui_masks()const;
    UINT native_ui_canvases()const;
    std::vector<ID3D11Texture2D*> native_ui_images()const;

    ID3D11Texture2D* native_ui_canvas()const;
    std::string native_ui_filter_reason()const;
    struct UiFilterAudit {bool available{};UINT width{},height{};uint64_t rgb{},alpha{};std::vector<unsigned char> canvas,input;};
    UiFilterAudit audit_ui_filter(ID3D11DeviceContext*);
    ID3D11Texture2D* texture(ID3D11Resource* original)const;
    ID3D11Texture2D* reference_texture(ID3D11Resource* original)const;
    ID3D11Resource* final_color()const;
    bool select_presented_output(ID3D11Resource*);
    uint64_t bytes()const;
    UINT draws()const;
    UINT copies()const;
    UINT clears()const;
    UINT dispatches()const;
    struct Stats {uint64_t cpuArenaAllocations{},cpuArenaDataBytes{},operationCount{},operationCapacity{},operationGrowths{},allocations{},shaderReflections{},viewCreations{},viewHits{},allocationReuses{},sharedImmutable{},metadataQueries{},metadataHits{},stateQueries{},stateHits{},fixedQueries{},fixedHits{},constantQueries{},constantHits{},samplerQueries{},samplerHits{},shaderQueries{},shaderHits{},unusedConstantRefs{},borrowedSamplerRefs{},textureRouteHits{},textureRouteMisses{},resourceQueries{},resourceHits{},assemblerQueries{},assemblerHits{},assemblerUpdates{},promotionBatches{},foreignWrites{},foreignInvalidations{};
    uint64_t ordinaryMotionEyes{},fgMotionEyes{},nativeUiScreenImages{},nativeUiScreenBindings{},nativeUiScreenReplays{},nativeUiScreenPruned{};
        uint64_t deviceIdentityChecks{},deviceIdentityResolutions{},pixelPackedBindings{},pixelPages{},pixelPackedBytes{},pixelPackedReuses{};
        uint64_t outputQueries{},outputHits{},layoutCacheHits{},layoutCacheQueries{},temporalDraws{},temporalCandidates{};
        uint64_t aliasedPresentation{},skippedOutputCopies{},borrowedDraws{},directReconstructionEyes{},skippedFallbackBlits{};
        uint64_t uiRasterCreates{},uiDepthCreates{},uiClipCreates{},uiDepthViewCreates{},uiImmutableHits{},uiDepthViewHits{};
        uint64_t nativeUpdatesSkipped{},nativeUpdateBytesSaved{};
        uint64_t nativeInvariantCopies{},nativeInvariantBytes{},nativeInvariantSkippedDraws{};
        uint64_t sharedOperations{},eyeOperations{},sharedDraws{},eyeDraws{},sharedValidatedEyes{};
        uint64_t rangeFullBytes{},rangeCopiedBytes{},immutableIndexHits{},immutableIndexMisses{};
        uint64_t noOverwriteGeometryWrites{},geometryDiscardWrites{};
        uint64_t gpuBufferSeedCommands{},coalescedStagingReaders{},gpuBufferSeedBytes{},gpuTextureSeedBytes{},largestBufferSeed{},borrowedSeedBytes{},borrowedSeedResources{};
        uint64_t fullOutputDiscards{},fullOutputBytes{},discardedInitialSnapshots{},inputCacheHits{},inputCacheBytes{};
        uint64_t cpuUploadReuses{},cpuUploadSavedBytes{};
        uint64_t cpuMetadataReuses{},cpuSnapshotReuses{},cpuUploadSnapshots{},cpuUploadBytes{},cpuUpdateCandidates{},cpuUpdatesCaptured{},cpuUpdateMutations{};
        uint64_t allocationUs{},snapshotUs{},uiUs{},recordUs{},shaderUs{},viewUs{},constantBuffers{},otherBuffers{},textures{},prepareUs{},sealUs{},executeUs{},cameraReadbacks{};};
    Stats stats()const;
private:
    void render_ui_plane(ID3D11DeviceContext*,UINT,ID3D11Texture2D*,DXGI_FORMAT,const gfd::Rows&,bool composite);
    struct State;std::unique_ptr<State> state_;
};
}
