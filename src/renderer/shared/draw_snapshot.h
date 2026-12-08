#pragma once
#include "src/renderer/shared/stereo_replay.h"
#include "src/renderer/shared/vertex_fetch.h"
#include "src/first_person/battle_hud_api.h"
#include "src/renderer/shared/replay_partition.h"
#include <wrl/client.h>
#include <d3d11_1.h>
#include <span>
#include <vector>
#include <optional>
namespace p5rvr {
class DeviceIdentityCache;
class TemporalSurface;

class DrawSnapshot {
public:
    enum class Kind {Indexed,Draw,IndexedInstanced,Instanced};
    enum class Mode {ExactDraw,GeometryInputs,FramePipeline};
    struct CaptureMetadata;
    static std::shared_ptr<CaptureMetadata> make_capture_metadata(ID3D11DeviceContext*,bool observePipelineChanges=false,bool observeShaderChanges=false,bool selectiveConstantRefs=false,bool borrowSamplers=false,bool observeResourceBindings=false,bool observeInputAssembler=false,bool cacheObserverLease=false,bool borrowFixedStates=false,bool observeOutputBindings=false);
    static void invalidate_capture_state(ID3D11DeviceContext*,UINT groups)noexcept;
    static void capture_input_layout(ID3D11DeviceContext*,ID3D11InputLayout*)noexcept;
    static void capture_vertex_buffers(ID3D11DeviceContext*,UINT,UINT,ID3D11Buffer*const*,const UINT*,const UINT*)noexcept;
    static void capture_index_buffer(ID3D11DeviceContext*,ID3D11Buffer*,DXGI_FORMAT,UINT)noexcept;
    static void capture_topology(ID3D11DeviceContext*,D3D11_PRIMITIVE_TOPOLOGY)noexcept;
    static void invalidate_capture_state(UINT groups=4095)noexcept;
    static void finish_capture_metadata(CaptureMetadata*)noexcept;
    struct MetadataStats {uint64_t outputQueries{},outputHits{},viewQueries{},viewHits{},stateQueries{},stateHits{},fixedQueries{},fixedHits{},constantQueries{},constantHits{},samplerQueries{},samplerHits{},shaderQueries{},shaderHits{},unusedConstantRefs{},borrowedSamplerRefs{},resourceQueries{},resourceHits{},assemblerQueries{},assemblerHits{},assemblerUpdates{};};
    static MetadataStats capture_metadata_stats(const CaptureMetadata*);
    struct Constant {ID3D11Buffer* original{};ID3D11Buffer* captured{};UINT first{},count{};};
    struct Router {void* state{};ID3D11Resource*(*resource)(void*,ID3D11Resource*,bool output){};ID3D11View*(*view)(void*,ID3D11View*,ID3D11Resource*){};ID3D11Resource*(*range)(void*,ID3D11Buffer*,UINT left,UINT right){};bool(*indices)(void*,ID3D11Buffer*,DXGI_FORMAT,UINT offset,UINT count,VertexIndexBounds&){};D3D11_BUFFER_DESC(*buffer)(void*,ID3D11Buffer*){};bool(*layout)(void*,ID3D11InputLayout*,const std::array<unsigned char,32>&,UINT&,const VertexFetchFacts*&){};CaptureMetadata* metadata{};bool(*pixelConstant)(void*,ID3D11Buffer*,UINT,UINT,UINT,Constant&){};bool trimInactiveOutputs{};bool packVertexConstants{};UINT cameraSlot{UINT32_MAX};bool borrowResources{};bool boundConstantRanges{};bool fullscreenQuad{};const std::array<uint8_t,8>* fullPixelMasks{};void(*discardOutput)(void*,ID3D11Resource*){};bool(*quadIndices)(void*,ID3D11Buffer*,DXGI_FORMAT,UINT){};bool fullGeometryCopies{};bool legacyFullConstants{};

        bool borrowViews{};
        struct RoutedSrv {ID3D11Resource* source{};ID3D11Resource* frozen{};ID3D11ShaderResourceView* view{};};

