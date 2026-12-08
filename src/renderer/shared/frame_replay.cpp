#include "src/renderer/shared/late_replay_resources.h"
#include "src/frame_generation/fg_endpoint_join.h"
#include "src/renderer/shared/native_snapshot_lease.h"
#include "src/renderer/shared/backdrop_quality.h"
#include "src/renderer/shared/gpu_phase_audit.h"
#include "src/renderer/shared/ui_stencil_coverage.h"
#include "src/renderer/shared/near_camera_overlay.h"
#include "src/renderer/shared/fullscreen_overwrite.h"
#include "src/renderer/shared/depth_dependency.h"
#include "src/renderer/shared/native_ui_filter.h"
#include "src/renderer/shared/deferred_context_pool.h"
#include "src/renderer/shared/depth_stencil_blit.h"
#include "src/renderer/shared/buffer_copy_ranges.h"
#include "src/renderer/shared/frame_replay.h"
#include "src/renderer/shared/immediate_context_batch.h"
#include "src/renderer/shared/deferred_lighting.h"
#include "src/renderer/shared/synthetic_scene.h"
#include <fstream>
#include "src/renderer/shared/temporal_surface.h"
#include "src/renderer/shared/texture_blit.h"
#include "src/host/shader_capture.h"
#include "src/renderer/shared/resource_copy.h"
#include "src/renderer/shared/frame_resource_pool.h"
#include "src/renderer/shared/snapshot_texture.h"
#include "src/renderer/shared/frame_input_cache.h"
#include "src/renderer/shared/frame_index_cache.h"
#include "src/renderer/shared/device_identity_cache.h"
#include <mutex>
#include "src/renderer/shared/perf_scope.h"
#include "src/renderer/shared/ui_projection.h"
#include "src/renderer/shared/color_error.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <unordered_map>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <functional>
#include <optional>
#include <memory_resource>
#include <map>
#include <set>
using Microsoft::WRL::ComPtr;
#ifdef P5R_FRAME_UI_MOTION
extern bool p5r_motion_capture_active();
#endif
namespace p5rvr {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}void check(HRESULT hr,const char* why){if(hr==E_OUTOFMEMORY)throw std::runtime_error(std::string("snapshot memory budget: ")+why);require(SUCCEEDED(hr),why);}
bool buffer(ID3D11Resource* r){D3D11_RESOURCE_DIMENSION dimension{};r->GetType(&dimension);return dimension==D3D11_RESOURCE_DIMENSION_BUFFER;}
bool copy_cpu_bytes(void* out,const void* input,size_t size)noexcept{__try{memcpy(out,input,size);return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
bool cpu_content_key(const void* input,size_t size,uint64_t& key)noexcept{if(!size)return false;__try{uint64_t first{},last{};const auto sample=std::min(size,size_t(8));memcpy(&first,input,sample);memcpy(&last,static_cast<const unsigned char*>(input)+size-sample,sample);key=first^((last<<17)|(last>>47))^(uint64_t(size)*0x9e3779b97f4a7c15ull);return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
bool equal_cpu_bytes(const void* input,const void* captured,size_t size)noexcept{__try{return memcmp(input,captured,size)==0;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}

std::vector<unsigned char> replay_pixels(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* source){D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);const auto pixel=snapshot_pixel_bytes(desc.Format);require(pixel&&desc.ArraySize==1&&desc.MipLevels==1&&desc.SampleDesc.Count==1,"shared comparison extent");desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Texture2D> readback;check(device->CreateTexture2D(&desc,nullptr,&readback),"shared comparison staging");context->CopyResource(readback.Get(),source);std::vector<unsigned char> result(size_t(desc.Width)*desc.Height*pixel);D3D11_MAPPED_SUBRESOURCE mapped{};check(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped),"shared comparison readback");for(UINT y=0;y<desc.Height;++y)memcpy(result.data()+size_t(y)*desc.Width*pixel,static_cast<unsigned char*>(mapped.pData)+size_t(y)*mapped.RowPitch,size_t(desc.Width)*pixel);context->Unmap(readback.Get(),0);return result;}

struct FrameShader {ComPtr<ID3D11DeviceChild> owner;DrawSnapshot::ShaderBindings bindings;std::optional<gfd::Layout> camera;FrameReplay::MotionVerifier motionVerifier{};bool motionVerified{},nativeUiFilter{},deferredVertex{},overwriteAnalysed{},conditionalAnalysed{},fullscreenQuad{};std::array<uint8_t,8> overwriteMasks{},conditionalMasks{};ComPtr<ID3D11PixelShader> motionPixel;};

struct FrameLayout {ComPtr<ID3D11InputLayout> owner;UINT slots{},readSlots{};std::array<unsigned char,32> signature{};VertexFetchFacts geometry;};
struct FrameShaderCache {ComPtr<ID3D11Device> device;std::mutex mutex;std::unordered_map<ID3D11DeviceChild*,std::shared_ptr<const FrameShader>> entries;std::map<std::pair<ID3D11VertexShader*,ID3D11PixelShader*>,std::optional<DeferredLightLayout>> lightLayouts;std::map<ID3D11InputLayout*,FrameLayout> layouts;};
std::shared_ptr<FrameShaderCache> frame_shaders(ID3D11Device* device){
    static std::mutex mutex;static std::map<ID3D11Device*,std::weak_ptr<FrameShaderCache>> caches;std::lock_guard lock(mutex);
    for(auto it=caches.begin();it!=caches.end();)if(it->second.expired())it=caches.erase(it);else ++it;
    if(auto existing=caches[device].lock())return existing;auto result=std::make_shared<FrameShaderCache>();result->device=device;caches[device]=result;return result;
}

class GraphSourceRef {
    uintptr_t value_{};
    void retain(){if(value_&&!(value_&1))Get()->AddRef();}
public:
    GraphSourceRef()=default;
    GraphSourceRef(ID3D11Resource* resource):value_(reinterpret_cast<uintptr_t>(resource)){require(!(value_&1),"graph source alignment");retain();}
    static GraphSourceRef borrow(ID3D11Resource* resource){GraphSourceRef value;value.value_=reinterpret_cast<uintptr_t>(resource);require(!(value.value_&1),"borrowed graph source alignment");if(resource)value.value_|=1;return value;}
    GraphSourceRef(const GraphSourceRef& other):value_(other.value_){retain();}
    GraphSourceRef(GraphSourceRef&& other)noexcept:value_(std::exchange(other.value_,0)){}
    GraphSourceRef& operator=(GraphSourceRef other)noexcept{std::swap(value_,other.value_);return *this;}
    ~GraphSourceRef(){if(value_&&!(value_&1))Get()->Release();}
    ID3D11Resource* Get()const noexcept{return reinterpret_cast<ID3D11Resource*>(value_&~uintptr_t(1));}
    template<class T>HRESULT As(Microsoft::WRL::Details::ComPtrRef<ComPtr<T>> output)const noexcept{return Get()?Get()->QueryInterface(__uuidof(T),output):E_NOINTERFACE;}
};
static_assert(sizeof(GraphSourceRef)==sizeof(ComPtr<ID3D11Resource>));

}
struct FrameReplay::State {

    std::pmr::monotonic_buffer_resource metadataArena{64*1024};
    std::pmr::memory_resource* metadataResource;
    struct Seed {ComPtr<ID3D11Resource> landing,frozen;UINT left{},right{};std::vector<BufferCopyRange> ranges;};
    struct PrefixGeometrySeed{ComPtr<ID3D11Resource> source,frozen;UINT left{},right{};std::optional<FrameInputCache::PrefixLease> lease;};
    std::pmr::unordered_map<ID3D11Resource*,PrefixGeometrySeed> prefixGeometry{metadataResource};bool prefixGeometrySubmitted{};
    struct PendingMap{const void* bytes{};UINT size{};};std::pmr::unordered_map<ID3D11Resource*,PendingMap> mappedConstants{metadataResource};
    std::unordered_set<ID3D11Resource*> noOverwriteGeometry;
    struct GeometryEpoch {ComPtr<ID3D11Resource> source,landing,frozen;UINT left{},right{};uint64_t version{};size_t seedIndex{};};
    std::pmr::unordered_map<ID3D11Resource*,GeometryEpoch> geometryEpochs{metadataResource};
    void flush_geometry(ID3D11Resource* resource=nullptr){
        auto flush=[&](auto it){const auto& e=it->second;const D3D11_BOX box{e.left,0,0,e.right,1,1};source->CopySubresourceRegion(e.landing.Get(),0,e.left,0,0,e.source.Get(),0,&box);++stats.gpuBufferSeedCommands;stats.gpuBufferSeedBytes+=e.right-e.left;stats.rangeCopiedBytes+=e.right-e.left;geometryEpochs.erase(it);};

        if(resource){if(auto it=geometryEpochs.find(resource);it!=geometryEpochs.end())flush(it);return;}
        while(!geometryEpochs.empty())flush(geometryEpochs.begin());
    }

    struct Texture {GraphSourceRef source;ComPtr<ID3D11Resource> working,expected;uint64_t version{};bool written{};};
    struct Buffer {GraphSourceRef source;ComPtr<ID3D11Resource> frozen;uint64_t version{};size_t seedIndex{SIZE_MAX};};
    struct Camera {ComPtr<ID3D11Buffer> captured,override;gfd::Layout layout;UINT first{},weight{};uint32_t width{},height{};std::vector<unsigned char> bytes;gfd::Source math{};bool decoded{},tracked{},affine{},secondary{};ComPtr<ID3D11Buffer> readback;bool cpuKnown{};ComPtr<ID3D11Buffer> secondaryOverride,original;};
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> source;DeferredContextLease shadow;ComPtr<ID3D11CommandList> native,commands,eyeCommands,motionCommands,uiCommands,fgMotionCommands,sharedCommands,fullProjectedCommands,fullProjectedUiCommands,cpuUploadCommands;DeferredContextLease cpuUploadContext;ComPtr<ID3D11Query> fence,eyeFence;bool referenceSubmitted{},eyePending{},externalReadsActive{},recordingsRetired{},gpuStarted{},sharedSubmitted{};UINT validatedEyes{};ComPtr<ID3D11Query> gpuFrequency,gpuStart,gpuNativeEnd,gpuCopyEnd,gpuCopyFrequency,gpuCopyStart;bool copyTimingInList{};
    std::shared_ptr<DrawSnapshot::Storage> drawStorage=DrawSnapshot::make_storage();
    std::unordered_set<const DrawSnapshot*> affineClipDraws,finiteClipDraws;
    static bool finite_clip_bytes(std::span<const unsigned char> bytes,size_t offset){if(offset>bytes.size()||64>bytes.size()-offset)return false;gfd::Rows m;memcpy(m.data(),bytes.data()+offset,64);return std::all_of(m.begin(),m.end(),[](float x){return std::isfinite(x);});}
    static bool affine_bytes(std::span<const unsigned char> bytes,size_t offset){if(offset>bytes.size()||64>bytes.size()-offset)return false;gfd::Rows m;memcpy(m.data(),bytes.data()+offset,64);if(!std::all_of(m.begin(),m.end(),[](float x){return std::isfinite(x);})||m[15]<=1e-8f)return false;const float tolerance=std::abs(m[15])*1e-6f;if(std::abs(m[12])>tolerance||std::abs(m[13])>tolerance||std::abs(m[14])>tolerance)return false;return true;}
    struct ClipReadback {ComPtr<ID3D11Buffer> captured,readback;UINT offset{};std::vector<const DrawSnapshot*> draws;};
    std::vector<ClipReadback> clipReadbacks;
    struct ClipProof {const DrawSnapshot* draw{};gfd::Rows matrix;};std::vector<ClipProof> clipProofs;
    struct NearOverlay {std::shared_ptr<DrawSnapshot> draw;DrawSnapshot::MotionGeometry geometry;ComPtr<ID3D11Buffer> vertices,model,indices,projection;gfd::Rows modelBytes{},projectionBytes{};bool modelKnown{},projectionKnown{},nearCapable{},matrixOnly{};ID3D11Buffer* camera{};};
    std::vector<NearOverlay> nearOverlays;std::unordered_set<const DrawSnapshot*> nearOverlayDraws;std::unordered_map<const DrawSnapshot*,const char*> nearOverlayRejections;
    void observe_affine_clip(const DrawSnapshot& draw,bool allowReadback){if(auto layout=ui->clip_projection(draw)){const auto cb=draw.vertex_constant(layout->slot);const auto offset=size_t(cb.first)*16+layout->offset;
        if(auto known=cpuFrozen.find(cb.captured);known!=cpuFrozen.end()){const auto& data=*known->second;if(offset<=data.size()&&64<=data.size()-offset){gfd::Rows m;memcpy(m.data(),data.data()+offset,64);if(std::all_of(m.begin(),m.end(),[](float x){return std::isfinite(x);}))finiteClipDraws.insert(&draw);if(config.presentationTrace)clipProofs.push_back({&draw,m});if(affine_bytes({data.data(),data.size()},offset))affineClipDraws.insert(&draw);}return;}
        if(!allowReadback||!cb.captured||!cb.original)return;D3D11_BUFFER_DESC original{};cb.captured->GetDesc(&original);if(offset>original.ByteWidth||64>original.ByteWidth-offset)return;
        for(auto& read:clipReadbacks)if(read.captured.Get()==cb.captured&&read.offset==offset){read.draws.push_back(&draw);return;}
        require(used<=config.budgetBytes&&64<=config.budgetBytes-used,"Clip projection readback budget");D3D11_BUFFER_DESC desc{};desc.ByteWidth=64;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ClipReadback read;read.captured=cb.captured;read.offset=UINT(offset);read.draws.push_back(&draw);check(device->CreateBuffer(&desc,nullptr,&read.readback),"Clip projection readback allocation");const D3D11_BOX box{UINT(offset),0,0,UINT(offset+64),1,1};source->CopySubresourceRegion(read.readback.Get(),0,0,0,0,cb.original,0,&box);used+=64;clipReadbacks.push_back(std::move(read));
    }}
    using Command=std::function<void(ID3D11DeviceContext*,ID3D11Resource*)>;
    struct Operation{Command call;ReplayAccess access;std::shared_ptr<DrawSnapshot> draw;ID3D11Resource* mirror{};ComPtr<ID3D11PixelShader> motion;ID3D11Resource* copySource{};ID3D11Resource* copyTarget{};ID3D11Resource* copyNativeSource{};ID3D11Resource* copyNativeTarget{};bool initializesColor{};UINT clearFlags{};void operator()(ID3D11DeviceContext* c,ID3D11Resource* target)const{if(draw)draw->record_routed(c,target);else call(c,target);}};std::vector<Operation> operations;
    struct ScreenImageOrigin {std::map<ID3D11Resource*,std::vector<size_t>> paths;uint64_t version{};};
    struct NativeUiImageBinding {std::shared_ptr<DrawSnapshot> draw;UINT slot{};std::vector<size_t> producers;};
    std::unordered_map<ID3D11Resource*,ScreenImageOrigin> screenImageOrigins;
    std::vector<NativeUiImageBinding> nativeUiImageBindings;
    std::unordered_map<ID3D11Resource*,ComPtr<ID3D11Resource>> screenFeedbackImages;
    bool screenFeedbackRecording{};
    void remember_screen_image(ID3D11Resource* destination,ID3D11Resource* input,size_t producer){
        if(!config.nativeUiScreenImages||!destination||!input||destination==input)return;
        ScreenImageOrigin origin;origin.version=versions[destination];
        if(const auto found=screenImageOrigins.find(input);found!=screenImageOrigins.end()&&found->second.version==versions[input])for(const auto& [canvas,path]:found->second.paths){auto next=path;next.push_back(producer);origin.paths.emplace(canvas,std::move(next));}
        origin.paths[input]={producer};screenImageOrigins[destination]=std::move(origin);
    }
    void observe_screen_images(const std::shared_ptr<DrawSnapshot>& draw){
        if(!config.nativeUiScreenImages)return;
        const auto output=draw->native_state().color;
        if(output&&(ui->authored_canvas_shader(*draw)||ui->clip_projection(*draw)))for(UINT slot=0;slot<draw->pixel_resource_slots();++slot){
            auto* input=draw->pixel_resource(slot);if(!input||input==output)continue;
            const auto origin=screenImageOrigins.find(input);if(origin==screenImageOrigins.end()||origin->second.version!=versions[input])continue;
            const auto path=origin->second.paths.find(output);if(path==origin->second.paths.end())continue;
            nativeUiImageBindings.push_back({draw,slot,path->second});
        }
        if(output)if(const auto sourceSlot=ui->screen_image_source(*draw))remember_screen_image(output,draw->pixel_resource(*sourceSlot),operations.size());
    }
    struct EndpointOverride {DrawSnapshot::MotionEndpoint binding;ComPtr<ID3D11Buffer> constants,positions;};

    using EndpointTapKey=std::tuple<ID3D11Resource*,uint64_t,uint64_t>;
    std::map<EndpointTapKey,ComPtr<ID3D11Buffer>> endpointTapCache;
    std::map<const DrawSnapshot*,ComPtr<ID3D11Buffer>> endpointVertices;
    std::map<ID3D11Resource*,uint64_t> endpointGpuVersions;
    void capture_endpoint_vertices(const DrawSnapshot& draw){
        const auto geometry=draw.motion_geometry();if(!geometry)return;
        auto* native=geometry->nativeVertices.Get();
        const EndpointTapKey key{native,versions[native],endpointGpuVersions[native]};
        auto found=endpointTapCache.find(key);
        if(found==endpointTapCache.end()){
            ComPtr<ID3D11Buffer> frozen;
            if(model(native).immutable())frozen=native;
            else{
                auto landing=allocate(native,false),snapshot=allocate(native);
                check(snapshot.As(&frozen),"Endpoint vertex snapshot type");
                source->CopyResource(landing.Get(),native);
                seeds.push_back({landing,snapshot});
                ++stats.gpuBufferSeedCommands;stats.gpuBufferSeedBytes+=model(native).buffer().ByteWidth;
            }
            found=endpointTapCache.emplace(key,std::move(frozen)).first;
        }
        endpointVertices.emplace(&draw,found->second);
    }
    struct FgDraw {UINT operation;std::shared_ptr<DrawSnapshot> draw;ComPtr<ID3D11PixelShader> pixel;};
    std::vector<FgDraw> fgDraws;ComPtr<ID3D11Texture2D> fgDepthSource;DXGI_FORMAT fgDepthFormat{};
    DeferredContextLease fgRecorder;ComPtr<ID3D11Query> fgUseFence;bool fgUsePending{};
    struct RetiredFg {ComPtr<ID3D11CommandList> commands;ComPtr<ID3D11Query> fence;std::shared_ptr<void> lease;};
    std::vector<RetiredFg> retiredFg;std::shared_ptr<const FgEndpointJoin> fgSource;
    std::map<UINT,EndpointOverride> endpointOverrides;std::shared_ptr<void> endpointInputLease;bool lateUiSafe{},lateSceneViews{};UINT lateSceneDraws{},lateCanvasPasses{};std::string lateUiReason{"Late UI not prepared"};
    using Shader=FrameShader;std::shared_ptr<FrameShaderCache> shaderCache;DeviceIdentityCache deviceIdentities;
    struct CachedView {ComPtr<ID3D11View> original,view;ComPtr<ID3D11Resource> resource;};
    std::pmr::unordered_map<ID3D11DeviceChild*,Shader> shaders{metadataResource};std::pmr::unordered_map<ID3D11DeviceChild*,std::shared_ptr<const Shader>> shaderLeases{metadataResource};using ViewKey=std::pair<ID3D11View*,ID3D11Resource*>;
    struct ViewHash{size_t operator()(const ViewKey& key)const noexcept{const auto a=reinterpret_cast<uintptr_t>(key.first),b=reinterpret_cast<uintptr_t>(key.second);return std::hash<uintptr_t>{}(a)^(std::hash<uintptr_t>{}(b)+0x9e3779b97f4a7c15ull+(a<<6)+(a>>2));}};
    struct TextureRoute {DrawSnapshot::Router::RoutedSrv routed;uint64_t* counter{};uint64_t version{};};
    std::pmr::unordered_map<ID3D11ShaderResourceView*,TextureRoute> textureRoutes{metadataResource};
    std::pmr::map<ViewKey,CachedView> views{metadataResource};std::pmr::unordered_map<ViewKey,CachedView,ViewHash> hashedViews{metadataResource};Stats stats;
    struct Recyclable {ComPtr<ID3D11Resource> resource;uint64_t bytes;FrameResourcePool::ReturnToken token;};std::vector<Recyclable> recyclable;std::vector<LandingResource> landings;
    Config config;uint64_t used{};UINT drawCount{},copyCount{},clearCount{},dispatchCount{};DWORD owner{};bool sealed{},submitted{},ready{},cancelled{},monoRecorded{};
    std::pmr::unordered_map<ID3D11Resource*,FrameResourcePool::Description> models{metadataResource};
    std::vector<FrameInputCache::Lease> borrowedInputs,freshInputs;bool cacheValidated{};
    std::vector<FrameIndexCache::Ticket> indexReadbacks;std::vector<Seed> seeds;std::pmr::unordered_map<ID3D11Resource*,Texture> textures{metadataResource},gpuBuffers{metadataResource};std::pmr::unordered_map<ID3D11Resource*,Buffer> buffers{metadataResource};std::pmr::unordered_map<ID3D11Resource*,uint64_t> versions{metadataResource};ComPtr<ID3D11Resource> finalColor;bool backdropWorldConnected{};std::unique_ptr<BackdropQuality> backdropQuality;bool backdropQualityFailed{};

    std::pmr::monotonic_buffer_resource cpuArena{size_t(std::max<uint64_t>(1,std::min<uint64_t>(256*1024,config.budgetBytes/2)))};
    struct CpuStorage {
        std::unique_ptr<unsigned char[]> allocation;unsigned char* region{};std::pmr::memory_resource* resource{};size_t length;
        explicit CpuStorage(size_t bytes,std::pmr::memory_resource* arena=nullptr):
            allocation(arena?nullptr:new unsigned char[bytes]),
            region(arena?static_cast<unsigned char*>(arena->allocate(bytes,alignof(std::max_align_t))):allocation.get()),resource(arena),length(bytes){}
        ~CpuStorage(){if(resource)resource->deallocate(region,length,alignof(std::max_align_t));}
        unsigned char* data(){return region;}const unsigned char* data()const{return region;}size_t size()const{return length;}
        bool operator==(const CpuStorage& other)const{return length==other.length&&!memcmp(data(),other.data(),length);}
    };
    std::shared_ptr<CpuStorage> cpu_storage(size_t bytes){
        if(!config.arenaCpuStorage)return std::make_shared<CpuStorage>(bytes);
        auto result=std::allocate_shared<CpuStorage>(std::pmr::polymorphic_allocator<CpuStorage>(&cpuArena),bytes,&cpuArena);
        ++stats.cpuArenaAllocations;stats.cpuArenaDataBytes+=bytes;return result;
    }
    using CpuBytes=std::shared_ptr<const CpuStorage>;
    struct CpuVersion {GraphSourceRef source;uint64_t version{};CpuBytes bytes;bool shareable{};const void* observedPointer{};};
    struct CpuUpload {ComPtr<ID3D11Resource> frozen;CpuBytes bytes;};
    std::pmr::unordered_map<ID3D11Resource*,CpuVersion> pendingCpu{metadataResource},cpuVersions{metadataResource};
    std::pmr::unordered_map<ID3D11Resource*,CpuBytes> cpuFrozen{metadataResource};

    std::pmr::unordered_map<ID3D11Resource*,CpuBytes> endpointCpuConstants{metadataResource};
    struct PixelPage {ComPtr<ID3D11Buffer> buffer;std::shared_ptr<CpuStorage> bytes;UINT used{};};std::vector<PixelPage> pixelPages;bool pixelPackingSupported{};
    struct PixelKey {const CpuStorage* bytes{};UINT first{},count{},required{};bool operator==(const PixelKey&)const=default;};
    struct PixelHash {size_t operator()(const PixelKey& key)const noexcept{return std::hash<const void*>{}(key.bytes)^(size_t(key.first)*0x9e3779b9u)^(size_t(key.count)<<17)^(size_t(key.required)<<1);}};
    struct PackedPixel {CpuBytes lease;DrawSnapshot::Constant value;};std::pmr::unordered_map<PixelKey,PackedPixel,PixelHash> packedPixels{metadataResource};
    std::pmr::unordered_map<uint64_t,std::vector<CpuBytes>> cpuSnapshotContent{metadataResource};
    struct DrawTile{UINT ordinal{},target{},x{},y{};DXGI_FORMAT format{};ComPtr<ID3D11Texture2D> landing,expected,actual;std::shared_ptr<DrawSnapshot> draw;};std::vector<DrawTile> drawTiles;struct ConstantInput{UINT ordinal{},stage{},slot{};ComPtr<ID3D11Resource> landing,expected,actual;};std::vector<ConstantInput> constantInputs;UINT constantBindingChanges{};std::shared_ptr<DrawSnapshot> tilePending;UINT tileShaderChanges{},tileTargetChanges{};
    std::vector<Seed> nativeInvariants;struct NativeReference{ComPtr<ID3D11Resource> source,expected,working;bool capture{};};std::vector<NativeReference> nativeReferences;
    std::vector<CpuUpload> cpuUploads;std::pmr::unordered_map<uint64_t,std::vector<CpuUpload>> cpuContent{metadataResource};uint64_t cpuCapturedBytes{};
    std::unordered_map<ID3D11Resource*,std::pair<UINT,UINT>> targetDimensions;std::vector<Camera> cameras;gfd::Source mainCamera{};Extent mainExtent{};std::vector<ResolutionAudit> resolutionAudit;bool camerasReady{},cameraDataReady{},cameraScanComplete{};UINT trackedCount{};
    struct Light {std::shared_ptr<DrawSnapshot> draw;std::shared_ptr<DeferredLightBinding> binding;std::array<ComPtr<ID3D11Buffer>,2> captured,readback;std::array<UINT,2> first{};std::array<bool,2> known{};ID3D11Resource* depth{};};
    std::vector<Light> lights;
    ComPtr<ID3D11Buffer> light_buffer(UINT bytes){
        require(used<=config.budgetBytes&&bytes<=config.budgetBytes-used,"Lighting buffer budget");ComPtr<ID3D11Resource> resource;FrameResourcePool::ReturnToken token;
        if(config.pool){bool reused{};resource=config.pool->acquire_constant(bytes,used,config.budgetBytes,reused,&token);stats.allocationReuses+=reused;stats.allocations+=!reused;recyclable.push_back({resource,bytes,std::move(token)});}
        else{D3D11_BUFFER_DESC desc{};desc.ByteWidth=bytes;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;ComPtr<ID3D11Buffer> value;check(device->CreateBuffer(&desc,nullptr,&value),"Lighting constant buffer");resource=value;used+=bytes;++stats.allocations;}
        ++stats.constantBuffers;ComPtr<ID3D11Buffer> result;check(resource.As(&result),"Lighting buffer type");return result;
    }
    void light(std::shared_ptr<DrawSnapshot> draw,std::span<const unsigned char> vs,std::span<const unsigned char> ps){
        const auto native=draw->native_state();std::optional<DeferredLightLayout> layout;
        {std::lock_guard lock(shaderCache->mutex);const auto key=std::make_pair(native.vertex,native.pixel);auto found=shaderCache->lightLayouts.find(key);if(found==shaderCache->lightLayouts.end())found=shaderCache->lightLayouts.emplace(key,deferred_light_layout(vs,ps)).first;layout=found->second;}
        if(!layout)return;const auto vb=draw->vertex_constant(layout->vertexSlot),pb=draw->pixel_constant(layout->pixelSlot);if(!vb.captured||!pb.captured)return;
        Light entry;entry.depth=draw->pixel_resource(0);entry.draw=std::move(draw);entry.binding=std::make_shared<DeferredLightBinding>();entry.binding->layout=*layout;entry.binding->shader=deferred_light_shader(device.Get(),*layout);entry.binding->vertex=light_buffer(80);entry.binding->pixel=light_buffer(96);entry.captured={vb.captured,pb.captured};entry.first={vb.first,pb.first};
        for(unsigned stage=0;stage<2;++stage){D3D11_BUFFER_DESC desc{};entry.captured[stage]->GetDesc(&desc);const auto start=size_t(entry.first[stage])*16;require(start<=desc.ByteWidth&&80<=desc.ByteWidth-start,"Deferred light constant range");
            auto& bytes=stage?entry.binding->source.pixel:entry.binding->source.vertex;
            if(auto cpu=cpuFrozen.find(entry.captured[stage].Get());cpu!=cpuFrozen.end()){require(start+80<=cpu->second->size(),"Deferred light CPU data range");memcpy(bytes.data(),cpu->second->data()+start,80);entry.known[stage]=true;}
            else{desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.CPUAccessFlags=desc.MiscFlags=desc.StructureByteStride=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;require(used<=config.budgetBytes&&desc.ByteWidth<=config.budgetBytes-used,"Deferred light readback budget");check(device->CreateBuffer(&desc,nullptr,&entry.readback[stage]),"Deferred light readback");used+=desc.ByteWidth;}
        }lights.push_back(std::move(entry));
    }
    struct DepthCandidate {ComPtr<ID3D11Resource> resource;ComPtr<ID3D11Buffer> camera;DXGI_FORMAT format{};UINT width{},height{};uint64_t weight{};};
    std::map<std::pair<ID3D11Buffer*,ID3D11Resource*>,DepthCandidate> depthCandidates;
    std::array<ComPtr<ID3D11Texture2D>,2> uiFilterNativeProof;UINT uiSamples{1},nativeUiFilters{};std::string nativeUiFilterReason{"No verified final filter"};std::set<DrawSnapshot*> uiFilterDraws;std::set<DrawSnapshot*> uiMaskDraws,uiMasksApplied;std::shared_ptr<ID3D11PixelShader> uiMaskProgram;UINT nativeUiMasks{};std::vector<ComPtr<ID3D11Buffer>> uiFilterConstants;std::map<DrawSnapshot*,std::vector<std::unique_ptr<NativeUiConstantResize>>> uiFilterGpuConstants;std::map<const Operation*,ComPtr<ID3D11Resource>> uiFilterCopies;ComPtr<ID3D11Texture2D> uiMultisampleColor;std::unique_ptr<TextureBlit> uiMultisampleBlit;std::unique_ptr<TemporalSurface> temporal,fgTemporal;bool fgInputsReady{},fgFrozenMotion{};gfd::Rows temporalViewProjection{};std::array<float,2> rasterJitter{};std::string temporalReason,preparationError;
    std::unique_ptr<UiProjection> ui;UINT uiDraws{};bool uiOnly{},uiCanvasSubmitted{};ComPtr<ID3D11Texture2D> presentationColor,worldColor;std::map<std::pair<ID3D11Texture2D*,DXGI_FORMAT>,ComPtr<ID3D11RenderTargetView>> presentationViews;std::unique_ptr<TextureBlit> presentationBlit,canvasReadBlit,uiPlaneBlit;DXGI_FORMAT presentationFormat{};Extent canvasExtent{};
    gfd::Rows unmodifiedCameraDelta{gfd::identity()};bool unmodifiedCameraDeltaSet{};
    struct TraceStep{size_t operation;ComPtr<ID3D11Texture2D> image;D3D11_BLEND_DESC blend;D3D11_DEPTH_STENCIL_DESC depth;};std::vector<TraceStep> traceSteps;std::unique_ptr<TextureBlit> traceBlit;bool traceSaved{};
    std::shared_ptr<DrawSnapshot::CaptureMetadata> captureMetadata;
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
    std::unique_ptr<gpu_phase::Audit> nativeAudit;
#endif
    std::shared_ptr<NativeSnapshotLease> snapshotLease;
#ifdef P5R_FRAME_UI_MOTION
    ComPtr<ID3D11Texture2D> motionOracle;ComPtr<ID3D11Resource> motionOracleSource;
#endif
    State(ID3D11DeviceContext* c,Config cfg):metadataResource(cfg.arenaGraphMetadata?&metadataArena:std::pmr::get_default_resource()),source(c),config(cfg){
        require(!cfg.captureEndpointInputs||!cfg.borrowSnapshotSeeds,"Endpoint capture requires detached snapshot inputs");
        require(c&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED&&cfg.budgetBytes&&cfg.maxDraws,"frame source/bounds");c->GetDevice(&device);require(!cfg.pool||cfg.pool->device(device.Get()),"frame pool device identity");require(!(device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED),"frame single-threaded device");

        if(cfg.operationReserve)operations.reserve(size_t(std::min<uint64_t>(cfg.operationReserve,cfg.budgetBytes/sizeof(Operation))));
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
        const auto auditOrdinal=gpu_phase::nativeOrdinal.fetch_add(1);
        if(cfg.measureGpu&&auditOrdinal>=3&&auditOrdinal<15){nativeAudit=std::make_unique<gpu_phase::Audit>(device.Get(),"native",auditOrdinal);nativeAudit->mark(source.Get(),"native_setup");}
#endif
        shadow.acquire(device.Get(),config.contextPool);if(cfg.hashViewCache)hashedViews.reserve(256);ui=std::make_unique<UiProjection>(device.Get(),cfg.uiTarget,cfg.cacheUiStates,cfg.stableUiDepth);shaderCache=frame_shaders(device.Get());if(cfg.cacheCaptureMetadata)captureMetadata=DrawSnapshot::make_capture_metadata(c,cfg.stateChecksObserved&&cfg.stateChecksObserved(c),cfg.cacheShaderBindings&&cfg.stateChecksObserved&&cfg.stateChecksObserved(c),cfg.selectiveConstantRefs,cfg.borrowDrawSamplers,cfg.resourceBindingsObserved&&cfg.resourceBindingsObserved(c),cfg.inputAssemblerObserved&&cfg.inputAssemblerObserved(c),cfg.cacheObserverLease,cfg.borrowFixedStates,cfg.cacheOutputBindings&&cfg.outputBindingsObserved&&cfg.outputBindingsObserved(c));
        if(cfg.packPixelConstants){D3D11_FEATURE_DATA_D3D11_OPTIONS options{};D3D11_FEATURE_DATA_THREADING threading{};pixelPackingSupported=SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS,&options,sizeof(options)))&&options.ConstantBufferOffsetting&&SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_THREADING,&threading,sizeof(threading)))&&threading.DriverCommandLists;}
    }
    ~State(){
        DrawSnapshot::finish_capture_metadata(captureMetadata.get());
        {timeline::Scope timed("Release draw snapshots");operations.clear();}
        {timeline::Scope timed("Release replay lists");{timeline::Scope part("Release ordinary list");commands.Reset();}{timeline::Scope part("Release eye list");eyeCommands.Reset();motionCommands.Reset();uiCommands.Reset();fgMotionCommands.Reset();retiredFg.clear();fgUseFence.Reset();fgRecorder.Reset();sharedCommands.Reset();fullProjectedCommands.Reset();fullProjectedUiCommands.Reset();}{timeline::Scope part("Release upload list");cpuUploadCommands.Reset();}{timeline::Scope part("Release native list");native.Reset();}}
        {timeline::Scope timed("Release recording contexts");shadow.Reset();cpuUploadContext.Reset();}
        {timeline::Scope timed("Release source bindings");temporal.reset();fgTemporal.reset();depthCandidates.clear();ui.reset();canvasDepthBlit.reset();canvasViews.clear();canvasImages.clear();presentationViews.clear();presentationColor.Reset();worldColor.Reset();presentationBlit.reset();canvasReadBlit.reset();views.clear();cameras.clear();textures.clear();prefixGeometry.clear();gpuBuffers.clear();buffers.clear();models.clear();shaders.clear();shaderLeases.clear();cpuUploads.clear();cpuFrozen.clear();endpointCpuConstants.clear();pendingCpu.clear();cpuVersions.clear();}
        {timeline::Scope timed("Return snapshot resources");if(ready&&!eyePending&&config.pool)for(auto& entry:recyclable){try{config.pool->release(std::move(entry.resource),entry.bytes,false,&entry.token);}catch(...){}}}
    }

    void promote(ID3D11DeviceContext* c){for(const auto& seed:seeds){if(seed.landing==seed.frozen)continue;if(!seed.ranges.empty()){for(const auto range:seed.ranges){const D3D11_BOX box{range.left,0,0,range.right,1,1};c->CopySubresourceRegion(seed.frozen.Get(),0,range.left,0,0,seed.landing.Get(),0,&box);}}else if(seed.right){const D3D11_BOX box{seed.left,0,0,seed.right,1,1};c->CopySubresourceRegion(seed.frozen.Get(),0,seed.left,0,0,seed.landing.Get(),0,&box);}else c->CopyResource(seed.frozen.Get(),seed.landing.Get());}for(const auto& light:lights)for(unsigned stage=0;stage<2;++stage)if(light.readback[stage])c->CopyResource(light.readback[stage].Get(),light.captured[stage].Get());for(const auto& camera:cameras){c->CopyResource(camera.override.Get(),camera.captured.Get());if(camera.readback)c->CopyResource(camera.readback.Get(),camera.captured.Get());}for(const auto& [_,texture]:textures)if(texture.written&&config.retainReference)c->CopyResource(texture.expected.Get(),texture.source.Get());for(const auto& tile:drawTiles)c->CopyResource(tile.expected.Get(),tile.landing.Get());for(const auto& input:constantInputs)c->CopyResource(input.expected.Get(),input.landing.Get());for(const auto& copy:nativeInvariants)c->CopyResource(copy.frozen.Get(),copy.landing.Get());for(const auto& reference:nativeReferences)if(reference.capture)c->CopyResource(reference.expected.Get(),reference.source.Get());}
    void recording(){require(!sealed,"frame already sealed");}
    void record(Command operation,ReplayAccess access={},std::shared_ptr<DrawSnapshot> draw={},ID3D11Resource* mirror=nullptr,ID3D11PixelShader* motion=nullptr){require(operations.size()<65536,"frame command count budget");{if(config.retainReference){PerfScope elapsed(stats.recordUs,"Record replay commands");if(draw)draw->record_routed(shadow.Get(),nullptr);else operation(shadow.Get(),nullptr);}}if(operations.size()==operations.capacity())++stats.operationGrowths;operations.push_back({std::move(operation),std::move(access),std::move(draw),mirror,motion});}
    uintptr_t snapshotCameraId{};bool perspectiveCanvas{};ComPtr<ID3D11Texture2D> canvasCoverageSource,canvasCoverage;DXGI_FORMAT canvasCoverageFormat{};
    std::unique_ptr<DepthStencilBlit> canvasDepthBlit;bool canvasRecording{};ID3D11Resource* scopedCanvasRoot{};std::unordered_map<ID3D11Resource*,ComPtr<ID3D11Resource>> canvasImages;std::map<ID3D11Resource*,ComPtr<ID3D11Texture2D>> nativeCanvasColors;std::unordered_map<ID3D11View*,ID3D11View*> canvasViews;
    ID3D11Resource* canvas_resource(ID3D11Resource* resource){if(scopedCanvasRoot&&resource==textures.at(finalColor.Get()).working.Get())return scopedCanvasRoot;if(screenFeedbackRecording)if(auto found=screenFeedbackImages.find(resource);found!=screenFeedbackImages.end())return found->second.Get();if(canvasRecording)if(auto found=canvasImages.find(resource);found!=canvasImages.end())return found->second.Get();return resource;}
    ID3D11View* canvas_view(ID3D11View* input){if(!input)return input;if(screenFeedbackRecording||scopedCanvasRoot){ComPtr<ID3D11Resource> resource;input->GetResource(&resource);auto replacement=canvas_resource(resource.Get());return replacement!=resource.Get()?view(input,replacement):input;}if(!canvasRecording)return input;if(auto found=canvasViews.find(input);found!=canvasViews.end())return found->second;ComPtr<ID3D11Resource> resource;input->GetResource(&resource);auto replacement=canvas_resource(resource.Get());auto result=replacement!=resource.Get()?view(input,replacement):input;canvasViews.emplace(input,result);return result;}
    static ID3D11View* canvas_routing_view(void* state,ID3D11View* input,ID3D11Resource*){return static_cast<State*>(state)->canvas_view(input);}
    void canvas_copy(ID3D11DeviceContext* c,ID3D11Resource* destination,ID3D11Resource* input){
        if(!canvasRecording&&!screenFeedbackRecording&&!scopedCanvasRoot){c->CopyResource(destination,input);return;}
        auto output=canvas_resource(destination),source=canvas_resource(input);ComPtr<ID3D11Texture2D> a,b;
        if(SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&a)))&&SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&b)))){D3D11_TEXTURE2D_DESC x{},y{};a->GetDesc(&x);b->GetDesc(&y);if(x.Width!=y.Width||x.Height!=y.Height){bridge_canvas_resource(source,output);return;}}
        c->CopyResource(output,source);
    }
    static DXGI_FORMAT canvas_color_format(DXGI_FORMAT f){switch(f){case DXGI_FORMAT_R8G8B8A8_TYPELESS:return DXGI_FORMAT_R8G8B8A8_UNORM;case DXGI_FORMAT_B8G8R8A8_TYPELESS:return DXGI_FORMAT_B8G8R8A8_UNORM;case DXGI_FORMAT_R16G16B16A16_TYPELESS:return DXGI_FORMAT_R16G16B16A16_FLOAT;case DXGI_FORMAT_R32G32B32A32_TYPELESS:return DXGI_FORMAT_R32G32B32A32_FLOAT;case DXGI_FORMAT_R10G10B10A2_TYPELESS:return DXGI_FORMAT_R10G10B10A2_UNORM;default:return f;}}

    void bridge_canvas_resource(ID3D11Resource* from,ID3D11Resource* to){
        if(from==to)return;ComPtr<ID3D11Texture2D> source,target;check(from->QueryInterface(IID_PPV_ARGS(&source)),"Canvas bridge source");check(to->QueryInterface(IID_PPV_ARGS(&target)),"Canvas bridge target");D3D11_TEXTURE2D_DESC a{},b{};source->GetDesc(&a);target->GetDesc(&b);
        require(a.MipLevels==1&&a.ArraySize==1&&a.SampleDesc.Count==1&&b.MipLevels==1&&b.ArraySize==1&&b.SampleDesc.Count==1,"Canvas bridge subresource shape");
        if(a.Width==b.Width&&a.Height==b.Height&&a.Format==b.Format){shadow->ClearState();shadow->CopyResource(target.Get(),source.Get());return;}
        if((a.BindFlags|b.BindFlags)&D3D11_BIND_DEPTH_STENCIL){if(!canvasDepthBlit)canvasDepthBlit=std::make_unique<DepthStencilBlit>(device.Get());canvasDepthBlit->record(shadow.Get(),source.Get(),target.Get(),used,config.budgetBytes,+[](void* state,const D3D11_TEXTURE2D_DESC& d,uint64_t& count,uint64_t budget){return static_cast<State*>(state)->allocate_texture(d,count,budget);},this);return;}
        if(!(a.BindFlags&D3D11_BIND_SHADER_RESOURCE)){a.Usage=D3D11_USAGE_DEFAULT;a.CPUAccessFlags=a.MiscFlags=0;a.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;ComPtr<ID3D11Texture2D> readable;auto allocation=allocate_texture(a,used,config.budgetBytes);check(allocation.As(&readable),"Readable canvas bridge");shadow->ClearState();shadow->CopyResource(readable.Get(),source.Get());source=readable;}
        ComPtr<ID3D11Texture2D> originalTarget=target;if(!(b.BindFlags&D3D11_BIND_RENDER_TARGET)){b.Usage=D3D11_USAGE_DEFAULT;b.CPUAccessFlags=b.MiscFlags=0;b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;auto allocation=allocate_texture(b,used,config.budgetBytes);check(allocation.As(&target),"Writable canvas bridge");}
        if(!canvasReadBlit)canvasReadBlit=std::make_unique<TextureBlit>(device.Get());canvasReadBlit->record(shadow.Get(),source.Get(),target.Get(),canvas_color_format(b.Format));if(target!=originalTarget){shadow->ClearState();shadow->CopyResource(originalTarget.Get(),target.Get());}
    }
    void record_native_canvas_operation(const Operation& op,ID3D11Resource* uiTarget,const std::map<ID3D11Resource*,ID3D11Resource*>& mapped){
        for(const auto& [native,image]:mapped)bridge_canvas_resource(image,native);
        struct Restore{State& s;bool canvas;ID3D11Resource* root;~Restore(){s.canvasRecording=canvas;s.scopedCanvasRoot=root;}}restore{*this,canvasRecording,scopedCanvasRoot};canvasRecording=false;scopedCanvasRoot=nullptr;
        op(shadow.Get(),uiTarget);for(auto token:op.access.writes)if(auto it=mapped.find(reinterpret_cast<ID3D11Resource*>(const_cast<void*>(token)));it!=mapped.end())bridge_canvas_resource(it->first,it->second);
    }
    void record_canvas_operation(const Operation& op,ID3D11Resource* uiTarget){

        if(op.initializesColor||(op.copyTarget&&op.copySource)){op(shadow.Get(),uiTarget);return;}
        std::map<ID3D11Resource*,ID3D11Resource*> mapped;auto add=[&](const auto& tokens){for(auto token:tokens){auto native=reinterpret_cast<ID3D11Resource*>(const_cast<void*>(token));if(auto image=canvas_resource(native);image!=native)mapped[native]=image;}};add(op.access.reads);add(op.access.writes);
        if(mapped.empty())op(shadow.Get(),uiTarget);else record_native_canvas_operation(op,uiTarget,mapped);
    }
    void initial_copy(ComPtr<ID3D11Resource> destination,ComPtr<ID3D11Resource> source){record([this,destination,source](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();canvas_copy(c,destination.Get(),source.Get());},{{source.Get()},{destination.Get()},false,true});operations.back().copySource=source.Get();operations.back().copyTarget=destination.Get();}
    const FrameResourcePool::Description& model(ID3D11Resource* resource){if(auto found=models.find(resource);found!=models.end())return found->second;auto description=FrameResourcePool::describe(resource,config.cacheResourceDescriptions);stats.sharedImmutable+=description.immutable();return models.emplace(resource,std::move(description)).first->second;}
    GraphSourceRef source_ref(ID3D11Resource* resource)const{
        return config.borrowGraphSources&&models.contains(resource)?GraphSourceRef::borrow(resource):GraphSourceRef(resource);
    }
    ComPtr<ID3D11Resource> allocate(ID3D11Resource* r,bool reusable=true){PerfScope elapsed(stats.allocationUs,"Allocate or reuse resource");const auto& shape=model(r);if(shape.type()==D3D11_RESOURCE_DIMENSION_BUFFER){if(shape.buffer().BindFlags&D3D11_BIND_CONSTANT_BUFFER)++stats.constantBuffers;else ++stats.otherBuffers;}else ++stats.textures;if(!config.pool){++stats.allocations;return clone_snapshot_resource(device.Get(),r,used,config.budgetBytes);}const auto before=used;bool reused{};FrameResourcePool::ReturnToken token;auto resource=config.pool->acquire(shape,used,config.budgetBytes,reused,false,&token);stats.allocationReuses+=reused;stats.allocations+=!reused;if(reusable)recyclable.push_back({resource,used-before,std::move(token)});else landings.push_back({resource,used-before,std::move(token)});return resource;}
    ComPtr<ID3D11Resource> allocate_texture(const D3D11_TEXTURE2D_DESC& desc,uint64_t& account,uint64_t budget){
        const auto before=account;++stats.textures;FrameResourcePool::ReturnToken token;ComPtr<ID3D11Resource> result;
        if(config.pool){bool reused{};result=config.pool->acquire_texture(desc,account,budget,reused,&token);stats.allocationReuses+=reused;stats.allocations+=!reused;recyclable.push_back({result,account-before,std::move(token)});}
        else{const auto bytes=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(desc.Format)*desc.SampleDesc.Count;require(bytes&&account<=budget&&bytes<=budget-account,"private texture byte budget");ComPtr<ID3D11Texture2D> image;check(device->CreateTexture2D(&desc,nullptr,&image),"private workspace allocation");result=image;account+=bytes;++stats.allocations;}return result;
    }
    ComPtr<ID3D11Resource> allocate_upload(ID3D11Resource* r){
        ++stats.constantBuffers;const auto before=used;ComPtr<ID3D11Resource> result;FrameResourcePool::ReturnToken token;
        if(config.pool){bool reused{};result=config.pool->acquire(model(r),used,config.budgetBytes,reused,true,&token);stats.allocationReuses+=reused;stats.allocations+=!reused;}
        else{ComPtr<ID3D11Buffer> sourceBuffer,value;check(r->QueryInterface(IID_PPV_ARGS(&sourceBuffer)),"upload source");D3D11_BUFFER_DESC desc{};sourceBuffer->GetDesc(&desc);require(desc.ByteWidth<=config.budgetBytes-used,"upload budget");desc.Usage=D3D11_USAGE_DYNAMIC;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;check(device->CreateBuffer(&desc,nullptr,&value),"upload buffer");check(value.As(&result),"upload resource");used+=desc.ByteWidth;++stats.allocations;}
        if(config.pool)recyclable.push_back({result,used-before,std::move(token)});return result;
    }
    bool pack_pixel(ID3D11Buffer* original,UINT first,UINT count,UINT required,DrawSnapshot::Constant& result){
        if(!pixelPackingSupported||!required||required>65536)return false;
        const auto found=cpuVersions.find(original);if(found==cpuVersions.end()||found->second.version!=versions[original]||!found->second.bytes||!found->second.shareable)return false;
        const auto& bytes=found->second.bytes;const PixelKey key{bytes.get(),first,count,required};
        if(const auto cached=packedPixels.find(key);cached!=packedPixels.end()){result=cached->second.value;result.original=original;++stats.pixelPackedBindings;++stats.pixelPackedReuses;return true;}
        const UINT window=(required+255u)&~255u;
        if(pixelPages.empty()||window>65536-pixelPages.back().used){
            PixelPage page;ComPtr<ID3D11Resource> resource;FrameResourcePool::ReturnToken token;const auto before=used;
            if(config.pool){bool reused{};resource=config.pool->acquire_constant(65536,used,config.budgetBytes,reused,&token,true);stats.allocationReuses+=reused;stats.allocations+=!reused;recyclable.push_back({resource,used-before,std::move(token)});}
            else{require(used<=config.budgetBytes&&65536<=config.budgetBytes-used,"pixel page budget");D3D11_BUFFER_DESC desc{};desc.ByteWidth=65536;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.Usage=D3D11_USAGE_DYNAMIC;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;check(device->CreateBuffer(&desc,nullptr,&page.buffer),"pixel page buffer");resource=page.buffer;used+=65536;++stats.allocations;}
            check(resource.As(&page.buffer),"pixel page type");page.bytes=cpu_storage(65536);memset(page.bytes->data(),0,65536);cpuFrozen.emplace(page.buffer.Get(),page.bytes);pixelPages.push_back(std::move(page));++stats.pixelPages;
        }
        auto& page=pixelPages.back();const auto offset=page.used;const uint64_t start=uint64_t(first)*16;
        const auto visible=start<bytes->size()?std::min<uint64_t>({bytes->size()-start,uint64_t(count)*16,uint64_t(required)}):0;
        if(visible)memcpy(page.bytes->data()+offset,bytes->data()+start,size_t(visible));page.used+=window;
        result={original,page.buffer.Get(),offset/16,window/16};packedPixels.emplace(key,PackedPixel{bytes,result});++stats.pixelPackedBindings;stats.pixelPackedBytes+=visible;return true;
    }
    static bool routing_pixel_constant(void* state,ID3D11Buffer* original,UINT first,UINT count,UINT bytes,DrawSnapshot::Constant& result){return static_cast<State*>(state)->pack_pixel(original,first,count,bytes,result);}
    void begin_copy_timing(ID3D11DeviceContext* context){
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};check(device->CreateQuery(&desc,&gpuCopyFrequency),"GPU copy frequency query");desc.Query=D3D11_QUERY_TIMESTAMP;check(device->CreateQuery(&desc,&gpuCopyStart),"GPU copy begin query");check(device->CreateQuery(&desc,&gpuCopyEnd),"GPU copy end query");context->Begin(gpuCopyFrequency.Get());context->End(gpuCopyStart.Get());
    }
    ID3D11DeviceContext* upload_context(){
        if(!cpuUploadContext)cpuUploadContext.acquire(device.Get(),config.contextPool);
        auto context=cpuUploadContext.Get();
        if(config.measureGpu&&config.batchSnapshotCopies&&!copyTimingInList){begin_copy_timing(context);copyTimingInList=true;}
        return context;
    }
    void upload_pixel_pages(){if(pixelPages.empty())return;upload_context();for(auto& page:pixelPages){D3D11_MAPPED_SUBRESOURCE map{};check(cpuUploadContext->Map(page.buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map),"pixel page map");memcpy(map.pData,page.bytes->data(),page.used);cpuUploadContext->Unmap(page.buffer.Get(),0);}}
    ComPtr<ID3D11Resource> seed_texture(ID3D11Resource* original,bool landing){
        if(!config.leanSeedTextures||model(original).type()!=D3D11_RESOURCE_DIMENSION_TEXTURE2D)return allocate(original,!landing);
        ComPtr<ID3D11Texture2D> image;check(original->QueryInterface(IID_PPV_ARGS(&image)),"seed texture source");D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);

        desc.BindFlags=landing?0u:desc.BindFlags&D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags&=~D3D11_RESOURCE_MISC_GENERATE_MIPS;if(landing||!desc.BindFlags)desc.MiscFlags&=~D3D11_RESOURCE_MISC_TEXTURECUBE;
        ++stats.textures;const auto before=used;ComPtr<ID3D11Resource> result;FrameResourcePool::ReturnToken token;
        if(config.pool){bool reused{};result=config.pool->acquire_snapshot_texture(desc,used,config.budgetBytes,reused,&token);stats.allocationReuses+=reused;stats.allocations+=!reused;if(landing)landings.push_back({result,used-before,std::move(token)});else recyclable.push_back({result,used-before,std::move(token)});}
        else{result=snapshot_texture::clone(device.Get(),desc,used,config.budgetBytes);++stats.allocations;}return result;
    }
    bool can_borrow_seed(ID3D11Resource* r){

        return config.borrowSnapshotSeeds&&config.pool&&model(r).type()==D3D11_RESOURCE_DIMENSION_BUFFER&&(!config.inputCache||!config.inputCache->may_retain(r));
    }
    ComPtr<ID3D11Resource> borrow_seed(ComPtr<ID3D11Resource> landing,uint64_t bytes){
        require(used<=config.budgetBytes&&bytes<=config.budgetBytes-used,"Cached-list backup reservation");
        used+=bytes;if(!snapshotLease)snapshotLease=std::make_shared<NativeSnapshotLease>();snapshotLease->add(landing);stats.borrowedSeedBytes+=bytes;++stats.borrowedSeedResources;return landing;
    }
    ComPtr<ID3D11Resource> seed(ID3D11Resource* r){
        if(auto found=cpuVersions.find(r);found!=cpuVersions.end()&&found->second.bytes&&found->second.version==versions[r]&&model(r).type()==D3D11_RESOURCE_DIMENSION_BUFFER&&model(r).buffer().BindFlags==D3D11_BIND_CONSTANT_BUFFER){
            const auto& data=*found->second.bytes;uint64_t contentKey{};const bool dedup=config.deduplicateCpuUploads&&found->second.shareable;
            if(dedup){require(cpu_content_key(data.data(),data.size(),contentKey),"captured CPU content key");if(auto candidates=cpuContent.find(contentKey);candidates!=cpuContent.end())for(const auto& previous:candidates->second)if(*previous.bytes==data){++stats.cpuUploadReuses;stats.cpuUploadSavedBytes+=data.size();return previous.frozen.Get();}}
            auto frozen=allocate_upload(r);upload_context();D3D11_MAPPED_SUBRESOURCE mapped{};check(cpuUploadContext->Map(frozen.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"CPU upload map");memcpy(mapped.pData,found->second.bytes->data(),found->second.bytes->size());cpuUploadContext->Unmap(frozen.Get(),0);cpuUploads.push_back({frozen,found->second.bytes});cpuFrozen.emplace(frozen.Get(),found->second.bytes);++stats.cpuUploadSnapshots;stats.cpuUploadBytes+=found->second.bytes->size();if(dedup){auto& bucket=cpuContent[contentKey];if(bucket.size()<16)bucket.push_back({frozen,found->second.bytes});}return frozen;
        }
        if(config.inputCache)if(auto known=config.inputCache->borrow(r)){require(known->bytes<=config.budgetBytes-used,"cached input byte budget");used+=known->bytes;borrowedInputs.push_back(known);++stats.inputCacheHits;stats.inputCacheBytes+=known->bytes;return known->frozen.Get();}
        const auto seedBefore=used;const bool borrowed=can_borrow_seed(r);auto landing=borrowed?allocate(r,false):seed_texture(r,true);const auto landingBytes=used-seedBefore;auto frozen=borrowed?borrow_seed(landing,landingBytes):seed_texture(r,false);const auto seedBytes=(used-seedBefore)/2;if(config.retainReference&&config.seedAudit)config.seedAudit(r,seedBytes);if(buffer(r)){stats.gpuBufferSeedBytes+=seedBytes;stats.largestBufferSeed=std::max(stats.largestBufferSeed,seedBytes);}else stats.gpuTextureSeedBytes+=seedBytes;seeds.push_back({landing,frozen});
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
        if(nativeAudit)nativeAudit->mark(source.Get(),buffer(r)?"snapshot_buffer_seed":"snapshot_texture_seed");
#endif
        if(buffer(r))++stats.gpuBufferSeedCommands;source->CopyResource(landing.Get(),r);
        if(config.inputCache&&config.pool&&!recyclable.empty()&&recyclable.back().resource.Get()==frozen.Get())if(auto saved=config.inputCache->remember(r,frozen,recyclable.back().bytes,config.pool,&recyclable.back().token)){freshInputs.push_back(std::move(saved));recyclable.pop_back();}
        return frozen;}
    ID3D11Resource* route(ID3D11Resource* r,bool output,bool discard=false,UINT left=0,UINT right=UINT32_MAX){
        require(!discard||output,"discard requires complete output overwrite");
        require(r!=nullptr,"frame missing resource");recording();if(output)screenImageOrigins.erase(r);const auto& input=model(r);if(input.immutable()){require(!output,"immutable resource cannot be a replay output");return r;}const auto version=versions[r];
        if(input.type()==D3D11_RESOURCE_DIMENSION_BUFFER){
            if(config.captureEndpointInputs&&output){auto& epoch=endpointGpuVersions[r];require(epoch!=UINT64_MAX,"Endpoint GPU input version exhaustion");++epoch;}
            auto graph=gpuBuffers.find(r);if(output||graph!=gpuBuffers.end()){
                if(graph==gpuBuffers.end()){flush_geometry(r);auto working=allocate(r);if(discard)++stats.discardedInitialSnapshots;else{auto initial=seed(r);initial_copy(working,initial);}graph=gpuBuffers.emplace(r,Texture{source_ref(r),working,{},version,output}).first;}
                else if(graph->second.version!=version){if(discard)++stats.discardedInitialSnapshots;else{auto initial=seed(r);initial_copy(graph->second.working,initial);}graph->second.version=version;}
                graph->second.written|=output;if(output)cpuVersions.erase(r);return graph->second.working.Get();
            }
            const auto epochDesc=input.buffer();
            if(config.preserveNoOverwriteGeometry&&epochDesc.Usage==D3D11_USAGE_DYNAMIC&&epochDesc.CPUAccessFlags==D3D11_CPU_ACCESS_WRITE&&epochDesc.BindFlags&&!(epochDesc.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER))&&!epochDesc.MiscFlags&&!epochDesc.StructureByteStride){
                const UINT from=left<epochDesc.ByteWidth?left:0,to=right==UINT32_MAX?epochDesc.ByteWidth:std::min(right,epochDesc.ByteWidth);
                require(from<to,"Geometry epoch read range");
                if(auto found=geometryEpochs.find(r);found!=geometryEpochs.end()){require(found->second.version==version,"Geometry epoch version");found->second.left=std::min(from,found->second.left);found->second.right=std::max(to,found->second.right);auto& seed=seeds[found->second.seedIndex];seed.left=found->second.left;seed.right=found->second.right;return found->second.frozen.Get();}
                auto landing=allocate(r,false);auto frozen=can_borrow_seed(r)?borrow_seed(landing,epochDesc.ByteWidth):allocate(r);seeds.push_back({landing,frozen,from,to});stats.rangeFullBytes+=epochDesc.ByteWidth;geometryEpochs.emplace(r,GeometryEpoch{r,landing,frozen,from,to,version,seeds.size()-1});return frozen.Get();
            }
            const auto prefixDesc=input.buffer();
            const bool prefixShape=config.prefixGeometrySeeds&&!version&&!prefixDesc.MiscFlags&&!prefixDesc.StructureByteStride&&prefixDesc.BindFlags&&!(prefixDesc.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER));
            std::optional<FrameInputCache::PrefixLease> prefixLease;
            if(prefixShape&&prefixDesc.Usage==D3D11_USAGE_DYNAMIC&&config.inputCache)prefixLease=config.inputCache->prefix_candidate(r);
            if(prefixShape&&((prefixDesc.Usage==D3D11_USAGE_DEFAULT&&!prefixDesc.CPUAccessFlags)||prefixLease)){
                const UINT from=left<prefixDesc.ByteWidth?left:0,to=right==UINT32_MAX?prefixDesc.ByteWidth:std::min(right,prefixDesc.ByteWidth);
                if(from<to){
                    if(auto previous=prefixGeometry.find(r);previous!=prefixGeometry.end()){previous->second.left=std::min(previous->second.left,from);previous->second.right=std::max(previous->second.right,to);return previous->second.frozen.Get();}
                    auto frozen=allocate(r);stats.rangeFullBytes+=prefixDesc.ByteWidth;prefixGeometry.emplace(r,PrefixGeometrySeed{r,frozen,from,to,std::move(prefixLease)});return frozen.Get();
                }
            }
            if(auto previous=buffers.find(r);previous!=buffers.end()&&previous->second.version==version&&previous->second.seedIndex==SIZE_MAX)return previous->second.frozen.Get();
            const auto desc=input.buffer();
            if(config.boundConstantRanges&&desc.BindFlags==D3D11_BIND_CONSTANT_BUFFER){
                if(auto cpu=cpuVersions.find(r);cpu!=cpuVersions.end()&&cpu->second.version==version&&cpu->second.bytes){auto frozen=seed(r);buffers[r]={source_ref(r),frozen,version};return frozen.Get();}
            }
            if(config.inputCache&&config.inputCache->can_seed_geometry(r,desc.ByteWidth)){
                if(auto found=buffers.find(r);found!=buffers.end()&&found->second.version==version)return found->second.frozen.Get();
                auto frozen=seed(r);buffers[r]={source_ref(r),frozen,version};return frozen.Get();
            }
            const bool ranged=!desc.MiscFlags&&!desc.StructureByteStride&&(right!=UINT32_MAX||(desc.BindFlags&&!(desc.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER))));if(!ranged||left>=desc.ByteWidth||right<=left){left=0;right=desc.ByteWidth;}right=std::min(right,desc.ByteWidth);

            const UINT page=config.geometrySnapshotPageBytes;
            if(ranged&&page&&desc.BindFlags&&!(desc.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER))){
                require(!(page&(page-1))&&page>=4096&&page<=1048576,"Geometry snapshot page size");
                left&=~(page-1);right=UINT(std::min<uint64_t>(desc.ByteWidth,(uint64_t(right)+page-1)&~uint64_t(page-1)));
            }
            auto append=[&](Seed& target,UINT from,UINT to){if(from>=to)return;const D3D11_BOX box{from,0,0,to,1,1};
#ifdef P5R_FRAME_GPU_PHASE_AUDIT
                if(nativeAudit)nativeAudit->mark(source.Get(),"snapshot_buffer_seed");
#endif
                source->CopySubresourceRegion(target.landing.Get(),0,from,0,0,r,0,&box);++stats.gpuBufferSeedCommands;stats.gpuBufferSeedBytes+=to-from;stats.rangeCopiedBytes+=to-from;};
            auto found=buffers.find(r);if(found!=buffers.end()&&found->second.version==version){if(found->second.seedIndex!=SIZE_MAX){auto& target=seeds[found->second.seedIndex];if(config.sparseBufferRanges)extend_buffer_copy_ranges(target.ranges,left,right,[&](UINT from,UINT to){append(target,from,to);});else{if(left<target.left)append(target,left,target.left);if(right>target.right)append(target,target.right,right);}target.left=std::min(left,target.left);target.right=std::max(right,target.right);}return found->second.frozen.Get();}
            if(ranged&&(left||right<desc.ByteWidth)){auto landing=allocate(r,false);auto frozen=can_borrow_seed(r)?borrow_seed(landing,desc.ByteWidth):allocate(r);const auto index=seeds.size();seeds.push_back({landing,frozen,left,right});if(config.retainReference&&config.seedAudit)config.seedAudit(r,right-left);if(config.sparseBufferRanges)extend_buffer_copy_ranges(seeds.back().ranges,left,right,[&](UINT from,UINT to){append(seeds.back(),from,to);});else append(seeds.back(),left,right);stats.rangeFullBytes+=desc.ByteWidth;stats.largestBufferSeed=std::max<uint64_t>(stats.largestBufferSeed,desc.ByteWidth);buffers[r]={source_ref(r),frozen,version,index};return frozen.Get();}
            auto frozen=seed(r);buffers[r]={source_ref(r),frozen,version};return frozen.Get();
        }
        auto found=textures.find(r);if(found==textures.end()){
            auto initial=discard?allocate(r):seed(r);if(discard)++stats.discardedInitialSnapshots;ComPtr<ID3D11Resource> working=initial;
            if(output&&!discard){working=allocate(r);initial_copy(working,initial);}
            found=textures.emplace(r,Texture{source_ref(r),working,{},version,output}).first;
        }else if(found->second.version!=version){if(discard)++stats.discardedInitialSnapshots;else{auto initial=seed(r);if(found->second.written)initial_copy(found->second.working,initial);else found->second.working=initial;}found->second.version=version;}

        if(output&&!found->second.written){auto initial=found->second.working;found->second.working=allocate(r);if(discard)++stats.discardedInitialSnapshots;else initial_copy(found->second.working,initial);}
        found->second.written|=output;return found->second.working.Get();
    }
    static void routing_discard(void* self,ID3D11Resource* resource){auto& s=*static_cast<State*>(self);const auto prior=s.textures.find(resource);const bool needed=prior==s.textures.end()||!prior->second.written||prior->second.version!=s.versions[resource];s.route(resource,true,true);if(needed){++s.stats.fullOutputDiscards;ComPtr<ID3D11Texture2D> texture;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture)))){D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);s.stats.fullOutputBytes+=snapshot_texture::bytes(desc);}}}
    static ID3D11Resource* routing(void* self,ID3D11Resource* resource,bool output){return static_cast<State*>(self)->route(resource,output);}
    static ID3D11Resource* routing_range(void* self,ID3D11Buffer* resource,UINT left,UINT right){return static_cast<State*>(self)->route(resource,false,false,left,right);}
    static bool routing_quad(void* self,ID3D11Buffer* buffer,DXGI_FORMAT format,UINT offset){
        auto& s=*static_cast<State*>(self);
        if(auto known=s.cpuVersions.find(buffer);known!=s.cpuVersions.end()&&known->second.version==s.versions[buffer]&&known->second.bytes)return sequential_quad_indices({known->second.bytes->data(),known->second.bytes->size()},format,offset);
        if(!s.config.indexCache)return false;
        if(s.config.indexCache->sequential_quad(buffer,format,offset))return true;
        if(auto ticket=s.config.indexCache->request(s.source.Get(),buffer))s.indexReadbacks.push_back(std::move(ticket));
        return false;
    }
    static bool routing_indices(void* self,ID3D11Buffer* buffer,DXGI_FORMAT format,UINT offset,UINT count,VertexIndexBounds& bounds){auto& s=*static_cast<State*>(self);if(!s.config.indexCache)return false;if(s.config.indexCache->query(buffer,format,offset,count,bounds)){++s.stats.immutableIndexHits;return true;}++s.stats.immutableIndexMisses;if(auto ticket=s.config.indexCache->request(s.source.Get(),buffer))s.indexReadbacks.push_back(std::move(ticket));return false;}
    static D3D11_BUFFER_DESC routing_buffer(void* self,ID3D11Buffer* buffer){return static_cast<State*>(self)->model(buffer).buffer();}
    static bool routing_layout(void* self,ID3D11InputLayout* layout,const std::array<unsigned char,32>& signature,UINT& slots,const VertexFetchFacts*& geometry){auto& s=*static_cast<State*>(self);if(!s.config.cacheInputLayouts)return false;std::lock_guard lock(s.shaderCache->mutex);const auto key=layout;if(auto found=s.shaderCache->layouts.find(key);found!=s.shaderCache->layouts.end()){++s.stats.layoutCacheHits;slots=signature==found->second.signature?found->second.readSlots:found->second.slots;geometry=&found->second.geometry;return true;}++s.stats.layoutCacheQueries;if(s.shaderCache->layouts.size()>=2048)return false;
        constexpr GUID associationGuid{0x8d7b4ea1,0x1075,0x4fd2,{0x87,0x4a,0x65,0x31,0xa2,0x8b,0x40,0xf9}};LayoutFacts facts;UINT size=sizeof(facts);if(FAILED(layout->GetPrivateData(associationGuid,&size,&facts))||size!=sizeof(facts)||facts.magic!=LayoutFacts{}.magic||facts.complete!=1||facts.runtimeEntry!=1)return false;FrameLayout entry;entry.owner=layout;size=sizeof(entry.geometry);if(FAILED(layout->GetPrivateData(vertexFetchGuid,&size,&entry.geometry))||size!=sizeof(entry.geometry)||entry.geometry.magic!=VertexFetchFacts{}.magic||entry.geometry.complete!=1||entry.geometry.runtimeEntry!=1||entry.geometry.signatureHash!=facts.signatureHash||entry.geometry.shaderHash!=facts.shaderHash)return false;
        for(unsigned slot=0;slot<32;++slot)if(entry.geometry.slots[slot].present)entry.slots|=1u<<slot;

        if(facts.vertexSlots&~entry.slots)return false;
        entry.readSlots=facts.vertexSlots;entry.signature=facts.signatureHash;
        const auto inserted=s.shaderCache->layouts.emplace(key,std::move(entry)).first;slots=signature==inserted->second.signature?inserted->second.readSlots:inserted->second.slots;geometry=&inserted->second.geometry;return true;
    }
    template<class View>ComPtr<ID3D11Resource> original(View* v){require(v!=nullptr,"frame null view");ComPtr<ID3D11Resource> r;v->GetResource(&r);return r;}
    bool whole_texture(ID3D11Resource* resource,UINT mip){ComPtr<ID3D11Texture2D> image;if(mip||FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return false;D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);return desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1;}
    ComPtr<ID3D11RenderTargetView> rtv(ID3D11RenderTargetView* v){auto r=original(v);D3D11_RENDER_TARGET_VIEW_DESC d{};v->GetDesc(&d);ComPtr<ID3D11RenderTargetView> out;if(config.reuseCompatibleViews){check(view(v,route(r.Get(),true,d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&whole_texture(r.Get(),d.Texture2D.MipSlice)))->QueryInterface(IID_PPV_ARGS(&out)),"reuse auxiliary RTV");return out;}++stats.viewCreations;check(device->CreateRenderTargetView(route(r.Get(),true,d.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&whole_texture(r.Get(),d.Texture2D.MipSlice)),&d,&out),"frame clear RTV");return out;}
    ComPtr<ID3D11DepthStencilView> dsv(ID3D11DepthStencilView* v,UINT flags){auto r=original(v);D3D11_DEPTH_STENCIL_VIEW_DESC d{};v->GetDesc(&d);ComPtr<ID3D11DepthStencilView> out;if(config.reuseCompatibleViews){check(view(v,route(r.Get(),true,!d.Flags&&d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D&&whole_texture(r.Get(),d.Texture2D.MipSlice)&&(flags&D3D11_CLEAR_DEPTH)&&((d.Format==DXGI_FORMAT_D16_UNORM||d.Format==DXGI_FORMAT_D32_FLOAT)||(flags&D3D11_CLEAR_STENCIL))))->QueryInterface(IID_PPV_ARGS(&out)),"reuse auxiliary DSV");return out;}++stats.viewCreations;check(device->CreateDepthStencilView(route(r.Get(),true,!d.Flags&&d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D&&whole_texture(r.Get(),d.Texture2D.MipSlice)&&(flags&D3D11_CLEAR_DEPTH)&&((d.Format==DXGI_FORMAT_D16_UNORM||d.Format==DXGI_FORMAT_D32_FLOAT)||(flags&D3D11_CLEAR_STENCIL))),&d,&out),"frame clear DSV");return out;}
    ComPtr<ID3D11UnorderedAccessView> uav(ID3D11UnorderedAccessView* v){auto r=original(v);D3D11_UNORDERED_ACCESS_VIEW_DESC d{};v->GetDesc(&d);require(d.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER||!(d.Buffer.Flags&(D3D11_BUFFER_UAV_FLAG_APPEND|D3D11_BUFFER_UAV_FLAG_COUNTER)),"hidden UAV counters");ComPtr<ID3D11UnorderedAccessView> out;if(config.reuseCompatibleViews){check(view(v,route(r.Get(),true,d.ViewDimension==D3D11_UAV_DIMENSION_TEXTURE2D&&whole_texture(r.Get(),d.Texture2D.MipSlice)))->QueryInterface(IID_PPV_ARGS(&out)),"reuse auxiliary UAV");return out;}++stats.viewCreations;check(device->CreateUnorderedAccessView(route(r.Get(),true,d.ViewDimension==D3D11_UAV_DIMENSION_TEXTURE2D&&whole_texture(r.Get(),d.Texture2D.MipSlice)),&d,&out),"frame clear UAV");return out;}
    const Shader& shader(ID3D11DeviceChild* object,std::span<const unsigned char> code,bool vertex){PerfScope elapsed(stats.shaderUs,"Reflect or cache shader");
        require(object&&!code.empty(),"shader cache provenance");
        if(config.shareShaderMetadata){if(auto it=shaderLeases.find(object);it!=shaderLeases.end())return *it->second;}
        else if(auto it=shaders.find(object);it!=shaders.end())return it->second;
        std::lock_guard lock(shaderCache->mutex);
        auto& cached=shaderCache->entries[object];std::shared_ptr<Shader> update;
        if(!cached){
            update=std::make_shared<Shader>();auto& entry=*update;entry.owner=object;entry.nativeUiFilter=native_ui_filter_code(code,vertex);entry.bindings=DrawSnapshot::reflect_bindings(code);
            if(vertex){constexpr std::string_view name="GFD_VSCONST_DEFERRED_LIGHT";entry.deferredVertex=std::search(code.begin(),code.end(),name.begin(),name.end())!=code.end();try{entry.camera=gfd::reflect(code);}catch(...){}}
            ++stats.shaderReflections;
        }else{
            const bool overwrite=(config.discardFullOutputs||config.enableLateUiCompositeProof||config.nativeUiScreenImages)&&!cached->overwriteAnalysed;
            const bool conditional=!vertex&&config.discardFullOutputs&&config.proveConditionalOutputs&&!cached->conditionalAnalysed;
            const bool motion=vertex&&config.motionVerifier&&!cached->motionVerifier;
            if(vertex&&config.motionVerifier&&cached->motionVerifier)require(cached->motionVerifier==config.motionVerifier,"motion verification authority changed");
            if(overwrite||conditional||motion)update=std::make_shared<Shader>(*cached);
        }
        if(update){
            auto& entry=*update;
            if((config.discardFullOutputs||config.enableLateUiCompositeProof||config.nativeUiScreenImages)&&!entry.overwriteAnalysed){entry.overwriteAnalysed=true;if(vertex)entry.fullscreenQuad=fullscreen::resource_free_quad(code);else entry.overwriteMasks=fullscreen::pixel_write_masks(code);}
            if(!vertex&&config.discardFullOutputs&&config.proveConditionalOutputs&&!entry.conditionalAnalysed){entry.conditionalAnalysed=true;entry.conditionalMasks=fullscreen::pixel_write_masks(code,true);}
            if(vertex&&config.motionVerifier&&!entry.motionVerifier){entry.motionVerifier=config.motionVerifier;entry.motionVerified=config.motionVerifier(code);if(entry.motionVerified)entry.motionPixel=TemporalSurface::motion_shader(device.Get(),code);}

            cached=std::move(update);
        }
        if(config.shareShaderMetadata)return *shaderLeases.emplace(object,cached).first->second;
        return shaders.emplace(object,*cached).first->second;
    }
    ID3D11View* view(ID3D11View* original,ID3D11Resource* resource){PerfScope elapsed(stats.viewUs,"Create or cache view");
        const auto key=std::make_pair(original,resource);
        const auto lookup=[&](auto& cache)->ID3D11View*{if(auto it=cache.find(key);it!=cache.end())return it->second.view.Get();return nullptr;};
        if(auto* found=config.hashViewCache?lookup(hashedViews):lookup(views)){++stats.viewHits;return found;}
        CachedView entry;entry.original=original;entry.resource=resource;
        const auto remember=[&]()->ID3D11View*{if(config.hashViewCache)return hashedViews.emplace(key,std::move(entry)).first->second.view.Get();return views.emplace(key,std::move(entry)).first->second.view.Get();};
        if(config.reuseCompatibleViews){ComPtr<ID3D11Resource> native;original->GetResource(&native);if(native.Get()==resource){entry.view=original;++stats.viewHits;return remember();}}
        if(config.pool){bool hit{};entry.view=config.pool->view(original,resource,hit);if(entry.view){if(hit)++stats.viewHits;else ++stats.viewCreations;return remember();}}
        ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;ComPtr<ID3D11UnorderedAccessView> uav;
        if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&srv)))){D3D11_SHADER_RESOURCE_VIEW_DESC d{};srv->GetDesc(&d);ComPtr<ID3D11ShaderResourceView> v;check(device->CreateShaderResourceView(resource,&d,&v),"cached frame SRV");entry.view=v;}
        else if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&rtv)))){D3D11_RENDER_TARGET_VIEW_DESC d{};rtv->GetDesc(&d);ComPtr<ID3D11RenderTargetView> v;check(device->CreateRenderTargetView(resource,&d,&v),"cached frame RTV");entry.view=v;}
        else if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&dsv)))){D3D11_DEPTH_STENCIL_VIEW_DESC d{};dsv->GetDesc(&d);ComPtr<ID3D11DepthStencilView> v;check(device->CreateDepthStencilView(resource,&d,&v),"cached frame DSV");entry.view=v;}
        else if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&uav)))){D3D11_UNORDERED_ACCESS_VIEW_DESC d{};uav->GetDesc(&d);ComPtr<ID3D11UnorderedAccessView> v;check(device->CreateUnorderedAccessView(resource,&d,&v),"cached frame UAV");entry.view=v;}
        else throw std::runtime_error("unsupported cached view interface");++stats.viewCreations;return remember();
    }
    static bool routing_texture_srv(void* self,ID3D11ShaderResourceView* srv,ID3D11Resource* resource,DrawSnapshot::Router::RoutedSrv& result){
        auto& s=*static_cast<State*>(self);
        if(auto found=s.textureRoutes.find(srv);found!=s.textureRoutes.end()){
            const auto& entry=found->second;
            if(entry.routed.source==resource&&*entry.counter==entry.version){result=entry.routed;++s.stats.textureRouteHits;return true;}
        }
        const auto& desc=s.model(resource);
        if(desc.type()!=D3D11_RESOURCE_DIMENSION_TEXTURE2D||desc.bindings()&(D3D11_BIND_RENDER_TARGET|D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_UNORDERED_ACCESS))return false;
        auto* frozen=s.route(resource,false);auto* view=s.view(srv,frozen);
        auto& counter=s.versions[resource];
        result={resource,frozen,static_cast<ID3D11ShaderResourceView*>(view)};

        s.textureRoutes[srv]={result,&counter,counter};++s.stats.textureRouteMisses;return true;
    }

    static ID3D11View* routing_view(void* state,ID3D11View* original,ID3D11Resource* resource){return static_cast<State*>(state)->view(original,resource);}
    void camera(DrawSnapshot& draw,const std::optional<gfd::Layout>& cached,UINT weight){
        if(!cached)return;const auto layout=*cached;const auto binding=draw.vertex_constant(layout.slot);if(!binding.original)return;
        ComPtr<ID3D11Buffer> captured=binding.captured;if(gpuBuffers.contains(binding.original)){auto resource=seed(binding.original);check(resource.As(&captured),"camera version snapshot");}
        Camera* selected{};for(auto& c:cameras)if(c.captured.Get()==captured.Get()&&c.first==binding.first&&c.layout.slot==layout.slot&&c.layout.bytes==layout.bytes&&c.layout.viewProjection==layout.viewProjection&&c.layout.view==layout.view&&c.layout.eye==layout.eye&&c.layout.previous==layout.previous){selected=&c;if(layout.previous!=UINT32_MAX)c.layout=layout;break;}
        if(!selected){D3D11_BUFFER_DESC desc{};captured->GetDesc(&desc);auto out=allocate(captured.Get());ComPtr<ID3D11Buffer> override;check(out.As(&override),"camera buffer interface");Camera entry{captured,override,layout,binding.first};entry.original=binding.original;if(auto known=cpuFrozen.find(captured.Get());known!=cpuFrozen.end()){entry.bytes.assign(known->second->data(),known->second->data()+known->second->size());entry.cpuKnown=true;}
            else {auto readDesc=desc;readDesc.Usage=D3D11_USAGE_STAGING;readDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;readDesc.BindFlags=readDesc.MiscFlags=readDesc.StructureByteStride=0;require(readDesc.ByteWidth<=config.budgetBytes-used,"camera readback byte budget");check(device->CreateBuffer(&readDesc,nullptr,&entry.readback),"camera readback allocation");used+=readDesc.ByteWidth;}
            cameras.push_back(std::move(entry));selected=&cameras.back();}
        if(auto resource=draw.native_state().color){auto [dimensions,inserted]=targetDimensions.try_emplace(resource);if(inserted){ComPtr<ID3D11Texture2D> image;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&image)))){D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);dimensions->second={desc.Width,desc.Height};}}selected->width=std::max(selected->width,dimensions->second.first);selected->height=std::max(selected->height,dimensions->second.second);selected->weight+=weight;}
        {const auto native=draw.native_state();if(native.depthResource&&native.depthView){const auto key=std::make_pair(selected->override.Get(),native.depthResource);auto it=depthCandidates.find(key);if(it==depthCandidates.end()){ComPtr<ID3D11Texture2D> image;if(SUCCEEDED(native.depthResource->QueryInterface(IID_PPV_ARGS(&image)))){D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);D3D11_DEPTH_STENCIL_VIEW_DESC view{};native.depthView->GetDesc(&view);it=depthCandidates.emplace(key,DepthCandidate{native.depthResource,selected->override,view.Format,desc.Width,desc.Height,0}).first;}}if(it!=depthCandidates.end())it->second.weight+=weight;}}
        draw.override_vertex_constant(layout.slot,selected->override.Get(),&deviceIdentities);
    }
    void patch_late_scene_views(ID3D11DeviceContext* c,const gfd::Rows& delta,const Fov* fov){
        for(const auto& camera:cameras)if(camera.secondary){
            const auto patch=gfd::patch(camera.layout,camera.bytes,camera.first,delta,gfd::History::ResetFrozenDraw,nullptr,fov);
            c->UpdateSubresource(camera.secondaryOverride.Get(),0,nullptr,patch.bytes.data(),0,0);
        }
        for(const auto& light:lights){
            const Camera* selected{};uint64_t weight{};
            for(const auto& [_,depth]:depthCandidates)if(depth.resource.Get()==light.depth&&depth.weight>=weight)
                for(const auto& camera:cameras)if(camera.override.Get()==depth.camera.Get()){selected=&camera;weight=depth.weight;}
            if(selected&&selected->secondary)light.binding->update(c,delta,fov,nullptr);
        }
    }
    void queue_near_overlays(ID3D11DeviceContext* c){

        std::set<ID3D11Resource*> canvases{finalColor.Get()};
        D3D11_TEXTURE2D_DESC logical{};ComPtr<ID3D11Texture2D> finalImage;if(!finalColor||FAILED(finalColor.As(&finalImage)))return;finalImage->GetDesc(&logical);
        auto sameCanvas=[&](ID3D11Resource* resource){ComPtr<ID3D11Texture2D> image;if(!resource||FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return false;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);return d.Width==logical.Width&&d.Height==logical.Height&&d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&snapshot_pixel_bytes(d.Format)==4;};

        if(!ui->has_content(finalColor.Get()))return;
        bool seenUi{};
        for(const auto& op:operations){
            if(op.draw&&op.draw->is_ui_content(finalColor.Get())){seenUi=true;continue;}
            ID3D11Resource* output{};bool reads{};
            if(seenUi&&op.draw&&!canvases.contains(op.draw->native_state().color)&&ui->canvas_shader(*op.draw)&&!op.draw->is_projected_ui(finalColor.Get())){output=op.draw->native_state().color;for(UINT slot=0;slot<16&&!reads;++slot)reads=canvases.contains(op.draw->pixel_resource(slot));}
            else if(seenUi&&op.copyNativeSource){output=op.copyNativeTarget;reads=canvases.contains(op.copyNativeSource);}
            if(seenUi&&reads&&!canvases.contains(output)&&sameCanvas(output))canvases.insert(output);

            if(!op.draw)continue;auto& draw=*op.draw;
            if(!canvases.contains(draw.native_state().color)||!ui->simple_camera_sprite(draw,true))continue;
            auto geometry=draw.motion_geometry();if(!geometry){nearOverlayRejections[&draw]="POSITION_OR_MODEL_UNPROVEN";continue;}
            NearOverlay item;item.draw=op.draw;item.geometry=std::move(*geometry);item.nearCapable=ui->simple_camera_sprite(draw);item.matrixOnly=ui->matrix_only_camera(draw);auto model=draw.vertex_constant(1);
            if(auto known=cpuFrozen.find(model.captured);known!=cpuFrozen.end()&&size_t(model.first)*16+64<=known->second->size()){memcpy(item.modelBytes.data(),known->second->data()+size_t(model.first)*16,64);item.modelKnown=true;}

            const auto layout=ui->clip_projection(draw);if(!layout){nearOverlayRejections[&draw]="CLIP_BINDING_UNPROVEN";continue;}auto binding=draw.vertex_constant(layout->slot);
            auto* projectionBuffer=binding.captured;UINT projectionFirst=binding.first;
            for(const auto& entry:cameras)if(projectionBuffer==entry.override.Get()){item.camera=entry.override.Get();projectionBuffer=entry.captured.Get();projectionFirst=entry.first;break;}
            if(!projectionBuffer)continue;const uint64_t projectionOffset=uint64_t(projectionFirst)*16+layout->offset;D3D11_BUFFER_DESC projectionDesc{};projectionBuffer->GetDesc(&projectionDesc);if(projectionOffset>projectionDesc.ByteWidth||64>projectionDesc.ByteWidth-projectionOffset)continue;
            if(auto known=cpuFrozen.find(projectionBuffer);known!=cpuFrozen.end()&&projectionOffset<=known->second->size()&&64<=known->second->size()-projectionOffset){memcpy(item.projectionBytes.data(),known->second->data()+size_t(projectionOffset),64);item.projectionKnown=true;}
            if(item.modelKnown&&item.projectionKnown&&!near_overlay_candidate(gfd::multiply(item.projectionBytes,item.modelBytes),1)){nearOverlayRejections[&draw]="CAMERA_PARALLEL_UNPROVEN";continue;}
            D3D11_BUFFER_DESC vertexDesc{};item.geometry.vertices->GetDesc(&vertexDesc);
            const auto& args=item.geometry.args;const bool indexed=args.kind==DrawSnapshot::Kind::Indexed||args.kind==DrawSnapshot::Kind::IndexedInstanced;
            const UINT indexWidth=item.geometry.indexFormat==DXGI_FORMAT_R16_UINT?2u:item.geometry.indexFormat==DXGI_FORMAT_R32_UINT?4u:0u;
            const uint64_t indexBegin=uint64_t(item.geometry.indexOffset)+uint64_t(args.start)*indexWidth,indexBytes=indexed?uint64_t(args.count)*indexWidth:0;
            if(indexed){if(!item.geometry.indices||!indexWidth||!indexBytes)continue;D3D11_BUFFER_DESC d{};item.geometry.indices->GetDesc(&d);if(indexBegin>d.ByteWidth||indexBytes>d.ByteWidth-indexBegin)continue;}
            const uint64_t bytes=uint64_t(vertexDesc.ByteWidth)+(item.modelKnown?0:64)+(item.projectionKnown?0:64)+indexBytes;if(used>config.budgetBytes||bytes>config.budgetBytes-used)continue;
            auto staging=[&](UINT bytes){D3D11_BUFFER_DESC desc{};desc.ByteWidth=bytes;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Buffer> result;if(FAILED(device->CreateBuffer(&desc,nullptr,&result)))return result;used+=bytes;return result;};
            item.vertices=staging(vertexDesc.ByteWidth);if(!item.vertices)continue;c->CopyResource(item.vertices.Get(),item.geometry.vertices.Get());
            if(indexed){item.indices=staging(UINT(indexBytes));if(!item.indices)continue;const D3D11_BOX box{UINT(indexBegin),0,0,UINT(indexBegin+indexBytes),1,1};c->CopySubresourceRegion(item.indices.Get(),0,0,0,0,item.geometry.indices.Get(),0,&box);}
            if(!item.modelKnown){item.model=staging(64);if(!item.model)continue;const D3D11_BOX box{model.first*16,0,0,model.first*16+64,1,1};c->CopySubresourceRegion(item.model.Get(),0,0,0,0,model.captured,0,&box);}
            if(!item.projectionKnown){item.projection=staging(64);if(!item.projection)continue;const D3D11_BOX box{UINT(projectionOffset),0,0,UINT(projectionOffset+64),1,1};c->CopySubresourceRegion(item.projection.Get(),0,0,0,0,projectionBuffer,0,&box);}
            nearOverlayRejections[&draw]="PENDING_PLANE_PROOF";nearOverlays.push_back(std::move(item));
        }
    }
    void resolve_near_overlays(ID3D11DeviceContext* c,const gfd::Rows* mainView){
        for(auto& item:nearOverlays){
            auto read=[&](ID3D11Buffer* buffer,gfd::Rows& rows){D3D11_MAPPED_SUBRESOURCE mapped{};if(c->Map(buffer,0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped)!=S_OK)return false;memcpy(rows.data(),mapped.pData,64);c->Unmap(buffer,0);return true;};
            if(!item.modelKnown&&!read(item.model.Get(),item.modelBytes)){nearOverlayRejections[item.draw.get()]="MODEL_READBACK_UNAVAILABLE";continue;}
            if(!item.projectionKnown&&!read(item.projection.Get(),item.projectionBytes)){nearOverlayRejections[item.draw.get()]="CLIP_READBACK_UNAVAILABLE";continue;}

            bool canvasCamera=item.matrixOnly;
            if(item.camera)for(const auto& camera:cameras)if(camera.override.Get()==item.camera&&camera.decoded){canvasCamera=false;if(mainView)for(size_t i=0;i<16;++i)canvasCamera|=std::abs(camera.math.view[i]-(*mainView)[i])>=.001f;break;}
            if(!canvasCamera&&!item.nearCapable){nearOverlayRejections[item.draw.get()]="NO_UI_CAMERA_CONTRACT";continue;}
            const float maximumDepth=canvasCamera?1.f:.2f;Extent proofCanvas{};if(canvasCamera){ComPtr<ID3D11Texture2D> canvas;if(finalColor&&SUCCEEDED(finalColor.As(&canvas))){D3D11_TEXTURE2D_DESC d{};canvas->GetDesc(&d);proofCanvas={d.Width,d.Height};}}
            const auto clip=gfd::multiply(item.projectionBytes,item.modelBytes);if(!near_overlay_candidate(clip,maximumDepth)){nearOverlayRejections[item.draw.get()]="CAMERA_PARALLEL_UNPROVEN";continue;}
            D3D11_MAPPED_SUBRESOURCE mapped{};if(c->Map(item.vertices.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped)!=S_OK){nearOverlayRejections[item.draw.get()]="VERTEX_READBACK_UNAVAILABLE";continue;}D3D11_BUFFER_DESC desc{};item.vertices->GetDesc(&desc);
            const auto& args=item.geometry.args;const std::span<const unsigned char> vertices{static_cast<const unsigned char*>(mapped.pData),desc.ByteWidth};bool overlay{};
            if(item.indices){D3D11_MAPPED_SUBRESOURCE indices{};if(c->Map(item.indices.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&indices)==S_OK){D3D11_BUFFER_DESC d{};item.indices->GetDesc(&d);const UINT width=item.geometry.indexFormat==DXGI_FORMAT_R16_UINT?2:4;const bool strip=item.geometry.topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP||item.geometry.topology==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;overlay=near_overlay_indexed_geometry(clip,vertices,item.geometry.stride,item.geometry.offset,{static_cast<const unsigned char*>(indices.pData),d.ByteWidth},width,args.count,args.baseVertex,strip,maximumDepth,proofCanvas);c->Unmap(item.indices.Get(),0);}}
            else overlay=near_overlay_geometry(clip,vertices,item.geometry.stride,item.geometry.offset,args.count,args.start,maximumDepth,proofCanvas);
            c->Unmap(item.vertices.Get(),0);
            if(overlay){nearOverlayDraws.insert(item.draw.get());nearOverlayRejections.erase(item.draw.get());}else nearOverlayRejections[item.draw.get()]="REFERENCED_VERTEX_PLANE_UNPROVEN";
        }
        nearOverlays.clear();
    }
};
FrameReplay::FrameReplay(ID3D11DeviceContext* c,Config config):state_(std::make_unique<State>(c,config)){}
FrameReplay::~FrameReplay(){if(state_)DrawSnapshot::finish_capture_metadata(state_->captureMetadata.get());if(state_&&((!state_->ready&&(!state_->seeds.empty()||state_->prefixGeometrySubmitted))||state_->eyePending))state_.release();}
bool FrameReplay::notify_external_write(ID3D11Resource* resource,bool invalidate){
    auto& s=*state_;s.recording();if(!resource||!s.models.contains(resource))return false;++s.stats.foreignWrites;
    if(invalidate){require(s.versions[resource]!=UINT64_MAX,"external resource version overflow");++s.versions[resource];s.pendingCpu.erase(resource);s.cpuVersions.erase(resource);++s.stats.foreignInvalidations;}return true;
}
bool FrameReplay::redundant_cpu_update(ID3D11Resource* resource,UINT sub,const D3D11_BOX* box,const void* data){
    auto& s=*state_;if(!s.config.deduplicateNativeUpdates||s.sealed||s.cancelled||!resource||sub||box||!data)return false;
    const auto found=s.cpuVersions.find(resource);if(found==s.cpuVersions.end()||!found->second.bytes||!found->second.shareable)return false;
    const auto version=s.versions.find(resource);if(version==s.versions.end()||version->second!=found->second.version)return false;
    const auto& captured=*found->second.bytes;if(!equal_cpu_bytes(data,captured.data(),captured.size()))return false;
    ++s.stats.nativeUpdatesSkipped;s.stats.nativeUpdateBytesSaved+=captured.size();return true;
}
void FrameReplay::flush_geometry_snapshots(){auto& s=*state_;s.recording();s.flush_geometry();}
void FrameReplay::before_geometry_map(ID3D11Resource* r,UINT sub,D3D11_MAP type){auto& s=*state_;if(s.config.preserveNoOverwriteGeometry&&r&&!sub&&type!=D3D11_MAP_WRITE_NO_OVERWRITE)s.flush_geometry(r);}
void FrameReplay::observe_geometry_map(ID3D11Resource* r,UINT sub,D3D11_MAP type,HRESULT result){
    auto& s=*state_;if(!s.config.preserveNoOverwriteGeometry||!r||sub)return;s.noOverwriteGeometry.erase(r);
    if(FAILED(result))return;ComPtr<ID3D11Buffer> buffer;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&buffer))))return;const auto desc=s.model(r).buffer();
    if(desc.Usage!=D3D11_USAGE_DYNAMIC||desc.CPUAccessFlags!=D3D11_CPU_ACCESS_WRITE||!desc.BindFlags||(desc.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER))||desc.MiscFlags||desc.StructureByteStride)return;
    if(type==D3D11_MAP_WRITE_NO_OVERWRITE)s.noOverwriteGeometry.insert(r);else if(type==D3D11_MAP_WRITE_DISCARD)++s.stats.geometryDiscardWrites;
}
void FrameReplay::observe_mapped_constant(ID3D11Resource* r,UINT sub,D3D11_MAP type,const D3D11_MAPPED_SUBRESOURCE* map,HRESULT result){
    auto& s=*state_;if(!s.config.mappedConstantByteLimit||!r||sub)return;s.mappedConstants.erase(r);
    if(FAILED(result)||!map||!map->pData||(type!=D3D11_MAP_WRITE_DISCARD&&type!=D3D11_MAP_WRITE_NO_OVERWRITE))return;
    ComPtr<ID3D11Buffer> buffer;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&buffer))))return;const auto desc=s.model(r).buffer();
    if(desc.Usage!=D3D11_USAGE_DYNAMIC||desc.BindFlags!=D3D11_BIND_CONSTANT_BUFFER||desc.CPUAccessFlags!=D3D11_CPU_ACCESS_WRITE||desc.MiscFlags||desc.StructureByteStride||!desc.ByteWidth||desc.ByteWidth>s.config.mappedConstantByteLimit||desc.ByteWidth%16)return;
    s.mappedConstants.emplace(r,State::PendingMap{map->pData,desc.ByteWidth});
}
void FrameReplay::snapshot_before_unmap(ID3D11Resource* r,UINT sub){
    auto& s=*state_;if(sub)return;auto found=s.mappedConstants.find(r);if(found==s.mappedConstants.end())return;const auto map=found->second;s.mappedConstants.erase(found);
    const auto used=std::max(s.cpuCapturedBytes,s.stats.cpuArenaDataBytes);if(used>s.config.budgetBytes/2||map.size>s.config.budgetBytes/2-used)return;
    ++s.stats.cpuUpdateCandidates;auto bytes=s.cpu_storage(map.size);if(!copy_cpu_bytes(bytes->data(),map.bytes,map.size))return;
    auto [entry,inserted]=s.pendingCpu.try_emplace(r);entry->second.source=s.source_ref(r);entry->second.bytes=std::move(bytes);entry->second.shareable=true;entry->second.observedPointer=nullptr;
    ++s.stats.cpuUpdatesCaptured;s.cpuCapturedBytes+=map.size;
}
void FrameReplay::prepare_cpu_update(ID3D11Resource* r,UINT sub,const D3D11_BOX* box,const void* bytes){
    auto& s=*state_;s.recording();if(!r)return;s.flush_geometry(r);if(s.config.stableCpuMetadata){if(auto old=s.pendingCpu.find(r);old!=s.pendingCpu.end()){old->second.bytes.reset();old->second.shareable=false;}}else s.pendingCpu.erase(r);if(sub||box||!bytes)return;
    D3D11_BUFFER_DESC desc{};if(auto known=s.models.find(r);known!=s.models.end()){if(known->second.type()!=D3D11_RESOURCE_DIMENSION_BUFFER)return;desc=known->second.buffer();}else{ComPtr<ID3D11Buffer> buffer;if(FAILED(r->QueryInterface(IID_PPV_ARGS(&buffer))))return;desc=s.model(r).buffer();}
    const bool constant=desc.BindFlags==D3D11_BIND_CONSTANT_BUFFER&&desc.ByteWidth%16==0;
    const bool quadIndices=(s.config.discardFullOutputs||s.config.enableLateUiCompositeProof||s.config.nativeUiScreenImages)&&desc.BindFlags==D3D11_BIND_INDEX_BUFFER&&!desc.MiscFlags&&!desc.StructureByteStride;
    const auto cpuUsed=std::max(s.cpuCapturedBytes,s.stats.cpuArenaDataBytes);if(desc.Usage!=D3D11_USAGE_DEFAULT||(!constant&&!quadIndices)||!desc.ByteWidth||cpuUsed>s.config.budgetBytes/2||desc.ByteWidth>s.config.budgetBytes/2-cpuUsed)return;
    ++s.stats.cpuUpdateCandidates;const bool shareable=!desc.MiscFlags&&!desc.StructureByteStride&&!desc.CPUAccessFlags;State::CpuBytes captured;

    if(s.config.packPixelConstants&&s.config.deduplicateCpuUploads&&shareable){uint64_t key{};if(!cpu_content_key(bytes,desc.ByteWidth,key))return;if(auto candidates=s.cpuSnapshotContent.find(key);candidates!=s.cpuSnapshotContent.end())for(const auto& previous:candidates->second)if(previous->size()==desc.ByteWidth&&equal_cpu_bytes(bytes,previous->data(),desc.ByteWidth)){captured=previous;++s.stats.cpuSnapshotReuses;break;}}
    if(!captured&&s.config.deduplicateCpuUploads&&shareable){uint64_t key{};if(!cpu_content_key(bytes,desc.ByteWidth,key))return;if(auto candidates=s.cpuContent.find(key);candidates!=s.cpuContent.end())for(const auto& candidate:candidates->second)if(candidate.bytes->size()==desc.ByteWidth&&equal_cpu_bytes(bytes,candidate.bytes->data(),desc.ByteWidth)){captured=candidate.bytes;++s.stats.cpuSnapshotReuses;break;}}
    if(!captured){auto copy=s.cpu_storage(desc.ByteWidth);if(!copy_cpu_bytes(copy->data(),bytes,copy->size()))return;captured=std::move(copy);}
    if(s.config.packPixelConstants&&s.config.deduplicateCpuUploads&&shareable){uint64_t key{};if(cpu_content_key(captured->data(),captured->size(),key)){auto& candidates=s.cpuSnapshotContent[key];if(candidates.size()<16&&std::find(candidates.begin(),candidates.end(),captured)==candidates.end())candidates.push_back(captured);}}
    ++s.stats.cpuUpdatesCaptured;s.cpuCapturedBytes+=captured->size();
    if(s.config.stableCpuMetadata){auto [entry,inserted]=s.pendingCpu.try_emplace(r);if(inserted)entry->second.source=s.source_ref(r);else ++s.stats.cpuMetadataReuses;entry->second.bytes=std::move(captured);entry->second.shareable=shareable;entry->second.observedPointer=s.config.verifyCpuUpdates?bytes:nullptr;}
    else s.pendingCpu.emplace(r,State::CpuVersion{s.source_ref(r),0,std::move(captured),shareable,s.config.verifyCpuUpdates?bytes:nullptr});
}
void FrameReplay::cpu_write(ID3D11Resource* r){
    auto& s=*state_;s.recording();require(r!=nullptr,"frame CPU resource");

    if(s.noOverwriteGeometry.erase(r)&&!s.gpuBuffers.contains(r)&&s.geometryEpochs.contains(r)){++s.stats.noOverwriteGeometryWrites;return;}
if(s.config.verifyCpuUpdates){if(auto pending=s.pendingCpu.find(r);pending!=s.pendingCpu.end()){if(pending->second.bytes&&pending->second.observedPointer&&!equal_cpu_bytes(pending->second.observedPointer,pending->second.bytes->data(),pending->second.bytes->size())){++s.stats.cpuUpdateMutations;s.pendingCpu.erase(pending);}else pending->second.observedPointer=nullptr;}}require(s.versions[r]!=UINT64_MAX,"frame version overflow");const auto version=++s.versions[r];
    if(s.config.stableCpuMetadata){
        if(auto previous=s.cpuVersions.find(r);previous!=s.cpuVersions.end()){previous->second.bytes.reset();previous->second.shareable=false;}
        if(auto pending=s.pendingCpu.find(r);pending!=s.pendingCpu.end()&&pending->second.bytes){auto [entry,inserted]=s.cpuVersions.try_emplace(r);if(inserted)entry->second.source=s.source_ref(r);else ++s.stats.cpuMetadataReuses;entry->second.version=version;entry->second.bytes=std::move(pending->second.bytes);entry->second.shareable=std::exchange(pending->second.shareable,false);}
    }else{s.cpuVersions.erase(r);if(auto pending=s.pendingCpu.find(r);pending!=s.pendingCpu.end()){auto captured=std::move(pending->second);captured.version=version;s.cpuVersions.emplace(r,std::move(captured));s.pendingCpu.erase(pending);}}
    if(s.textures.contains(r)||s.gpuBuffers.contains(r))s.route(r,false);
}
DrawSnapshot::BoundShaders FrameReplay::bound_shaders(){return DrawSnapshot::bound_shaders(state_->source.Get(),state_->captureMetadata.get());}
void FrameReplay::draw(DrawSnapshot::Args args,std::span<const unsigned char> vs,std::span<const unsigned char> ps,DrawSnapshot::BoundShaders* bindings){
    auto& s=*state_;s.recording();require(s.drawCount<s.config.maxDraws,"frame draw budget");auto local=bindings?DrawSnapshot::BoundShaders{}:bound_shaders();auto* bound=bindings?bindings:&local;require(bound->context==s.source.Get(),"frame shader capture context mismatch");auto* vertex=bound->vertex.Get();auto& vertexInfo=s.shader(vertex,vs,true);const auto* pixelShaderInfo=bound->pixel?&s.shader(bound->pixel.Get(),ps,false):nullptr;const auto* pixelInfo=pixelShaderInfo?&pixelShaderInfo->bindings:nullptr;auto draw=s.config.arenaDrawHandles?DrawSnapshot::make(s.config.arenaDrawStorage?s.drawStorage:nullptr):std::make_shared<DrawSnapshot>(s.config.arenaDrawStorage?s.drawStorage:nullptr);{PerfScope elapsed(s.stats.snapshotUs,"Capture draw state");draw->before(s.source.Get(),args,vs,ps,s.config.budgetBytes,DrawSnapshot::Mode::FramePipeline,{&s,&State::routing,&State::routing_view,&State::routing_range,&State::routing_indices,&State::routing_buffer,&State::routing_layout,s.captureMetadata.get(),&State::routing_pixel_constant,s.config.trimInactiveOutputs,s.config.packVertexConstants,vertexInfo.camera?vertexInfo.camera->slot:UINT32_MAX,s.config.borrowDrawResources&&bool(s.config.pool),s.config.boundConstantRanges,(s.config.discardFullOutputs||s.config.enableLateUiCompositeProof||s.config.nativeUiScreenImages)&&vertexInfo.fullscreenQuad,pixelShaderInfo?(s.config.proveConditionalOutputs?&pixelShaderInfo->conditionalMasks:&pixelShaderInfo->overwriteMasks):nullptr,s.config.discardFullOutputs?&State::routing_discard:nullptr,(s.config.discardFullOutputs||s.config.enableLateUiCompositeProof||s.config.nativeUiScreenImages)?&State::routing_quad:nullptr,s.config.fullGeometryCopies,s.config.legacyFullConstants,s.config.borrowDrawViews,s.config.cacheTextureRoutes?&State::routing_texture_srv:nullptr},&vertexInfo.bindings,pixelInfo,bound);}if(s.config.borrowDrawResources&&s.config.pool)++s.stats.borrowedDraws;{PerfScope elapsed(s.stats.uiUs,"Capture HUD projection");s.ui->track(s.source.Get(),vs,*draw,vertex,false,false,ps);if(s.config.connectedUiProjection)s.observe_affine_clip(*draw,!vertexInfo.camera);}s.observe_screen_images(draw);s.camera(*draw,vertexInfo.camera,args.count);if(vertexInfo.deferredVertex)s.light(draw,vs,ps);if((s.config.uiFilterVerifier&&s.config.uiFilterVerifier(vs,ps))||(vertexInfo.nativeUiFilter&&pixelShaderInfo&&pixelShaderInfo->nativeUiFilter)){s.uiFilterDraws.insert(draw.get());if(s.config.uiFilterAudit&&!s.uiFilterNativeProof[0]){if(s.config.presentationFailure)s.config.presentationFailure(*draw,"NATIVE_FXAA_SOURCE_PROOF");const auto n=draw->native_state();std::array<ID3D11Resource*,2> sources{n.color,draw->pixel_resource(0)};for(UINT i=0;i<2;++i){if(!sources[i])break;ComPtr<ID3D11Texture2D> image;check(sources[i]->QueryInterface(IID_PPV_ARGS(&image)),"UI filter proof native texture");D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);auto landing=s.allocate_texture(d,s.used,s.config.budgetBytes),frozen=s.allocate_texture(d,s.used,s.config.budgetBytes);s.source->CopyResource(landing.Get(),sources[i]);s.seeds.push_back({landing,frozen});check(frozen.As(&s.uiFilterNativeProof[i]),"UI filter proof type");}}}if(native_ui_mask_code(vs,ps))s.uiMaskDraws.insert(draw.get());if(s.config.captureEndpointInputs&&vertexInfo.motionPixel)s.capture_endpoint_vertices(*draw);s.record({},{},draw,nullptr,vertexInfo.motionPixel.Get());if(s.config.retainReference&&s.config.auditDrawTiles)s.tilePending=draw;
    if(auto color=draw->native_state().color;color&&color!=s.finalColor.Get())s.finalColor=color;++s.drawCount;

#ifdef P5R_FRAME_GPU_PHASE_AUDIT
    if(s.nativeAudit){const auto state=draw->native_state();D3D11_TEXTURE2D_DESC target{};if(state.color){ComPtr<ID3D11Texture2D> image;if(SUCCEEDED(state.color->QueryInterface(IID_PPV_ARGS(&image))))image->GetDesc(&target);}else if(state.depthResource){ComPtr<ID3D11Texture2D> image;if(SUCCEEDED(state.depthResource->QueryInterface(IID_PPV_ARGS(&image))))image->GetDesc(&target);}char label[192]{};sprintf_s(label,"native_draw_%ux%u_fmt%u_vs%llx_ps%llx",target.Width,target.Height,unsigned(target.Format),static_cast<unsigned long long>(gpu_phase::hash(vs)),static_cast<unsigned long long>(gpu_phase::hash(ps)));s.nativeAudit->mark(s.source.Get(),label);}
#endif
}
void FrameReplay::after_draw(){
    auto& s=*state_;if(!s.config.retainReference||!s.config.auditDrawTiles||!s.tilePending)return;s.recording();auto draw=std::exchange(s.tilePending,{});if(s.drawCount<s.config.drawTileBegin||s.drawCount>s.config.drawTileEnd||s.drawCount%std::max(1u,s.config.drawTileStride))return;const auto native=draw->native_state();const auto colors=draw->native_colors();
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;s.source->VSGetShader(&vs,nullptr,nullptr);s.source->PSGetShader(&ps,nullptr,nullptr);s.tileShaderChanges+=vs.Get()!=native.vertex||ps.Get()!=native.pixel;
    if(s.config.auditConstantInputs&&s.config.drawTileMode==3){
        ComPtr<ID3D11DeviceContext1> extended;check(s.source.As(&extended),"Constant audit context");
        for(UINT stage=0;stage<2;++stage){ID3D11Buffer* raw[14]{};UINT first[14]{},count[14]{};if(stage)extended->PSGetConstantBuffers1(0,14,raw,first,count);else extended->VSGetConstantBuffers1(0,14,raw,first,count);std::array<ComPtr<ID3D11Buffer>,14> current;for(UINT slot=0;slot<14;++slot)current[slot].Attach(raw[slot]);
            for(UINT slot=0;slot<14;++slot){const auto binding=stage?draw->pixel_constant(slot):draw->vertex_constant(slot);if(!binding.original||!binding.captured)continue;s.constantBindingChanges+=binding.original!=current[slot].Get()||binding.first!=first[slot]||binding.count!=count[slot];D3D11_BUFFER_DESC original{},captured{};binding.original->GetDesc(&original);binding.captured->GetDesc(&captured);if(original.ByteWidth!=captured.ByteWidth)continue;
                State::ConstantInput input;input.ordinal=s.drawCount;input.stage=stage;input.slot=slot;input.landing=s.allocate(binding.original,false);input.expected=s.allocate(binding.original);input.actual=s.allocate(binding.original);s.source->CopyResource(input.landing.Get(),binding.original);s.shadow->CopyResource(input.actual.Get(),binding.captured);s.constantInputs.push_back(std::move(input));
            }
        }
    }
    ID3D11RenderTargetView* rawViews[8]{};s.source->OMGetRenderTargets(8,rawViews,nullptr);std::array<ComPtr<ID3D11RenderTargetView>,8> currentViews;for(UINT slot=0;slot<8;++slot)currentViews[slot].Attach(rawViews[slot]);
    for(UINT slot=0;slot<8;++slot){
        if(!colors[slot])continue;ComPtr<ID3D11Resource> current;if(currentViews[slot])currentViews[slot]->GetResource(&current);s.tileTargetChanges+=current.Get()!=colors[slot];
        ComPtr<ID3D11Texture2D> image;if(FAILED(colors[slot]->QueryInterface(IID_PPV_ARGS(&image))))continue;D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);const auto view=draw->color_target_desc(slot);if(desc.ArraySize!=1||desc.SampleDesc.Count!=1||view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||view.Texture2D.MipSlice!=0||!snapshot_pixel_bytes(view.Format))continue;
    State::DrawTile tile;tile.ordinal=s.drawCount;tile.target=slot;tile.x=desc.Width>128?desc.Width-128:0;tile.y=desc.Height>256?desc.Height-256:0;tile.format=view.Format;tile.draw=draw;const D3D11_BOX box{tile.x,tile.y,0,desc.Width,desc.Height,1};desc.Width-=tile.x;desc.Height-=tile.y;desc.MipLevels=desc.ArraySize=1;desc.MiscFlags=desc.CPUAccessFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;desc.Format=view.Format;desc.BindFlags=0;
    const auto before=s.used;ComPtr<ID3D11Resource> landing;FrameResourcePool::ReturnToken token;++s.stats.textures;
    if(s.config.pool){bool reused{};landing=s.config.pool->acquire_snapshot_texture(desc,s.used,s.config.budgetBytes,reused,&token);s.stats.allocationReuses+=reused;s.stats.allocations+=!reused;}else{landing=snapshot_texture::clone(s.device.Get(),desc,s.used,s.config.budgetBytes);++s.stats.allocations;}
    check(landing.As(&tile.landing),"Draw tile landing");

    if(s.config.pool)s.landings.push_back({landing,s.used-before,std::move(token)});
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;auto expected=s.allocate_texture(desc,s.used,s.config.budgetBytes),actual=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(expected.As(&tile.expected),"Draw tile expected");check(actual.As(&tile.actual),"Draw tile actual");
    if(s.config.drawTileMode&1)s.source->CopySubresourceRegion(tile.landing.Get(),0,0,0,0,image.Get(),0,&box);s.shadow->ClearState();if(s.config.drawTileMode&2)s.shadow->CopySubresourceRegion(tile.actual.Get(),0,0,0,0,tile.draw->captured_color_resource(slot),0,&box);s.drawTiles.push_back(std::move(tile));
    }
}
FrameReplay::DrawTileAudit FrameReplay::compare_draw_tiles(ID3D11DeviceContext* c){
    auto& s=*state_;require(s.ready&&!s.cancelled&&s.config.retainReference&&s.owner==GetCurrentThreadId(),"Draw tile reference ownership");DrawTileAudit result;result.changedShaders=s.tileShaderChanges;result.changedTargets=s.tileTargetChanges;if(s.config.drawTileMode!=3)return result;
    for(const auto& tile:s.drawTiles){++result.checked;D3D11_TEXTURE2D_DESC desc{};tile.actual->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=desc.MiscFlags=0;ComPtr<ID3D11Texture2D> a,b;check(s.device->CreateTexture2D(&desc,nullptr,&a),"Draw tile staging");check(s.device->CreateTexture2D(&desc,nullptr,&b),"Draw tile reference staging");c->CopyResource(a.Get(),tile.actual.Get());c->CopyResource(b.Get(),tile.expected.Get());D3D11_MAPPED_SUBRESOURCE ma{},mb{};check(c->Map(a.Get(),0,D3D11_MAP_READ,0,&ma),"Draw tile map");const auto hr=c->Map(b.Get(),0,D3D11_MAP_READ,0,&mb);if(FAILED(hr)){c->Unmap(a.Get(),0);check(hr,"Draw tile expected map");}const UINT bytes=snapshot_pixel_bytes(desc.Format);
        for(UINT y=0;y<desc.Height;++y)for(UINT x=0;x<desc.Width;++x){const auto actual=static_cast<const unsigned char*>(ma.pData)+size_t(y)*ma.RowPitch+x*bytes,expected=static_cast<const unsigned char*>(mb.pData)+size_t(y)*mb.RowPitch+x*bytes;if(memcmp(actual,expected,bytes)){++result.different;result.outsideTolerance+=!display_color_error(actual,expected,desc.Format,bytes).bounded;}}c->Unmap(a.Get(),0);c->Unmap(b.Get(),0);
        if(result.different){result.firstDraw=tile.ordinal;result.firstTarget=tile.target;result.x=tile.x;result.y=tile.y;result.width=desc.Width;result.height=desc.Height;result.format=tile.format;result.actual=tile.actual;result.expected=tile.expected;if(s.config.presentationFailure)s.config.presentationFailure(*tile.draw,("DRAW_TILE_FIRST_"+std::to_string(tile.ordinal)).c_str());break;}
    }return result;
}
FrameReplay::ConstantAudit FrameReplay::compare_constant_inputs(ID3D11DeviceContext* c){
    auto& s=*state_;require(s.ready&&!s.cancelled&&s.config.retainReference&&s.owner==GetCurrentThreadId(),"Constant input reference ownership");ConstantAudit result;result.changedBindings=s.constantBindingChanges;
    for(const auto& input:s.constantInputs){++result.checked;ComPtr<ID3D11Buffer> actual;check(input.actual.As(&actual),"Constant input buffer");D3D11_BUFFER_DESC desc{};actual->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;ComPtr<ID3D11Buffer> a,b;check(s.device->CreateBuffer(&desc,nullptr,&a),"Constant audit staging");check(s.device->CreateBuffer(&desc,nullptr,&b),"Constant audit expected staging");c->CopyResource(a.Get(),input.actual.Get());c->CopyResource(b.Get(),input.expected.Get());D3D11_MAPPED_SUBRESOURCE ma{},mb{};check(c->Map(a.Get(),0,D3D11_MAP_READ,0,&ma),"Constant audit map");const auto hr=c->Map(b.Get(),0,D3D11_MAP_READ,0,&mb);if(FAILED(hr)){c->Unmap(a.Get(),0);check(hr,"Constant audit expected map");}
        for(UINT byte=0;byte<desc.ByteWidth;++byte){const auto x=static_cast<const unsigned char*>(ma.pData)[byte],y=static_cast<const unsigned char*>(mb.pData)[byte];if(x!=y){if(!result.differentBytes){result.firstDraw=input.ordinal;result.firstStage=input.stage;result.firstSlot=input.slot;result.firstByte=byte;result.actual=x;result.expected=y;}++result.differentBytes;}}c->Unmap(a.Get(),0);c->Unmap(b.Get(),0);if(result.differentBytes)break;
    }return result;
}
void FrameReplay::clear(ID3D11RenderTargetView* view,const float color[4]){auto& s=*state_;s.recording();auto target=s.rtv(view);const std::array<float,4> values{color[0],color[1],color[2],color[3]};s.record([owner=&s,target,values](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();c->ClearRenderTargetView(static_cast<ID3D11RenderTargetView*>(owner->canvas_view(target.Get())),values.data());},{{},{s.original(target.Get()).Get()},false,true});s.operations.back().initializesColor=true;++s.clearCount;}
void FrameReplay::clear(ID3D11DepthStencilView* view,UINT flags,float depth,UINT8 stencil){auto& s=*state_;s.recording();auto target=s.dsv(view,flags);auto original=s.original(view);auto ui=s.ui.get();s.record([owner=&s,target,original,ui,flags,depth,stencil](ID3D11DeviceContext* c,ID3D11Resource* uiTarget){c->ClearState();c->ClearDepthStencilView(static_cast<ID3D11DepthStencilView*>(owner->canvas_view(target.Get())),flags,depth,stencil);ui->mirror_clear(c,original.Get(),flags,depth,stencil,uiTarget);},{{},{s.original(target.Get()).Get()},false,true},{},original.Get());s.operations.back().clearFlags=flags;++s.clearCount;}
void FrameReplay::clear(ID3D11UnorderedAccessView* view,const UINT values[4]){auto& s=*state_;s.recording();auto target=s.uav(view);const std::array<UINT,4> data{values[0],values[1],values[2],values[3]};s.record([owner=&s,target,data](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();c->ClearUnorderedAccessViewUint(static_cast<ID3D11UnorderedAccessView*>(owner->canvas_view(target.Get())),data.data());},{{},{s.original(target.Get()).Get()},false,true});++s.clearCount;}
void FrameReplay::clear(ID3D11UnorderedAccessView* view,const float values[4]){auto& s=*state_;s.recording();auto target=s.uav(view);const std::array<float,4> data{values[0],values[1],values[2],values[3]};s.record([owner=&s,target,data](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();c->ClearUnorderedAccessViewFloat(static_cast<ID3D11UnorderedAccessView*>(owner->canvas_view(target.Get())),data.data());},{{},{s.original(target.Get()).Get()},false,true});++s.clearCount;}
void FrameReplay::copy(ID3D11Resource* destination,ID3D11Resource* source){
    auto& s=*state_;s.recording();
    ComPtr<ID3D11Resource> input=s.route(source,false),output=s.route(destination,true,true);s.initial_copy(output,input);s.operations.back().copyNativeSource=source;s.operations.back().copyNativeTarget=destination;s.remember_screen_image(destination,source,s.operations.size()-1);++s.copyCount;
}
void FrameReplay::copy_region(ID3D11Resource* destination,UINT sub,UINT x,UINT y,UINT z,ID3D11Resource* source,UINT sourceSub,const D3D11_BOX* box){
    auto& s=*state_;s.recording();

    ComPtr<ID3D11Resource> input;ComPtr<ID3D11Buffer> sourceBuffer;if(box&&sourceSub==0&&box->top==0&&box->bottom==1&&box->front==0&&box->back==1&&box->left<box->right&&SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&sourceBuffer)))){D3D11_BUFFER_DESC desc{};sourceBuffer->GetDesc(&desc);if(box->right<=desc.ByteWidth){

        const bool coalesce=s.config.coalesceStagingCopies&&desc.Usage==D3D11_USAGE_STAGING&&desc.CPUAccessFlags==D3D11_CPU_ACCESS_WRITE&&!desc.BindFlags&&!desc.MiscFlags&&!desc.StructureByteStride;
        if(coalesce){input=s.route(source,false);++s.stats.coalescedStagingReaders;}
        else input=s.route(source,false,false,box->left&~3u,UINT(std::min<uint64_t>(desc.ByteWidth,(uint64_t(box->right)+3)&~3ull)));
    }}
    if(!input)input=s.route(source,false);ComPtr<ID3D11Resource> output=s.route(destination,true);const std::optional<D3D11_BOX> region=box?std::optional<D3D11_BOX>(*box):std::nullopt;s.record([owner=&s,input,output,sub,x,y,z,sourceSub,region](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();auto a=owner->canvas_resource(output.Get()),b=owner->canvas_resource(input.Get());auto box=region;UINT dx=x,dy=y;if(a!=output.Get()||b!=input.Get()){require(a!=output.Get()&&b!=input.Get()&&!sub&&!sourceSub&&!z,"UI partial copy canvas endpoints");const auto from=owner->canvasExtent,to=owner->config.presentationExtent;auto sx=[&](UINT v){return UINT(uint64_t(v)*to.width/from.width);};auto sy=[&](UINT v){return UINT(uint64_t(v)*to.height/from.height);};dx=sx(x);dy=sy(y);if(box){box->left=sx(box->left);box->right=sx(box->right);box->top=sy(box->top);box->bottom=sy(box->bottom);}}c->CopySubresourceRegion(a,sub,dx,dy,z,b,sourceSub,box?&*box:nullptr);},{{input.Get()},{output.Get()},false,true});++s.copyCount;
    if(!sub&&!sourceSub&&!x&&!y&&!z){ComPtr<ID3D11Texture2D> a,b;if(SUCCEEDED(output.As(&a))&&SUCCEEDED(input.As(&b))){D3D11_TEXTURE2D_DESC dst{},src{};a->GetDesc(&dst);b->GetDesc(&src);const bool whole=!box||(box->left==0&&box->top==0&&box->front==0&&box->right==src.Width&&box->bottom==src.Height&&box->back==1);if(whole&&dst.Width==src.Width&&dst.Height==src.Height&&dst.MipLevels==1&&src.MipLevels==1&&dst.ArraySize==1&&src.ArraySize==1){s.operations.back().copySource=input.Get();s.operations.back().copyTarget=output.Get();s.operations.back().copyNativeSource=source;s.operations.back().copyNativeTarget=destination;s.operations.back().call=[owner=&s,output,input](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();owner->canvas_copy(c,output.Get(),input.Get());};s.remember_screen_image(destination,source,s.operations.size()-1);}}}
}
void FrameReplay::generate_mips(ID3D11ShaderResourceView* view){auto& s=*state_;s.recording();auto r=s.original(view);D3D11_SHADER_RESOURCE_VIEW_DESC d{};view->GetDesc(&d);ComPtr<ID3D11ShaderResourceView> target;if(s.config.reuseCompatibleViews)check(s.view(view,s.route(r.Get(),true))->QueryInterface(IID_PPV_ARGS(&target)),"reuse mip SRV");else{++s.stats.viewCreations;check(s.device->CreateShaderResourceView(s.route(r.Get(),true),&d,&target),"frame mip view");}s.record([owner=&s,target](ID3D11DeviceContext* c,ID3D11Resource*){c->ClearState();c->GenerateMips(static_cast<ID3D11ShaderResourceView*>(owner->canvas_view(target.Get())));},{{s.original(target.Get()).Get()},{s.original(target.Get()).Get()},false,true});}
void FrameReplay::dispatch(UINT x,UINT y,UINT z,std::span<const unsigned char> code){
    auto& s=*state_;s.recording();require(x&&y&&z&&x<=65535&&y<=65535&&z<=65535,"frame dispatch bounds");ComPtr<ID3D11ComputeShader> cs;UINT classes{};s.source->CSGetShader(&cs,nullptr,&classes);require(cs&&classes==0,"frame CS linkage");const bool conservative=code.empty();require(!conservative||s.config.allowUnreflectedCompute,"unreflected compute disabled");
    ComPtr<ID3D11Predicate> predicate;BOOL predicateValue{};s.source->GetPredication(&predicate,&predicateValue);require(!predicate,"predicated compute");
    std::array<bool,14> constants{};std::array<bool,128> inputs{};std::array<bool,64> outputs{};
    if(conservative){constants.fill(true);inputs.fill(true);outputs.fill(true);}
    else{ComPtr<ID3D11ShaderReflection> reflection;check(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection)),"frame CS reflection");D3D11_SHADER_DESC shader{};check(reflection->GetDesc(&shader),"frame CS descriptor");require(shader.Version>>16==5,"compute shader stage");