        bool(*cachedTextureSrv)(void*,ID3D11ShaderResourceView*,ID3D11Resource*,RoutedSrv&){};};
    struct ShaderBindings {std::array<bool,14> cb{};std::array<bool,128> srv{};std::array<bool,16> samplers{};bool vertexInputs{},signatureKnown{},otherSystemInputs{},countsKnown{};UINT constantCount{},resourceCount{},samplerCount{};std::array<unsigned char,32> signatureHash{};std::array<UINT,14> constantBytes{};UINT colorOutputs{};};
    static ShaderBindings reflect_bindings(std::span<const unsigned char>);
    struct Args {Kind kind{Kind::Indexed};UINT count{},start{},instances{1},startInstance{};INT baseVertex{};};
    struct Targets {std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>,9> images;
        std::array<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>,8> colors;Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;};
    struct Difference {uint64_t different{},changedBySource{},compared{};};
    struct BoundShaders {ID3D11DeviceContext* context{};Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;UINT vertexClasses{},pixelClasses{};};
    static BoundShaders bound_shaders(ID3D11DeviceContext*,CaptureMetadata* metadata=nullptr);
    struct NativeState {ID3D11Resource* color{};ID3D11DepthStencilView* depthView{};ID3D11RasterizerState* raster{};ID3D11DepthStencilState* depth{};const D3D11_VIEWPORT* viewports{};UINT viewportCount{};const D3D11_RECT* scissors{};UINT scissorCount{};D3D11_PRIMITIVE_TOPOLOGY topology{};ID3D11Resource* depthResource{};ID3D11VertexShader* vertex{};ID3D11PixelShader* pixel{};ID3D11BlendState* blend{};};
    NativeState native_state()const;
    UINT stencil_reference()const;
    bool samples_resource(ID3D11Resource* native,ID3D11Resource* captured)const;
    struct UiState {ID3D11GeometryShader* geometry{};ID3D11Buffer* matrix{};ID3D11Buffer* clip{};ID3D11RasterizerState* raster{};ID3D11DepthStencilState* depth{};bool canvasOperation{};ID3D11PixelShader* pixel{};};
    UiState ui_state()const;
    std::optional<fp::battle_hud::DrawAnchor> battle_hud_anchor()const;
    ID3D11SamplerState* pixel_sampler(UINT slot)const;

    bool canvas_copy_state(UINT textureSlot,UINT samplerSlot,UINT vertexCount=4,bool allowResampling=false)const;
    void override_ui_pixel(ID3D11PixelShader*);
    void override_ui_canvas(ID3D11Resource*);
    void override_resized_pixel(ID3D11PixelShader*);
    void override_resized_views(Router);
    void override_resized_vertex_constant(ID3D11Buffer*);
    void override_pixel_constant(UINT,ID3D11Buffer*);
    void override_pixel_texture(UINT,ID3D11Resource*);

    struct BindingTracker {const DrawSnapshot* previous{};bool projected{},resized{};ID3D11RenderTargetView* resizedColor{};UINT resizedWidth{},resizedHeight{},viewportCount{},scissorCount{};std::array<D3D11_VIEWPORT,16> viewports{};std::array<D3D11_RECT,16> scissors{};ID3D11DeviceContext* context{};ID3D11Device* device{};Microsoft::WRL::ComPtr<ID3D11DeviceContext1> extended;void reset(){previous=nullptr;resized=false;resizedColor=nullptr;}};
    struct MotionBindingTracker {BindingTracker inputs;DeviceIdentityCache* endpointDevices{};const TemporalSurface* target{};ID3D11PixelShader* pixel{};void reset(){inputs.reset();target=nullptr;pixel=nullptr;}};

    struct Storage;static std::shared_ptr<Storage> make_storage();
    static std::shared_ptr<DrawSnapshot> make(const std::shared_ptr<Storage>&);
    DrawSnapshot();explicit DrawSnapshot(std::shared_ptr<Storage>);~DrawSnapshot();DrawSnapshot(const DrawSnapshot&)=delete;DrawSnapshot& operator=(const DrawSnapshot&)=delete;

    void before(ID3D11DeviceContext*,Args,std::span<const unsigned char> vertexCode,std::span<const unsigned char> pixelCode,uint64_t budgetBytes=256ull*1024*1024,Mode=Mode::ExactDraw,Router={},const ShaderBindings* vertexBindings=nullptr,const ShaderBindings* pixelBindings=nullptr,BoundShaders* bindings=nullptr);
    void after(ID3D11DeviceContext*);
    void bind_list(ID3D11DeviceContext*,ID3D11CommandList*);