for(UINT i=0;i<shader.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};check(reflection->GetResourceBindingDesc(i,&b),"CS binding");require(b.BindCount&&b.BindCount<=128,"CS binding count");
        if(b.Type==D3D_SIT_CBUFFER){require(b.BindPoint<14&&b.BindCount<=14-b.BindPoint,"CS CB slots");for(UINT n=0;n<b.BindCount;++n)constants[b.BindPoint+n]=true;}
        else if(b.Type==D3D_SIT_TEXTURE||b.Type==D3D_SIT_TBUFFER||b.Type==D3D_SIT_STRUCTURED||b.Type==D3D_SIT_BYTEADDRESS){require(b.BindPoint<128&&b.BindCount<=128-b.BindPoint,"CS SRV slots");for(UINT n=0;n<b.BindCount;++n)inputs[b.BindPoint+n]=true;}
        else if(b.Type==D3D_SIT_UAV_RWTYPED||b.Type==D3D_SIT_UAV_RWSTRUCTURED||b.Type==D3D_SIT_UAV_RWBYTEADDRESS){require(b.BindPoint<64&&b.BindCount<=64-b.BindPoint,"CS UAV slots");for(UINT n=0;n<b.BindCount;++n)outputs[b.BindPoint+n]=true;}
        else require(b.Type==D3D_SIT_SAMPLER,"CS append/counter/interface binding");
    }
    }
    ComPtr<ID3D11DeviceContext1> native,privateContext;check(s.source.As(&native),"CS source Context1");check(s.shadow.Get()->QueryInterface(IID_PPV_ARGS(&privateContext)),"CS private Context1");
    std::array<ComPtr<ID3D11Buffer>,14> cb;UINT first[14]{},count[14]{};ID3D11Buffer* rawCb[14]{};native->CSGetConstantBuffers1(0,14,rawCb,first,count);for(size_t i=0;i<14;++i)cb[i].Attach(rawCb[i]);
    ID3D11Buffer* routedCb[14]{};for(size_t i=0;i<14;++i)if(constants[i]){if(conservative&&!cb[i])continue;require(cb[i]!=nullptr,"missing CS constant");const auto span=s.config.boundConstantRanges?constant_buffer_copy_range(s.model(cb[i].Get()).buffer().ByteWidth,first[i],count[i]):BufferCopyRange{};routedCb[i]=static_cast<ID3D11Buffer*>(span.right?s.route(cb[i].Get(),false,false,span.left,span.right):s.route(cb[i].Get(),false));}
    ID3D11ShaderResourceView* rawSrv[128]{};s.source->CSGetShaderResources(0,128,rawSrv);std::array<ComPtr<ID3D11ShaderResourceView>,128> srv,routedSrv;ID3D11ShaderResourceView* boundSrv[128]{};
    for(size_t i=0;i<128;++i)srv[i].Attach(rawSrv[i]);for(size_t i=0;i<128;++i)if(inputs[i]&&srv[i]){auto r=s.original(srv[i].Get());D3D11_SHADER_RESOURCE_VIEW_DESC desc{};srv[i]->GetDesc(&desc);if(s.config.reuseCompatibleViews)check(s.view(srv[i].Get(),s.route(r.Get(),false))->QueryInterface(IID_PPV_ARGS(&routedSrv[i])),"reuse CS SRV");else{++s.stats.viewCreations;check(s.device->CreateShaderResourceView(s.route(r.Get(),false),&desc,&routedSrv[i]),"CS routed SRV");}boundSrv[i]=routedSrv[i].Get();}
    const UINT slots=s.device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64u:8u;ID3D11UnorderedAccessView* rawUav[64]{};s.source->CSGetUnorderedAccessViews(0,slots,rawUav);std::array<ComPtr<ID3D11UnorderedAccessView>,64> uav,routedUav;ID3D11UnorderedAccessView* boundUav[64]{};
    for(size_t i=0;i<slots;++i)uav[i].Attach(rawUav[i]);for(size_t i=0;i<64;++i)if(outputs[i]){if(conservative&&(i>=slots||!uav[i]))continue;require(i<slots&&uav[i]!=nullptr,"missing CS output");auto r=s.original(uav[i].Get());D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};uav[i]->GetDesc(&desc);require(desc.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER||!(desc.Buffer.Flags&(D3D11_BUFFER_UAV_FLAG_APPEND|D3D11_BUFFER_UAV_FLAG_COUNTER)),"hidden UAV counters");if(s.config.reuseCompatibleViews)check(s.view(uav[i].Get(),s.route(r.Get(),true))->QueryInterface(IID_PPV_ARGS(&routedUav[i])),"reuse CS UAV");else{++s.stats.viewCreations;check(s.device->CreateUnorderedAccessView(s.route(r.Get(),true),&desc,&routedUav[i]),"CS routed UAV");}boundUav[i]=routedUav[i].Get();}
    ID3D11SamplerState* rawSampler[16]{};s.source->CSGetSamplers(0,16,rawSampler);std::array<ComPtr<ID3D11SamplerState>,16> samplers;for(size_t i=0;i<16;++i)samplers[i].Attach(rawSampler[i]);
    std::array<ComPtr<ID3D11Buffer>,14> recordedCb;for(UINT i=0;i<14;++i)recordedCb[i]=routedCb[i];const auto recordedFirst=std::to_array(first),recordedCount=std::to_array(count);
    ReplayAccess computeAccess;computeAccess.known=true;for(auto& resource:recordedCb)if(resource)computeAccess.reads.push_back(resource.Get());for(auto& view:routedSrv)if(view)computeAccess.reads.push_back(s.original(view.Get()).Get());for(auto& view:routedUav)if(view){auto resource=s.original(view.Get());computeAccess.reads.push_back(resource.Get());computeAccess.writes.push_back(resource.Get());}
    s.record([owner=&s,cs,recordedCb,recordedFirst,recordedCount,routedSrv,routedUav,samplers,slots,x,y,z](ID3D11DeviceContext* c,ID3D11Resource*){
        ComPtr<ID3D11DeviceContext1> extended;check(c->QueryInterface(IID_PPV_ARGS(&extended)),"recorded CS Context1");ID3D11Buffer* constants[14]{};ID3D11ShaderResourceView* inputs[128]{};ID3D11UnorderedAccessView* outputs[64]{};ID3D11SamplerState* states[16]{};for(UINT i=0;i<14;++i)constants[i]=recordedCb[i].Get();for(UINT i=0;i<128;++i)inputs[i]=static_cast<ID3D11ShaderResourceView*>(owner->canvas_view(routedSrv[i].Get()));for(UINT i=0;i<slots;++i){outputs[i]=static_cast<ID3D11UnorderedAccessView*>(owner->canvas_view(routedUav[i].Get()));require(outputs[i]==routedUav[i].Get(),"UI compute canvas resize requires dispatch metadata");}for(UINT i=0;i<16;++i)states[i]=samplers[i].Get();c->ClearState();c->CSSetShader(cs.Get(),nullptr,0);extended->CSSetConstantBuffers1(0,14,constants,recordedFirst.data(),recordedCount.data());c->CSSetShaderResources(0,128,inputs);c->CSSetSamplers(0,16,states);c->CSSetUnorderedAccessViews(0,slots,outputs,nullptr);c->Dispatch(x,y,z);
    },std::move(computeAccess));++s.dispatchCount;

#ifdef P5R_FRAME_GPU_PHASE_AUDIT
    if(s.nativeAudit)s.nativeAudit->mark(s.source.Get(),"native_compute");
#endif
}
namespace {
std::vector<ReplayAccess> canonical_access(std::vector<ReplayAccess> access,std::vector<const void*>& inputs){
    std::unordered_map<const void*,ComPtr<IUnknown>> identities;
    auto canonical=[&](const void* token)->const void*{if(auto found=identities.find(token);found!=identities.end())return found->second.Get();ComPtr<IUnknown> identity;check(reinterpret_cast<IUnknown*>(const_cast<void*>(token))->QueryInterface(IID_PPV_ARGS(&identity)),"native invariant resource identity");return identities.emplace(token,std::move(identity)).first->second.Get();};
    for(auto& op:access){for(auto& token:op.reads)token=canonical(token);for(auto& token:op.writes)token=canonical(token);}for(auto& token:inputs)token=canonical(token);return access;
}
const void* resource_identity(IUnknown* resource){ComPtr<IUnknown> identity;check(resource->QueryInterface(IID_PPV_ARGS(&identity)),"native invariant identity");return identity.Get();}
}
void FrameReplay::seal(ID3D11CommandList* native){auto& s=*state_;require(s.geometryEpochs.empty(),"Flush geometry snapshots before native FinishCommandList");s.upload_pixel_pages();PerfScope elapsed(s.stats.sealUs,"Seal snapshot");s.recording();require(native&&s.drawCount,"frame empty recording");ComPtr<ID3D11Device> d;native->GetDevice(&d);require(d.Get()==s.device.Get(),"frame list device");for(auto& [_,texture]:s.textures)if(texture.written&&s.config.retainReference)texture.expected=s.allocate(texture.source.Get());if(s.config.retainReference){check(s.shadow.finish(&s.commands),"frame private finish");s.monoRecorded=true;}D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&q,&s.fence),"frame event");if(s.config.reuseNativeInvariants&&s.config.shareInvariantPasses){
    std::vector<ReplayAccess> access;std::vector<const void*> inputs,candidates;

    for(const auto& camera:s.cameras){bool sensitive=true;if(camera.cpuKnown){try{(void)gfd::decode(camera.layout,camera.bytes,camera.first);}catch(...){sensitive=false;}}if(sensitive)inputs.push_back(camera.override.Get());}
    for(const auto& op:s.operations){auto item=op.draw?op.draw->replay_access(s.finalColor.Get()):op.access;if(op.draw&&op.draw->native_state().color==s.finalColor.Get())item.eye=true;for(const auto& light:s.lights)if(light.draw==op.draw)item.eye=true;access.push_back(std::move(item));}
    access=canonical_access(std::move(access),inputs);
    for(const auto& [_,image]:s.textures)if(image.written&&s.config.nativeReuseTextures)candidates.push_back(resource_identity(image.working.Get()));
    for(const auto& [_,image]:s.gpuBuffers)if(image.written&&s.config.nativeReuseBuffers)candidates.push_back(resource_identity(image.working.Get()));
    const auto partition=partition_replay(access,inputs);const auto plan=native_reuse_plan(access,partition,candidates);
    if(s.config.retainReference&&s.config.nativeReuseAudit){auto audit=[&](const auto& images){for(const auto& [_,image]:images)if(image.written){const auto token=resource_identity(image.working.Get());UINT shared{},eye{},reads{};for(size_t i=0;i<access.size();++i){if(std::find(access[i].writes.begin(),access[i].writes.end(),token)!=access[i].writes.end())(partition[i]?eye:shared)++;if(partition[i]&&std::find(access[i].reads.begin(),access[i].reads.end(),token)!=access[i].reads.end())++reads;}s.config.nativeReuseAudit(image.source.Get(),shared,eye,reads);}};audit(s.textures);audit(s.gpuBuffers);}
    for(auto token:plan.copies){
        auto append=[&](const auto& images){for(const auto& [_,image]:images)if(resource_identity(image.working.Get())==token){s.nativeInvariants.push_back({image.source.Get(),image.working});if(s.config.retainReference){const bool capture=!image.expected;auto expected=image.expected?image.expected:s.allocate(image.source.Get());s.nativeReferences.push_back({image.source.Get(),expected,image.working,capture});}++s.stats.nativeInvariantCopies;const auto shape=FrameResourcePool::describe(image.source.Get());if(shape.type()==D3D11_RESOURCE_DIMENSION_BUFFER)s.stats.nativeInvariantBytes+=shape.buffer().ByteWidth;else{ComPtr<ID3D11Texture2D> texture;check(image.source.As(&texture),"native invariant texture");D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);s.stats.nativeInvariantBytes+=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(desc.Format);}return true;}return false;};
        if(!append(s.textures))append(s.gpuBuffers);
    }
}if(s.config.batchSnapshotCopies){s.promote(s.upload_context());++s.stats.promotionBatches;}if(s.cpuUploadContext){if(s.copyTimingInList){s.cpuUploadContext->End(s.gpuCopyEnd.Get());s.cpuUploadContext->End(s.gpuCopyFrequency.Get());}check(s.cpuUploadContext.finish(&s.cpuUploadCommands),"CPU upload and promotion command finish");}s.native=native;if(s.snapshotLease)check(s.snapshotLease->attach(native),"Native snapshot lease marker");if(s.config.pool&&!s.landings.empty())retire_landings_with_native_list(native,s.config.pool,std::move(s.landings));DrawSnapshot::finish_capture_metadata(s.captureMetadata.get());s.sealed=true;}
void FrameReplay::cancel(ID3D11CommandList* native){auto& s=*state_;require(native&&!s.submitted,"frame cancellation order");ComPtr<ID3D11Device> d;native->GetDevice(&d);require(d.Get()==s.device.Get(),"cancelled list device");ComPtr<ID3D11CommandList> discarded;check(s.shadow.finish(&discarded),"discard private recording");s.commands.Reset();D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&q,&s.fence),"cancel completion event");s.native=native;if(s.config.pool&&!s.landings.empty())retire_landings_with_native_list(native,s.config.pool,std::move(s.landings));DrawSnapshot::finish_capture_metadata(s.captureMetadata.get());s.sealed=true;s.cancelled=true;}
void FrameReplay::begin_source(ID3D11DeviceContext* c,ID3D11CommandList* list){auto& s=*state_;if(s.native.Get()!=list||s.submitted)return;if(s.config.inputCache){s.cacheValidated=true;if(!s.config.inputCache->valid(s.borrowedInputs))s.cancelled=true;}if(!s.cancelled&&!s.prefixGeometrySubmitted&&!s.prefixGeometry.empty()){
    for(const auto& [_,seed]:s.prefixGeometry)if(seed.lease&&(!s.config.inputCache||!s.config.inputCache->prefix_valid(*seed.lease)))s.cancelled=true;
}if(!s.cancelled&&!s.prefixGeometrySubmitted&&!s.prefixGeometry.empty()){
    for(const auto& [_,seed]:s.prefixGeometry){const D3D11_BOX box{seed.left,0,0,seed.right,1,1};c->CopySubresourceRegion(seed.frozen.Get(),0,seed.left,0,0,seed.source.Get(),0,&box);++s.stats.gpuBufferSeedCommands;s.stats.gpuBufferSeedBytes+=seed.right-seed.left;s.stats.rangeCopiedBytes+=seed.right-seed.left;}
    s.prefixGeometrySubmitted=true;
}if(!s.config.measureGpu||s.gpuStarted)return;require(s.sealed&&!s.submitted&&c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE,"source GPU timing owner");D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};check(s.device->CreateQuery(&desc,&s.gpuFrequency),"GPU frequency query");desc.Query=D3D11_QUERY_TIMESTAMP;check(s.device->CreateQuery(&desc,&s.gpuStart),"GPU source begin query");check(s.device->CreateQuery(&desc,&s.gpuNativeEnd),"GPU source end query");c->Begin(s.gpuFrequency.Get());c->End(s.gpuStart.Get());s.gpuStarted=true;}
FrameReplay::GpuTiming FrameReplay::gpu_timing(ID3D11DeviceContext* c)const{
    const auto& s=*state_;GpuTiming result;if(!s.gpuStarted||!s.submitted||!s.gpuCopyFrequency)return result;require(s.owner==GetCurrentThreadId(),"GPU timing owner");
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT nativeFrequency{},copyFrequency{};UINT64 begin{},nativeEnd{},copyBegin{},copyEnd{};
    auto ready=[&](ID3D11Query* query,void* bytes,UINT size){return c->GetData(query,bytes,size,D3D11_ASYNC_GETDATA_DONOTFLUSH)==S_OK;};
    if(!ready(s.gpuFrequency.Get(),&nativeFrequency,sizeof(nativeFrequency))||nativeFrequency.Disjoint||!nativeFrequency.Frequency||
       !ready(s.gpuCopyFrequency.Get(),&copyFrequency,sizeof(copyFrequency))||copyFrequency.Disjoint||!copyFrequency.Frequency||
       !ready(s.gpuStart.Get(),&begin,sizeof(begin))||!ready(s.gpuNativeEnd.Get(),&nativeEnd,sizeof(nativeEnd))||
       !ready(s.gpuCopyStart.Get(),&copyBegin,sizeof(copyBegin))||!ready(s.gpuCopyEnd.Get(),&copyEnd,sizeof(copyEnd))||nativeEnd<begin||copyEnd<copyBegin)return result;
    result.available=true;result.nativeMs=double(nativeEnd-begin)*1000./double(nativeFrequency.Frequency);result.copiesMs=double(copyEnd-copyBegin)*1000./double(copyFrequency.Frequency);return result;
}
bool FrameReplay::execute(ID3D11DeviceContext* c,ID3D11CommandList* native){
    auto& s=*state_;PerfScope elapsed(s.stats.executeUs,"Queue snapshot copies");if(!s.sealed||s.submitted||s.native.Get()!=native)return false;require(s.cancelled||!s.snapshotLease||(s.snapshotLease->valid()&&s.snapshotLease->observed_execution()),"Native snapshot lease requires observed source execution");ComPtr<ID3D11Device> d;c->GetDevice(&d);require(c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&d.Get()==s.device.Get(),"frame native execution owner");
    require(!s.config.inputCache||s.cacheValidated,"cached inputs require validation before source execution");if(s.config.inputCache&&!s.config.inputCache->valid(s.borrowedInputs))s.cancelled=true;require(s.cancelled||s.prefixGeometry.empty()||s.prefixGeometrySubmitted,"Geometry prefix must precede native execution");if(s.gpuStarted){c->End(s.gpuNativeEnd.Get());c->End(s.gpuFrequency.Get());if(!s.copyTimingInList)s.begin_copy_timing(c);}
#ifdef P5R_FRAME_UI_MOTION
    if(!s.cancelled&&p5r_motion_capture_active()&&s.finalColor){
        auto image=s.allocate(s.finalColor.Get());check(image.As(&s.motionOracle),"Motion native final color type");
        s.motionOracleSource=s.finalColor;c->CopyResource(s.motionOracle.Get(),s.finalColor.Get());
    }
#endif
    if(!s.cancelled){if(s.cpuUploadCommands)ImmediateContextBatch::execute(c,s.cpuUploadCommands.Get());if(!s.config.batchSnapshotCopies)s.promote(c);if(s.config.connectedUiProjection)s.queue_near_overlays(c);if(s.config.retainReference&&!s.config.fenceReferenceReplay){ImmediateContextBatch::execute(c,s.commands.Get());s.referenceSubmitted=true;}}
    if(!s.cancelled&&s.config.captureEndpointInputs)for(const auto& op:s.operations)if(op.draw&&op.motion){
        const auto geometry=op.draw->motion_geometry();if(!geometry)continue;
        auto known=s.cpuFrozen.find(geometry->model.Get());
        if(known!=s.cpuFrozen.end())s.endpointCpuConstants.try_emplace(known->first,known->second);
    }
    if(s.gpuStarted&&!s.copyTimingInList){c->End(s.gpuCopyEnd.Get());c->End(s.gpuCopyFrequency.Get());}s.cpuContent.clear();s.cpuUploads.clear();s.cpuFrozen.clear();s.cpuSnapshotContent.clear();s.packedPixels.clear();for(auto& page:s.pixelPages)page.bytes.reset();s.cpuVersions.clear();s.pendingCpu.clear();c->End(s.fence.Get());if(s.config.flushSourceCopies)c->Flush();s.owner=GetCurrentThreadId();s.submitted=true;return true;
}
bool FrameReplay::poll(ID3D11DeviceContext* c){auto& s=*state_;if(s.ready)return true;if(!s.submitted)return false;require(s.owner==GetCurrentThreadId(),"frame completion thread");BOOL done{};const auto hr=c->GetData(s.fence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(hr,"frame completion");if(hr==S_OK&&done){if(!s.cancelled&&s.config.retainReference&&!s.referenceSubmitted){ImmediateContextBatch::execute(c,s.commands.Get());c->End(s.fence.Get());s.referenceSubmitted=true;

            c->Flush();return false;}s.ready=true;if(s.config.indexCache)for(const auto& ticket:s.indexReadbacks)require(s.config.indexCache->complete(c,ticket),"immutable index readback");s.indexReadbacks.clear();s.native.Reset();s.seeds.clear();if(s.config.inputCache)for(auto& input:s.freshInputs)s.config.inputCache->complete(input,s.cancelled);}return s.ready;}
bool FrameReplay::retirement_ready(ID3D11DeviceContext* c){auto& s=*state_;require(s.owner==GetCurrentThreadId(),"retirement completion owner");if(s.externalReadsActive)return false;if(!poll(c))return false;if(!s.eyePending)return true;BOOL done{};const auto hr=c->GetData(s.eyeFence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(hr,"eye retirement completion");if(hr==S_OK&&done)s.eyePending=false;return !s.eyePending;}
void FrameReplay::retire_recordings(ID3D11DeviceContext* c){auto& s=*state_;require(retirement_ready(c),"GPU recordings still in use");if(s.recordingsRetired)return;{timeline::Scope timed("Release eye list on owner");s.eyeCommands.Reset();s.motionCommands.Reset();s.uiCommands.Reset();s.fgMotionCommands.Reset();s.retiredFg.clear();s.fgUseFence.Reset();s.fgRecorder.Reset();s.sharedCommands.Reset();s.fullProjectedCommands.Reset();s.fullProjectedUiCommands.Reset();}{timeline::Scope timed("Release other lists on owner");s.commands.Reset();s.cpuUploadCommands.Reset();s.native.Reset();s.shadow.Reset();s.cpuUploadContext.Reset();}s.recordingsRetired=true;}
bool FrameReplay::cancelled()const{return state_->cancelled;}
bool FrameReplay::reference_retained()const{return state_->config.retainReference;}
bool FrameReplay::cpu_cameras_available()const{const auto& s=*state_;return s.clipReadbacks.empty()&&s.nearOverlays.empty()&&std::all_of(s.lights.begin(),s.lights.end(),[](const auto& light){return light.known[0]&&light.known[1];})&&s.submitted&&!s.cancelled&&!s.cameras.empty()&&std::all_of(s.cameras.begin(),s.cameras.end(),[](const auto& camera){return camera.cpuKnown;});}
FrameReplay::Difference FrameReplay::compare(ID3D11DeviceContext* c){
    auto& s=*state_;require(s.ready&&!s.cancelled&&s.config.retainReference&&s.owner==GetCurrentThreadId(),"frame comparison ownership/reference retention");Difference result;
    for(const auto& [_,texture]:s.textures)if(texture.written){
        ComPtr<ID3D11Texture2D> actual,expected;check(texture.working.As(&actual),"frame comparison texture");check(texture.expected.As(&expected),"frame comparison reference");D3D11_TEXTURE2D_DESC d{};actual->GetDesc(&d);const auto bytes=snapshot_pixel_bytes(d.Format);require(bytes,"frame output comparison format");const auto meaningful=d.Format==DXGI_FORMAT_R32G8X24_TYPELESS?5u:bytes;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.BindFlags=d.MiscFlags=0;ComPtr<ID3D11Texture2D> a,b;check(s.device->CreateTexture2D(&d,nullptr,&a),"frame readback");check(s.device->CreateTexture2D(&d,nullptr,&b),"frame reference readback");c->CopyResource(a.Get(),actual.Get());c->CopyResource(b.Get(),expected.Get());bool different=false;const auto before=result.different,beforeOutside=result.outsideTolerance;UINT maximum{};
        for(UINT mip=0;mip<d.MipLevels;++mip){D3D11_MAPPED_SUBRESOURCE ma{},mb{};check(c->Map(a.Get(),mip,D3D11_MAP_READ,0,&ma),"frame readback map");const auto hr=c->Map(b.Get(),mip,D3D11_MAP_READ,0,&mb);if(FAILED(hr)){c->Unmap(a.Get(),mip);check(hr,"frame reference map");}const auto w=std::max(1u,d.Width>>mip),h=std::max(1u,d.Height>>mip);
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x){++result.pixels;if(memcmp(static_cast<const unsigned char*>(ma.pData)+size_t(y)*ma.RowPitch+x*bytes,static_cast<const unsigned char*>(mb.pData)+size_t(y)*mb.RowPitch+x*bytes,meaningful)){++result.different;different=true;const auto error=display_color_error(static_cast<const unsigned char*>(ma.pData)+size_t(y)*ma.RowPitch+x*bytes,static_cast<const unsigned char*>(mb.pData)+size_t(y)*mb.RowPitch+x*bytes,d.Format,meaningful);maximum=std::max(maximum,error.maximum);result.outsideTolerance+=!error.bounded;if(!error.bounded&&s.config.pixelComparisonAudit&&result.outsideTolerance-beforeOutside<=16)s.config.pixelComparisonAudit(mip,x,y,d.Format,static_cast<const unsigned char*>(ma.pData)+size_t(y)*ma.RowPitch+x*bytes,static_cast<const unsigned char*>(mb.pData)+size_t(y)*mb.RowPitch+x*bytes,meaningful);}}
            c->Unmap(a.Get(),mip);c->Unmap(b.Get(),mip);
        }++result.textures;result.differentTextures+=different;result.maximumColorError=std::max(result.maximumColorError,maximum);result.images.push_back({texture.source.Get(),d.Width,d.Height,UINT(d.Format),result.different-before,result.outsideTolerance-beforeOutside,maximum});
    }return result;
}
FrameReplay::Difference FrameReplay::repeat_reference(ID3D11DeviceContext* c){
    auto& s=*state_;require(s.ready&&!s.cancelled&&s.config.retainReference&&s.owner==GetCurrentThreadId()&&!s.eyeCommands&&!s.sharedCommands,"repeat reference before eye preparation");
    struct Saved{ID3D11Resource* original;ComPtr<ID3D11Texture2D> before,current;};std::vector<Saved> saved;
    for(const auto& [_,texture]:s.textures)if(texture.written){Saved item{texture.source.Get()};check(texture.working.As(&item.current),"repeat reference image");D3D11_TEXTURE2D_DESC desc{};item.current->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=desc.MiscFlags=0;check(s.device->CreateTexture2D(&desc,nullptr,&item.before),"repeat reference snapshot");c->CopyResource(item.before.Get(),item.current.Get());saved.push_back(std::move(item));}
    ImmediateContextBatch::execute(c,s.commands.Get());Difference result;
    for(const auto& item:saved){D3D11_TEXTURE2D_DESC desc{};item.before->GetDesc(&desc);ComPtr<ID3D11Texture2D> after;check(s.device->CreateTexture2D(&desc,nullptr,&after),"repeat reference readback");c->CopyResource(after.Get(),item.current.Get());const UINT bytes=snapshot_pixel_bytes(desc.Format),meaningful=desc.Format==DXGI_FORMAT_R32G8X24_TYPELESS?5u:bytes;require(bytes,"repeat reference format");const auto before=result.different;
        for(UINT mip=0;mip<desc.MipLevels;++mip){D3D11_MAPPED_SUBRESOURCE a{},b{};check(c->Map(item.before.Get(),mip,D3D11_MAP_READ,0,&a),"repeat reference original map");const auto hr=c->Map(after.Get(),mip,D3D11_MAP_READ,0,&b);if(FAILED(hr)){c->Unmap(item.before.Get(),mip);check(hr,"repeat reference repeated map");}const UINT width=std::max(1u,desc.Width>>mip),height=std::max(1u,desc.Height>>mip);for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){++result.pixels;result.different+=memcmp(static_cast<const unsigned char*>(a.pData)+size_t(y)*a.RowPitch+x*bytes,static_cast<const unsigned char*>(b.pData)+size_t(y)*b.RowPitch+x*bytes,meaningful)!=0;}c->Unmap(item.before.Get(),mip);c->Unmap(after.Get(),mip);}
        ++result.textures;result.differentTextures+=result.different!=before;result.images.push_back({item.original,desc.Width,desc.Height,UINT(desc.Format),result.different-before,0,0});
    }return result;
}
ID3D11Texture2D* FrameReplay::texture(ID3D11Resource* original)const{const auto& s=*state_;require(s.submitted,"frame image not submitted");const auto it=s.textures.find(original);return it==s.textures.end()?nullptr:static_cast<ID3D11Texture2D*>(it->second.working.Get());}
ID3D11Texture2D* FrameReplay::reference_texture(ID3D11Resource* original)const{
#ifdef P5R_FRAME_UI_MOTION
if(state_->motionOracleSource.Get()==original&&state_->motionOracle)return state_->motionOracle.Get();
#endif
const auto& s=*state_;require(s.ready,"reference image not ready");const auto it=s.textures.find(original);return it==s.textures.end()?nullptr:static_cast<ID3D11Texture2D*>(it->second.expected.Get());}
ID3D11Resource* FrameReplay::final_color()const{return state_->finalColor.Get();}
bool FrameReplay::select_presented_output(ID3D11Resource* resource){auto& s=*state_;require(s.submitted&&!s.cameraDataReady,"Presented output selection before camera preparation");if(!resource)return false;const auto found=s.textures.find(resource);if(found==s.textures.end()||!found->second.written)return false;s.finalColor=resource;return true;}