    bool execution_complete(ID3D11DeviceContext*,ID3D11CommandList*);
    bool poll(ID3D11DeviceContext*);
    bool ready()const;
    Targets targets();
    void record_exact(ID3D11DeviceContext*,const Targets&);

    void record_routed(ID3D11DeviceContext*,ID3D11Resource* projectedUiTarget=nullptr,BindingTracker* tracker=nullptr);
    bool is_projected_ui(ID3D11Resource*)const;
    bool is_ui_content(ID3D11Resource*)const;
    void override_resized_depth(ID3D11DepthStencilView*);

    ID3D11Resource* render_depth_resource()const;

    ID3D11Resource* pixel_resource(UINT slot)const;
    UINT pixel_resource_slots()const;
    ID3D11Resource* captured_pixel_resource(UINT slot)const;
    std::array<ID3D11Resource*,8> native_colors()const;
    ID3D11Resource* captured_color_resource(UINT slot=0)const;
    D3D11_RENDER_TARGET_VIEW_DESC color_target_desc(UINT slot=0)const;

    void record_resized_target(ID3D11DeviceContext*,ID3D11Resource* uiTarget,ID3D11RenderTargetView*,UINT nativeWidth,UINT nativeHeight,UINT outputWidth,UINT outputHeight,BindingTracker* tracker=nullptr);

    void record_canvas(ID3D11DeviceContext*,Router,Extent logical,Extent native,ID3D11Resource* projectedUiTarget=nullptr);

    struct MotionEndpoint {
        ID3D11Buffer* rigidConstants{};
        ID3D11Buffer* previousWorld{};
        UINT previousSlot{},previousStride{16},previousOffset{};

        bool invalid{};
    };
    struct MotionGeometry {
        Microsoft::WRL::ComPtr<ID3D11Buffer> vertices,model,indices;
        Microsoft::WRL::ComPtr<ID3D11Buffer> nativeVertices,nativeIndices,nativePrevious;
        Microsoft::WRL::ComPtr<ID3D11InputLayout> layout;
        Microsoft::WRL::ComPtr<ID3D11VertexShader> shader;
        Args args;
        UINT stride{},offset{},count{},modelOffset{};
        UINT previousSlot{UINT32_MAX},previousStride{},previousOffset{},indexOffset{};
        DXGI_FORMAT indexFormat{};
        D3D11_PRIMITIVE_TOPOLOGY topology{};
    };

    std::optional<MotionGeometry> motion_geometry()const;
    void record_motion(ID3D11DeviceContext*,const TemporalSurface&,ID3D11PixelShader* verifiedMotionShader,MotionBindingTracker* tracker=nullptr,const MotionEndpoint* endpoint=nullptr);
    ReplayAccess replay_access(ID3D11Resource* projectedUiTarget)const;
    Constant vertex_constant(UINT slot)const;
    Constant pixel_constant(UINT slot)const;

    void replay_hook(void* user,void(*beforeDraw)(void*,ID3D11DeviceContext*));
    void override_vertex_constant(UINT slot,ID3D11Buffer*,DeviceIdentityCache* devices=nullptr);

    void override_pixel_resource(UINT slot,ID3D11Resource*);
    void override_ui(ID3D11GeometryShader*,ID3D11Buffer* matrix,ID3D11Buffer* clipping,ID3D11RasterizerState*,ID3D11DepthStencilState*,bool canvasOperation=false);
    void override_ui_depth(ID3D11DepthStencilView*);
    void record_geometry(const StereoReplay::Recording&,ID3D11Buffer* eyeCamera,UINT cameraSlot,ID3D11PixelShader* diagnosticPixel);
    std::vector<unsigned char> constant_bytes(ID3D11DeviceContext*,UINT slot);
    UINT constant_first(UINT slot)const;
    Difference compare(ID3D11DeviceContext*,const Targets&);
    uint64_t bytes()const;
    UINT elements()const;
private:struct State;struct StateDeleter{void operator()(State*)const noexcept;};std::unique_ptr<State,StateDeleter> state_;
};
}