UINT FrameReplay::read_cameras(ID3D11DeviceContext* c,CameraSelector selector,void* user){
    auto& s=*state_;PerfScope elapsed(s.stats.prepareUs,"Read camera state");require((s.ready||cpu_cameras_available())&&!s.cancelled&&GetCurrentThreadId()==s.owner,"camera preparation owner");if(s.cameraDataReady)return s.trackedCount;ComPtr<ID3D11Texture2D> final;require(s.finalColor&&SUCCEEDED(s.finalColor.As(&final)),"camera scene output");D3D11_TEXTURE2D_DESC target{};final->GetDesc(&target);State::Camera* main{};
    for(auto& camera:s.cameras){if(!camera.cpuKnown){++s.stats.cameraReadbacks;D3D11_BUFFER_DESC desc{};camera.readback->GetDesc(&desc);D3D11_MAPPED_SUBRESOURCE mapped{};check(c->Map(camera.readback.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped),"fenced camera readback readiness");camera.bytes.resize(desc.ByteWidth);memcpy(camera.bytes.data(),mapped.pData,camera.bytes.size());c->Unmap(camera.readback.Get(),0);}
        camera.affine=gfd::affine_projection(camera.layout,camera.bytes,camera.first);
#ifdef P5RVR_DEBUG_VR_ANALYZER
        if(s.config.diagnosticExceptionalCameraScan){try{camera.math=gfd::decode(camera.layout,camera.bytes,camera.first);camera.decoded=true;}catch(...){camera.decoded=false;}}else
#endif
        camera.decoded=gfd::try_decode(camera.layout,camera.bytes,camera.math,camera.first);if(camera.decoded&&(selector?selector(user,camera.math):(camera.width==target.Width&&camera.height==target.Height))&&(!main||camera.weight>main->weight))main=&camera;
    }
    if(s.config.connectedUiProjection)for(const auto& camera:s.cameras){const auto offset=size_t(camera.first)*16+camera.layout.viewProjection;const bool affine=State::affine_bytes(camera.bytes,offset);for(const auto& op:s.operations)if(op.draw&&op.draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){if(affine)s.affineClipDraws.insert(op.draw.get());if(State::finite_clip_bytes(camera.bytes,offset))s.finiteClipDraws.insert(op.draw.get());if(s.config.presentationTrace&&offset<=camera.bytes.size()&&64<=camera.bytes.size()-offset){gfd::Rows m;memcpy(m.data(),camera.bytes.data()+offset,64);s.clipProofs.push_back({op.draw.get(),m});}}}
    for(auto& read:s.clipReadbacks){D3D11_MAPPED_SUBRESOURCE mapped{};check(c->Map(read.readback.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped),"Fenced clip projection readback");gfd::Rows matrix;memcpy(matrix.data(),mapped.pData,64);c->Unmap(read.readback.Get(),0);const auto data=std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(matrix.data()),64);for(auto draw:read.draws){if(std::all_of(matrix.begin(),matrix.end(),[](float x){return std::isfinite(x);}))s.finiteClipDraws.insert(draw);if(s.config.presentationTrace)s.clipProofs.push_back({draw,matrix});if(State::affine_bytes(data,0))s.affineClipDraws.insert(draw);}}s.clipReadbacks.clear();
    for(auto& light:s.lights)for(unsigned stage=0;stage<2;++stage)if(!light.known[stage]){D3D11_MAPPED_SUBRESOURCE mapped{};check(c->Map(light.readback[stage].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped),"Deferred light fenced readback");auto& bytes=stage?light.binding->source.pixel:light.binding->source.vertex;memcpy(bytes.data(),static_cast<const unsigned char*>(mapped.pData)+size_t(light.first[stage])*16,80);c->Unmap(light.readback[stage].Get(),0);light.known[stage]=true;}
    s.resolve_near_overlays(c,main?&main->math.view:nullptr);s.cameraScanComplete=true;if(!main&&selector)return 0;require(main!=nullptr,"no full-size perspective camera");s.mainCamera=main->math;s.mainExtent={main->width,main->height};UINT tracked{};for(auto& camera:s.cameras){camera.tracked=camera.decoded;for(size_t i=0;i<16&&camera.tracked;++i)camera.tracked=std::abs(camera.math.view[i]-s.mainCamera.view[i])<.001f;tracked+=camera.tracked;}s.trackedCount=tracked;s.cameraDataReady=true;return tracked;
}
UINT FrameReplay::select_output_camera(){
    auto& s=*state_;require(s.cameraScanComplete&&!s.cancelled,"Output camera requires a completed matrix scan");if(s.cameraDataReady)return s.trackedCount;
    std::vector<ReplayAccess> access;access.reserve(s.operations.size());for(const auto& op:s.operations)access.push_back(op.draw?op.draw->replay_access(nullptr):op.access);
    const auto visible=contributing_replay(access,{texture(s.finalColor.Get())});State::Camera* selected{};uintptr_t identity{};
    for(size_t i=0;i<s.operations.size();++i)if(visible[i])if(auto& draw=s.operations[i].draw){const auto n=draw->native_state();if(!n.color||!n.depthResource)continue;D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;if(n.depth)n.depth->GetDesc(&depth);if(!depth.DepthEnable)continue;D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=15;if(n.blend)n.blend->GetDesc(&blend);if(!(blend.RenderTarget[0].RenderTargetWriteMask&7))continue;
        if(s.config.uiFilterAudit&&s.config.presentationFailure)s.config.presentationFailure(*draw,("OUTPUT_CAMERA draw="+std::to_string(i)+" cameras="+std::to_string(s.cameras.size())).c_str());
        for(auto& camera:s.cameras)if(camera.decoded&&draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){
            if(s.config.uiFilterAudit&&s.config.presentationFailure)s.config.presentationFailure(*draw,("OUTPUT_CAMERA candidate="+std::to_string(camera.weight)+" width="+std::to_string(camera.width)+" view_x="+std::to_string(camera.math.view[3])).c_str());
            if(selected)for(size_t k=0;k<16;++k)if(std::abs(camera.math.view[k]-selected->math.view[k])>=.001f)return 0;
            if(!selected){selected=&camera;identity=reinterpret_cast<uintptr_t>(camera.original.Get());}
        }
    }
    if(!selected||!identity)return 0;s.mainCamera=selected->math;s.mainExtent={selected->width,selected->height};s.snapshotCameraId=identity;UINT count{};
    for(auto& camera:s.cameras){camera.tracked=camera.decoded;for(size_t k=0;k<16&&camera.tracked;++k)camera.tracked=std::abs(camera.math.view[k]-s.mainCamera.view[k])<.001f;count+=camera.tracked;}
    s.trackedCount=count;s.cameraDataReady=true;return count;
}
uintptr_t FrameReplay::snapshot_camera_id()const{return state_->snapshotCameraId;}
bool FrameReplay::ui_only()const{return state_->uiOnly;}
bool FrameReplay::presented_video()const{
    const auto& s=*state_;require(s.submitted&&!s.cancelled&&s.cameraScanComplete,"Video proof after native camera scan");
    std::vector<ReplayAccess> access;access.reserve(s.operations.size());for(const auto& op:s.operations)access.push_back(op.draw?op.draw->replay_access(nullptr):op.access);
    const auto visible=contributing_replay(access,{texture(s.finalColor.Get())});bool video{};
    for(size_t i=0;i<s.operations.size();++i)if(visible[i])if(const auto& draw=s.operations[i].draw){
        for(const auto& camera:s.cameras)if(camera.decoded&&!camera.affine&&draw->vertex_constant(camera.layout.slot).captured==camera.override.Get())return false;
        video|=s.ui->video_content(*draw);
    }return video;
}
bool FrameReplay::prepare_ui_only(Extent native){
    auto& s=*state_;require(s.submitted&&!s.cancelled&&GetCurrentThreadId()==s.owner,"UI preparation owner");
    if(s.cameraDataReady)return s.uiOnly;
    if(!s.cameraScanComplete)return false;
    auto reject=[&](const char* reason,const DrawSnapshot* draw=nullptr){s.temporalReason=std::string("UI admission: ")+reason;if(s.config.presentationFailure){if(!draw)for(const auto& op:s.operations)if(op.draw&&op.draw->native_state().color==s.finalColor.Get()){draw=op.draw.get();break;}if(draw)s.config.presentationFailure(*draw,s.temporalReason.c_str());}return false;};
    if(!native.width||!native.height||native.width>16384||native.height>16384)return reject("invalid presentation extent");
    if(!s.ui->has_content(s.finalColor.Get()))return reject("no recognized UI on selected output");

    std::vector<ReplayAccess> access;access.reserve(s.operations.size());for(const auto& op:s.operations)access.push_back(op.draw?op.draw->replay_access(nullptr):op.access);
    const auto visible=contributing_replay(access,{texture(s.finalColor.Get())});
    for(size_t i=0;i<s.operations.size();++i)if(visible[i]){
        if(!access[i].known)return reject("unknown contributing operation");
        const auto& draw=s.operations[i].draw;if(!draw)continue;
        bool affine{};for(const auto& camera:s.cameras)if(draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){if(!camera.affine)return reject("contributing perspective camera",draw.get());affine=true;}
        if(s.ui->canvas_shader(*draw))continue;
        if(!affine)return reject("unclassified contributing draw",draw.get());
    }
    s.config.presentationExtent=native;s.config.presentationImage.Reset();s.mainExtent=native;
    s.uiOnly=true;s.cameraDataReady=true;s.temporalReason="UI-only native canvas; temporal world upscaling bypassed";return true;
}
std::vector<FrameReplay::EndpointDraw> FrameReplay::endpoint_draws()const{
    const auto& s=*state_;require(!s.submitted&&!s.cancelled&&!s.recordingsRetired&&!s.config.borrowSnapshotSeeds,"FG endpoint capture phase/immutable inputs");
    std::vector<EndpointDraw> result;uint64_t ordinal{};
    for(size_t index=0;index<s.operations.size();++index){const auto& operation=s.operations[index];if(operation.draw)++ordinal;if(!operation.draw||!operation.motion)continue;
        EndpointDraw value;value.operation=UINT(index);value.nativeDrawOrdinal=ordinal;value.drawPointCaptured=s.config.captureEndpointInputs;value.geometry=operation.draw->motion_geometry();
        if(value.geometry&&s.config.captureEndpointInputs){auto found=s.endpointVertices.find(operation.draw.get());if(found==s.endpointVertices.end())value.geometry.reset();else value.geometry->vertices=found->second;}
        if(value.geometry){auto known=s.cpuFrozen.find(value.geometry->model.Get());if(known!=s.cpuFrozen.end()&&known->second&&value.geometry->modelOffset<=known->second->size()){
            const auto offset=value.geometry->modelOffset;value.modelBytes=UINT(std::min<size_t>(128,known->second->size()-offset));memcpy(value.model.data(),known->second->data()+offset,value.modelBytes);
        }}
        result.push_back(std::move(value));
    }
    return result;
}
void FrameReplay::read_snapshot_inputs(ID3D11DeviceContext* context,SnapshotRead read,void* user){
    auto& s=*state_;require(context&&read&&context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&s.owner==GetCurrentThreadId()&&s.submitted&&!s.cancelled&&!s.recordingsRetired&&!s.externalReadsActive,"Endpoint source read ownership");
    ComPtr<ID3D11Device> device;context->GetDevice(&device);require(s.deviceIdentities.same(device.Get(),s.device.Get()),"Endpoint source read device");
    if(s.snapshotLease)require(s.snapshotLease->valid(),"Endpoint source snapshot lease invalid");
    if(!s.eyeFence){const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&query,&s.eyeFence),"Endpoint source read fence");}
    s.externalReadsActive=true;s.eyePending=true;
    struct EndReads{State& state;ID3D11DeviceContext* context;~EndReads(){context->End(state.eyeFence.Get());state.externalReadsActive=false;}}end{s,context};
    read(user,context);
}
void FrameReplay::set_motion_endpoints(std::span<const EndpointBinding> bindings,std::shared_ptr<void> lifetime){
    auto& s=*state_;require(!s.camerasReady&&!s.cancelled&&!s.recordingsRetired&&!s.config.borrowSnapshotSeeds,"FG endpoint binding phase/immutable inputs");
    std::map<UINT,State::EndpointOverride> replacements;
    for(const auto& value:bindings){require(value.operation<s.operations.size()&&s.operations[value.operation].draw&&s.operations[value.operation].motion,"FG endpoint draw identity");
        require(unsigned(value.endpoint.rigidConstants!=nullptr)+unsigned(value.endpoint.previousWorld!=nullptr)+unsigned(value.endpoint.invalid)==1,"FG endpoint binding route");
        State::EndpointOverride entry{value.endpoint,value.endpoint.rigidConstants,value.endpoint.previousWorld};
        require(replacements.emplace(value.operation,std::move(entry)).second,"FG duplicate endpoint draw");
    }
    s.endpointOverrides=std::move(replacements);s.endpointInputLease=std::move(lifetime);
}
void FrameReplay::attach_fg_source(std::shared_ptr<const FgEndpointJoin> source){auto& s=*state_;require(!s.camerasReady&&!s.recordingsRetired,"FG source attachment phase");s.fgSource=std::move(source);}
std::shared_ptr<const FgEndpointJoin> FrameReplay::fg_source()const{return state_->fgSource;}
std::span<const unsigned char> FrameReplay::endpoint_constant_bytes(ID3D11Buffer* buffer)const{
    const auto& s=*state_;if(!buffer||!s.submitted||s.recordingsRetired||!s.config.captureEndpointInputs)return {};
    const auto at=s.endpointCpuConstants.find(buffer);if(at==s.endpointCpuConstants.end()||!at->second)return {};
    D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
    if(!(desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER)||at->second->size()!=desc.ByteWidth)return {};
    return {at->second->data(),at->second->size()};
}
bool FrameReplay::prepare_fg_motion(ID3D11DeviceContext* context,std::span<const EndpointBinding> bindings,std::shared_ptr<void> lifetime,bool endpointSr){
    auto& s=*state_;
    require(context&&context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&s.owner==GetCurrentThreadId()&&s.camerasReady&&!s.recordingsRetired&&!s.cancelled,"Selected FG endpoint ownership");
    s.fgInputsReady=false;
    ComPtr<ID3D11Device> actual;context->GetDevice(&actual);require(s.deviceIdentities.same(actual.Get(),s.device.Get()),"Selected FG device");
    if(!s.fgDepthSource||s.fgDraws.empty()||s.config.borrowSnapshotSeeds)return false;
    std::map<UINT,State::EndpointOverride> next;
    for(const auto& value:bindings){
        require(unsigned(value.endpoint.rigidConstants!=nullptr)+unsigned(value.endpoint.previousWorld!=nullptr)+unsigned(value.endpoint.invalid)==1,"Selected FG binding route");
        require(next.emplace(value.operation,State::EndpointOverride{value.endpoint,value.endpoint.rigidConstants,value.endpoint.previousWorld}).second,"Duplicate selected FG draw");
    }
    for(const auto& draw:s.fgDraws)if(!next.contains(draw.operation))return false;
    for(auto at=s.retiredFg.begin();at!=s.retiredFg.end();){BOOL done{};const auto hr=context->GetData(at->fence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(hr,"Retired FG input read fence");if(hr==S_OK&&done)at=s.retiredFg.erase(at);else ++at;}
    if(!s.fgRecorder.Get())s.fgRecorder.acquire(s.device.Get(),s.config.contextPool);
    ComPtr<ID3D11CommandList> commands;ComPtr<ID3D11Query> fence;
    try{
        if(!s.fgTemporal||(endpointSr&&!s.fgTemporal->sr_motion())){D3D11_TEXTURE2D_DESC d{};s.fgDepthSource->GetDesc(&d);const auto bytes=uint64_t(d.Width)*d.Height*(endpointSr?23:14);if(s.used>s.config.budgetBytes||bytes>s.config.budgetBytes-s.used)return false;
            s.fgTemporal=std::make_unique<TemporalSurface>(s.device.Get(),s.fgDepthSource.Get(),s.fgDepthFormat,+[](void* state,const D3D11_TEXTURE2D_DESC& d,uint64_t& used,uint64_t budget){return static_cast<State*>(state)->allocate_texture(d,used,budget);},&s,&s.used,s.config.budgetBytes,true,endpointSr);}
        s.fgTemporal->record_begin(s.fgRecorder.Get());DrawSnapshot::MotionBindingTracker tracker;tracker.endpointDevices=&s.deviceIdentities;
        for(const auto& draw:s.fgDraws)draw.draw->record_motion(s.fgRecorder.Get(),*s.fgTemporal,draw.pixel.Get(),s.config.compactMotionBindings?&tracker:nullptr,&next.at(draw.operation).binding);
        s.fgTemporal->record_finalize(s.fgRecorder.Get());check(s.fgRecorder.finish(&commands),"Selected FG command recording");
        const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&q,&fence),"Selected FG use fence");
    }catch(...){ComPtr<ID3D11CommandList> discard;check(s.fgRecorder.finish(&discard),"Discard selected FG recording");return false;}
    if(s.fgUsePending&&s.fgUseFence){BOOL done{};const auto hr=context->GetData(s.fgUseFence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(hr,"Previous FG input use");if(hr!=S_OK||!done)s.retiredFg.push_back({s.fgMotionCommands,s.fgUseFence,s.endpointInputLease});}
    s.fgMotionCommands=std::move(commands);s.fgUseFence=std::move(fence);s.fgUsePending=false;s.endpointOverrides=std::move(next);s.endpointInputLease=std::move(lifetime);s.fgFrozenMotion=false;return true;
}
bool FrameReplay::frozen_world_available()const{
    const auto& s=*state_;
    return s.submitted&&s.camerasReady&&!s.cancelled&&!s.recordingsRetired&&
        !s.uiOnly&&!s.perspectiveCanvas&&s.backdropWorldConnected&&s.temporal&&s.fgDepthSource&&
        !s.config.borrowSnapshotSeeds&&!s.config.borrowGraphSources&&(!s.snapshotLease||s.snapshotLease->valid());
}
bool FrameReplay::prepare_frozen_fg_motion(ID3D11DeviceContext* context){
    auto& s=*state_;require(context&&context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&s.owner==GetCurrentThreadId(),"Frozen FG immediate owner");
    if(!frozen_world_available())return false;
    if(s.fgFrozenMotion&&s.fgTemporal&&s.fgMotionCommands)return true;
    ComPtr<ID3D11Device> actual;context->GetDevice(&actual);require(s.deviceIdentities.same(actual.Get(),s.device.Get()),"Frozen FG device");
    if(!s.fgRecorder.Get())s.fgRecorder.acquire(s.device.Get(),s.config.contextPool);
    ComPtr<ID3D11CommandList> commands;ComPtr<ID3D11Query> fence;
    try{
        if(!s.fgTemporal||!s.fgTemporal->sr_motion()){
            D3D11_TEXTURE2D_DESC d{};s.fgDepthSource->GetDesc(&d);const auto bytes=uint64_t(d.Width)*d.Height*23;
            if(s.used>s.config.budgetBytes||bytes>s.config.budgetBytes-s.used)return false;
            s.fgTemporal=std::make_unique<TemporalSurface>(s.device.Get(),s.fgDepthSource.Get(),s.fgDepthFormat,+[](void* state,const D3D11_TEXTURE2D_DESC& d,uint64_t& used,uint64_t budget){return static_cast<State*>(state)->allocate_texture(d,used,budget);},&s,&s.used,s.config.budgetBytes,true,true);
        }
        s.fgTemporal->record_begin(s.fgRecorder.Get(),true);s.fgTemporal->record_finalize(s.fgRecorder.Get());
        check(s.fgRecorder.finish(&commands),"Frozen FG camera/depth commands");
        const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&q,&fence),"Frozen FG use fence");
    }catch(...){ComPtr<ID3D11CommandList> discard;check(s.fgRecorder.finish(&discard),"Discard frozen FG recording");return false;}
    if(s.fgUsePending&&s.fgUseFence){BOOL done{};const auto hr=context->GetData(s.fgUseFence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(hr,"Frozen FG prior input use");if(hr!=S_OK||!done)s.retiredFg.push_back({s.fgMotionCommands,s.fgUseFence,s.endpointInputLease});}
    s.fgMotionCommands=std::move(commands);s.fgUseFence=std::move(fence);s.fgUsePending=false;s.endpointOverrides.clear();s.endpointInputLease.reset();s.fgFrozenMotion=true;return true;
}
void FrameReplay::record_eye_commands(){
    auto& s=*state_;require(s.submitted&&s.cameraDataReady&&!s.cancelled,"eye preparation admission");if(s.camerasReady)return;PerfScope elapsed(s.stats.prepareUs,"Record eye command list");

    for(const auto& op:s.operations)if(op.draw&&s.nearOverlayDraws.contains(op.draw.get())){
        for(const auto& camera:s.cameras){const auto bound=op.draw->vertex_constant(camera.layout.slot).captured;if(bound==camera.override.Get()||(camera.secondaryOverride&&bound==camera.secondaryOverride.Get()))op.draw->override_vertex_constant(camera.layout.slot,camera.captured.Get(),&s.deviceIdentities);}
        s.ui->project_to_canvas(*op.draw,s.finalColor.Get());
    }
    if(s.config.presentationTrace&&s.config.presentationFailure)for(const auto& op:s.operations)if(op.draw&&s.nearOverlayDraws.contains(op.draw.get()))s.config.presentationFailure(*op.draw,"NEAR_CAMERA_OVERLAY_PROVEN");

    auto exactMask=[&](DrawSnapshot& draw,Extent output){if(!s.config.exactUiMask||!s.uiMaskDraws.contains(&draw))return;const auto n=draw.native_state();if(n.viewportCount!=1||n.viewports[0].TopLeftX!=0||n.viewports[0].TopLeftY!=0||n.viewports[0].Width!=s.canvasExtent.width||n.viewports[0].Height!=s.canvasExtent.height||n.topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP||draw.elements()!=4||!n.blend)return;D3D11_BLEND_DESC blend{};n.blend->GetDesc(&blend);const auto& b=blend.RenderTarget[0];if(!b.BlendEnable||b.SrcBlend!=D3D11_BLEND_SRC_ALPHA||b.DestBlend!=D3D11_BLEND_INV_SRC_ALPHA||b.BlendOp!=D3D11_BLEND_OP_ADD)return;auto input=draw.captured_pixel_resource(0);if(auto mapped=s.canvasImages.find(input);mapped!=s.canvasImages.end())input=mapped->second.Get();ComPtr<ID3D11Texture2D> image;if(!input||FAILED(input->QueryInterface(IID_PPV_ARGS(&image))))return;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);if(d.Width!=output.width||d.Height!=output.height||d.MipLevels!=1||d.ArraySize!=1||d.SampleDesc.Count!=1)return;if(!s.uiMaskProgram)s.uiMaskProgram=native_ui_mask_program(s.device.Get());draw.override_resized_pixel(s.uiMaskProgram.get());if(s.uiMasksApplied.insert(&draw).second)++s.nativeUiMasks;};
    bool independentMrt{};for(const auto& op:s.operations)if(op.draw&&(s.snapshotCameraId||s.nearOverlayDraws.contains(op.draw.get()))){const auto colors=op.draw->native_colors();independentMrt|=std::any_of(colors.begin()+1,colors.end(),[](auto r){return r!=nullptr;});}

    if(s.config.nativeWorldExtent.width&&s.config.nativeWorldExtent.height){
        D3D11_TEXTURE2D_DESC canvas{};texture(s.finalColor.Get())->GetDesc(&canvas);
        if(canvas.Width!=s.config.nativeWorldExtent.width||canvas.Height!=s.config.nativeWorldExtent.height)
            for(const auto& op:s.operations)if(op.draw&&op.draw->native_state().color==s.finalColor.Get()){
                const auto colors=op.draw->native_colors();
                independentMrt|=std::any_of(colors.begin()+1,colors.end(),[](auto r){return r!=nullptr;});
            }
    }

    if(s.config.nativeWorldExtent.width&&s.config.nativeWorldExtent.height&&s.ui->has_content(s.finalColor.Get())){
        D3D11_TEXTURE2D_DESC canvas{};texture(s.finalColor.Get())->GetDesc(&canvas);
        independentMrt|=s.mainExtent.width==canvas.Width&&s.mainExtent.height==canvas.Height&&(s.mainExtent.width!=s.config.nativeWorldExtent.width||s.mainExtent.height!=s.config.nativeWorldExtent.height);
    }
    if(independentMrt){

        for(const auto& op:s.operations)if(op.draw&&op.draw->native_state().color==s.finalColor.Get()&&!op.draw->is_projected_ui(s.finalColor.Get()))for(auto& camera:s.cameras)if(camera.decoded&&op.draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){

            if(!camera.tracked){camera.tracked=true;++s.trackedCount;}
            s.ui->project_affine_camera(*op.draw);break;
        }
        D3D11_TEXTURE2D_DESC logical{};texture(s.finalColor.Get())->GetDesc(&logical);s.canvasExtent={logical.Width,logical.Height};
        s.ui->prepare_canvas_operations(s.finalColor.Get());s.uiDraws=s.ui->select(s.finalColor.Get(),s.config.budgetBytes-s.used,s.config.presentationExtent,+[](void* state,const D3D11_TEXTURE2D_DESC& d,uint64_t& used,uint64_t budget){return static_cast<State*>(state)->allocate_texture(d,used,budget);},&s,1);s.used+=s.ui->bytes();
        for(const auto& [original,image]:s.textures)if(image.written){ComPtr<ID3D11Texture2D> input;if(FAILED(image.working.As(&input)))continue;D3D11_TEXTURE2D_DESC desc{};input->GetDesc(&desc);if(desc.Width!=logical.Width||desc.Height!=logical.Height)continue;require(desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1,"Perspective MRT canvas shape");ComPtr<ID3D11Resource> output=s.ui->mirrored_depth(original);if(!output){desc.Width=s.config.presentationExtent.width;desc.Height=s.config.presentationExtent.height;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;output=s.allocate_texture(desc,s.used,s.config.budgetBytes);}s.canvasImages.emplace(image.working.Get(),output);if(desc.BindFlags&D3D11_BIND_RENDER_TARGET){ComPtr<ID3D11Texture2D> color;check(output.As(&color),"Perspective MRT canvas color");s.nativeCanvasColors.emplace(original,color);}}
        check(s.canvasImages.at(texture(s.finalColor.Get())).As(&s.presentationColor),"Perspective MRT final canvas");s.worldColor=s.presentationColor;
        const float sx=float(s.config.presentationExtent.width)/s.canvasExtent.width,sy=float(s.config.presentationExtent.height)/s.canvasExtent.height;
        s.canvasRecording=true;struct ResetCanvas{State& state;~ResetCanvas(){state.canvasRecording=false;}}reset{s};
        for(const auto& op:s.operations){if(op.draw){const auto n=op.draw->native_state();if(s.uiFilterDraws.contains(op.draw.get())){auto constant=[&](DrawSnapshot::Constant binding,bool vertex){if(auto known=s.cpuFrozen.find(binding.captured);known!=s.cpuFrozen.end()){auto data=native_ui_filter_constants({known->second->data(),known->second->size()},binding.first,vertex,sx,sy);auto out=s.allocate(binding.captured);ComPtr<ID3D11Buffer> buffer;check(out.As(&buffer),"Perspective canvas filter constant");s.shadow->UpdateSubresource(buffer.Get(),0,nullptr,data.data(),0,0);s.uiFilterConstants.push_back(buffer);return buffer;}auto resize=std::make_unique<NativeUiConstantResize>(s.device.Get(),binding.captured,binding.first,vertex,sx,sy,s.used,s.config.budgetBytes);ComPtr<ID3D11Buffer> out=resize->output();resize->record(s.shadow.Get());s.uiFilterGpuConstants[op.draw.get()].push_back(std::move(resize));return out;};auto vb=op.draw->vertex_constant(0),pb=op.draw->pixel_constant(0);if(vb.captured&&pb.captured){auto vertex=constant(vb,true),pixel=constant(pb,false);op.draw->override_resized_vertex_constant(vertex.Get());op.draw->override_pixel_constant(0,pixel.Get());++s.nativeUiFilters;}}
                if(n.color==s.finalColor.Get()){const auto format=op.draw->color_target_desc().Format;require(s.presentationFormat==DXGI_FORMAT_UNKNOWN||s.presentationFormat==format,"Perspective canvas transfer format");s.presentationFormat=format;}if(s.nativeCanvasColors.contains(n.color))exactMask(*op.draw,s.config.presentationExtent);op.draw->record_canvas(s.shadow.Get(),{&s,nullptr,&State::canvas_routing_view},s.canvasExtent,s.config.presentationExtent,s.finalColor.Get());
            }else s.record_canvas_operation(op,s.finalColor.Get());}
        const State::DepthCandidate* coverage{};for(const auto& [_,candidate]:s.depthCandidates)for(const auto& camera:s.cameras)if(camera.tracked&&candidate.camera.Get()==camera.override.Get()&&(!coverage||candidate.weight>coverage->weight))coverage=&candidate;
        if(coverage){auto source=texture(coverage->resource.Get());if(auto mapped=s.canvasImages.find(source);mapped!=s.canvasImages.end())check(mapped->second.As(&s.canvasCoverageSource),"Perspective coverage depth type");else s.canvasCoverageSource=source;
            if(s.canvasCoverageSource){D3D11_TEXTURE2D_DESC desc{};s.canvasCoverageSource->GetDesc(&desc);if(desc.Width==s.config.presentationExtent.width&&desc.Height==s.config.presentationExtent.height){switch(coverage->format){case DXGI_FORMAT_D32_FLOAT:desc.Format=DXGI_FORMAT_R32_TYPELESS;s.canvasCoverageFormat=DXGI_FORMAT_R32_FLOAT;break;case DXGI_FORMAT_D24_UNORM_S8_UINT:desc.Format=DXGI_FORMAT_R24G8_TYPELESS;s.canvasCoverageFormat=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;break;case DXGI_FORMAT_D16_UNORM:desc.Format=DXGI_FORMAT_R16_TYPELESS;s.canvasCoverageFormat=DXGI_FORMAT_R16_UNORM;break;case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:desc.Format=DXGI_FORMAT_R32G8X24_TYPELESS;s.canvasCoverageFormat=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;break;default:s.canvasCoverageSource.Reset();break;}if(s.canvasCoverageSource){desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;auto resource=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(resource.As(&s.canvasCoverage),"Perspective coverage snapshot");}}else s.canvasCoverageSource.Reset();}
        }
        s.perspectiveCanvas=true;
        check(s.shadow.finish(&s.eyeCommands),"Perspective native MRT canvas commands");s.temporalReason="Perspective MRT canvas; native stereo composition with projected UI";s.nativeUiFilterReason="Coherent native MRT canvases and filter constants";s.camerasReady=true;if(s.config.retainReference)s.operations.clear();return;
    }
    if(s.uiOnly){
        if(s.config.uiFilterAudit&&s.config.presentationFailure)for(size_t i=0;i<s.operations.size();++i)if(auto& draw=s.operations[i].draw){const auto n=draw->native_state();s.config.presentationFailure(*draw,("UI_ONLY_GRAPH index="+std::to_string(i)+" color="+std::to_string(reinterpret_cast<uintptr_t>(n.color))+" input0="+std::to_string(reinterpret_cast<uintptr_t>(draw->pixel_resource(0)))+" final="+std::to_string(n.color==s.finalColor.Get())).c_str());}
        D3D11_TEXTURE2D_DESC logical{};texture(s.finalColor.Get())->GetDesc(&logical);s.canvasExtent={logical.Width,logical.Height};
        for(const auto& [_,image]:s.textures)if(image.written){ComPtr<ID3D11Texture2D> input;if(FAILED(image.working.As(&input)))continue;D3D11_TEXTURE2D_DESC desc{};input->GetDesc(&desc);if(desc.Width!=logical.Width||desc.Height!=logical.Height)continue;require(desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1,"UI canvas resource shape");desc.Width=s.config.presentationExtent.width;desc.Height=s.config.presentationExtent.height;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;s.canvasImages.emplace(image.working.Get(),s.allocate_texture(desc,s.used,s.config.budgetBytes));}
        check(s.canvasImages.at(texture(s.finalColor.Get())).As(&s.presentationColor),"Native UI canvas target");s.worldColor=s.presentationColor;
        s.canvasRecording=true;struct ResetCanvas{State& state;~ResetCanvas(){state.canvasRecording=false;}}reset{s};
        for(const auto& op:s.operations){if(op.draw){const auto state=op.draw->native_state();if(state.color==s.finalColor.Get()){const auto format=op.draw->color_target_desc().Format;require(s.presentationFormat==DXGI_FORMAT_UNKNOWN||s.presentationFormat==format,"UI canvas transfer format");s.presentationFormat=format;s.uiDraws+=s.ui->canvas_shader(*op.draw);}op.draw->record_canvas(s.shadow.Get(),{&s,nullptr,&State::canvas_routing_view},s.canvasExtent,s.config.presentationExtent);}else s.record_canvas_operation(op,nullptr);}
        check(s.shadow.finish(&s.eyeCommands),"Native UI canvas command list");s.camerasReady=true;if(s.config.retainReference)s.operations.clear();return;
    }
    {
        std::vector<ReplayAccess> access;access.reserve(s.operations.size());
        for(const auto& op:s.operations)access.push_back(op.draw?op.draw->replay_access(nullptr):op.access);
        const auto visible=contributing_replay(access,{texture(s.finalColor.Get())});
        for(size_t i=0;i<s.operations.size()&&!s.backdropWorldConnected;++i)if(visible[i])if(const auto& draw=s.operations[i].draw){
            const auto n=draw->native_state();if(!n.color||!n.depthResource||draw->is_ui_content(n.color))continue;
            D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=15;if(n.blend)n.blend->GetDesc(&blend);
            D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;if(n.depth)n.depth->GetDesc(&depth);
            if(!(blend.RenderTarget[0].RenderTargetWriteMask&7)||!depth.DepthEnable)continue;
            for(const auto& camera:s.cameras)if(camera.tracked&&draw->vertex_constant(camera.layout.slot).captured==camera.override.Get())s.backdropWorldConnected=true;
        }
    }
    for(auto& light:s.lights)light.draw->replay_hook(light.binding.get(),+[](void* value,ID3D11DeviceContext* context){static_cast<DeferredLightBinding*>(value)->bind(context);});
    if(!s.lights.empty()&&s.monoRecorded){s.commands.Reset();for(const auto& operation:s.operations)operation(s.shadow.Get(),nullptr);check(s.shadow.finish(&s.commands),"Lighting-aware ordinary graph");}
    {D3D11_TEXTURE2D_DESC desc{};texture(s.finalColor.Get())->GetDesc(&desc);s.canvasExtent={desc.Width,desc.Height};const auto desired=s.config.presentationExtent;
    require(bool(desired.width)==bool(desired.height),"Incomplete presentation extent");
    if(desired.width){require(desired.width<=16384&&desired.height<=16384&&desc.MipLevels==1&&desc.ArraySize==1&&desc.SampleDesc.Count==1,"Presentation target shape");desc.Width=desired.width;desc.Height=desired.height;desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;const auto bytes=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(desc.Format);require(bytes&&bytes<=s.config.budgetBytes-s.used,"Presentation target budget");{
        if(s.config.directReconstruction&&s.config.presentationImage&&(s.mainExtent.width!=desired.width||s.mainExtent.height!=desired.height||s.config.motionVerifier)){
            D3D11_TEXTURE2D_DESC candidate{};s.config.presentationImage->GetDesc(&candidate);ComPtr<ID3D11Device> owner;s.config.presentationImage->GetDevice(&owner);
            if(candidate.Width==desc.Width&&candidate.Height==desc.Height&&candidate.Format==desc.Format&&candidate.MipLevels==1&&candidate.ArraySize==1&&candidate.SampleDesc.Count==1&&!candidate.SampleDesc.Quality&&candidate.Usage==D3D11_USAGE_DEFAULT&&!candidate.CPUAccessFlags&&(candidate.BindFlags&(D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE))==(D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE)&&s.deviceIdentities.same(owner.Get(),s.device.Get())){s.presentationColor=s.config.presentationImage;s.used+=bytes;}
        }
        if(!s.presentationColor){auto resource=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(resource.As(&s.presentationColor),"Presentation target type");}
    }

    s.worldColor=s.presentationColor;if(s.mainExtent.width!=desired.width||s.mainExtent.height!=desired.height||(s.config.motionVerifier&&s.presentationColor==s.config.presentationImage)){desc.Width=s.mainExtent.width;desc.Height=s.mainExtent.height;const auto worldBytes=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(desc.Format);require(worldBytes&&worldBytes<=s.config.budgetBytes-s.used,"World color target budget");s.worldColor.Reset();

        if(s.config.typedWorldColor&&desc.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS){
            bool typed{},compatible=true;
            for(const auto& operation:s.operations)if(operation.draw&&operation.draw->native_state().color==s.finalColor.Get()){
                typed=true;compatible&=operation.draw->color_target_desc().Format==DXGI_FORMAT_R8G8B8A8_UNORM;
            }
            if(typed&&compatible)desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        }
        {auto resource=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(resource.As(&s.worldColor),"World color target type");}s.presentationBlit=std::make_unique<TextureBlit>(s.device.Get());}}}

    if(std::any_of(s.cameras.begin(),s.cameras.end(),[](const auto& camera){return camera.decoded&&!camera.tracked;})){
        std::vector<ReplayAccess> access;access.reserve(s.operations.size());for(const auto& op:s.operations)access.push_back(op.draw?op.draw->replay_access(nullptr):op.access);
        const auto visible=contributing_replay(access,{texture(s.finalColor.Get())});
        for(size_t i=0;i<s.operations.size();++i)if(visible[i])if(const auto& draw=s.operations[i].draw)for(auto& camera:s.cameras)if(camera.decoded&&!camera.tracked&&draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){
            camera.secondary=true;if(!camera.secondaryOverride){auto clone=s.allocate(camera.override.Get());check(clone.As(&camera.secondaryOverride),"Secondary camera private constant");}draw->override_vertex_constant(camera.layout.slot,camera.secondaryOverride.Get(),&s.deviceIdentities);
        }
    }
    if(s.config.presentationTrace&&s.config.presentationFailure)for(const auto& proof:s.clipProofs){std::string tag="CLIP_PROJECTION affine="+std::to_string(s.affineClipDraws.contains(proof.draw))+" matrix=";for(auto value:proof.matrix)tag+=std::to_string(value)+",";s.config.presentationFailure(*proof.draw,tag.c_str());}

    s.ui->prepare_canvas_operations(s.finalColor.Get());
    size_t uiPreparationStart=SIZE_MAX;bool mixedUiPrefix{};
    std::unordered_map<const void*,const void*> nativeIdentity;
    for(const auto& [native,image]:s.textures)nativeIdentity[image.working.Get()]=native;
    auto identity=[&](const void* token){const auto found=nativeIdentity.find(token);return found==nativeIdentity.end()?token:found->second;};
    std::vector<ReplayAccess> prefixAccess;std::vector<bool> prefixFullWrites;
    prefixAccess.reserve(s.operations.size());prefixFullWrites.reserve(s.operations.size());
    for(size_t i=0;i<s.operations.size();++i){const auto& op=s.operations[i];auto access=op.draw?op.draw->replay_access(nullptr):op.access;
        bool full=op.initializesColor||bool(op.copyTarget&&op.copySource);
        if(op.draw)full=bool(s.ui->screen_image_source(*op.draw));
        for(auto& token:access.reads)token=identity(token);for(auto& token:access.writes)token=identity(token);

        if(full)access.reads.erase(std::remove_if(access.reads.begin(),access.reads.end(),[&](const void* token){return std::find(access.writes.begin(),access.writes.end(),token)!=access.writes.end();}),access.reads.end());
        prefixAccess.push_back(std::move(access));prefixFullWrites.push_back(full);
    }
    const auto prefixVisible=contributing_late_replay(prefixAccess,prefixFullWrites,{s.finalColor.Get()});
    if(s.config.connectedUiProjection&&s.ui->has_content(s.finalColor.Get())){
        size_t start=s.operations.size();for(size_t i=0;i<s.operations.size();++i)if(s.operations[i].draw&&s.operations[i].draw->is_ui_content(s.finalColor.Get())){start=i;break;}
        const auto firstColoredUi=start;
        for(size_t i=0;i<firstColoredUi;++i)if(prefixVisible[i])if(const auto& draw=s.operations[i].draw)if(draw->is_projected_ui(s.finalColor.Get())&&draw->ui_state().canvasOperation){
            D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=15;const auto n=draw->native_state();if(n.blend)n.blend->GetDesc(&blend);
            if((blend.RenderTarget[0].RenderTargetWriteMask&15)==D3D11_COLOR_WRITE_ENABLE_ALPHA){start=std::min(start,i);uiPreparationStart=std::min(uiPreparationStart,i);}
        }
        std::set<ID3D11Resource*> canvases{s.finalColor.Get()};
        auto sameCanvas=[&](ID3D11Resource* resource){ComPtr<ID3D11Texture2D> image;if(!resource||FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return false;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);return d.Width==s.canvasExtent.width&&d.Height==s.canvasExtent.height&&d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&snapshot_pixel_bytes(d.Format)==4;};
        auto stencilMask=[&](size_t index,const DrawSnapshot& draw){
            if(!s.finiteClipDraws.contains(&draw))return false;const auto writer=draw.native_state();if(!writer.depth||!writer.depthResource||!s.ui->clip_projection(draw))return false;

            for(const auto& camera:s.cameras)if(camera.tracked&&draw.vertex_constant(camera.layout.slot).captured==camera.override.Get())return false;
            D3D11_DEPTH_STENCIL_DESC w{};writer.depth->GetDesc(&w);if(!w.StencilEnable||!w.StencilWriteMask)return false;
            auto modifies=[](const D3D11_DEPTH_STENCILOP_DESC& face){return face.StencilFailOp!=D3D11_STENCIL_OP_KEEP||face.StencilDepthFailOp!=D3D11_STENCIL_OP_KEEP||face.StencilPassOp!=D3D11_STENCIL_OP_KEEP;};if(!modifies(w.FrontFace)&&!modifies(w.BackFace))return false;

            for(size_t j=index+1;j<s.operations.size();++j){const auto& operation=s.operations[j];if(operation.mirror==writer.depthResource&&(operation.clearFlags&D3D11_CLEAR_STENCIL))break;if(const auto& reader=operation.draw){if(!reader->is_ui_content(s.finalColor.Get()))continue;const auto n=reader->native_state();if(n.depthResource!=writer.depthResource||!n.depth)continue;D3D11_DEPTH_STENCIL_DESC r{};n.depth->GetDesc(&r);if(!r.StencilEnable||!r.StencilReadMask||!(w.StencilWriteMask&r.StencilReadMask))continue;if(r.FrontFace.StencilFunc!=D3D11_COMPARISON_EQUAL&&r.BackFace.StencilFunc!=D3D11_COMPARISON_EQUAL)continue;return true;}}
            return false;
        };

        for(size_t i=0;i<s.operations.size();++i)if(const auto& draw=s.operations[i].draw)if(stencilMask(i,*draw)&&sameCanvas(draw->native_state().color)){canvases.insert(draw->native_state().color);start=std::min(start,i);}
        bool changed=true;while(changed){changed=false;for(size_t i=start;i<s.operations.size();++i){const auto& op=s.operations[i];ID3D11Resource* output{};bool reads{};if(op.draw){output=op.draw->native_state().color;for(UINT slot=0;slot<16&&!reads;++slot)reads=canvases.contains(op.draw->pixel_resource(slot));}else if(op.copyNativeSource){output=op.copyNativeTarget;reads=canvases.contains(op.copyNativeSource);}if(reads&&sameCanvas(output)&&canvases.insert(output).second)changed=true;}}
        for(size_t i=start;i<s.operations.size();++i)if(auto& draw=s.operations[i].draw){const auto n=draw->native_state();if(!canvases.contains(n.color)||draw->is_projected_ui(s.finalColor.Get()))continue;
            bool affine=s.affineClipDraws.contains(draw.get());if(auto layout=s.ui->clip_projection(*draw)){const auto cb=draw->vertex_constant(layout->slot);if(!affine)for(const auto& camera:s.cameras)if(camera.affine&&cb.captured==camera.override.Get())affine=true;}
            if(affine||stencilMask(i,*draw)||draw->is_projected_ui(n.color)){

                for(const auto& camera:s.cameras){const auto bound=draw->vertex_constant(camera.layout.slot).captured;if(bound==camera.override.Get()||(camera.secondaryOverride&&bound==camera.secondaryOverride.Get()))draw->override_vertex_constant(camera.layout.slot,camera.captured.Get(),&s.deviceIdentities);}
                s.ui->project_to_canvas(*draw,s.finalColor.Get());
            }
        }

        auto primaryDraw=[&](const DrawSnapshot& draw){for(const auto& camera:s.cameras)if(camera.tracked&&draw.vertex_constant(camera.layout.slot).captured==camera.override.Get())return true;return false;};
        std::map<ID3D11Resource*,size_t> firstUiWriter;
        std::map<ID3D11Resource*,UINT> uiDepths;
        for(size_t i=0;i<s.operations.size();++i)if(const auto& draw=s.operations[i].draw)if(draw->is_projected_ui(s.finalColor.Get())){
            const auto n=draw->native_state();if(n.color!=s.finalColor.Get())firstUiWriter.try_emplace(n.color,i);
            if(n.depthResource){D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;if(n.depth)n.depth->GetDesc(&depth);uiDepths[n.depthResource]|=(depth.DepthEnable?D3D11_CLEAR_DEPTH:0)|(depth.StencilEnable?D3D11_CLEAR_STENCIL:0);}
        }
        for(const auto& [target,first]:firstUiWriter)for(size_t i=first;i-->0;){const auto& op=s.operations[i];
            if(op.draw){const auto n=op.draw->native_state();if(n.color!=target)continue;if(primaryDraw(*op.draw))break;
                uiPreparationStart=std::min(uiPreparationStart,i);
                if(s.ui->screen_image_source(*op.draw))break;
            }else if(op.copyNativeTarget==target){uiPreparationStart=std::min(uiPreparationStart,i);if(op.copyTarget&&op.copySource)break;
            }else if(op.initializesColor){const auto working=texture(target);if(std::find(op.access.writes.begin(),op.access.writes.end(),working)!=op.access.writes.end()){uiPreparationStart=std::min(uiPreparationStart,i);break;}}
        }
        for(size_t i=start;i-->0;){const auto& op=s.operations[i];
            if(op.mirror&&uiDepths.contains(op.mirror)){auto& needed=uiDepths[op.mirror];if(needed&op.clearFlags)needed&=~op.clearFlags;if(!needed)uiDepths.erase(op.mirror);continue;}
            if(op.draw){const auto n=op.draw->native_state();if(primaryDraw(*op.draw))break;
                D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=15;if(n.blend)n.blend->GetDesc(&blend);
                if(n.color==s.finalColor.Get()&&uiDepths.contains(n.depthResource)&&!(blend.RenderTarget[0].RenderTargetWriteMask&7))uiPreparationStart=std::min(uiPreparationStart,i);
            }
        }

        for(size_t i=std::min(uiPreparationStart,start);i<firstColoredUi;++i)if(s.operations[i].draw&&primaryDraw(*s.operations[i].draw)){mixedUiPrefix=true;break;}

    }

    for(const auto& op:s.operations)if(op.draw&&op.draw->native_state().color==s.finalColor.Get()&&!op.draw->is_projected_ui(s.finalColor.Get())){

        if(s.affineClipDraws.contains(op.draw.get())&&s.ui->clip_projection(*op.draw)){s.ui->project_affine_camera(*op.draw);continue;}
        for(const auto& camera:s.cameras)if(camera.affine&&op.draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){s.ui->project_affine_camera(*op.draw);break;}
    }
    if(s.config.uiFilterAudit&&s.config.presentationFailure){const DrawSnapshot* filter{};for(const auto& op:s.operations)if(op.draw&&s.uiFilterDraws.contains(op.draw.get()))filter=op.draw.get();if(filter)for(size_t i=0;i<s.operations.size();++i){const auto& op=s.operations[i];std::string row="UI_GRAPH index="+std::to_string(i);if(op.draw){const auto n=op.draw->native_state();ComPtr<ID3D11Texture2D> color;if(!n.color||FAILED(n.color->QueryInterface(IID_PPV_ARGS(&color))))continue;D3D11_TEXTURE2D_DESC d{};color->GetDesc(&d);if(d.Width!=s.canvasExtent.width||d.Height!=s.canvasExtent.height)continue;row+=" color="+std::to_string(reinterpret_cast<uintptr_t>(n.color))+" captured="+std::to_string(reinterpret_cast<uintptr_t>(op.draw->captured_color_resource()))+" native_canvas_shader="+std::to_string(s.ui->canvas_shader(*op.draw))+" projected="+std::to_string(op.draw->is_projected_ui(n.color))+" final="+std::to_string(n.color==s.finalColor.Get())+" input0="+std::to_string(reinterpret_cast<uintptr_t>(op.draw->pixel_resource(0)))+" captured0="+std::to_string(reinterpret_cast<uintptr_t>(op.draw->captured_pixel_resource(0)));s.config.presentationFailure(*op.draw,row.c_str());}else if(op.copySource){row+=" copy_source="+std::to_string(reinterpret_cast<uintptr_t>(op.copySource))+" copy_target="+std::to_string(reinterpret_cast<uintptr_t>(op.copyTarget))+" native_source="+std::to_string(reinterpret_cast<uintptr_t>(op.copyNativeSource));s.config.presentationFailure(*filter,row.c_str());}}}
    s.ui->prepare_canvas_operations(s.finalColor.Get());

    UiStencilCoverage stencilCoverage;
    for(const auto& op:s.operations)if(op.draw){
        const auto native=op.draw->native_state();
        if(!op.draw->is_projected_ui(s.finalColor.Get())||!native.depthResource||!native.depth)continue;
        D3D11_DEPTH_STENCIL_DESC depth{};native.depth->GetDesc(&depth);
        D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=15;if(native.blend)native.blend->GetDesc(&blend);
        stencilCoverage.observe(native.depthResource,true,native.topology,depth,bool(blend.RenderTarget[0].RenderTargetWriteMask&7));
    }

    const UINT requestedUiSamples=std::max(s.config.uiMultisampleCount,stencilCoverage.needed()?4u:1u);
    if(requestedUiSamples>1&&s.presentationColor&&s.ui->has_content(s.finalColor.Get())){
        std::map<ID3D11Resource*,DXGI_FORMAT> depths;for(const auto& op:s.operations)if(op.draw&&op.draw->is_projected_ui(s.finalColor.Get())){const auto native=op.draw->native_state();if(native.depthResource&&native.depthView){D3D11_DEPTH_STENCIL_VIEW_DESC desc{};native.depthView->GetDesc(&desc);depths[native.depthResource]=desc.Format;}}

        bool sharedDepth{},seenUi{};for(const auto& op:s.operations)if(op.draw){if(op.draw->is_projected_ui(s.finalColor.Get())){seenUi=true;sharedDepth|=op.draw->native_state().color!=s.finalColor.Get();continue;}if(!seenUi)continue;const auto native=op.draw->native_state();if(!depths.contains(native.depthResource))continue;D3D11_DEPTH_STENCIL_DESC depth{};if(native.depth)native.depth->GetDesc(&depth);else depth.DepthEnable=TRUE;if(uses_depth_stencil(depth))sharedDepth=true;}
        D3D11_TEXTURE2D_DESC desc{};s.presentationColor->GetDesc(&desc);const auto format=desc.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS?DXGI_FORMAT_R8G8B8A8_UNORM:desc.Format==DXGI_FORMAT_B8G8R8A8_TYPELESS?DXGI_FORMAT_B8G8R8A8_UNORM:desc.Format;
        if(!sharedDepth)for(UINT samples:{8u,4u,2u}){if(samples>requestedUiSamples)continue;UINT quality{};bool supported=SUCCEEDED(s.device->CheckMultisampleQualityLevels(format,samples,&quality))&&quality;uint64_t bytes=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(desc.Format)*samples;for(const auto& [_,depthFormat]:depths){quality=0;supported&=SUCCEEDED(s.device->CheckMultisampleQualityLevels(depthFormat,samples,&quality))&&quality;bytes+=uint64_t(desc.Width)*desc.Height*snapshot_pixel_bytes(depthFormat)*samples;}
            if(supported&&bytes&&(s.config.budgetBytes-s.used)/2>=bytes){desc.SampleDesc.Count=samples;desc.SampleDesc.Quality=0;desc.BindFlags=D3D11_BIND_RENDER_TARGET;auto resource=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(resource.As(&s.uiMultisampleColor),"UI multisample color type");s.uiMultisampleBlit=std::make_unique<TextureBlit>(s.device.Get());s.uiSamples=samples;break;}}
    }
    s.uiDraws=s.ui->select(s.finalColor.Get(),s.config.budgetBytes-s.used,s.config.presentationExtent,+[](void* state,const D3D11_TEXTURE2D_DESC& desc,uint64_t& used,uint64_t budget){return static_cast<State*>(state)->allocate_texture(desc,used,budget);},&s,s.uiSamples);s.used+=s.ui->bytes();
#ifdef P5R_FRAME_UI_AUDIT
    if(s.config.presentationTrace&&s.config.presentationFailure)for(size_t i=0;i<s.operations.size();++i)if(const auto& draw=s.operations[i].draw){const auto native=draw->native_state();std::string tag="UI_AUDIT_op_"+std::to_string(i)+"_final_"+std::to_string(native.color==s.finalColor.Get())+"_ui_"+std::to_string(draw->is_projected_ui(s.finalColor.Get()));for(size_t ci=0;ci<s.cameras.size();++ci){const auto& camera=s.cameras[ci];if(draw->vertex_constant(camera.layout.slot).captured==camera.override.Get()){tag+="_camera_"+std::to_string(ci)+"_tracked_"+std::to_string(camera.tracked)+"_affine_"+std::to_string(camera.affine)+"_decoded_"+std::to_string(camera.decoded)+"_vp";for(size_t k=0;k<16;++k){float value{};const auto offset=size_t(camera.first)*16+camera.layout.viewProjection+k*4;if(offset+4<=camera.bytes.size())memcpy(&value,camera.bytes.data()+offset,4);tag+="_"+std::to_string(value);}break;}}s.config.presentationFailure(*draw,tag.c_str());}
#endif
    struct FeedbackRestore{DrawSnapshot* draw;UINT slot;ComPtr<ID3D11Resource> original;DrawSnapshot::UiState ui;};
    std::vector<FeedbackRestore> feedbackRestore;
    std::set<size_t> feedbackProducers;
    if(s.presentationColor&&!s.uiOnly&&!s.perspectiveCanvas){
        auto root=texture(s.finalColor.Get());s.screenFeedbackImages[root]=s.presentationColor;
        auto feedbackExtent=[&](const D3D11_TEXTURE2D_DESC& d){return Extent{std::max(1u,UINT((uint64_t(d.Width)*s.config.presentationExtent.width+s.canvasExtent.width/2)/s.canvasExtent.width)),std::max(1u,UINT((uint64_t(d.Height)*s.config.presentationExtent.height+s.canvasExtent.height/2)/s.canvasExtent.height))};};
        auto imageFor=[&](ID3D11Resource* original)->ID3D11Resource*{
            if(auto found=s.screenFeedbackImages.find(original);found!=s.screenFeedbackImages.end())return found->second.Get();
            ComPtr<ID3D11Texture2D> image;check(original->QueryInterface(IID_PPV_ARGS(&image)),"Screen-feedback image");D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);
            require(desc.ArraySize==1&&desc.MipLevels==1&&desc.SampleDesc.Count==1,"Screen-feedback image shape");
            const auto extent=feedbackExtent(desc);desc.Width=extent.width;desc.Height=extent.height;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;desc.CPUAccessFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_DEFAULT;
            auto allocated=s.allocate_texture(desc,s.used,s.config.budgetBytes);auto* result=allocated.Get();s.screenFeedbackImages.emplace(original,std::move(allocated));++s.stats.nativeUiScreenImages;return result;
        };
        for(const auto& binding:s.nativeUiImageBindings){
            if(!binding.draw->is_ui_content(s.finalColor.Get()))continue;

            bool supported=true;uint64_t required{};std::set<ID3D11Resource*> missing;
            for(auto index:binding.producers){if(index>=s.operations.size()){supported=false;break;}const auto& op=s.operations[index];auto* output=op.draw?op.draw->captured_color_resource():op.copyTarget;
                if(!output||output==root||(!op.draw&&!op.copySource)){supported=false;break;}
                if(s.screenFeedbackImages.contains(output)||!missing.insert(output).second)continue;
                ComPtr<ID3D11Texture2D> image;D3D11_TEXTURE2D_DESC d{};if(FAILED(output->QueryInterface(IID_PPV_ARGS(&image)))){supported=false;break;}image->GetDesc(&d);
                const auto bytes=snapshot_pixel_bytes(d.Format);if(d.ArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||!bytes){supported=false;break;}
                const auto typedFormat=d.Format==DXGI_FORMAT_R8G8B8A8_TYPELESS?DXGI_FORMAT_R8G8B8A8_UNORM:d.Format==DXGI_FORMAT_B8G8R8A8_TYPELESS?DXGI_FORMAT_B8G8R8A8_UNORM:d.Format==DXGI_FORMAT_R16G16B16A16_TYPELESS?DXGI_FORMAT_R16G16B16A16_FLOAT:d.Format==DXGI_FORMAT_R32G32B32A32_TYPELESS?DXGI_FORMAT_R32G32B32A32_FLOAT:d.Format==DXGI_FORMAT_R10G10B10A2_TYPELESS?DXGI_FORMAT_R10G10B10A2_UNORM:d.Format;
                UINT formatSupport{};if(FAILED(s.device->CheckFormatSupport(typedFormat,&formatSupport))||!(formatSupport&D3D11_FORMAT_SUPPORT_RENDER_TARGET)||!(formatSupport&D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)){supported=false;break;}
                const auto extent=feedbackExtent(d);required+=uint64_t(extent.width)*extent.height*bytes;
            }
            if(!supported||s.used>s.config.budgetBytes||required>s.config.budgetBytes-s.used)continue;
            const auto oldUi=binding.draw->ui_state();ComPtr<ID3D11Resource> oldInput=binding.draw->captured_pixel_resource(binding.slot);
            if(!s.ui->project_screen_image(*binding.draw,binding.slot))continue;
            feedbackRestore.push_back({binding.draw.get(),binding.slot,oldInput,oldUi});
            for(auto index:binding.producers){require(index<s.operations.size(),"Screen-feedback producer order");const auto& producer=s.operations[index];
                if(producer.draw){auto* output=producer.draw->captured_color_resource();require(output!=root,"Screen-feedback root cannot be overwritten");imageFor(output);}
                else{require(producer.copyTarget&&producer.copySource,"Screen-feedback copy proof");imageFor(producer.copyTarget);}
                feedbackProducers.insert(index);
            }
            binding.draw->override_pixel_resource(binding.slot,imageFor(binding.draw->captured_pixel_resource(binding.slot)));++s.stats.nativeUiScreenBindings;++s.stats.viewCreations;
        }
    }
    const bool nativeCanvas=s.uiDraws==0&&bool(s.presentationColor);
    if(nativeCanvas){s.worldColor=texture(s.finalColor.Get());s.presentationBlit=std::make_unique<TextureBlit>(s.device.Get());}

    bool canvasSizedWorld{},reachedUiDepth{};
    for(const auto& op:s.operations)if(!nativeCanvas&&s.presentationColor&&op.draw){const auto native=op.draw->native_state();if(native.color!=s.finalColor.Get())continue;if(op.draw->is_projected_ui(s.finalColor.Get())){reachedUiDepth=true;continue;}if(!native.depthView||(s.uiSamples>1&&!reachedUiDepth))continue;D3D11_DEPTH_STENCIL_DESC state{};if(native.depth){native.depth->GetDesc(&state);if(!uses_depth_stencil(state))continue;}if(auto image=s.ui->mirrored_depth(native.depthResource)){D3D11_DEPTH_STENCIL_VIEW_DESC desc{};native.depthView->GetDesc(&desc);ComPtr<ID3D11DepthStencilView> view;check(s.device->CreateDepthStencilView(image,&desc,&view),"Canvas filter resized depth view");op.draw->override_resized_depth(view.Get());if(!op.draw->is_projected_ui(s.finalColor.Get()))canvasSizedWorld=true;}}
    if(canvasSizedWorld){s.worldColor=s.presentationColor;s.presentationBlit.reset();}
    if(nativeCanvas)for(const auto& op:s.operations)if(op.draw&&op.draw->native_state().color==s.finalColor.Get()){const auto format=op.draw->color_target_desc().Format;if(s.presentationFormat!=DXGI_FORMAT_UNKNOWN)require(s.presentationFormat==format,"Native canvas color view format");s.presentationFormat=format;}
    bool logicalWorldCanvas{};size_t temporalInsert=SIZE_MAX;std::set<const State::Operation*> canvasReadUsers,postCanvasDraws;
    bool multisampleDirty{};
    auto resolveUi=[&]{if(multisampleDirty){s.shadow->ResolveSubresource(s.presentationColor.Get(),0,s.uiMultisampleColor.Get(),0,s.presentationFormat);multisampleDirty=false;}};
    auto finishShadow=[&](ID3D11CommandList** output,const char* why){resolveUi();check(s.shadow.finish(output),why);};
    auto bridgeColor=[&](ID3D11Resource* from,ID3D11Resource* to){s.bridge_canvas_resource(from,to);};
    auto stageImage=[&](const void* token,bool postUi)->ID3D11Resource*{if(token==texture(s.finalColor.Get()))return postUi?s.presentationColor.Get():s.worldColor.Get();if(postUi)if(auto found=s.canvasImages.find(reinterpret_cast<ID3D11Resource*>(const_cast<void*>(token)));found!=s.canvasImages.end())return found->second.Get();return nullptr;};
    auto mirrorFilterCopy=[&](const State::Operation& op,DrawSnapshot::BindingTracker* tracker){if(auto full=s.uiFilterCopies.find(&op);full!=s.uiFilterCopies.end()){resolveUi();s.shadow->CopyResource(full->second.Get(),s.presentationColor.Get());if(tracker)tracker->reset();}};
    auto recordPresentation=[&](const State::Operation& op,DrawSnapshot::BindingTracker* tracker){
        const bool postUi=size_t(&op-s.operations.data())>=temporalInsert;
        struct CanvasScope{State& s;bool before;~CanvasScope(){s.canvasRecording=before;}} scope{s,s.canvasRecording};s.canvasRecording=postUi&&!s.nativeCanvasColors.empty();
        if(!postUi&&logicalWorldCanvas){

            if(op.draw)op.draw->record_canvas(s.shadow.Get(),{nullptr,nullptr,+[](void*,ID3D11View* view,ID3D11Resource*){return view;}},s.canvasExtent,s.canvasExtent);
            else op(s.shadow.Get(),s.finalColor.Get());if(tracker)tracker->reset();return;
        }
        if(!op.draw&&s.presentationColor){
            auto isMapped=[&](const void* token){auto image=stageImage(token,postUi);return image&&image!=token;};
            const bool wholeMapped=(op.initializesColor&&std::any_of(op.access.writes.begin(),op.access.writes.end(),isMapped))||(op.copyTarget&&op.copySource&&(isMapped(op.copyTarget)||isMapped(op.copySource)));
            if(wholeMapped){

                struct RootScope{State& s;ID3D11Resource* before;~RootScope(){s.scopedCanvasRoot=before;}}rootScope{s,s.scopedCanvasRoot};s.scopedCanvasRoot=postUi?s.presentationColor.Get():s.worldColor.Get();
                if(multisampleDirty)resolveUi();op(s.shadow.Get(),s.finalColor.Get());mirrorFilterCopy(op,tracker);if(tracker)tracker->reset();return;
            }
            std::map<ID3D11Resource*,ID3D11Resource*> mapped;
            for(auto token:op.access.reads)if(auto image=stageImage(token,postUi);image&&image!=token)mapped[reinterpret_cast<ID3D11Resource*>(const_cast<void*>(token))]=image;
            for(auto token:op.access.writes)if(auto image=stageImage(token,postUi);image&&image!=token){auto native=reinterpret_cast<ID3D11Resource*>(const_cast<void*>(token));mapped[native]=image;}
            if(!mapped.empty()){

                resolveUi();s.record_native_canvas_operation(op,s.finalColor.Get(),mapped);if(tracker)tracker->reset();return;
            }
        }
        const bool projected=op.draw&&op.draw->is_projected_ui(s.finalColor.Get());
        if(multisampleDirty){const auto access=op.draw?op.draw->replay_access(s.finalColor.Get()):op.access;auto canvas=[&](const auto& resources){return std::any_of(resources.begin(),resources.end(),[&](auto r){return r==s.finalColor.Get()||r==texture(s.finalColor.Get())||r==s.presentationColor.Get();});};if(canvasReadUsers.contains(&op)||!projected&&(canvas(access.reads)||canvas(access.writes)))resolveUi();}
        if(canvasReadUsers.contains(&op)&&!(postUi&&op.draw&&s.nativeCanvasColors.contains(op.draw->native_state().color))&&!(postUi&&op.copyTarget&&s.canvasImages.contains(op.copyTarget))){if(!s.canvasReadBlit)s.canvasReadBlit=std::make_unique<TextureBlit>(s.device.Get());s.canvasReadBlit->record(s.shadow.Get(),s.presentationColor.Get(),texture(s.finalColor.Get()),s.presentationFormat);if(tracker)tracker->reset();}
        if(!nativeCanvas&&s.presentationColor&&op.draw&&(op.draw->native_state().color==s.finalColor.Get()||(postUi&&s.nativeCanvasColors.contains(op.draw->native_state().color)))){
            const auto desc=op.draw->color_target_desc();require(desc.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&desc.Texture2D.MipSlice==0,"Presentation color view shape");const bool ui=op.draw->is_projected_ui(s.finalColor.Get());const bool presentation=ui||postCanvasDraws.contains(&op);auto* image=presentation?s.presentationColor.Get():s.worldColor.Get();if(postUi)if(auto native=s.nativeCanvasColors.find(op.draw->native_state().color);native!=s.nativeCanvasColors.end())image=native->second.Get();const auto extent=presentation||s.worldColor==s.presentationColor?s.config.presentationExtent:s.mainExtent;
            if(s.presentationFormat!=DXGI_FORMAT_UNKNOWN)require(s.presentationFormat==desc.Format,"UI resolve transfer format");s.presentationFormat=desc.Format;
            if(ui&&s.uiMultisampleColor){if(!multisampleDirty){s.uiMultisampleBlit->record(s.shadow.Get(),s.presentationColor.Get(),s.uiMultisampleColor.Get(),desc.Format);if(tracker)tracker->reset();multisampleDirty=true;}image=s.uiMultisampleColor.Get();}
            auto& view=s.presentationViews[{image,desc.Format}];if(!view){auto targetDesc=desc;if(image==s.uiMultisampleColor.Get())targetDesc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DMS;check(s.device->CreateRenderTargetView(image,&targetDesc,&view),"Presentation color view");}if(s.presentationFormat!=DXGI_FORMAT_UNKNOWN)require(s.presentationFormat==desc.Format,"Final color views disagree on transfer format");s.presentationFormat=desc.Format;
            if(auto constants=s.uiFilterGpuConstants.find(op.draw.get());constants!=s.uiFilterGpuConstants.end()){for(const auto& resize:constants->second)resize->record(s.shadow.Get());if(tracker)tracker->reset();}
            exactMask(*op.draw,extent);try{op.draw->record_resized_target(s.shadow.Get(),s.finalColor.Get(),view.Get(),s.canvasExtent.width,s.canvasExtent.height,extent.width,extent.height,s.config.compactEyeBindings?tracker:nullptr);}catch(const std::exception& e){if(s.config.presentationFailure)s.config.presentationFailure(*op.draw,e.what());throw;}if(tracker&&!s.config.compactEyeBindings)tracker->reset();
        }else if(tracker&&s.config.compactEyeBindings&&op.draw)op.draw->record_routed(s.shadow.Get(),s.finalColor.Get(),tracker);else{op(s.shadow.Get(),s.finalColor.Get());if(tracker)tracker->reset();}
        mirrorFilterCopy(op,tracker);
    };
    if(s.config.auditResolution){
      for(const auto& op:s.operations)if(op.draw){const auto native=op.draw->native_state();if(!native.color)continue;const auto id=reinterpret_cast<uintptr_t>(native.color);auto row=std::find_if(s.resolutionAudit.begin(),s.resolutionAudit.end(),[&](const auto& item){return item.resource==id;});if(row==s.resolutionAudit.end()){ComPtr<ID3D11Texture2D> image;check(native.color->QueryInterface(IID_PPV_ARGS(&image)),"Audit target image");D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);s.resolutionAudit.push_back({id,desc.Width,desc.Height,UINT(desc.Format)});row=std::prev(s.resolutionAudit.end());}++row->draws;row->uiDraws+=op.draw->is_projected_ui(s.finalColor.Get());bool tracked{};for(const auto& camera:s.cameras)if(camera.tracked&&op.draw->vertex_constant(camera.layout.slot).captured==camera.override.Get())tracked=true;row->worldDraws+=tracked;}
    }
    std::vector<size_t> motionDraws;ComPtr<ID3D11Texture2D> fgDepth;DXGI_FORMAT fgDepthFormat{};uint64_t fgGuideBytes{};bool splitUi{};
    if(s.config.motionVerifier||s.presentationColor){
        temporalInsert=s.operations.size();for(size_t index=0;index<s.operations.size();++index)if(s.operations[index].draw&&s.operations[index].draw->is_ui_content(s.finalColor.Get())){temporalInsert=index;break;}
        temporalInsert=std::min(temporalInsert,uiPreparationStart);

        while(temporalInsert&&temporalInsert<s.operations.size()){
            const auto& before=s.operations[temporalInsert-1];
            if((before.draw&&before.draw->is_projected_ui(s.finalColor.Get()))||(before.mirror&&s.ui->mirrored_depth(before.mirror)))--temporalInsert;else break;
        }

        bool tail=!mixedUiPrefix;std::string tailBarrier=mixedUiPrefix?" UI dependency crosses primary world work":std::string{};
        for(size_t index=temporalInsert;index<s.operations.size();++index){const auto& op=s.operations[index];
            if(op.draw&&op.draw->is_projected_ui(s.finalColor.Get()))continue;
            if(op.mirror&&s.ui->mirrored_depth(op.mirror))continue;
            const auto access=op.draw?op.draw->replay_access(s.finalColor.Get()):op.access;
            auto canvas=[&](const auto& resources){return std::any_of(resources.begin(),resources.end(),[&](auto token){return token==s.finalColor.Get()||token==texture(s.finalColor.Get());});};
            if(s.presentationColor&&canvas(access.reads))canvasReadUsers.insert(&op);
            if(op.draw&&op.draw->native_state().color==s.finalColor.Get())postCanvasDraws.insert(&op);
            if(!access.known){if(tailBarrier.empty()){tailBarrier=" index="+std::to_string(index)+" draw="+std::to_string(bool(op.draw))+" reads_canvas="+std::to_string(canvas(access.reads))+" writes_canvas="+std::to_string(canvas(access.writes));if(op.draw&&s.config.retainReference&&s.config.presentationFailure)s.config.presentationFailure(*op.draw,("UI_TAIL_BARRIER"+tailBarrier).c_str());}tail=false;}
        }
        if(!tail&&s.presentationColor){

            s.worldColor=s.presentationColor;s.presentationBlit.reset();
            s.temporalReason="Interleaved canvas dependencies; native stereo composition";
        }

        if(s.presentationColor&&s.presentationColor==s.config.presentationImage&&s.worldColor==s.presentationColor){D3D11_TEXTURE2D_DESC desc{};s.presentationColor->GetDesc(&desc);auto replacement=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(replacement.As(&s.presentationColor),"Private connected-canvas presentation");s.worldColor=s.presentationColor;}
        if(s.config.uiFilterAudit)for(size_t i=temporalInsert;i<s.operations.size();++i)if(auto& draw=s.operations[i].draw){const auto n=draw->native_state();if(n.color!=s.finalColor.Get()||draw->is_projected_ui(s.finalColor.Get())||!s.ui->mirrored_depth(n.depthResource))continue;D3D11_DEPTH_STENCIL_DESC d{};d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;d.DepthFunc=D3D11_COMPARISON_LESS;if(n.depth)n.depth->GetDesc(&d);if(uses_depth_stencil(d)){if(s.config.presentationFailure)s.config.presentationFailure(*draw,("UI_CANVAS_SHARED_DEPTH index="+std::to_string(i)+" depth="+std::to_string(reinterpret_cast<uintptr_t>(n.depthResource))+" write="+std::to_string(d.DepthWriteMask)).c_str());}}

        if(s.presentationColor){
            std::set<ID3D11Resource*> targets{s.finalColor.Get()};auto sameCanvas=[&](ID3D11Resource* resource){if(!resource)return false;ComPtr<ID3D11Texture2D> image;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return false;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);return d.Width==s.canvasExtent.width&&d.Height==s.canvasExtent.height&&d.MipLevels==1&&d.ArraySize==1&&d.SampleDesc.Count==1&&snapshot_pixel_bytes(d.Format)==4;};
            bool changed=true;while(changed){changed=false;for(size_t i=temporalInsert;i<s.operations.size();++i){const auto& op=s.operations[i];ID3D11Resource* output{};bool reads{};if(op.draw){output=op.draw->native_state().color;for(UINT slot=0;slot<16&&!reads;++slot)reads=targets.contains(op.draw->pixel_resource(slot));}else if(op.copyNativeSource){output=op.copyNativeTarget;reads=targets.contains(op.copyNativeSource);}if(reads&&sameCanvas(output)&&targets.insert(output).second)changed=true;}}
            bool compatibleDepth=true;for(size_t i=temporalInsert;i<s.operations.size();++i)if(auto& draw=s.operations[i].draw){const auto n=draw->native_state();if(n.color==s.finalColor.Get()||!targets.contains(n.color)||!n.depthView||!n.depthResource)continue;D3D11_DEPTH_STENCIL_DESC d{};d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;d.DepthFunc=D3D11_COMPARISON_LESS;if(n.depth)n.depth->GetDesc(&d);if(uses_depth_stencil(d)&&!s.ui->mirrored_depth(n.depthResource)){compatibleDepth=false;if(s.config.uiFilterAudit&&s.config.presentationFailure)s.config.presentationFailure(*draw,("UI_CANVAS_AUX_DEPTH index="+std::to_string(i)+" depth="+std::to_string(reinterpret_cast<uintptr_t>(n.depthResource))+" write="+std::to_string(d.DepthWriteMask)).c_str());}}
            const auto extraCanvasBytes=uint64_t(targets.size()-1)*s.config.presentationExtent.width*s.config.presentationExtent.height*4;

            if(targets.size()>1&&compatibleDepth&&s.used<=s.config.budgetBytes&&extraCanvasBytes<=s.config.budgetBytes-s.used){s.nativeCanvasColors[s.finalColor.Get()]=s.presentationColor;s.canvasImages[texture(s.finalColor.Get())]=s.presentationColor;
                for(auto target:targets)if(target!=s.finalColor.Get()){const auto found=s.textures.find(target);if(found==s.textures.end())continue;ComPtr<ID3D11Texture2D> input;check(found->second.working.As(&input),"Connected canvas texture");D3D11_TEXTURE2D_DESC d{};input->GetDesc(&d);d.Width=s.config.presentationExtent.width;d.Height=s.config.presentationExtent.height;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=d.MiscFlags=0;d.BindFlags|=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;auto resource=s.allocate_texture(d,s.used,s.config.budgetBytes);ComPtr<ID3D11Texture2D> image;check(resource.As(&image),"Connected native canvas type");s.nativeCanvasColors.emplace(target,image);s.canvasImages[found->second.working.Get()]=image;}
                for(size_t i=temporalInsert;i<s.operations.size();++i){const auto& op=s.operations[i];if(!op.draw)continue;const auto n=op.draw->native_state();if(auto target=s.nativeCanvasColors.find(n.color);target!=s.nativeCanvasColors.end()){s.canvasImages[op.draw->captured_color_resource()]=target->second;postCanvasDraws.insert(&op);if(n.color!=s.finalColor.Get()&&n.depthView&&n.depthResource){D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;if(n.depth)n.depth->GetDesc(&depth);if(uses_depth_stencil(depth))if(auto mirror=s.ui->mirrored_depth(n.depthResource)){D3D11_DEPTH_STENCIL_VIEW_DESC d{};n.depthView->GetDesc(&d);ComPtr<ID3D11DepthStencilView> view;check(s.device->CreateDepthStencilView(mirror,&d,&view),"Connected native canvas depth");op.draw->override_resized_depth(view.Get());}}}}
                s.canvasRecording=true;for(size_t i=temporalInsert;i<s.operations.size();++i)if(auto& draw=s.operations[i].draw)if(s.nativeCanvasColors.contains(draw->native_state().color))draw->override_resized_views({&s,nullptr,&State::canvas_routing_view});s.canvasRecording=false;
            }
        }

        if(s.presentationColor)for(size_t i=temporalInsert;i<s.operations.size();++i){auto& op=s.operations[i];if(!op.draw||!s.uiFilterDraws.contains(op.draw.get())||op.draw->native_state().color!=s.finalColor.Get()||op.draw->is_projected_ui(s.finalColor.Get()))continue;
            s.nativeUiFilterReason="Verified filter; no matching full canvas copy";auto input=op.draw->captured_pixel_resource(0);ComPtr<ID3D11Resource> mapped;if(auto native=s.nativeCanvasColors.find(op.draw->pixel_resource(0));native!=s.nativeCanvasColors.end())mapped=native->second;size_t producer=SIZE_MAX;for(size_t j=temporalInsert;j<i;++j)if(s.operations[j].copyTarget==input)producer=j;
            if(!mapped&&(producer==SIZE_MAX||(s.operations[producer].copySource!=texture(s.finalColor.Get())&&s.operations[producer].copyNativeSource!=s.finalColor.Get()))){s.nativeUiFilterReason="Verified filter copy proof: producer="+std::to_string(producer==SIZE_MAX?-1:static_cast<long long>(producer))+" input_is_final="+std::to_string(input==texture(s.finalColor.Get()))+" native_source_final="+std::to_string(producer!=SIZE_MAX&&s.operations[producer].copyNativeSource==s.finalColor.Get());continue;}
            auto vb=op.draw->vertex_constant(0),pb=op.draw->pixel_constant(0);if(!vb.captured||!pb.captured)continue;
            const float sx=float(s.config.presentationExtent.width)/s.canvasExtent.width,sy=float(s.config.presentationExtent.height)/s.canvasExtent.height;
            ComPtr<ID3D11Texture2D> source;check(input->QueryInterface(IID_PPV_ARGS(&source)),"Native filter input texture");D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);if(d.Width!=s.canvasExtent.width||d.Height!=s.canvasExtent.height||d.SampleDesc.Count!=1||d.MipLevels!=1||d.ArraySize!=1)continue;d.Width=s.config.presentationExtent.width;d.Height=s.config.presentationExtent.height;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=d.MiscFlags=0;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;ComPtr<ID3D11Resource> image=mapped;if(!image){if(auto existing=s.uiFilterCopies.find(&s.operations[producer]);existing!=s.uiFilterCopies.end())image=existing->second;else image=s.allocate_texture(d,s.used,s.config.budgetBytes);}
            auto constant=[&](DrawSnapshot::Constant binding,bool vertex){auto known=s.cpuFrozen.find(binding.captured);if(known!=s.cpuFrozen.end()){auto data=native_ui_filter_constants({known->second->data(),known->second->size()},binding.first,vertex,sx,sy);if(!data.empty()){auto out=s.allocate(binding.captured);ComPtr<ID3D11Buffer> buffer;check(out.As(&buffer),"Native filter constant type");s.shadow->UpdateSubresource(buffer.Get(),0,nullptr,data.data(),0,0);s.uiFilterConstants.push_back(buffer);return buffer;}}
                auto resize=std::make_unique<NativeUiConstantResize>(s.device.Get(),binding.captured,binding.first,vertex,sx,sy,s.used,s.config.budgetBytes);ComPtr<ID3D11Buffer> output=resize->output();s.uiFilterGpuConstants[op.draw.get()].push_back(std::move(resize));return output;};
            auto vertex=constant(vb,true),pixel=constant(pb,false);op.draw->override_resized_vertex_constant(vertex.Get());op.draw->override_pixel_constant(0,pixel.Get());op.draw->override_pixel_texture(0,image.Get());if(!mapped)s.uiFilterCopies.emplace(&s.operations[producer],image);++s.nativeUiFilters;s.nativeUiFilterReason=mapped?"Native connected canvas and filter constants preserved":"Full-resolution copy and system constants preserved";
        }
        splitUi=tail&&bool(s.presentationColor);
        if(s.config.motionVerifier&&!s.uiOnly){
            const auto target=s.worldColor?s.worldColor.Get():texture(s.finalColor.Get());D3D11_TEXTURE2D_DESC targetDesc{};target->GetDesc(&targetDesc);targetDesc.Width=s.mainExtent.width;targetDesc.Height=s.mainExtent.height;const State::DepthCandidate* selected{};
            for(const auto& [key,candidate]:s.depthCandidates)if(candidate.width==targetDesc.Width&&candidate.height==targetDesc.Height)for(const auto& camera:s.cameras)if(camera.tracked&&camera.override.Get()==candidate.camera.Get()&&(!selected||candidate.weight>selected->weight))selected=&candidate;
            if(!selected)s.temporalReason="No accepted world-input-sized depth";else if(!tail)s.temporalReason="Post-UI resource dependencies unavailable"+tailBarrier;else{

                ComPtr<ID3D11Texture2D> depth;ID3D11Resource* depthIdentity{};bool mixedDepth{};UINT candidateCount{};std::vector<size_t> motion;
                for(size_t index=0;index<temporalInsert;++index){const auto& op=s.operations[index];if(!op.draw)continue;const auto native=op.draw->native_state();if(native.depthResource!=selected->resource.Get())continue;bool accepted{};for(const auto& camera:s.cameras)if(camera.tracked&&op.draw->vertex_constant(camera.layout.slot).captured==camera.override.Get())accepted=true;if(!accepted)continue;
                    auto resource=op.draw->render_depth_resource();if(!resource||(depthIdentity&&depthIdentity!=resource)){mixedDepth=true;break;}if(!depth){if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&depth)))){mixedDepth=true;break;}depthIdentity=resource;}++candidateCount;if(op.motion)motion.push_back(index);
                }
                D3D11_TEXTURE2D_DESC actual{};if(depth)depth->GetDesc(&actual);
                if(mixedDepth)s.temporalReason="World draws require multiple private depth versions";
                else if(!depth)s.temporalReason="No private world depth version";
                else if(actual.Width!=targetDesc.Width||actual.Height!=targetDesc.Height)s.temporalReason="World depth follows a differently sized shared UI canvas";
                else{const auto extra=uint64_t(targetDesc.Width)*targetDesc.Height*14;require(extra<=s.config.budgetBytes-s.used,"temporal surface byte budget");s.temporal=std::make_unique<TemporalSurface>(s.device.Get(),depth.Get(),selected->format,+[](void* state,const D3D11_TEXTURE2D_DESC& desc,uint64_t& used,uint64_t budget){return static_cast<State*>(state)->allocate_texture(desc,used,budget);},&s,&s.used,s.config.budgetBytes);
                    s.fgDepthSource=depth;s.fgDepthFormat=selected->format;if(s.config.captureEndpointInputs){for(auto i:motion)s.fgDraws.push_back({UINT(i),s.operations[i].draw,s.operations[i].motion});}
                    if(!s.endpointOverrides.empty()&&std::all_of(motion.begin(),motion.end(),[&](size_t i){return s.endpointOverrides.contains(UINT(i));})){fgDepth=depth;fgDepthFormat=selected->format;fgGuideBytes=extra;}
                    s.stats.temporalCandidates=candidateCount;s.stats.temporalDraws=UINT(motion.size());motionDraws=std::move(motion);
                    s.temporalReason="World-input depth and object motion recorded before output-resolution HUD";splitUi=true;
                    if(s.config.enableLateUiCompositeProof){
                        s.lateUiSafe=true;
                        s.lateUiReason="Validated projected UI tail";UINT canvasTransfers{};

                        std::unordered_map<const void*,ComPtr<IUnknown>> identities;
                        auto identity=[&](const void* p)->const void*{if(!p)return nullptr;if(auto it=identities.find(p);it!=identities.end())return it->second.Get();ComPtr<IUnknown> id;check(reinterpret_cast<IUnknown*>(const_cast<void*>(p))->QueryInterface(IID_PPV_ARGS(&id)),"Late layer resource identity");return identities.emplace(p,std::move(id)).first->second.Get();};
                        auto accesses=[&](const State::Operation& op){
                            auto access=op.draw?op.draw->replay_access(s.finalColor.Get()):op.access;

                            if(!op.draw&&!op.initializesColor&&!op.copyNativeTarget)
                                access.reads.insert(access.reads.end(),access.writes.begin(),access.writes.end());
                            for(auto& p:access.reads)p=identity(p);for(auto& p:access.writes)p=identity(p);
                            return access;
                        };
                        std::vector<ReplayAccess> layerAccess;layerAccess.reserve(s.operations.size());
                        std::vector<bool> fullWrites;fullWrites.reserve(s.operations.size());
                        for(const auto& op:s.operations){layerAccess.push_back(accesses(op));fullWrites.push_back(op.initializesColor||op.copyNativeTarget);}
                        const auto visible=contributing_late_replay(layerAccess,fullWrites,{identity(texture(s.finalColor.Get())),identity(s.presentationColor.Get())});
                        LateReplayResources resources;std::unordered_set<const void*> initializedColors;
                        for(const auto& camera:s.cameras)if(camera.tracked||camera.secondary)resources.sensitive(identity(camera.secondary?camera.secondaryOverride.Get():camera.override.Get()));
                        for(size_t i=0;i<temporalInsert;++i)resources.prefix(layerAccess[i]);

                        for(auto p:{static_cast<ID3D11Resource*>(s.finalColor.Get()),static_cast<ID3D11Resource*>(texture(s.finalColor.Get())),static_cast<ID3D11Resource*>(s.presentationColor.Get())}){resources.replace(identity(p));initializedColors.insert(identity(p));}
                        for(const auto& camera:s.cameras)if(camera.secondary)resources.replace(identity(camera.secondaryOverride.Get()));
                        for(const auto& op:s.operations)if(op.draw)if(auto mirror=s.ui->mirrored_depth(op.draw->native_state().depthResource);mirror&&mirror!=s.fgDepthSource.Get())resources.replace(identity(mirror));
                        std::set<ID3D11Resource*> lateCanvases{s.finalColor.Get()};
                        auto routedCanvas=[&](ID3D11Resource* image){return image&&(image==s.finalColor.Get()||s.nativeCanvasColors.contains(image));};
                        for(size_t i=temporalInsert;i<s.operations.size();++i){const auto& op=s.operations[i];
                            auto access=layerAccess[i];
                            if(op.draw){
                                const auto n=op.draw->native_state();D3D11_DEPTH_STENCIL_DESC d{};d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;d.DepthFunc=D3D11_COMPARISON_LESS;if(n.depth)n.depth->GetDesc(&d);

                                if(!uses_depth_stencil(d)||!n.depthView){const auto p=identity(op.draw->render_depth_resource());std::erase(access.reads,p);std::erase(access.writes,p);}
                            }
                            if(access.known&&!visible[i]){resources.late(access,resources.available(access));continue;}
                            if(!op.draw&&!op.access.known){if(s.lateUiSafe)s.lateUiReason="Unknown post-HUD operation index="+std::to_string(i);s.lateUiSafe=false;}
                            if(op.draw){
                                const auto output=op.draw->native_state().color;
                                const bool existing=op.draw->ui_state().geometry||op.draw->is_projected_ui(s.finalColor.Get())||s.uiFilterDraws.contains(op.draw.get())||s.uiMaskDraws.contains(op.draw.get());
                                bool transfer{};
                                if(!existing)if(auto slot=s.ui->canvas_copy_source(*op.draw)){auto* input=op.draw->pixel_resource(*slot);transfer=lateCanvases.contains(input)&&routedCanvas(input)&&routedCanvas(output);}
                                if(transfer){lateCanvases.insert(output);++canvasTransfers;for(auto p:access.writes)initializedColors.insert(p);}
                                bool independentScene{},canvasPass{};const auto n=op.draw->native_state();
                                const char* layerReason="CAMERA_OR_TARGET_UNPROVEN";
                                if(!existing&&!transfer){
                                    bool secondary{},primary{};
                                    for(const auto& camera:s.cameras){const auto bound=op.draw->vertex_constant(camera.layout.slot).captured;if(camera.tracked&&bound==camera.override.Get())primary=true;if(camera.decoded&&camera.secondary&&bound==camera.secondaryOverride.Get())secondary=true;}
                                    D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;depth.DepthFunc=D3D11_COMPARISON_LESS;if(n.depth)n.depth->GetDesc(&depth);
                                    const auto mirror=s.ui->mirrored_depth(n.depthResource);
                                    const bool independentDepth=!n.depthView||!uses_depth_stencil(depth)||(mirror&&mirror!=s.fgDepthSource.Get()&&op.draw->render_depth_resource()==mirror);
                                    const bool initialized=initializedColors.contains(identity(op.draw->captured_color_resource()));
                                    const bool inputs=resources.available(access);
                                    if(!initialized)layerReason="TARGET_NOT_INITIALIZED_IN_LAYER";
                                    else if(!independentDepth)layerReason="DEPTH_DEPENDS_ON_WORLD";
                                    else if(!inputs)layerReason="INPUT_DEPENDS_ON_EARLIER_EYE";
                                    else if(primary)layerReason="PRIMARY_WORLD_CAMERA";
                                    else{
                                        independentScene=secondary;
                                        canvasPass=!secondary&&!access.eye&&s.ui->canvas_shader(*op.draw)&&routedCanvas(output);
                                    }
                                    if(independentScene){s.lateSceneViews=true;++s.lateSceneDraws;}
                                    if(canvasPass)++s.lateCanvasPasses;
                                }
                                const bool accepted=existing||transfer||independentScene||canvasPass;
                                resources.late(access,accepted);
                                if(!accepted){lateCanvases.erase(output);if(s.lateUiSafe){s.lateUiReason="Unproven post-HUD draw index="+std::to_string(i)+" layer_reason="+layerReason;if(auto why=s.nearOverlayRejections.find(op.draw.get());why!=s.nearOverlayRejections.end())s.lateUiReason+=" plane_reason="+std::string(why->second);}s.lateUiSafe=false;}
                            }else if(op.copyNativeTarget){
                                const bool ready=resources.available(access);resources.late(access,ready);
                                if(ready)for(auto p:access.writes)initializedColors.insert(p);
                                if(lateCanvases.contains(op.copyNativeSource)&&routedCanvas(op.copyNativeSource)&&routedCanvas(op.copyNativeTarget))lateCanvases.insert(op.copyNativeTarget);
                                else lateCanvases.erase(op.copyNativeTarget);
                            }else{
                                const bool ready=resources.available(access);resources.late(access,ready);
                                if(ready&&op.initializesColor)for(auto p:access.writes)initializedColors.insert(p);
                                if(!op.access.known)s.lateUiSafe=false;

                                for(auto it=lateCanvases.begin();it!=lateCanvases.end();){auto writes=[&](const void* token){return std::find(op.access.writes.begin(),op.access.writes.end(),token)!=op.access.writes.end();};if(*it!=s.finalColor.Get()&&(writes(*it)||writes(texture(*it))))it=lateCanvases.erase(it);else ++it;}
                            }
                        }
                        if(s.lateUiSafe)s.lateUiReason="Validated late layer; canvas transfers="+std::to_string(canvasTransfers)+" stereo draws="+std::to_string(s.lateSceneDraws)+" canvas passes="+std::to_string(s.lateCanvasPasses);
                    }
                }
            }
        }
    }
    if(splitUi&&s.presentationColor)for(size_t i=0;i<temporalInsert;++i)if(i<prefixVisible.size()&&prefixVisible[i]){const auto& op=s.operations[i];if(op.draw){if(op.draw->samples_resource(s.finalColor.Get(),texture(s.finalColor.Get())))logicalWorldCanvas=true;}else if(!op.initializesColor&&std::find(op.access.writes.begin(),op.access.writes.end(),texture(s.finalColor.Get()))!=op.access.writes.end())logicalWorldCanvas=true;}
    if(logicalWorldCanvas)s.temporalReason+="; native world canvas dependencies preserved";
    auto publishWorldCanvas=[&]{if(logicalWorldCanvas)bridgeColor(texture(s.finalColor.Get()),s.worldColor.Get());};
    std::map<size_t,std::vector<size_t>> feedbackReplayAt;
    std::set<size_t> unusedFeedbackProducers;
    if(!feedbackProducers.empty()&&!splitUi){

        for(const auto& restore:feedbackRestore){restore.draw->override_pixel_resource(restore.slot,restore.original.Get());restore.draw->override_ui(restore.ui.geometry,restore.ui.matrix,restore.ui.clip,restore.ui.raster,restore.ui.depth,restore.ui.canvasOperation);if(restore.ui.pixel)restore.draw->override_ui_pixel(restore.ui.pixel);++s.stats.viewCreations;}
        s.stats.nativeUiScreenBindings=0;feedbackProducers.clear();
    }
    if(!feedbackProducers.empty()&&splitUi){
        for(auto index:feedbackProducers)feedbackReplayAt[std::max(index,temporalInsert)].push_back(index);
        std::vector<ReplayAccess> access;access.reserve(s.operations.size());for(const auto& op:s.operations)access.push_back(op.draw?op.draw->replay_access(s.finalColor.Get()):op.access);
        const auto visible=contributing_replay(access,{texture(s.finalColor.Get())});
        for(auto index:feedbackProducers)if(!visible[index]&&!s.uiFilterCopies.contains(&s.operations[index]))unusedFeedbackProducers.insert(index);
    }

    if(s.presentationColor&&s.presentationColor==s.config.presentationImage){
        if(s.worldColor==s.presentationColor){D3D11_TEXTURE2D_DESC desc{};s.presentationColor->GetDesc(&desc);auto replacement=s.allocate_texture(desc,s.used,s.config.budgetBytes);check(replacement.As(&s.presentationColor),"Private fallback presentation");s.worldColor=s.presentationColor;}
        else ++s.stats.aliasedPresentation;
    }
    if(!feedbackProducers.empty()&&splitUi)s.screenFeedbackImages[texture(s.finalColor.Get())]=s.presentationColor;
    const auto recordTemporal=[&](bool fg=false){auto* target=fg?s.fgTemporal.get():s.temporal.get();if(!target)return;target->record_begin(s.shadow.Get());DrawSnapshot::MotionBindingTracker motionBindings;for(auto index:motionDraws){const auto* endpoint=fg?&s.endpointOverrides.at(UINT(index)).binding:nullptr;s.operations[index].draw->record_motion(s.shadow.Get(),*target,s.operations[index].motion.Get(),s.config.compactMotionBindings?&motionBindings:nullptr,endpoint);}target->record_finalize(s.shadow.Get());};
    auto recordFeedback=[&](size_t operationIndex){
        if(auto found=feedbackReplayAt.find(operationIndex);found!=feedbackReplayAt.end()){
            resolveUi();s.screenFeedbackRecording=true;
            struct EndFeedback{State& s;~EndFeedback(){s.screenFeedbackRecording=false;}} endFeedback{s};
            for(auto index:found->second){const auto& producer=s.operations[index];
                if(producer.draw){ComPtr<ID3D11Texture2D> original,output;check(producer.draw->captured_color_resource()->QueryInterface(IID_PPV_ARGS(&original)),"Feedback native producer target");check(s.canvas_resource(original.Get())->QueryInterface(IID_PPV_ARGS(&output)),"Feedback eye producer target");D3D11_TEXTURE2D_DESC a{},b{};original->GetDesc(&a);output->GetDesc(&b);producer.draw->record_canvas(s.shadow.Get(),{&s,nullptr,&State::canvas_routing_view},{a.Width,a.Height},{b.Width,b.Height});}
                else{s.shadow->ClearState();s.canvas_copy(s.shadow.Get(),producer.copyTarget,producer.copySource);}
                ++s.stats.nativeUiScreenReplays;
            }
            return true;
        }
        return false;
    };
    if(s.config.shareInvariantPasses&&s.config.validateSharedPasses){bool split{};for(size_t index=0;index<s.operations.size();++index){if(splitUi&&index==temporalInsert){publishWorldCanvas();finishShadow(&s.fullProjectedCommands,"full projected world graph");split=true;}recordFeedback(index);if(!unusedFeedbackProducers.contains(index))recordPresentation(s.operations[index],nullptr);}finishShadow(split?&s.fullProjectedUiCommands:&s.fullProjectedCommands,"full projected comparison graph");}
    bool separated{};DrawSnapshot::BindingTracker bindings;auto finishWorld=[&]{publishWorldCanvas();finishShadow(&s.eyeCommands,"world graph finish");recordTemporal();finishShadow(&s.motionCommands,"ordinary motion graph finish");separated=true;bindings.reset();};auto recordEye=[&](const State::Operation& operation){
        const auto operationIndex=size_t(&operation-s.operations.data());
        if(splitUi&&temporalInsert<s.operations.size()&&operationIndex==temporalInsert)finishWorld();
        if(recordFeedback(operationIndex))bindings.reset();
        if(unusedFeedbackProducers.contains(operationIndex)){++s.stats.nativeUiScreenPruned;return;}
        recordPresentation(operation,&bindings);
#ifdef P5R_FRAME_UI_TRACE
        if(s.config.presentationTrace&&s.presentationColor&&operation.draw&&s.traceSteps.size()<512){
            const auto index=size_t(&operation-s.operations.data());const auto native=operation.draw->native_state();
            auto capture=[&](ID3D11Resource* resource,size_t label){if(!resource)return;ComPtr<ID3D11Texture2D> source;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&source))))return;D3D11_TEXTURE2D_DESC original{};source->GetDesc(&original);if(original.SampleDesc.Count!=1||original.ArraySize!=1||!(original.BindFlags&D3D11_BIND_SHADER_RESOURCE))return;
#ifdef P5R_FRAME_UI_EDGE_TRACE
                if(original.Width!=s.config.presentationExtent.width||original.Height!=s.config.presentationExtent.height||snapshot_pixel_bytes(original.Format)!=4)return;
                const UINT traceWidth=std::min(1024u,original.Width),traceHeight=std::min(128u,original.Height);const auto top=float(original.Height)*(1-std::tan(1.22173048f/2)/(float(s.canvasExtent.width)/s.canvasExtent.height)/std::tan(.87f))*.5f;const UINT x=(original.Width-traceWidth)/2,y=UINT(std::clamp(top-float(traceHeight)/2,0.f,float(original.Height-traceHeight)));D3D11_TEXTURE2D_DESC d{};d.Width=traceWidth;d.Height=traceHeight;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;ComPtr<ID3D11Texture2D> tile;auto allocated=s.allocate_texture(d,s.used,s.config.budgetBytes);check(allocated.As(&tile),"UI edge trace tile");const D3D11_BOX region{x,y,0,x+traceWidth,y+traceHeight,1};s.shadow->ClearState();s.shadow->CopySubresourceRegion(tile.Get(),0,0,0,0,source.Get(),0,&region);D3D11_BLEND_DESC b{};D3D11_DEPTH_STENCIL_DESC z{};if(native.blend)native.blend->GetDesc(&b);if(native.depth)native.depth->GetDesc(&z);s.traceSteps.push_back({label,tile,b,z});bindings.reset();return;
#endif
                D3D11_TEXTURE2D_DESC desc{};desc.Width=256;desc.Height=std::clamp(UINT(256ull*original.Height/original.Width),1u,512u);desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;ComPtr<ID3D11Texture2D> image;check(s.device->CreateTexture2D(&desc,nullptr,&image),"Trace image");if(!s.traceBlit)s.traceBlit=std::make_unique<TextureBlit>(s.device.Get());s.traceBlit->record(s.shadow.Get(),source.Get(),image.Get(),desc.Format);D3D11_BLEND_DESC blend{};D3D11_DEPTH_STENCIL_DESC depth{};if(native.blend)native.blend->GetDesc(&blend);if(native.depth)native.depth->GetDesc(&depth);s.traceSteps.push_back({label,image,blend,depth});bindings.reset();};
            if(index>=temporalInsert||native.color==s.finalColor.Get()){auto* color=native.color==s.finalColor.Get()?s.presentationColor.Get():operation.draw->captured_color_resource();if(auto mapped=s.nativeCanvasColors.find(native.color);mapped!=s.nativeCanvasColors.end())color=mapped->second.Get();capture(color,index);auto* input=operation.draw->captured_pixel_resource(0);if(auto mapped=s.canvasImages.find(input);mapped!=s.canvasImages.end())input=mapped->second.Get();capture(input,100000+index);}
            if(s.config.presentationFailure)s.config.presentationFailure(*operation.draw,("GRAPH_OP_"+std::to_string(index)+"_final_"+std::to_string(native.color==s.finalColor.Get())).c_str());
        }
#endif
    };
    if(s.config.shareInvariantPasses){std::vector<ReplayAccess> access;access.reserve(s.operations.size());for(const auto& op:s.operations){auto data=op.draw?op.draw->replay_access(s.finalColor.Get()):op.access;if(s.presentationColor&&op.draw&&op.draw->native_state().color==s.finalColor.Get())data.eye=true;if(op.mirror)if(auto image=s.ui->mirrored_depth(op.mirror))data.writes.push_back(image);access.push_back(std::move(data));}std::vector<const void*> inputs;for(const auto& camera:s.cameras)if(camera.tracked)inputs.push_back(camera.override.Get());else if(camera.secondary)inputs.push_back(camera.secondaryOverride.Get());std::unordered_map<const void*,ComPtr<IUnknown>> identities;auto canonical=[&](const void* token)->const void*{if(auto found=identities.find(token);found!=identities.end())return found->second.Get();ComPtr<IUnknown> identity;check(reinterpret_cast<IUnknown*>(const_cast<void*>(token))->QueryInterface(IID_PPV_ARGS(&identity)),"replay resource identity");return identities.emplace(token,std::move(identity)).first->second.Get();};for(auto& op:access){for(auto& token:op.reads)token=canonical(token);for(auto& token:op.writes)token=canonical(token);}for(auto& token:inputs)token=canonical(token);if(splitUi)for(size_t i=temporalInsert;i<access.size();++i)access[i].eye=true;const auto partition=partition_replay(access,inputs);
        std::vector<const void*> copied;for(const auto& copy:s.nativeInvariants)copied.push_back(resource_identity(copy.frozen.Get()));
        auto nativePlan=NativeReusePlan{};nativePlan.shared.resize(partition.size());for(size_t i=0;i<partition.size();++i)nativePlan.shared[i]=!partition[i];if(s.config.reuseNativeInvariants)nativePlan=native_reuse_plan(access,partition,copied);else if(s.config.pruneUnusedPasses)nativePlan=native_reuse_plan(access,partition,{});
        for(size_t i=0;i<s.operations.size();++i)if(!partition[i]&&!nativePlan.shared[i])s.stats.nativeInvariantSkippedDraws+=bool(s.operations[i].draw);
        for(size_t i=0;i<s.operations.size();++i)if(!partition[i]&&nativePlan.shared[i]){recordEye(s.operations[i]);++s.stats.sharedOperations;s.stats.sharedDraws+=bool(s.operations[i].draw);}finishShadow(&s.sharedCommands,"shared graph finish");bindings.reset();
        for(size_t i=0;i<s.operations.size();++i)if(partition[i]){recordEye(s.operations[i]);++s.stats.eyeOperations;s.stats.eyeDraws+=bool(s.operations[i].draw);}
    }else for(const auto& operation:s.operations)recordEye(operation);if(s.temporal&&temporalInsert==s.operations.size())finishWorld();finishShadow(separated?&s.uiCommands:&s.eyeCommands,"eye graph finish");if(fgDepth&&s.used<=s.config.budgetBytes&&fgGuideBytes<=s.config.budgetBytes-s.used){

        try{s.fgTemporal=std::make_unique<TemporalSurface>(s.device.Get(),fgDepth.Get(),fgDepthFormat,+[](void* state,const D3D11_TEXTURE2D_DESC& desc,uint64_t& used,uint64_t budget){return static_cast<State*>(state)->allocate_texture(desc,used,budget);},&s,&s.used,s.config.budgetBytes,true);recordTemporal(true);finishShadow(&s.fgMotionCommands,"FG-only motion graph finish");}
        catch(...){ComPtr<ID3D11CommandList> discard;check(s.shadow.finish(&discard),"Discard failed FG guide recording");s.fgMotionCommands.Reset();s.fgTemporal.reset();}
    }if(s.config.retainReference)s.operations.clear();s.camerasReady=true;
}
bool FrameReplay::try_record_eye_commands()noexcept{try{record_eye_commands();return true;}catch(const std::exception& e){state_->preparationError=e.what();}catch(...){state_->preparationError="Unknown eye preparation error";}return false;}
std::string FrameReplay::preparation_error()const{return state_->preparationError;}
UINT FrameReplay::prepare_cameras(ID3D11DeviceContext* c,CameraSelector selector,void* user){const auto count=read_cameras(c,selector,user);if(count)record_eye_commands();return count;}

Extent FrameReplay::ui_canvas_extent()const{require(state_->camerasReady,"UI canvas unavailable");return state_->canvasExtent;}
Extent FrameReplay::presentation_extent()const{const auto& s=*state_;require(s.camerasReady,"Presentation extent unavailable");return s.config.presentationExtent.width?s.config.presentationExtent:s.canvasExtent;}
Extent FrameReplay::render_extent()const{require(state_->cameraDataReady,"Main render extent unavailable");return state_->mainExtent;}
std::vector<FrameReplay::ResolutionAudit> FrameReplay::resolution_audit()const{return state_->resolutionAudit;}
std::vector<FrameReplay::ResolutionBoundary> FrameReplay::resolution_boundary()const{
    const auto& s=*state_;std::vector<ResolutionBoundary> result;require(s.config.auditResolution&&s.cameraDataReady,"Resolution boundary audit disabled");
    for(size_t index=0;index<s.operations.size();++index){const auto& op=s.operations[index];if(!op.draw)continue;const auto native=op.draw->native_state();if(!native.color)continue;
        ComPtr<ID3D11Texture2D> output;if(FAILED(native.color->QueryInterface(IID_PPV_ARGS(&output))))continue;D3D11_TEXTURE2D_DESC target{};output->GetDesc(&target);

        const bool ui=op.draw->is_projected_ui(s.finalColor.Get());
        for(UINT slot=0;slot<16;++slot){const auto input=op.draw->pixel_resource(slot);if(!input)continue;ComPtr<ID3D11Texture2D> image;if(FAILED(input->QueryInterface(IID_PPV_ARGS(&image))))continue;D3D11_TEXTURE2D_DESC source{};image->GetDesc(&source);
            if((source.Width!=target.Width||source.Height!=target.Height)&&(!ui||native.color==s.finalColor.Get()))result.push_back({uint32_t(index),slot,reinterpret_cast<uintptr_t>(input),reinterpret_cast<uintptr_t>(native.color),{source.Width,source.Height},{target.Width,target.Height},uint32_t(source.Format),uint32_t(target.Format),ui});
        }
    }return result;
}
gfd::Source FrameReplay::main_camera()const{require(state_->cameraDataReady,"main camera unavailable");return state_->mainCamera;}
void FrameReplay::set_battle_hud_view(const gfd::Rows& head,Fov fov){state_->ui->battle_hud_head(head,fov);}
void FrameReplay::set_unmodified_camera_delta(const gfd::Rows& delta){auto& s=*state_;require(GetCurrentThreadId()==s.owner,"Secondary camera pose owner");for(float v:delta)require(std::isfinite(v),"Secondary camera pose finite");(void)gfd::inverse(delta);s.unmodifiedCameraDelta=delta;s.unmodifiedCameraDeltaSet=true;}
UINT FrameReplay::deferred_lights()const{return UINT(state_->lights.size());}
UINT FrameReplay::secondary_cameras()const{UINT count{};for(const auto& camera:state_->cameras)count+=camera.secondary;return count;}
void FrameReplay::composite_ui(ID3D11DeviceContext* c,UINT eye,ID3D11Texture2D* output,DXGI_FORMAT format,const gfd::Rows& projection){render_ui_plane(c,eye,output,format,projection,true);}
void FrameReplay::render_ui_plane(ID3D11DeviceContext* c,UINT eye,ID3D11Texture2D* output,DXGI_FORMAT format,const gfd::Rows& projection,bool composite){
    auto& s=*state_;require(s.uiOnly&&s.submitted&&s.camerasReady&&!s.recordingsRetired&&eye<2&&GetCurrentThreadId()==s.owner&&output,"UI plane ownership");
    if(!s.eyeFence){const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&query,&s.eyeFence),"eye retirement fence");}s.eyePending=true;
    struct EndEye{ID3D11DeviceContext* context;ID3D11Query* fence;~EndEye(){context->End(fence);}}endEye{c,s.eyeFence.Get()};

        require(s.presentationColor&&s.worldColor==s.presentationColor,"UI canvas composition");

        if(!s.uiCanvasSubmitted){ImmediateContextBatch::execute(c,s.eyeCommands.Get());s.uiCanvasSubmitted=true;}
        require(output!=s.presentationColor.Get(),"UI plane output must be separate from its canvas");
        D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};viewDesc.Format=format;viewDesc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;ComPtr<ID3D11RenderTargetView> view;check(s.device->CreateRenderTargetView(output,&viewDesc,&view),"UI plane output view");const float black[]{0,0,0,1};if(!composite)c->ClearRenderTargetView(view.Get(),black);
        if(!s.uiPlaneBlit)s.uiPlaneBlit=std::make_unique<TextureBlit>(s.device.Get());s.uiPlaneBlit->render(c,s.presentationColor.Get(),output,format,false,composite?TextureBlit::ColorTarget::LinearCompositor:TextureBlit::ColorTarget::DisplayEncoded,&projection);
}
bool FrameReplay::late_ui_available()const{const auto& s=*state_;return s.submitted&&!s.cancelled&&(!s.snapshotLease||s.snapshotLease->valid())&&s.lateUiSafe&&s.temporal&&!s.uiOnly&&!s.perspectiveCanvas&&s.camerasReady&&!s.recordingsRetired&&s.presentationColor&&s.uiCommands;}
std::string FrameReplay::late_ui_reason()const{return state_->lateUiReason;}
UINT FrameReplay::late_scene_draws()const{return state_->lateSceneDraws;}
bool FrameReplay::composite_frame_ui(ID3D11DeviceContext* context,UINT eye,ID3D11Texture2D* world,ID3D11Texture2D* alpha,ID3D11Texture2D* output,const gfd::Rows& projection,const gfd::Rows* eyeDelta,const Fov* eyeFov){
    auto& s=*state_;require(context&&context->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&GetCurrentThreadId()==s.owner&&eye<2,"Late UI immediate owner");
    if(!late_ui_available()||!world||!alpha||!output||world==s.presentationColor.Get()||alpha==s.presentationColor.Get()||(s.lateSceneViews&&!eyeDelta))return false;
    D3D11_TEXTURE2D_DESC input{},a{},destination{},canvas{};world->GetDesc(&input);alpha->GetDesc(&a);output->GetDesc(&destination);s.presentationColor->GetDesc(&canvas);
    auto rgba=[](DXGI_FORMAT format){return format==DXGI_FORMAT_R8G8B8A8_UNORM||format==DXGI_FORMAT_R8G8B8A8_TYPELESS||format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;};
    if((input.Format!=DXGI_FORMAT_R8G8B8A8_UNORM&&input.Format!=DXGI_FORMAT_R8G8B8A8_TYPELESS)||!rgba(a.Format)||!rgba(destination.Format)||!rgba(canvas.Format))return false;
    for(const auto& desc:{input,a,destination,canvas})if(desc.Width!=canvas.Width||desc.Height!=canvas.Height||desc.ArraySize!=1||desc.MipLevels!=1||desc.SampleDesc.Count!=1)return false;
    for(auto* image:{world,alpha,output}){ComPtr<ID3D11Device> device;image->GetDevice(&device);if(!s.deviceIdentities.same(device.Get(),s.device.Get()))return false;}
    if(!s.eyeFence){const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&query,&s.eyeFence),"Late UI retirement fence");}s.eyePending=true;
    struct EndEye{ID3D11DeviceContext* context;ID3D11Query* fence;~EndEye(){context->End(fence);}}endEye{context,s.eyeFence.Get()};
    for(const auto& reference:s.nativeReferences)context->CopyResource(reference.working.Get(),reference.expected.Get());
    if(s.lateSceneViews)s.patch_late_scene_views(context,*eyeDelta,eyeFov);
    s.ui->update(context,&projection,eyeDelta,eyeFov);if(s.sharedCommands&&!s.sharedSubmitted){ImmediateContextBatch::execute(context,s.sharedCommands.Get());s.sharedSubmitted=true;}
    const float empty[4]{};for(const auto& [_,view]:s.presentationViews)context->ClearRenderTargetView(view.Get(),empty);

    if(!s.uiPlaneBlit)s.uiPlaneBlit=std::make_unique<TextureBlit>(s.device.Get());
    s.uiPlaneBlit->render_rgb_alpha(context,world,alpha,s.presentationColor.Get());
    ImmediateContextBatch::execute(context,s.uiCommands.Get());if(output!=s.presentationColor.Get())context->CopyResource(output,s.presentationColor.Get());return true;
}
bool FrameReplay::perspective_canvas()const{return state_->perspectiveCanvas;}
bool FrameReplay::world_backdrop_candidate(Extent requested)const{const auto& s=*state_;return s.backdropWorldConnected&&!s.uiOnly&&!s.perspectiveCanvas&&requested.width&&requested.height&&s.mainExtent.width==requested.width&&s.mainExtent.height==requested.height;}
void FrameReplay::queue_backdrop_quality(ID3D11DeviceContext* c){
    auto& s=*state_;if(s.backdropQuality||s.backdropQualityFailed||!s.backdropWorldConnected||s.uiOnly||s.perspectiveCanvas)return;
    auto* image=s.worldColor?s.worldColor.Get():texture(s.finalColor.Get());
    try{s.backdropQuality=std::make_unique<BackdropQuality>(s.device.Get(),c,image);}catch(...){s.backdropQualityFailed=true;return;}
    c->End(s.eyeFence.Get());s.eyePending=true;
}
bool FrameReplay::backdrop_quality_started()const{return bool(state_->backdropQuality);}
std::optional<bool> FrameReplay::backdrop_quality(ID3D11DeviceContext* c){return state_->backdropQuality?state_->backdropQuality->poll(c):std::nullopt;}
void FrameReplay::composite_perspective_canvas(ID3D11DeviceContext* c,ID3D11Texture2D* scene,ID3D11Texture2D* output,DXGI_FORMAT format,const gfd::Rows& projection){auto& s=*state_;require(s.perspectiveCanvas&&s.camerasReady&&s.owner==GetCurrentThreadId()&&s.eyeFence,"Perspective canvas composition ownership");s.eyePending=true;struct EndEye{ID3D11DeviceContext* c;ID3D11Query* fence;~EndEye(){c->End(fence);}}end{c,s.eyeFence.Get()};if(s.canvasCoverage)c->CopyResource(s.canvasCoverage.Get(),s.canvasCoverageSource.Get());if(!s.uiPlaneBlit)s.uiPlaneBlit=std::make_unique<TextureBlit>(s.device.Get());s.uiPlaneBlit->render_canvas_overlay(c,scene,s.canvasCoverage.Get(),s.canvasCoverageFormat,output,format,projection);}
void FrameReplay::render_eye(ID3D11DeviceContext* c,UINT eye,const gfd::Rows& delta,ID3D11Texture2D* output,const Fov* fov,const gfd::Rows* ui,const TemporalView* temporal,Reconstruct reconstruct,void* reconstructionUser,bool compositeUi,const TemporalView* fgTemporal){
    auto& s=*state_;require(!s.snapshotLease||s.snapshotLease->valid(),"Native snapshot backup allocation failed");require(!reconstruct||(ui&&s.temporal),"Reconstruction requires separated projected world/HUD");require(s.submitted&&s.camerasReady&&!s.recordingsRetired&&eye<2&&GetCurrentThreadId()==s.owner&&output,"eye render ownership");
    if(s.uiOnly&&ui){render_ui_plane(c,eye,output,s.presentationFormat,*ui,false);return;}
    if(!s.eyeFence){const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&query,&s.eyeFence),"eye retirement fence");}s.eyePending=true;
    struct EndEye{ID3D11DeviceContext* context;ID3D11Query* fence;~EndEye(){context->End(fence);}}endEye{c,s.eyeFence.Get()};

    if(!ui&&!s.monoRecorded){PerfScope elapsed(s.stats.recordUs,"Record unprojected fallback");for(const auto& operation:s.operations)operation(s.shadow.Get(),nullptr);check(s.shadow.finish(&s.commands),"lazy unprojected graph finish");s.monoRecorded=true;s.operations.clear();}
    s.fgInputsReady=false;bool fgGuidesUpdated{};gfd::PixelJitter jitter{s.mainExtent,temporal?temporal->jitterX:0,temporal?temporal->jitterY:0};s.rasterJitter={jitter.x,jitter.y};
    if(s.temporal){const auto unjittered=gfd::multiply(fov?gfd::with_fov(s.mainCamera.projection,*fov):s.mainCamera.projection,gfd::multiply(delta,s.mainCamera.view));auto projection=fov?gfd::with_fov(s.mainCamera.projection,*fov):s.mainCamera.projection;projection=gfd::with_pixel_jitter(projection,jitter.extent,jitter.x,jitter.y);const auto current=gfd::multiply(projection,gfd::multiply(delta,s.mainCamera.view));s.temporalViewProjection=unjittered;s.temporal->update(c,{unjittered,gfd::inverse(current),temporal?temporal->previousViewProjection:unjittered,jitter.extent,jitter.x,jitter.y,temporal?temporal->sameSnapshot:true});if(fgTemporal&&s.fgTemporal&&ui){try{s.fgTemporal->update(c,{unjittered,gfd::inverse(current),fgTemporal->previousViewProjection,jitter.extent,jitter.x,jitter.y,fgTemporal->sameSnapshot});fgGuidesUpdated=true;}catch(...){fgGuidesUpdated=false;}}}
    gfd::Rows canvasDelta=delta;if(s.perspectiveCanvas&&ui){const auto eye=gfd::inverse(delta);canvasDelta=gfd::identity();canvasDelta[3]=-eye[3];canvasDelta[7]=-eye[7];canvasDelta[11]=-eye[11];}
    for(const auto& camera:s.cameras)if(camera.tracked||camera.secondary){const auto& cameraDelta=s.perspectiveCanvas&&ui?canvasDelta:camera.secondary&&ui&&s.unmodifiedCameraDeltaSet?s.unmodifiedCameraDelta:delta;const auto patch=gfd::patch(camera.layout,camera.bytes,camera.first,cameraDelta,gfd::History::ResetFrozenDraw,nullptr,s.perspectiveCanvas&&ui?nullptr:fov,camera.secondary?nullptr:temporal?&jitter:nullptr);c->UpdateSubresource(camera.secondary?camera.secondaryOverride.Get():camera.override.Get(),0,nullptr,patch.bytes.data(),0,0);}
    for(const auto& light:s.lights){const State::Camera* sourceCamera{};uint64_t weight{};for(const auto& [_,depth]:s.depthCandidates)if(depth.resource.Get()==light.depth&&depth.weight>=weight){for(const auto& camera:s.cameras)if(camera.override.Get()==depth.camera.Get()){sourceCamera=&camera;weight=depth.weight;}}const bool original=sourceCamera&&!sourceCamera->tracked&&!sourceCamera->secondary;const bool secondary=sourceCamera&&sourceCamera->secondary;const auto& lightDelta=original?gfd::identity():secondary&&s.unmodifiedCameraDeltaSet?s.unmodifiedCameraDelta:delta;light.binding->update(c,lightDelta,original?nullptr:fov,!original&&!secondary&&temporal?&jitter:nullptr);}

    if(ui)for(const auto& reference:s.nativeReferences)c->CopyResource(reference.working.Get(),reference.expected.Get());
    gpu_phase::mark(c,"eye_shared_work");
    s.ui->update(c,ui,s.unmodifiedCameraDeltaSet?&s.unmodifiedCameraDelta:&delta,fov);if(ui&&s.sharedCommands&&!s.sharedSubmitted){ImmediateContextBatch::execute(c,s.sharedCommands.Get());s.sharedSubmitted=true;}const auto image=ui&&s.presentationColor?s.presentationColor.Get():texture(s.finalColor.Get());require(image!=nullptr,"eye final output");D3D11_TEXTURE2D_DESC src{},dst{};image->GetDesc(&src);output->GetDesc(&dst);require(src.Width==dst.Width&&src.Height==dst.Height&&src.MipLevels==dst.MipLevels&&src.ArraySize==dst.ArraySize,"eye output extent");if(ui&&s.presentationColor){const float empty[4]{};for(const auto& [_,view]:s.presentationViews)c->ClearRenderTargetView(view.Get(),empty);}gpu_phase::mark(c,"eye_world_and_motion");ImmediateContextBatch::execute(c,ui?s.eyeCommands.Get():s.commands.Get());if(ui&&s.motionCommands&&!(fgGuidesUpdated&&s.fgMotionCommands)){ImmediateContextBatch::execute(c,s.motionCommands.Get());++s.stats.ordinaryMotionEyes;}if(fgGuidesUpdated&&s.fgMotionCommands){if(!s.fgUseFence){const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&q,&s.fgUseFence),"FG input use fence");}ImmediateContextBatch::execute(c,s.fgMotionCommands.Get());++s.stats.fgMotionEyes;c->End(s.fgUseFence.Get());s.fgUsePending=true;s.fgInputsReady=true;}
    if(!s.config.directReconstruction&&ui&&s.presentationBlit)s.presentationBlit->render(c,s.worldColor.Get(),s.presentationColor.Get(),s.presentationFormat);
    const auto temporalInputs=fgTemporal&&fgTemporal->endpointSr?fg_sr_temporal_inputs():temporal_inputs();const bool direct=s.config.directReconstruction&&reconstruct&&image!=temporalInputs.color;
    gpu_phase::mark(c,"reconstruction_input");
    const bool reconstructed=reconstruct&&reconstruct(reconstructionUser,c,eye,temporalInputs,direct?image:output);
    if(reconstruct&&temporal&&!reconstructed){

        render_eye(c,eye,delta,output,fov,ui,nullptr,nullptr,nullptr,compositeUi,fgTemporal);
        return;
    }
    if(reconstructed){if(direct)++s.stats.directReconstructionEyes;else if(image!=output)c->CopyResource(image,output);if(s.config.directReconstruction&&ui&&s.presentationBlit)++s.stats.skippedFallbackBlits;}
    else if(s.config.directReconstruction&&ui&&s.presentationBlit)s.presentationBlit->render(c,s.worldColor.Get(),s.presentationColor.Get(),s.presentationFormat);
    gpu_phase::mark(c,"eye_UI");
    if(compositeUi&&ui&&s.uiCommands)ImmediateContextBatch::execute(c,s.uiCommands.Get());gpu_phase::mark(c,"eye_output_copy");if(output!=image)c->CopyResource(output,image);else ++s.stats.skippedOutputCopies;
    if(compositeUi&&!reconstruct&&ui&&s.fullProjectedCommands&&!(s.validatedEyes&(1u<<eye))){const auto actual=replay_pixels(s.device.Get(),c,output);s.ui->update(c,ui,s.unmodifiedCameraDeltaSet?&s.unmodifiedCameraDelta:&delta,fov);if(s.presentationColor){const float empty[4]{};for(const auto& [_,view]:s.presentationViews)c->ClearRenderTargetView(view.Get(),empty);}ImmediateContextBatch::execute(c,s.fullProjectedCommands.Get());if(s.presentationBlit)s.presentationBlit->render(c,s.worldColor.Get(),s.presentationColor.Get(),s.presentationFormat);if(s.fullProjectedUiCommands)ImmediateContextBatch::execute(c,s.fullProjectedUiCommands.Get());const auto expected=replay_pixels(s.device.Get(),c,image);if(actual!=expected&&s.config.projectedComparisonAudit)s.config.projectedComparisonAudit(actual.data(),expected.data(),src.Width,src.Height,src.Format);require(actual==expected,"shared-pass projected eye differs from full replay");s.validatedEyes|=1u<<eye;++s.stats.sharedValidatedEyes;}
}
FrameReplay::TemporalInputs FrameReplay::temporal_inputs()const{const auto& s=*state_;if(!s.temporal)return {};return {s.temporal->depth(),s.temporal->motion(),s.temporal->bias(),s.temporalViewProjection,true,s.worldColor?s.worldColor.Get():texture(s.finalColor.Get()),s.rasterJitter[0],s.rasterJitter[1]};}
FrameReplay::TemporalInputs FrameReplay::fg_temporal_inputs()const{const auto& s=*state_;if(!s.fgInputsReady||!s.fgTemporal||s.recordingsRetired)return {};return {s.fgTemporal->depth(),s.fgTemporal->motion(),s.fgTemporal->bias(),s.temporalViewProjection,true,s.worldColor?s.worldColor.Get():texture(s.finalColor.Get()),s.rasterJitter[0],s.rasterJitter[1]};}
FrameReplay::TemporalInputs FrameReplay::fg_sr_temporal_inputs()const{const auto& s=*state_;if(!s.fgInputsReady||!s.fgTemporal||!s.fgTemporal->sr_motion()||s.recordingsRetired)return {};return {s.fgTemporal->depth(),s.fgTemporal->sr_motion(),s.fgTemporal->sr_bias(),s.temporalViewProjection,true,s.worldColor?s.worldColor.Get():texture(s.finalColor.Get()),s.rasterJitter[0],s.rasterJitter[1]};}
std::string FrameReplay::temporal_reason()const{return state_->temporalReason;}
std::array<uint64_t,2> FrameReplay::temporal_coverage(ID3D11DeviceContext* c)const{const auto& s=*state_;require(s.temporal!=nullptr,"Temporal inputs unavailable");const auto count=s.temporal->read_coverage(c);return {count.world,count.missing};}
UINT FrameReplay::ui_draws()const{return state_->uiDraws;}
UINT FrameReplay::near_overlay_draws()const{return UINT(state_->nearOverlayDraws.size());}
UINT FrameReplay::ui_samples()const{return state_->uiSamples;}
UINT FrameReplay::native_ui_filters()const{return state_->nativeUiFilters;}
UINT FrameReplay::native_ui_masks()const{return state_->nativeUiMasks;}
UINT FrameReplay::native_ui_canvases()const{return UINT(state_->nativeCanvasColors.size());}
std::vector<ID3D11Texture2D*> FrameReplay::native_ui_images()const{std::vector<ID3D11Texture2D*> out;for(const auto& [_,image]:state_->nativeCanvasColors)if(image.Get()!=state_->presentationColor.Get())out.push_back(image.Get());return out;}

std::string FrameReplay::native_ui_filter_reason()const{return state_->nativeUiFilterReason;}
FrameReplay::UiFilterAudit FrameReplay::audit_ui_filter(ID3D11DeviceContext* c){auto& s=*state_;UiFilterAudit out;if(!s.uiFilterNativeProof[0]||!s.uiFilterNativeProof[1])return out;D3D11_TEXTURE2D_DESC a{},b{};s.uiFilterNativeProof[0]->GetDesc(&a);s.uiFilterNativeProof[1]->GetDesc(&b);if(a.Width!=b.Width||a.Height!=b.Height||snapshot_pixel_bytes(a.Format)!=4||snapshot_pixel_bytes(b.Format)!=4)return out;auto x=replay_pixels(s.device.Get(),c,s.uiFilterNativeProof[0].Get()),y=replay_pixels(s.device.Get(),c,s.uiFilterNativeProof[1].Get());out.available=true;out.width=a.Width;out.height=a.Height;for(size_t i=0;i<x.size();i+=4){out.rgb+=memcmp(x.data()+i,y.data()+i,3)!=0;out.alpha+=x[i+3]!=y[i+3];}out.canvas=std::move(x);out.input=std::move(y);return out;}

uint64_t FrameReplay::bytes()const{return state_->used;}UINT FrameReplay::draws()const{return state_->drawCount;}UINT FrameReplay::copies()const{return state_->copyCount;}UINT FrameReplay::clears()const{return state_->clearCount;}
UINT FrameReplay::dispatches()const{return state_->dispatchCount;}
FrameReplay::Stats FrameReplay::stats()const{auto result=state_->stats;result.operationCount=state_->operations.size();result.operationCapacity=state_->operations.capacity();const auto ui=state_->ui->stats();result.uiRasterCreates=ui.rasterCreates;result.uiDepthCreates=ui.depthCreates;result.uiClipCreates=ui.clipCreates;result.uiDepthViewCreates=ui.depthViewCreates;result.uiImmutableHits=ui.immutableHits;result.uiDepthViewHits=ui.depthViewHits;const auto metadata=DrawSnapshot::capture_metadata_stats(state_->captureMetadata.get());result.metadataQueries=metadata.viewQueries;result.metadataHits=metadata.viewHits;result.stateQueries=metadata.stateQueries;result.stateHits=metadata.stateHits;result.fixedQueries=metadata.fixedQueries;result.fixedHits=metadata.fixedHits;result.outputQueries=metadata.outputQueries;result.outputHits=metadata.outputHits;result.constantQueries=metadata.constantQueries;result.constantHits=metadata.constantHits;result.samplerQueries=metadata.samplerQueries;result.samplerHits=metadata.samplerHits;result.borrowedSamplerRefs=metadata.borrowedSamplerRefs;result.resourceQueries=metadata.resourceQueries;result.resourceHits=metadata.resourceHits;result.assemblerQueries=metadata.assemblerQueries;result.assemblerHits=metadata.assemblerHits;result.assemblerUpdates=metadata.assemblerUpdates;result.shaderQueries=metadata.shaderQueries;result.shaderHits=metadata.shaderHits;result.unusedConstantRefs=metadata.unusedConstantRefs;result.deviceIdentityChecks=state_->deviceIdentities.checks();result.deviceIdentityResolutions=state_->deviceIdentities.resolutions();return result;}
}

namespace p5rvr {
bool FrameReplay::presentation_trace_pending()const{return !state_->traceSaved&&!state_->traceSteps.empty();}
bool FrameReplay::save_presentation_trace(ID3D11DeviceContext* c,const std::filesystem::path& folder){
#ifdef P5R_FRAME_UI_TRACE
auto& s=*state_;if(s.traceSaved||s.traceSteps.empty())return false;std::filesystem::create_directories(folder);std::ofstream meta(folder/"steps.tsv");meta<<"operation\tfile\tblend\tsrc\tdst\top\tsrcAlpha\tdstAlpha\topAlpha\tmask\tdepth\tdepthFunc\tstencil\tstencilFunc\tstencilPass\n";for(const auto& step:s.traceSteps){const auto name="step-"+std::to_string(step.operation)+".png";synthetic::save_png(s.device.Get(),step.image.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,folder/name);const auto& b=step.blend.RenderTarget[0];const auto& z=step.depth;meta<<step.operation<<'\t'<<name<<'\t'<<b.BlendEnable<<'\t'<<b.SrcBlend<<'\t'<<b.DestBlend<<'\t'<<b.BlendOp<<'\t'<<b.SrcBlendAlpha<<'\t'<<b.DestBlendAlpha<<'\t'<<b.BlendOpAlpha<<'\t'<<unsigned(b.RenderTargetWriteMask)<<'\t'<<z.DepthEnable<<'\t'<<z.DepthFunc<<'\t'<<z.StencilEnable<<'\t'<<z.FrontFace.StencilFunc<<'\t'<<z.FrontFace.StencilPassOp<<'\n';}

    D3D11_TEXTURE2D_DESC desc{};texture(s.finalColor.Get())->GetDesc(&desc);desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;ComPtr<ID3D11Texture2D> native;check(s.device->CreateTexture2D(&desc,nullptr,&native),"Trace native image");render_eye(c,0,gfd::identity(),native.Get());synthetic::save_png(s.device.Get(),native.Get(),s.presentationFormat,folder/"native.png");s.traceSaved=true;return true;
#else
(void)c;(void)folder;return false;
#endif
}
}

namespace p5rvr { ID3D11Texture2D* FrameReplay::native_ui_canvas()const{return state_->presentationColor.Get();} }
