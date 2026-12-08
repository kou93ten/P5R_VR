#include "src/renderer/shared/depth_dependency.h"
#include "src/renderer/shared/fullscreen_overwrite.h"
#include "src/renderer/shared/draw_snapshot.h"
#include "src/renderer/shared/buffer_copy_ranges.h"
#include "src/renderer/shared/snapshot_texture.h"
#include "src/renderer/shared/temporal_surface.h"
#include <bit>
#include <atomic>
#include <mutex>
#include <utility>
#include <memory_resource>
#include <new>
#include <unordered_map>
#include "src/renderer/shared/resource_copy.h"
#include "src/renderer/shared/native_d3d11.h"
#include "src/renderer/shared/device_identity_cache.h"
#include "src/renderer/shared/dxbc_signature.h"
#include "src/host/shader_capture.h"
#include "src/renderer/shared/vertex_fetch.h"
#include "src/renderer/shared/input_layout_declaration.h"
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
#include <d3d11_1.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <cstring>
#include <stdexcept>
#include <algorithm>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void check(HRESULT hr,const char* why){if(hr==E_OUTOFMEMORY)throw std::runtime_error(std::string("snapshot memory budget: ")+why);require(SUCCEEDED(hr),why);}
bool same_device(ID3D11Device* a,ID3D11Device* b){
    if(!a||!b)return false;if(a==b)return true;
    ComPtr<IUnknown> x,y;if(SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&x)))&&SUCCEEDED(b->QueryInterface(IID_PPV_ARGS(&y)))&&x.Get()==y.Get())return true;
    const auto nativeA=native_d3d11_device(a),nativeB=native_d3d11_device(b);
    return nativeA&&nativeB&&nativeA.Get()==nativeB.Get();
}
UINT pixel_bytes(DXGI_FORMAT f){return snapshot_texture::pixel_bytes(f);}
using Resources=DrawSnapshot::ShaderBindings;
template<class T,size_t N>UINT binding_count(const std::array<T,N>& slots){for(size_t i=N;i;--i)if(slots[i-1])return UINT(i);return 0;}
Resources reflect(std::span<const unsigned char> code){
    ComPtr<ID3D11ShaderReflection> reflection;check(D3DReflect(code.data(),code.size(),IID_PPV_ARGS(&reflection)),"shader reflection");D3D11_SHADER_DESC d{};check(reflection->GetDesc(&d),"shader descriptor");Resources result;for(UINT i=0;i<d.InputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC input{};check(reflection->GetInputParameterDesc(i,&input),"shader input signature");result.vertexInputs|=input.SystemValueType!=D3D_NAME_VERTEX_ID&&input.SystemValueType!=D3D_NAME_INSTANCE_ID;result.otherSystemInputs|=input.SystemValueType!=D3D_NAME_UNDEFINED&&input.SystemValueType!=D3D_NAME_VERTEX_ID&&input.SystemValueType!=D3D_NAME_INSTANCE_ID;}
    for(UINT i=0;i<d.OutputParameters;++i){D3D11_SIGNATURE_PARAMETER_DESC output{};check(reflection->GetOutputParameterDesc(i,&output),"shader output signature");if(output.SystemValueType==D3D_NAME_TARGET){require(output.Register<8,"pixel output register");result.colorOutputs|=1u<<output.Register;}}
    InputSignature signature;if(input_signature(code,signature)){static const auto algorithm=[](){BCRYPT_ALG_HANDLE value{};return BCryptOpenAlgorithmProvider(&value,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0?value:nullptr;}();if(algorithm)result.signatureKnown=BCryptHash(algorithm,nullptr,0,const_cast<PUCHAR>(signature.chunk.data()),ULONG(signature.chunk.size()),result.signatureHash.data(),ULONG(result.signatureHash.size()))>=0;}
    for(UINT i=0;i<d.BoundResources;++i){D3D11_SHADER_INPUT_BIND_DESC b{};check(reflection->GetResourceBindingDesc(i,&b),"shader binding");
        require(b.BindCount&&b.BindCount<=128,"unbounded shader bindings");
        if(b.Type==D3D_SIT_CBUFFER){require(b.BindPoint<14&&b.BindCount<=14-b.BindPoint,"constant slot range");for(UINT n=0;n<b.BindCount;++n)result.cb[b.BindPoint+n]=true;if(b.BindCount==1){D3D11_SHADER_BUFFER_DESC desc{};if(SUCCEEDED(reflection->GetConstantBufferByName(b.Name)->GetDesc(&desc))&&desc.Type==D3D_CT_CBUFFER&&desc.Size<=65536)result.constantBytes[b.BindPoint]=desc.Size;}}
        else if(b.Type==D3D_SIT_TEXTURE||b.Type==D3D_SIT_TBUFFER){require(b.BindPoint<128&&b.BindCount<=128-b.BindPoint,"SRV slot range");for(UINT n=0;n<b.BindCount;++n)result.srv[b.BindPoint+n]=true;}
        else if(b.Type==D3D_SIT_SAMPLER){require(b.BindPoint<16&&b.BindCount<=16-b.BindPoint,"sampler slot range");for(UINT n=0;n<b.BindCount;++n)result.samplers[b.BindPoint+n]=true;}else require(false,"unsupported shader resource type");
    }result.constantCount=binding_count(result.cb);result.resourceCount=binding_count(result.srv);result.samplerCount=binding_count(result.samplers);result.countsKnown=true;return result;
}

template<class T>void release_array(T** objects,size_t n){for(size_t i=0;i<n;++i)if(objects[i])objects[i]->Release();}
ComPtr<ID3D11Resource> clone(ID3D11Device* device,ID3D11Resource* source,uint64_t& total,uint64_t budget){
    require(source!=nullptr,"missing snapshot resource");ComPtr<ID3D11Resource> out;D3D11_RESOURCE_DIMENSION dimension{};source->GetType(&dimension);
    if(dimension==D3D11_RESOURCE_DIMENSION_BUFFER){ComPtr<ID3D11Buffer> b;check(source->QueryInterface(IID_PPV_ARGS(&b)),"buffer interface");D3D11_BUFFER_DESC d{};b->GetDesc(&d);
        require(d.ByteWidth&&!(d.BindFlags&D3D11_BIND_STREAM_OUTPUT)&&!(d.MiscFlags&~(D3D11_RESOURCE_MISC_BUFFER_STRUCTURED|D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS|D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS)),"unsupported buffer flags");
        require(total<=budget&&d.ByteWidth<=budget-total,("snapshot byte budget size="+std::to_string(d.ByteWidth)+" used="+std::to_string(total)+" budget="+std::to_string(budget)).c_str());total+=d.ByteWidth;d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;ComPtr<ID3D11Buffer> target;check(device->CreateBuffer(&d,nullptr,&target),"snapshot buffer");check(target.As(&out),"snapshot buffer resource");
    }else if(dimension==D3D11_RESOURCE_DIMENSION_TEXTURE2D){ComPtr<ID3D11Texture2D> t;check(source->QueryInterface(IID_PPV_ARGS(&t)),"texture interface");D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        out=snapshot_texture::clone(device,d,total,budget);
    }else throw std::runtime_error("unsupported resource dimension");
    return out;
}
std::vector<unsigned char> texture_bytes(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11Texture2D* source){
    D3D11_TEXTURE2D_DESC desc{};source->GetDesc(&desc);const auto bpp=pixel_bytes(desc.Format);require(bpp,"readback format");desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=desc.MiscFlags=0;
    ComPtr<ID3D11Texture2D> staging;check(d->CreateTexture2D(&desc,nullptr,&staging),"texture readback");c->CopyResource(staging.Get(),source);D3D11_MAPPED_SUBRESOURCE m{};check(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"texture readback map");
    std::vector<unsigned char> bytes(size_t(desc.Width)*desc.Height*bpp);for(UINT y=0;y<desc.Height;++y)memcpy(bytes.data()+size_t(y)*desc.Width*bpp,static_cast<const unsigned char*>(m.pData)+size_t(y)*m.RowPitch,size_t(desc.Width)*bpp);c->Unmap(staging.Get(),0);return bytes;
}
}
ComPtr<ID3D11Resource> clone_snapshot_resource(ID3D11Device* d,ID3D11Resource* r,uint64_t& bytes,uint64_t budget){return clone(d,r,bytes,budget);}
UINT snapshot_pixel_bytes(DXGI_FORMAT format){return pixel_bytes(format);}
DrawSnapshot::ShaderBindings DrawSnapshot::reflect_bindings(std::span<const unsigned char> code){return reflect(code);}

namespace {
std::mutex captureRegistration;
std::atomic<std::shared_ptr<DrawSnapshot::CaptureMetadata>> observedCapture;
std::array<std::atomic<ID3D11DeviceContext*>,5> observedAliases{};
std::atomic<uint64_t> observedEpoch{1};
std::atomic<bool> cacheObservedLease{};
struct ObserverThreadLease {uint64_t epoch{};std::shared_ptr<DrawSnapshot::CaptureMetadata> capture;};
thread_local ObserverThreadLease observerThreadLease;

struct CaptureCallbackLease {
    std::shared_ptr<DrawSnapshot::CaptureMetadata> owner;
    DrawSnapshot::CaptureMetadata* value{};
    CaptureCallbackLease()=default;
    explicit CaptureCallbackLease(bool acquire){
        if(!acquire)return;
        if(cacheObservedLease.load(std::memory_order_acquire)){
            const auto epoch=observedEpoch.load(std::memory_order_acquire);
            if(observerThreadLease.epoch!=epoch){observerThreadLease.capture=observedCapture.load(std::memory_order_acquire);observerThreadLease.epoch=epoch;}
            value=observerThreadLease.capture.get();
        }else{owner=observedCapture.load(std::memory_order_acquire);value=owner.get();}
    }
    explicit operator bool()const noexcept{return value!=nullptr;}
    DrawSnapshot::CaptureMetadata* operator->()const noexcept{return value;}
};
}
struct DrawSnapshot::CaptureMetadata {
    bool observePipelineChanges{},observeShaderChanges{},selectiveConstantRefs{},borrowSamplers{},observeResourceBindings{},observeInputAssembler{},borrowFixedStates{},observeOutputBindings{};uint64_t checkedRevision{};std::array<uint64_t,16> fixedRevision{};std::array<std::atomic<uint64_t>,16> revision;
    BoundShaders shaders;
    std::array<ID3D11DeviceContext*,5> aliases{};ComPtr<ID3D11DeviceContext> owner;std::vector<ComPtr<IUnknown>> aliasOwners;
    std::array<std::array<ComPtr<ID3D11Buffer>,14>,2> constants;
    std::array<std::array<UINT,14>,2> constantFirst{},constantCount{};
    std::array<std::array<ComPtr<ID3D11SamplerState>,16>,2> samplers;
    std::unordered_map<ID3D11SamplerState*,ComPtr<ID3D11SamplerState>> samplerOwners;
    bool belongs(ID3D11DeviceContext* c)const{return c&&std::find(aliases.begin(),aliases.end(),c)!=aliases.end();}
    void get_constants(unsigned stage,UINT n,ID3D11Buffer** result,UINT* first,UINT* count,const std::array<bool,14>& required){
        const auto current=revision[6+stage].load(std::memory_order_acquire);
        if(!observePipelineChanges){++stats.constantQueries;if(stage)extended->PSGetConstantBuffers1(0,n,result,first,count);else extended->VSGetConstantBuffers1(0,n,result,first,count);return;}
        if(fixedRevision[6+stage]!=current){ID3D11Buffer* raw[14]{};if(stage)extended->PSGetConstantBuffers1(0,14,raw,constantFirst[stage].data(),constantCount[stage].data());else extended->VSGetConstantBuffers1(0,14,raw,constantFirst[stage].data(),constantCount[stage].data());for(UINT i=0;i<14;++i)constants[stage][i].Attach(raw[i]);fixedRevision[6+stage]=current;++stats.constantQueries;}else ++stats.constantHits;
        for(UINT i=0;i<n;++i){first[i]=constantFirst[stage][i];count[i]=constantCount[stage][i];if(selectiveConstantRefs&&!required[i]){if(constants[stage][i])++stats.unusedConstantRefs;continue;}result[i]=constants[stage][i].Get();if(result[i])result[i]->AddRef();}
    }
    struct InputAssembler {ComPtr<ID3D11InputLayout> layout;std::array<ComPtr<ID3D11Buffer>,32> vertices;ComPtr<ID3D11Buffer> indices;std::array<UINT,32> strides{},offsets{};DXGI_FORMAT format{};UINT indexOffset{};D3D11_PRIMITIVE_TOPOLOGY topology{};} assembler;
    bool assemblerValid{};
    const InputAssembler* get_assembler(){
        if(!observeInputAssembler)return nullptr;
        if(!assemblerValid){assembler.layout.Reset();context->IAGetInputLayout(&assembler.layout);ID3D11Buffer* raw[32]{};context->IAGetVertexBuffers(0,32,raw,assembler.strides.data(),assembler.offsets.data());for(UINT i=0;i<32;++i)assembler.vertices[i].Attach(raw[i]);assembler.indices.Reset();context->IAGetIndexBuffer(&assembler.indices,&assembler.format,&assembler.indexOffset);context->IAGetPrimitiveTopology(&assembler.topology);assemblerValid=true;++stats.assemblerQueries;}else ++stats.assemblerHits;
        return &assembler;
    }
    std::array<ComPtr<ID3D11RenderTargetView>,8> outputColors;ComPtr<ID3D11DepthStencilView> outputDepth;
    bool get_outputs(ID3D11RenderTargetView** colors,ID3D11DepthStencilView** depth){
        if(!observeOutputBindings){context->OMGetRenderTargets(8,colors,depth);++stats.outputQueries;return false;}
        const auto current=revision[15].load(std::memory_order_acquire);
        if(fixedRevision[15]!=current){ID3D11RenderTargetView* raw[8]{};ComPtr<ID3D11DepthStencilView> d;context->OMGetRenderTargets(8,raw,&d);for(UINT i=0;i<8;++i)outputColors[i].Attach(raw[i]);outputDepth=std::move(d);fixedRevision[15]=current;++stats.outputQueries;}else ++stats.outputHits;
        for(UINT i=0;i<8;++i)colors[i]=outputColors[i].Get();*depth=outputDepth.Get();if(*depth)(*depth)->AddRef();return true;
    }
    std::array<std::array<ComPtr<ID3D11ShaderResourceView>,128>,2> resources;
    bool get_resources(unsigned stage,UINT n,ID3D11ShaderResourceView** result){
        if(!observeResourceBindings){++stats.resourceQueries;if(stage)context->PSGetShaderResources(0,n,result);else context->VSGetShaderResources(0,n,result);return false;}
        const auto current=revision[12+stage].load(std::memory_order_acquire);
        if(fixedRevision[12+stage]!=current){ID3D11ShaderResourceView* raw[128]{};if(stage)context->PSGetShaderResources(0,128,raw);else context->VSGetShaderResources(0,128,raw);for(UINT i=0;i<128;++i)resources[stage][i].Attach(raw[i]);fixedRevision[12+stage]=current;++stats.resourceQueries;}else ++stats.resourceHits;

        for(UINT i=0;i<n;++i)result[i]=resources[stage][i].Get();return true;
    }
    bool get_samplers(unsigned stage,UINT n,ID3D11SamplerState** result){
        const auto current=revision[8+stage].load(std::memory_order_acquire);
        if(!observePipelineChanges){++stats.samplerQueries;if(stage)context->PSGetSamplers(0,n,result);else context->VSGetSamplers(0,n,result);return false;}
        if(fixedRevision[8+stage]!=current){ID3D11SamplerState* raw[16]{};if(stage)context->PSGetSamplers(0,16,raw);else context->VSGetSamplers(0,16,raw);for(UINT i=0;i<16;++i){if(borrowSamplers&&raw[i]&&raw[i]!=samplers[stage][i].Get())samplerOwners.try_emplace(raw[i],raw[i]);samplers[stage][i].Attach(raw[i]);}fixedRevision[8+stage]=current;++stats.samplerQueries;}else ++stats.samplerHits;

        for(UINT i=0;i<n;++i){result[i]=samplers[stage][i].Get();if(result[i]){if(borrowSamplers)++stats.borrowedSamplerRefs;else result[i]->AddRef();}}
        return borrowSamplers;
    }
    ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11BlendState> blend;ComPtr<ID3D11DepthStencilState> depth;
    std::unordered_map<IUnknown*,ComPtr<IUnknown>> fixedOwners;
    template<class T>void retain_fixed(const ComPtr<T>& value){if(borrowFixedStates&&value)fixedOwners.try_emplace(value.Get(),value.Get());}
    std::array<float,4> blendFactor{};UINT sampleMask{},stencil{},viewportCount{},scissorCount{};
    std::array<D3D11_VIEWPORT,16> viewports{};std::array<D3D11_RECT,16> scissors{};
    template<class T>void fixed(T& target){
        const auto refresh=[&](UINT group){const auto revision=this->revision[group].load(std::memory_order_acquire);if(!observePipelineChanges||fixedRevision[group]!=revision){fixedRevision[group]=revision;++stats.fixedQueries;return true;}++stats.fixedHits;return false;};
        if(refresh(1)){raster.Reset();context->RSGetState(&raster);retain_fixed(raster);}target.raster=borrowFixedStates?decltype(target.raster)::borrow(raster.Get()):decltype(target.raster)(raster);
        if(refresh(2)){viewportCount=16;context->RSGetViewports(&viewportCount,viewports.data());require(viewportCount<=16,"cached viewport count");}target.viewportCount=viewportCount;target.viewports=viewports;
        if(refresh(3)){scissorCount=16;context->RSGetScissorRects(&scissorCount,scissors.data());require(scissorCount<=16,"cached scissor count");}target.scissorCount=scissorCount;target.scissors=scissors;
        if(refresh(4)){blend.Reset();context->OMGetBlendState(&blend,blendFactor.data(),&sampleMask);retain_fixed(blend);}target.blend=borrowFixedStates?decltype(target.blend)::borrow(blend.Get()):decltype(target.blend)(blend);target.blendFactor=blendFactor;target.sampleMask=sampleMask;
        if(refresh(5)){depth.Reset();context->OMGetDepthStencilState(&depth,&stencil);retain_fixed(depth);}target.depth=borrowFixedStates?decltype(target.depth)::borrow(depth.Get()):decltype(target.depth)(depth);target.stencil=stencil;
    }
    ID3D11DeviceContext* context{};ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext1> extended;UINT uavSlots{};
    struct View {ComPtr<ID3D11View> owner;ComPtr<ID3D11Resource> resource;D3D11_RENDER_TARGET_VIEW_DESC rtv{};D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};bool hasRtv{},hasDsv{};};
    std::unordered_map<ID3D11View*,View> views;MetadataStats stats;
    explicit CaptureMetadata(ID3D11DeviceContext* source):owner(source),context(source){
        for(auto& value:revision)value.store(1,std::memory_order_relaxed);
        source->GetDevice(&device);require(!(device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED),"single-threaded device");
        check(source->QueryInterface(IID_PPV_ARGS(&extended)),"capture metadata Context1");uavSlots=device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64u:8u;
    }
    View& get(ID3D11View* original){auto [entry,inserted]=views.try_emplace(original);if(inserted){++stats.viewQueries;entry->second.owner=original;original->GetResource(&entry->second.resource);}else ++stats.viewHits;return entry->second;}
    D3D11_RENDER_TARGET_VIEW_DESC describe(ID3D11RenderTargetView* view){auto& entry=get(view);if(!entry.hasRtv){view->GetDesc(&entry.rtv);entry.hasRtv=true;}return entry.rtv;}
    D3D11_DEPTH_STENCIL_VIEW_DESC describe(ID3D11DepthStencilView* view){auto& entry=get(view);if(!entry.hasDsv){view->GetDesc(&entry.dsv);entry.hasDsv=true;}return entry.dsv;}
};
void DrawSnapshot::invalidate_capture_state(ID3D11DeviceContext* context,UINT groups)noexcept{

    if(context){bool match{};for(const auto& alias:observedAliases)if(alias.load(std::memory_order_acquire)==context){match=true;break;}if(!match)return;}
    CaptureCallbackLease capture(true);if(!capture||(context&&!capture->belongs(context)))return;
    if(groups&1)groups|=61440;groups&=65535;if(groups&16384)capture->assemblerValid=false;while(groups){const auto group=std::countr_zero(groups);capture->revision[group].fetch_add(1,std::memory_order_release);groups&=groups-1;}
}
namespace {
CaptureCallbackLease assembler_capture(ID3D11DeviceContext* c)noexcept{
    bool match{};for(const auto& alias:observedAliases)if(alias.load(std::memory_order_acquire)==c){match=true;break;}if(!match)return {};
    CaptureCallbackLease capture(true);if(!capture||!capture->belongs(c)||!capture->observeInputAssembler||!capture->assemblerValid){capture.value=nullptr;}return capture;
}
}
void DrawSnapshot::capture_input_layout(ID3D11DeviceContext* c,ID3D11InputLayout* value)noexcept{if(auto m=assembler_capture(c)){m->assembler.layout=value;++m->stats.assemblerUpdates;}}
void DrawSnapshot::capture_vertex_buffers(ID3D11DeviceContext* c,UINT first,UINT n,ID3D11Buffer*const* buffers,const UINT* strides,const UINT* offsets)noexcept{if(auto m=assembler_capture(c)){if(first>32||n>32-first||(n&&(!buffers||!strides||!offsets))){m->assemblerValid=false;return;}for(UINT i=0;i<n;++i)if(strides[i]>2048){m->assemblerValid=false;return;}for(UINT i=0;i<n;++i){m->assembler.vertices[first+i]=buffers[i];m->assembler.strides[first+i]=strides[i];m->assembler.offsets[first+i]=offsets[i];}++m->stats.assemblerUpdates;}}
void DrawSnapshot::capture_index_buffer(ID3D11DeviceContext* c,ID3D11Buffer* value,DXGI_FORMAT format,UINT offset)noexcept{if(auto m=assembler_capture(c)){if(value&&format!=DXGI_FORMAT_R16_UINT&&format!=DXGI_FORMAT_R32_UINT){m->assemblerValid=false;return;}m->assembler.indices=value;m->assembler.format=format;m->assembler.indexOffset=offset;++m->stats.assemblerUpdates;}}
void DrawSnapshot::capture_topology(ID3D11DeviceContext* c,D3D11_PRIMITIVE_TOPOLOGY value)noexcept{if(auto m=assembler_capture(c)){if(value>D3D11_PRIMITIVE_TOPOLOGY_32_CONTROL_POINT_PATCHLIST){m->assemblerValid=false;return;}m->assembler.topology=value;++m->stats.assemblerUpdates;}}
void DrawSnapshot::invalidate_capture_state(UINT groups)noexcept{invalidate_capture_state(nullptr,groups);}
void DrawSnapshot::finish_capture_metadata(CaptureMetadata* metadata)noexcept{
    if(!metadata)return;std::lock_guard lock(captureRegistration);if(observedCapture.load(std::memory_order_acquire).get()!=metadata)return;
    observedCapture.store({},std::memory_order_release);for(auto& alias:observedAliases)alias.store(nullptr,std::memory_order_release);observedEpoch.fetch_add(1,std::memory_order_release);cacheObservedLease.store(false,std::memory_order_release);observerThreadLease.capture.reset();observerThreadLease.epoch=0;
}
std::shared_ptr<DrawSnapshot::CaptureMetadata> DrawSnapshot::make_capture_metadata(ID3D11DeviceContext* c,bool observed,bool shaders,bool selective,bool borrowSamplers,bool resources,bool assembler,bool cacheObserverLease,bool borrowFixedStates,bool outputs){
    require(c&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED,"capture metadata source");auto result=std::make_shared<CaptureMetadata>(c);result->borrowFixedStates=borrowFixedStates;if(!observed&&!shaders&&!resources&&!assembler&&!outputs)return result;
    result->aliases[0]=c;result->aliases[1]=result->extended.Get();
    auto alias=[&]<class T>(UINT index){ComPtr<T> value;if(SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&value)))){result->aliases[index]=value.Get();result->aliasOwners.emplace_back(static_cast<IUnknown*>(value.Get()));}};
    alias.operator()<ID3D11DeviceContext2>(2);alias.operator()<ID3D11DeviceContext3>(3);alias.operator()<ID3D11DeviceContext4>(4);
    std::lock_guard lock(captureRegistration);if(observedCapture.load(std::memory_order_acquire))return result;
    result->observePipelineChanges=observed;result->observeShaderChanges=shaders;result->selectiveConstantRefs=selective;result->borrowSamplers=borrowSamplers&&observed;result->observeResourceBindings=resources;result->observeInputAssembler=assembler;result->observeOutputBindings=outputs;for(UINT i=0;i<5;++i)observedAliases[i].store(result->aliases[i],std::memory_order_release);observedCapture.store(result,std::memory_order_release);observedEpoch.fetch_add(1,std::memory_order_release);cacheObservedLease.store(cacheObserverLease,std::memory_order_release);return result;
}
DrawSnapshot::MetadataStats DrawSnapshot::capture_metadata_stats(const CaptureMetadata* metadata){return metadata?metadata->stats:MetadataStats{};}
struct DrawSnapshot::Storage {std::pmr::monotonic_buffer_resource arena{256*1024};};
std::shared_ptr<DrawSnapshot::Storage> DrawSnapshot::make_storage(){return std::make_shared<Storage>();}
namespace {

template<class T>struct DrawHandleAllocator {
    using value_type=T;
    std::shared_ptr<DrawSnapshot::Storage> storage;
    explicit DrawHandleAllocator(std::shared_ptr<DrawSnapshot::Storage> value):storage(std::move(value)){}
    template<class U>DrawHandleAllocator(const DrawHandleAllocator<U>& other):storage(other.storage){}
    T* allocate(size_t count){if(count>SIZE_MAX/sizeof(T))throw std::bad_array_new_length();return static_cast<T*>(storage->arena.allocate(count*sizeof(T),alignof(T)));}
    void deallocate(T* pointer,size_t count)noexcept{storage->arena.deallocate(pointer,count*sizeof(T),alignof(T));}
    template<class U>bool operator==(const DrawHandleAllocator<U>& other)const noexcept{return storage==other.storage;}
};
}
std::shared_ptr<DrawSnapshot> DrawSnapshot::make(const std::shared_ptr<Storage>& storage){
    if(!storage)return std::make_shared<DrawSnapshot>();
    return std::allocate_shared<DrawSnapshot>(DrawHandleAllocator<DrawSnapshot>(storage),storage);
}

template<class Interface>class SnapshotRef {
    uintptr_t value_{};
    void retain(){if(value_&&!(value_&1))Get()->AddRef();}
public:
    SnapshotRef()=default;
    SnapshotRef(Interface* value):value_(reinterpret_cast<uintptr_t>(value)){require(!(value_&1),"snapshot COM alignment");retain();}
    SnapshotRef(const ComPtr<Interface>& value):SnapshotRef(value.Get()){}
    static SnapshotRef borrow(Interface* value){SnapshotRef result;result.value_=reinterpret_cast<uintptr_t>(value);require(!(result.value_&1),"borrowed COM alignment");if(value)result.value_|=1;return result;}
    SnapshotRef(const SnapshotRef& other):value_(other.value_){retain();}
    SnapshotRef(SnapshotRef&& other)noexcept:value_(std::exchange(other.value_,0)){}
    SnapshotRef& operator=(SnapshotRef other)noexcept{std::swap(value_,other.value_);return *this;}
    ~SnapshotRef(){Reset();}
    Interface* Get()const noexcept{return reinterpret_cast<Interface*>(value_&~uintptr_t(1));}
    Interface* operator->()const noexcept{return Get();}
    explicit operator bool()const noexcept{return Get()!=nullptr;}
    bool operator==(const SnapshotRef& other)const noexcept{return Get()==other.Get();}

    Interface** operator&()noexcept{Reset();return reinterpret_cast<Interface**>(&value_);}
    void Attach(Interface* value)noexcept{Reset();value_=reinterpret_cast<uintptr_t>(value);}
    void Reset()noexcept{const auto old=std::exchange(value_,0);if(old&&!(old&1))reinterpret_cast<Interface*>(old)->Release();}
};
using SnapshotResourceRef=SnapshotRef<ID3D11Resource>;
static_assert(sizeof(SnapshotResourceRef)==sizeof(ComPtr<ID3D11Resource>));
struct DrawSnapshot::State {
    std::optional<fp::battle_hud::DrawAnchor> battleAnchor;
    std::shared_ptr<Storage> storage;
    ComPtr<ID3D11Device> device;ID3D11DeviceContext* source{};ComPtr<ID3D11CommandList> list;ComPtr<ID3D11Query> fence,promotionFence;bool after{},executed{},ready{};DWORD renderThread{};Args args{};Mode mode{};Router router{};uint64_t total{},budget{};
    bool sequentialCanvasQuad{};bool borrowResources{};struct Resource {SnapshotResourceRef source,landing,frozen;};std::pmr::vector<Resource> resources;
    struct Buffer {int resource{-1};UINT first{},count{4096};};std::array<Buffer,14> vcb,pcb;std::array<UINT,2> constantSlots{},samplerSlots{};UINT vertexSlots{};
    std::array<int,32> vertices;int indices{-1};std::array<UINT,32> strides{},offsets{};DXGI_FORMAT indexFormat{};UINT indexOffset{};
    struct Srv {int resource{-1};SnapshotRef<ID3D11ShaderResourceView> frozen;};std::pmr::vector<Srv> vsrv,psrv;
    struct SamplerSlots {
        std::array<ID3D11SamplerState*,16> values{};bool borrowed{};
        SamplerSlots()=default;SamplerSlots(const SamplerSlots&)=delete;
        ~SamplerSlots(){if(!borrowed)for(auto* value:values)if(value)value->Release();}
    } vsamp,psamp;
    std::array<int,9> outputs;struct ReferenceTargets {std::array<ComPtr<ID3D11Texture2D>,9> landing,expected;};std::unique_ptr<ReferenceTargets> reference;std::array<SnapshotRef<ID3D11RenderTargetView>,8> routedColors;SnapshotRef<ID3D11DepthStencilView> routedDepth;ComPtr<ID3D11DepthStencilView> nativeDepth;std::array<D3D11_RENDER_TARGET_VIEW_DESC,8> rtvDesc{};D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11InputLayout> layout;
    void* replayUser{};void(*replayBefore)(void*,ID3D11DeviceContext*){};
    ComPtr<ID3D11Resource> uiCanvas;bool canvasOperation{};ComPtr<ID3D11DepthStencilView> resizedDepth;ComPtr<ID3D11Resource> resizedDepthImage;ComPtr<ID3D11GeometryShader> uiGeometry;ComPtr<ID3D11Buffer> uiMatrix,uiClip;ComPtr<ID3D11RasterizerState> uiRaster;ComPtr<ID3D11DepthStencilState> uiDepth;ComPtr<ID3D11DepthStencilView> uiDepthView;ComPtr<ID3D11Resource> uiDepthImage;
    SnapshotRef<ID3D11RasterizerState> raster;SnapshotRef<ID3D11BlendState> blend;SnapshotRef<ID3D11DepthStencilState> depth;
    std::array<float,4> blendFactor{};UINT sampleMask{},stencil{};D3D11_PRIMITIVE_TOPOLOGY topology{};UINT viewportCount{16},scissorCount{16};std::array<D3D11_VIEWPORT,16> viewports{};std::array<D3D11_RECT,16> scissors{};
    explicit State(std::shared_ptr<Storage> value):storage(std::move(value)),resources(storage?&storage->arena:std::pmr::get_default_resource()),vsrv(resources.get_allocator().resource()),psrv(resources.get_allocator().resource()){vertices.fill(-1);outputs.fill(-1);resources.reserve(24);}
    bool legacyFullConstants{};
    void bind_constants(ID3D11DeviceContext* c,ID3D11DeviceContext1* extended,UINT stage,UINT n,ID3D11Buffer*const* buffers,const UINT* first,const UINT* count)const{
        bool whole=legacyFullConstants;for(UINT i=0;i<n&&whole;++i)if(buffers[i]&&(first[i]!=0||count[i]!=4096))whole=false;

        if(whole){if(stage)c->PSSetConstantBuffers(0,n,buffers);else c->VSSetConstantBuffers(0,n,buffers);}
        else{if(stage)extended->PSSetConstantBuffers1(0,n,buffers,first,count);else extended->VSSetConstantBuffers1(0,n,buffers,first,count);}
    }
    int resource(ID3D11Resource* input,bool output=false){
        if(!input)return -1;for(size_t i=0;i<resources.size();++i)if(resources[i].source.Get()==input){if(output&&router.resource)router.resource(router.state,input,true);return int(i);}
        if(router.resource){auto routed=router.resource(router.state,input,output);require(routed!=nullptr,"frame resource route");resources.push_back({borrowResources?SnapshotResourceRef::borrow(input):SnapshotResourceRef(input),{},borrowResources?SnapshotResourceRef::borrow(routed):SnapshotResourceRef(routed)});return int(resources.size()-1);}
        auto landing=clone(device.Get(),input,total,budget),target=clone(device.Get(),input,total,budget);resources.push_back({input,landing,target});return int(resources.size()-1);
    }
    int range(ID3D11Buffer* input,UINT left,UINT right){if(!input)return -1;if(!router.range)return resource(input);auto routed=router.range(router.state,input,left,right);require(routed!=nullptr,"frame buffer range route");for(size_t i=0;i<resources.size();++i)if(resources[i].source.Get()==input){require(resources[i].frozen.Get()==routed,"draw resource route identity");return int(i);}resources.push_back({borrowResources?SnapshotResourceRef::borrow(input):SnapshotResourceRef(input),{},borrowResources?SnapshotResourceRef::borrow(routed):SnapshotResourceRef(routed)});return int(resources.size()-1);}
    int constant_resource(ID3D11Buffer* input,UINT first,UINT count){
        if(router.boundConstantRanges&&router.range){
            D3D11_BUFFER_DESC desc{};if(router.buffer)desc=router.buffer(router.state,input);else input->GetDesc(&desc);
            const auto span=constant_buffer_copy_range(desc.ByteWidth,first,count);
            if(span.right)return range(input,span.left,span.right);
        }
        return resource(input);
    }
    ID3D11Resource* frozen(int index)const{return index<0?nullptr:resources[size_t(index)].frozen.Get();}
    void context(ID3D11DeviceContext* c)const{ComPtr<ID3D11Device> d;c->GetDevice(&d);require(d.Get()==device.Get(),"snapshot context device mismatch");}
    void inputs(ID3D11DeviceContext* c,ID3D11Buffer* overrideCamera=nullptr,UINT slot=0,bool projected=false){
        c->ClearState();c->VSSetShader(vs.Get(),nullptr,0);c->PSSetShader(projected&&uiPixel?uiPixel.Get():ps.Get(),nullptr,0);c->IASetInputLayout(layout.Get());c->IASetPrimitiveTopology(topology);
        ID3D11Buffer* vb[32]{};for(size_t i=0;i<32;++i)vb[i]=static_cast<ID3D11Buffer*>(frozen(vertices[i]));UINT vertexCount{};for(UINT i=0;i<32;++i)if(vb[i])vertexCount=i+1;if(vertexCount)c->IASetVertexBuffers(0,vertexCount,vb,strides.data(),offsets.data());c->IASetIndexBuffer(static_cast<ID3D11Buffer*>(frozen(indices)),indexFormat,indexOffset);
        ComPtr<ID3D11DeviceContext1> extended;check(c->QueryInterface(IID_PPV_ARGS(&extended)),"snapshot replay Context1");
        for(unsigned stage=0;stage<2;++stage){ID3D11Buffer* buffers[14]{};UINT first[14]{},count[14]{};const auto& bindings=stage?pcb:vcb;
            for(size_t i=0;i<14;++i){buffers[i]=static_cast<ID3D11Buffer*>(frozen(bindings[i].resource));first[i]=bindings[i].first;count[i]=bindings[i].count;}
            if(!stage&&overrideCamera){require(slot<14,"camera slot");buffers[slot]=overrideCamera;}
            UINT bufferCount{};for(UINT i=0;i<14;++i)if(buffers[i])bufferCount=i+1;if(bufferCount){bind_constants(c,extended.Get(),stage,bufferCount,buffers,first,count);}
            ID3D11ShaderResourceView* views[128]{};const auto& srvs=stage?psrv:vsrv;for(size_t i=0;i<srvs.size();++i)views[i]=srvs[i].frozen.Get();
            ID3D11SamplerState* samplers[16]{};const auto& states=stage?psamp:vsamp;for(size_t i=0;i<16;++i)samplers[i]=states.values[i];
            UINT viewCount{},samplerCount{};for(UINT i=0;i<128;++i)if(views[i])viewCount=i+1;for(UINT i=0;i<16;++i)if(samplers[i])samplerCount=i+1;if(stage){if(viewCount)c->PSSetShaderResources(0,viewCount,views);if(samplerCount)c->PSSetSamplers(0,samplerCount,samplers);}else{if(viewCount)c->VSSetShaderResources(0,viewCount,views);if(samplerCount)c->VSSetSamplers(0,samplerCount,samplers);}
        }
    }
    void compact_inputs(ID3D11DeviceContext* c,const State* previous,bool resetViews,ID3D11DeviceContext1* extended,bool vertexOnly=false,bool projected=false,bool previousProjected=false)const{
        if(!previous||vs!=previous->vs)c->VSSetShader(vs.Get(),nullptr,0);
        const auto pixel=projected&&uiPixel?uiPixel.Get():ps.Get();const auto previousPixel=previous?(previousProjected&&previous->uiPixel?previous->uiPixel.Get():previous->ps.Get()):nullptr;if(!vertexOnly&&(!previous||pixel!=previousPixel))c->PSSetShader(pixel,nullptr,0);
        if(!previous||layout!=previous->layout)c->IASetInputLayout(layout.Get());
        if(!previous||topology!=previous->topology)c->IASetPrimitiveTopology(topology);
        ID3D11Buffer* vb[32]{};UINT vertexCount{};bool changed=!previous;
        for(UINT i=0;i<std::max(vertexSlots,previous?previous->vertexSlots:0u);++i){vb[i]=static_cast<ID3D11Buffer*>(frozen(vertices[i]));auto old=previous?previous->frozen(previous->vertices[i]):nullptr;if(vb[i]||old)vertexCount=i+1;changed|=vb[i]!=old||(previous&&(strides[i]!=previous->strides[i]||offsets[i]!=previous->offsets[i]));}
        if(changed&&vertexCount)c->IASetVertexBuffers(0,vertexCount,vb,strides.data(),offsets.data());
        const auto index=static_cast<ID3D11Buffer*>(frozen(indices));if(!previous||index!=previous->frozen(previous->indices)||indexFormat!=previous->indexFormat||indexOffset!=previous->indexOffset)c->IASetIndexBuffer(index,indexFormat,indexOffset);
        for(unsigned stage=0;stage<(vertexOnly?1u:2u);++stage){
            ID3D11Buffer* buffers[14]{};UINT first[14]{},count[14]{},bufferCount{};changed=!previous;const auto& bindings=stage?pcb:vcb;
            for(UINT i=0;i<std::max(constantSlots[stage],previous?previous->constantSlots[stage]:0u);++i){buffers[i]=static_cast<ID3D11Buffer*>(frozen(bindings[i].resource));first[i]=bindings[i].first;count[i]=bindings[i].count;ID3D11Resource* old{};if(previous){const auto& b=(stage?previous->pcb:previous->vcb)[i];old=previous->frozen(b.resource);changed|=buffers[i]!=old||first[i]!=b.first||count[i]!=b.count;}if(buffers[i]||old)bufferCount=i+1;}
            if(changed&&bufferCount){bind_constants(c,extended,stage,bufferCount,buffers,first,count);}
            ID3D11ShaderResourceView* views[128];UINT viewCount{};changed=!previous||resetViews;const auto& current=stage?psrv:vsrv;const auto viewSlots=std::max(current.size(),previous&&!resetViews?(stage?previous->psrv:previous->vsrv).size():size_t(0));
            for(UINT i=0;i<viewSlots;++i){views[i]=i<current.size()?current[i].frozen.Get():nullptr;ID3D11ShaderResourceView* old{};if(previous&&!resetViews){const auto& list=stage?previous->psrv:previous->vsrv;if(i<list.size())old=list[i].frozen.Get();}changed|=views[i]!=old;if(views[i]||old)viewCount=i+1;}
            if(changed&&viewCount){if(stage)c->PSSetShaderResources(0,viewCount,views);else c->VSSetShaderResources(0,viewCount,views);}
            ID3D11SamplerState* samplers[16]{};UINT samplerCount{};changed=!previous;for(UINT i=0;i<std::max(samplerSlots[stage],previous?previous->samplerSlots[stage]:0u);++i){samplers[i]=(stage?psamp:vsamp).values[i];auto old=previous?(stage?previous->psamp:previous->vsamp).values[i]:nullptr;changed|=samplers[i]!=old;if(samplers[i]||old)samplerCount=i+1;}
            if(changed&&samplerCount){if(stage)c->PSSetSamplers(0,samplerCount,samplers);else c->VSSetSamplers(0,samplerCount,samplers);}
        }
    }
    void draw(ID3D11DeviceContext* c)const{if(replayBefore)replayBefore(replayUser,c);switch(args.kind){
        case Kind::Indexed:c->DrawIndexed(args.count,args.start,args.baseVertex);break;case Kind::Draw:c->Draw(args.count,args.start);break;
        case Kind::IndexedInstanced:c->DrawIndexedInstanced(args.count,args.instances,args.start,args.baseVertex,args.startInstance);break;
        case Kind::Instanced:c->DrawInstanced(args.count,args.instances,args.start,args.startInstance);break;
    }}
    ComPtr<ID3D11PixelShader> uiPixel;
    std::vector<std::tuple<UINT,UINT,ComPtr<ID3D11ShaderResourceView>>> resizedViews;ComPtr<ID3D11Buffer> resizedVertexConstant,resizedPixelConstant;ComPtr<ID3D11ShaderResourceView> resizedPixelView;ComPtr<ID3D11PixelShader> resizedPixelProgram;
    bool resized_inputs_present()const{return !resizedViews.empty()||resizedVertexConstant||resizedPixelConstant||resizedPixelView||resizedPixelProgram;}
    void resized_inputs(ID3D11DeviceContext* c)const{ComPtr<ID3D11DeviceContext1> extended;check(c->QueryInterface(IID_PPV_ARGS(&extended)),"Native UI filter Context1");for(UINT stage=0;stage<2;++stage){auto buffer=stage?resizedPixelConstant.Get():resizedVertexConstant.Get();if(!buffer)continue;const auto& binding=stage?pcb[0]:vcb[0];UINT first=binding.first,count=binding.count;bind_constants(c,extended.Get(),stage,1,&buffer,&first,&count);}for(const auto& [stage,slot,retained]:resizedViews){auto view=retained.Get();if(stage)c->PSSetShaderResources(slot,1,&view);else c->VSSetShaderResources(slot,1,&view);}if(resizedPixelView){auto view=resizedPixelView.Get();c->PSSetShaderResources(0,1,&view);}if(resizedPixelProgram)c->PSSetShader(resizedPixelProgram.Get(),nullptr,0);}

};
DrawSnapshot::BoundShaders DrawSnapshot::bound_shaders(ID3D11DeviceContext* c,CaptureMetadata* metadata){
    require(c!=nullptr,"shader capture context");BoundShaders result;result.context=c;
    if(!metadata||!metadata->observeShaderChanges||!metadata->belongs(c)){
        c->VSGetShader(&result.vertex,nullptr,&result.vertexClasses);c->PSGetShader(&result.pixel,nullptr,&result.pixelClasses);return result;
    }
    auto& m=*metadata;
    for(UINT stage=0;stage<2;++stage){
        const UINT group=10+stage;const auto revision=m.revision[group].load(std::memory_order_acquire);
        if(m.fixedRevision[group]!=revision){
            if(stage){m.shaders.pixel.Reset();m.shaders.pixelClasses=0;c->PSGetShader(&m.shaders.pixel,nullptr,&m.shaders.pixelClasses);}
            else{m.shaders.vertex.Reset();m.shaders.vertexClasses=0;c->VSGetShader(&m.shaders.vertex,nullptr,&m.shaders.vertexClasses);}
            m.fixedRevision[group]=revision;++m.stats.shaderQueries;
        }else ++m.stats.shaderHits;
    }
    result.vertex=m.shaders.vertex;result.pixel=m.shaders.pixel;result.vertexClasses=m.shaders.vertexClasses;result.pixelClasses=m.shaders.pixelClasses;return result;
}
DrawSnapshot::DrawSnapshot():DrawSnapshot(std::shared_ptr<Storage>{}){}
DrawSnapshot::DrawSnapshot(std::shared_ptr<Storage> storage){if(!storage){state_.reset(new State({}));return;}auto* memory=storage->arena.allocate(sizeof(State),alignof(State));try{state_.reset(new(memory) State(storage));}catch(...){storage->arena.deallocate(memory,sizeof(State),alignof(State));throw;}}
void DrawSnapshot::StateDeleter::operator()(State* value)const noexcept{if(!value)return;auto storage=value->storage;if(!storage){delete value;return;}value->~State();storage->arena.deallocate(value,sizeof(State),alignof(State));}
DrawSnapshot::~DrawSnapshot(){if(state_&&state_->after&&!state_->ready)state_.release();}
void DrawSnapshot::before(ID3D11DeviceContext* c,Args args,std::span<const unsigned char> vertexCode,std::span<const unsigned char> pixelCode,uint64_t budget,Mode mode,Router router,const ShaderBindings* vertexBindings,const ShaderBindings* pixelBindings,BoundShaders* bindings){

    static std::atomic<fp::battle_hud::GetDrawAnchor> provider{};
    static std::atomic<ULONGLONG> retryAfter{};
    auto getAnchor=provider.load(std::memory_order_relaxed);
    if(!getAnchor){const auto now=GetTickCount64();auto previous=retryAfter.load();if(now>=previous&&retryAfter.compare_exchange_strong(previous,now+1000)){
        if(auto module=GetModuleHandleW(L"P5R_FP.dll"))getAnchor=reinterpret_cast<fp::battle_hud::GetDrawAnchor>(GetProcAddress(module,"P5RFPGetBattleHudDraw"));
        if(getAnchor)provider.store(getAnchor,std::memory_order_release);
    }}
    if(getAnchor){fp::battle_hud::DrawAnchor anchor;if(getAnchor(&anchor)==ERROR_SUCCESS&&anchor.valid&&anchor.size==sizeof(anchor)&&anchor.abi==1)state_->battleAnchor=anchor;}

    require(c&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED&&args.count&&args.instances&&budget&&budget<=UINT64_MAX/2&&unsigned(args.kind)<=unsigned(Kind::Instanced)&&unsigned(mode)<=unsigned(Mode::FramePipeline)&&(mode==Mode::FramePipeline?router.resource!=nullptr:router.resource==nullptr),"snapshot source/draw");require(state_->resources.empty(),"snapshot already prepared");
    auto& s=*state_;const bool borrowViews=mode==Mode::FramePipeline&&router.borrowResources&&router.borrowViews;s.borrowResources=router.borrowResources;s.legacyFullConstants=router.legacyFullConstants;s.source=c;s.args=args;s.mode=mode;s.router=router;s.budget=budget;if(router.metadata){require(router.metadata->context==c,"capture metadata context mismatch");s.device=router.metadata->device;}else{c->GetDevice(&s.device);require(!(s.device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED),"single-threaded device");}
    auto local=bindings?BoundShaders{}:bound_shaders(c);auto& bound=bindings?*bindings:local;require(bound.context==c,"captured shader context mismatch");require(bound.vertex&&bound.vertexClasses==0,"VS linkage");require(bound.pixelClasses==0&&(bound.pixel?!pixelCode.empty():pixelCode.empty()),"PS identity/linkage");s.vs=std::move(bound.vertex);s.ps=std::move(bound.pixel);

    const auto revision=router.metadata?router.metadata->revision[0].load(std::memory_order_acquire):0;
    if(!router.metadata||!router.metadata->observePipelineChanges||router.metadata->checkedRevision!=revision){
    if(router.metadata)++router.metadata->stats.stateQueries;
    ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);require(!gs&&!hs&&!ds,"unsupported graphics stages");
    ComPtr<ID3D11Predicate> predicate;BOOL pred{};c->GetPredication(&predicate,&pred);require(!predicate,"predicated draw");
    ID3D11Buffer* so[4]{};c->SOGetTargets(4,so);bool stream=false;for(auto b:so)if(b){stream=true;b->Release();}require(!stream,"stream output");
    ID3D11UnorderedAccessView* uavs[64]{};const UINT slots=router.metadata?router.metadata->uavSlots:(s.device->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1?64u:8u);c->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uavs);bool writes=false;for(UINT i=0;i<slots;++i)if(uavs[i]){writes=true;uavs[i]->Release();}require(!writes,"graphics UAV writes");
        if(router.metadata&&router.metadata->observePipelineChanges)router.metadata->checkedRevision=revision;
    }else ++router.metadata->stats.stateHits;
    const auto vr=vertexBindings?*vertexBindings:reflect(vertexCode);auto pr=s.ps?(pixelBindings?*pixelBindings:reflect(pixelCode)):Resources{};if(!s.ps)pr.countsKnown=true;ComPtr<ID3D11DeviceContext1> ownedExtended;auto* extended=router.metadata?router.metadata->extended.Get():nullptr;if(!extended){check(c->QueryInterface(IID_PPV_ARGS(&ownedExtended)),"snapshot Context1");extended=ownedExtended.Get();}
    for(unsigned stage=0;stage<2;++stage){const auto& required=stage?pr:vr;auto& bindings=stage?s.pcb:s.vcb;
        ID3D11Buffer* cb[14]{};UINT first[14]{},count[14]{};const auto cbCount=required.countsKnown?required.constantCount:binding_count(required.cb),srvCount=required.countsKnown?required.resourceCount:binding_count(required.srv);require(cbCount<=14&&srvCount<=128,"cached shader binding bounds");s.constantSlots[stage]=cbCount;if(cbCount){if(router.metadata)router.metadata->get_constants(stage,cbCount,cb,first,count,required.cb);else if(stage)extended->PSGetConstantBuffers1(0,cbCount,cb,first,count);else extended->VSGetConstantBuffers1(0,cbCount,cb,first,count);}
        try{for(size_t i=0;i<cbCount;++i)if(required.cb[i]){require(cb[i]!=nullptr,"missing shader constant");Constant packed;if((stage||(s.router.packVertexConstants&&i!=s.router.cameraSlot))&&s.router.pixelConstant&&s.router.pixelConstant(s.router.state,cb[i],first[i],count[i],required.constantBytes[i],packed)){require(packed.captured&&packed.count<=4096&&packed.first%16==0&&packed.count%16==0,"packed constant window");s.resources.push_back({s.borrowResources?SnapshotResourceRef::borrow(cb[i]):SnapshotResourceRef(cb[i]),{},s.borrowResources?SnapshotResourceRef::borrow(packed.captured):SnapshotResourceRef(packed.captured)});bindings[i]={int(s.resources.size()-1),packed.first,packed.count};}else bindings[i]={s.constant_resource(cb[i],first[i],count[i]),first[i],count[i]};}}catch(...){release_array(cb,cbCount);throw;}release_array(cb,cbCount);
        ID3D11ShaderResourceView* views[128]{};bool borrowedBindings{};if(srvCount){if(router.metadata)borrowedBindings=router.metadata->get_resources(stage,srvCount,views);else if(stage)c->PSGetShaderResources(0,srvCount,views);else c->VSGetShaderResources(0,srvCount,views);}auto& targets=stage?s.psrv:s.vsrv;targets.resize(srvCount);
        try{for(size_t i=0;i<srvCount;++i)if(required.srv[i]&&views[i]){ComPtr<ID3D11Resource> owned;auto* r=router.metadata?router.metadata->get(views[i]).resource.Get():nullptr;if(!router.metadata){views[i]->GetResource(&owned);r=owned.Get();}Router::RoutedSrv cached;if(s.router.cachedTextureSrv&&s.router.cachedTextureSrv(s.router.state,views[i],r,cached)){int index=-1;for(size_t n=0;n<s.resources.size();++n)if(s.resources[n].source.Get()==cached.source){require(s.resources[n].frozen.Get()==cached.frozen,"cached texture route identity");index=int(n);break;}if(index<0){s.resources.push_back({s.borrowResources?SnapshotResourceRef::borrow(cached.source):SnapshotResourceRef(cached.source),{},s.borrowResources?SnapshotResourceRef::borrow(cached.frozen):SnapshotResourceRef(cached.frozen)});index=int(s.resources.size()-1);}targets[i].resource=index;if(borrowViews)targets[i].frozen=SnapshotRef<ID3D11ShaderResourceView>::borrow(cached.view);else targets[i].frozen=SnapshotRef<ID3D11ShaderResourceView>(cached.view);continue;}targets[i].resource=s.resource(r);if(s.router.view){auto view=s.router.view(s.router.state,views[i],s.frozen(targets[i].resource));require(view!=nullptr,"cached SRV");if(borrowViews)targets[i].frozen=SnapshotRef<ID3D11ShaderResourceView>::borrow(static_cast<ID3D11ShaderResourceView*>(view));else check(view->QueryInterface(IID_PPV_ARGS(&targets[i].frozen)),"cached SRV interface");}else{D3D11_SHADER_RESOURCE_VIEW_DESC desc{};views[i]->GetDesc(&desc);check(s.device->CreateShaderResourceView(s.frozen(targets[i].resource),&desc,&targets[i].frozen),"frozen SRV");}}}catch(...){if(!borrowedBindings)release_array(views,srvCount);throw;}if(!borrowedBindings)release_array(views,srvCount);
        ID3D11SamplerState* samplers[16]{};const auto samplerCount=required.countsKnown?required.samplerCount:binding_count(required.samplers);require(samplerCount<=16,"cached sampler bounds");s.samplerSlots[stage]=samplerCount;bool borrowed{};if(samplerCount){if(router.metadata)borrowed=router.metadata->get_samplers(stage,samplerCount,samplers);else if(stage)c->PSGetSamplers(0,samplerCount,samplers);else c->VSGetSamplers(0,samplerCount,samplers);}auto& samplerStorage=stage?s.psamp:s.vsamp;samplerStorage.borrowed=borrowed;for(size_t i=0;i<samplerCount;++i){if(required.samplers[i])samplerStorage.values[i]=samplers[i];else if(samplers[i]&&!borrowed)samplers[i]->Release();}
    }
    const auto* assembler=router.metadata?router.metadata->get_assembler():nullptr;VertexFetchFacts geometry;const VertexFetchFacts* exactGeometry=&geometry;bool preciseGeometry{};UINT vertexMask=vr.vertexInputs?UINT32_MAX:0;if(vr.vertexInputs){if(assembler)s.layout=assembler->layout;else c->IAGetInputLayout(&s.layout);if(!s.router.fullGeometryCopies&&s.layout&&vr.signatureKnown&&!vr.otherSystemInputs){const VertexFetchFacts* cached{};UINT cachedSlots{};if(s.router.layout&&s.router.layout(s.router.state,s.layout.Get(),vr.signatureHash,cachedSlots,cached)&&cached){vertexMask=cachedSlots;exactGeometry=cached;preciseGeometry=true;}else{constexpr GUID guid{0x8d7b4ea1,0x1075,0x4fd2,{0x87,0x4a,0x65,0x31,0xa2,0x8b,0x40,0xf9}};LayoutFacts layout{};UINT size=sizeof(layout);if(SUCCEEDED(s.layout->GetPrivateData(guid,&size,&layout))&&size==sizeof(layout)&&layout.magic==LayoutFacts{}.magic&&layout.complete==1&&layout.runtimeEntry==1&&layout.signatureHash==vr.signatureHash){vertexMask=layout.vertexSlots;UINT geometrySize=sizeof(geometry);preciseGeometry=SUCCEEDED(s.layout->GetPrivateData(vertexFetchGuid,&geometrySize,&geometry))&&geometrySize==sizeof(geometry)&&geometry.magic==VertexFetchFacts{}.magic&&geometry.complete==1&&geometry.runtimeEntry==1&&geometry.signatureHash==vr.signatureHash&&geometry.shaderHash==layout.shaderHash;}}}}
    const bool indexed=args.kind==Kind::Indexed||args.kind==Kind::IndexedInstanced;ComPtr<ID3D11Buffer> ib;if(indexed){if(assembler){ib=assembler->indices;s.indexFormat=assembler->format;s.indexOffset=assembler->indexOffset;}else c->IAGetIndexBuffer(&ib,&s.indexFormat,&s.indexOffset);}
    if(ib){D3D11_BUFFER_DESC desc{};if(s.router.buffer)desc=s.router.buffer(s.router.state,ib.Get());else ib->GetDesc(&desc);const auto size=s.indexFormat==DXGI_FORMAT_R16_UINT?2u:s.indexFormat==DXGI_FORMAT_R32_UINT?4u:0u;const uint64_t begin=uint64_t(s.indexOffset)+uint64_t(args.start)*size,end=begin+uint64_t(args.count)*size;if(!s.router.fullGeometryCopies&&indexed&&size&&begin<desc.ByteWidth&&end<=UINT32_MAX){const UINT left=UINT(begin)&~3u,right=UINT(std::min<uint64_t>(desc.ByteWidth,(end+3)&~3ull));s.indices=s.range(ib.Get(),left,right);}else s.indices=s.resource(ib.Get());}
    VertexIndexBounds indexBounds;bool exactIndices{};if(preciseGeometry&&indexed&&ib&&s.router.indices){const UINT indexSize=s.indexFormat==DXGI_FORMAT_R16_UINT?2u:s.indexFormat==DXGI_FORMAT_R32_UINT?4u:0u;const uint64_t begin=uint64_t(s.indexOffset)+uint64_t(args.start)*indexSize;if(indexSize&&begin<=UINT32_MAX)exactIndices=s.router.indices(s.router.state,ib.Get(),s.indexFormat,UINT(begin),args.count,indexBounds);}

    const UINT vertexSlots=std::bit_width(vertexMask);s.vertexSlots=vertexSlots;ID3D11Buffer* vb[32]{};if(vertexMask){if(assembler){s.strides=assembler->strides;s.offsets=assembler->offsets;for(UINT i=0;i<vertexSlots;++i)vb[i]=assembler->vertices[i].Get();}else c->IAGetVertexBuffers(0,vertexSlots,vb,s.strides.data(),s.offsets.data());}try{for(size_t i=0;i<vertexSlots;++i)if(vb[i]&&(vertexMask&(1u<<i))){D3D11_BUFFER_DESC desc{};if(s.router.buffer)desc=s.router.buffer(s.router.state,vb[i]);else vb[i]->GetDesc(&desc);const auto range=s.router.fullGeometryCopies?VertexByteRange{0,desc.ByteWidth,false}:preciseGeometry?vertex_byte_range(exactGeometry->slots[i],desc.ByteWidth,s.offsets[i],s.strides[i],indexed,s.indexFormat,args.start,args.count,args.baseVertex,args.instances,args.startInstance,exactIndices?&indexBounds:nullptr):VertexByteRange{std::min(s.offsets[i]&~3u,desc.ByteWidth),desc.ByteWidth,false};s.vertices[i]=s.range(vb[i],range.left,range.right);}}catch(...){if(!assembler)release_array(vb,vertexSlots);throw;}if(!assembler)release_array(vb,vertexSlots);
    if(args.kind==Kind::Indexed||args.kind==Kind::IndexedInstanced)require(ib&&(s.indexFormat==DXGI_FORMAT_R16_UINT||s.indexFormat==DXGI_FORMAT_R32_UINT),"indexed snapshot");
    if(router.metadata)router.metadata->fixed(s);else{c->RSGetState(&s.raster);c->RSGetViewports(&s.viewportCount,s.viewports.data());c->RSGetScissorRects(&s.scissorCount,s.scissors.data());require(s.viewportCount<=16&&s.scissorCount<=16,"viewport count");c->OMGetBlendState(&s.blend,s.blendFactor.data(),&s.sampleMask);c->OMGetDepthStencilState(&s.depth,&s.stencil);}
    if(assembler)s.topology=assembler->topology;else c->IAGetPrimitiveTopology(&s.topology);
    ID3D11RenderTargetView* colors[8]{};ComPtr<ID3D11DepthStencilView> depth;const bool borrowedOutputs=router.metadata?router.metadata->get_outputs(colors,&depth):false;if(!router.metadata)c->OMGetRenderTargets(8,colors,&depth);
    const bool hasColor=std::any_of(std::begin(colors),std::end(colors),[](auto color){return color!=nullptr;});
    bool quadIds=args.kind==Kind::Draw&&args.start==0;
    if(router.fullscreenQuad&&args.kind==Kind::Indexed&&args.count==4&&args.baseVertex==0&&ib&&router.quadIndices){const UINT stride=s.indexFormat==DXGI_FORMAT_R16_UINT?2u:s.indexFormat==DXGI_FORMAT_R32_UINT?4u:0u;const uint64_t begin=uint64_t(s.indexOffset)+uint64_t(args.start)*stride;if(stride&&begin<=UINT32_MAX)quadIds=router.quadIndices(router.state,ib.Get(),s.indexFormat,UINT(begin));}
    s.sequentialCanvasQuad=quadIds;
    bool fullQuad=mode==Mode::FramePipeline&&router.fullscreenQuad&&router.fullPixelMasks&&router.discardOutput&&quadIds&&args.count==4&&s.topology==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP&&s.sampleMask==~0u&&s.viewportCount==1;
    D3D11_RASTERIZER_DESC fullRaster{};D3D11_BLEND_DESC fullBlend{};std::array<bool,8> logic{};
    if(fullQuad){
        fullRaster.FillMode=D3D11_FILL_SOLID;fullRaster.CullMode=D3D11_CULL_BACK;if(s.raster)s.raster->GetDesc(&fullRaster);fullQuad=fullRaster.FillMode==D3D11_FILL_SOLID&&fullRaster.CullMode==D3D11_CULL_NONE;
        fullBlend.RenderTarget[0].RenderTargetWriteMask=15;if(s.blend){s.blend->GetDesc(&fullBlend);ComPtr<ID3D11BlendState1> extendedBlend;if(SUCCEEDED(s.blend->QueryInterface(IID_PPV_ARGS(&extendedBlend)))){D3D11_BLEND_DESC1 settings{};extendedBlend->GetDesc1(&settings);for(unsigned i=0;i<8;++i)logic[i]=settings.RenderTarget[i].LogicOpEnable!=FALSE;}}fullQuad&=!fullBlend.AlphaToCoverageEnable;
        if(depth){D3D11_DEPTH_STENCIL_DESC settings{};settings.DepthEnable=TRUE;if(s.depth)s.depth->GetDesc(&settings);fullQuad&=!settings.DepthEnable&&!settings.StencilEnable;}
    }
    auto discardFullOutput=[&](UINT slot,ID3D11Resource* resource){
        if(!fullQuad)return;const auto components=fullscreen::color_components(s.rtvDesc[slot].Format);const auto blendSlot=fullBlend.IndependentBlendEnable?slot:0;const auto& blend=fullBlend.RenderTarget[blendSlot];if(!components||((*router.fullPixelMasks)[slot]&components)!=components||blend.BlendEnable||logic[blendSlot]||(blend.RenderTargetWriteMask&components)!=components)return;
        ComPtr<ID3D11Texture2D> image;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return;D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);const auto& viewport=s.viewports[0];if(desc.MiscFlags||desc.MipLevels!=1||desc.ArraySize!=1||desc.SampleDesc.Count!=1||viewport.TopLeftX!=0||viewport.TopLeftY!=0||viewport.Width!=float(desc.Width)||viewport.Height!=float(desc.Height))return;
        if(fullRaster.ScissorEnable&&(s.scissorCount!=1||s.scissors[0].left>0||s.scissors[0].top>0||s.scissors[0].right<LONG(desc.Width)||s.scissors[0].bottom<LONG(desc.Height)))return;
        router.discardOutput(router.state,resource);
    };

    try{if(mode!=Mode::GeometryInputs)for(size_t i=0;i<8;++i)if(colors[i]&&(!router.trimInactiveOutputs||!pr.countsKnown||(pr.colorOutputs&(1u<<i)))){if(router.metadata)s.rtvDesc[i]=router.metadata->describe(colors[i]);else colors[i]->GetDesc(&s.rtvDesc[i]);require(s.rtvDesc[i].ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&s.rtvDesc[i].Texture2D.MipSlice==0,"output subresource");ComPtr<ID3D11Resource> owned;auto* r=router.metadata?router.metadata->get(colors[i]).resource.Get():nullptr;if(!router.metadata){colors[i]->GetResource(&owned);r=owned.Get();}discardFullOutput(UINT(i),r);s.outputs[i]=s.resource(r,true);if(mode==Mode::FramePipeline&&s.router.view){auto view=s.router.view(s.router.state,colors[i],s.frozen(s.outputs[i]));require(view!=nullptr,"cached RTV");if(borrowViews)s.routedColors[i]=SnapshotRef<ID3D11RenderTargetView>::borrow(static_cast<ID3D11RenderTargetView*>(view));else check(view->QueryInterface(IID_PPV_ARGS(&s.routedColors[i])),"cached RTV interface");}}}catch(...){if(!borrowedOutputs)release_array(colors,8);throw;}if(!borrowedOutputs)release_array(colors,8);
    bool activeDepth=true;if(router.trimInactiveOutputs){D3D11_DEPTH_STENCIL_DESC settings{};if(s.depth){s.depth->GetDesc(&settings);activeDepth=settings.DepthEnable||settings.StencilEnable;}}
    if(depth&&activeDepth&&mode!=Mode::GeometryInputs){if(router.metadata)s.dsvDesc=router.metadata->describe(depth.Get());else depth->GetDesc(&s.dsvDesc);require(s.dsvDesc.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D&&s.dsvDesc.Texture2D.MipSlice==0,"depth subresource");ComPtr<ID3D11Resource> owned;auto* r=router.metadata?router.metadata->get(depth.Get()).resource.Get():nullptr;if(!router.metadata){depth->GetResource(&owned);r=owned.Get();}s.outputs[8]=s.resource(r,true);}
    require(hasColor||depth,"missing graphics output");
    if(mode==Mode::FramePipeline){
        for(size_t i=0;i<8;++i)if(s.outputs[i]>=0&&!s.routedColors[i])check(s.device->CreateRenderTargetView(s.frozen(s.outputs[i]),&s.rtvDesc[i],&s.routedColors[i]),"frame RTV");
        if(s.outputs[8]>=0){if(s.router.view){auto view=s.router.view(s.router.state,depth.Get(),s.frozen(s.outputs[8]));require(view!=nullptr,"cached DSV");if(borrowViews)s.routedDepth=SnapshotRef<ID3D11DepthStencilView>::borrow(static_cast<ID3D11DepthStencilView*>(view));else check(view->QueryInterface(IID_PPV_ARGS(&s.routedDepth)),"cached DSV interface");}else check(s.device->CreateDepthStencilView(s.frozen(s.outputs[8]),&s.dsvDesc,&s.routedDepth),"frame DSV");}
        s.nativeDepth=std::move(depth);s.router={};s.ready=true;return;
    }

    for(const auto& views:{&s.vsrv,&s.psrv})for(const auto& view:*views)if(view.resource>=0)require(std::find(s.outputs.begin(),s.outputs.end(),view.resource)==s.outputs.end(),"output/SRV alias");
    s.reference=std::make_unique<State::ReferenceTargets>();
    for(size_t i=0;i<9;++i)if(s.outputs[i]>=0){auto input=s.resources[size_t(s.outputs[i])].source.Get();auto landing=clone(s.device.Get(),input,s.total,s.budget),resource=clone(s.device.Get(),input,s.total,s.budget);check(landing.As(&s.reference->landing[i]),"expected landing texture");check(resource.As(&s.reference->expected[i]),"expected output texture");}
    const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};check(s.device->CreateQuery(&q,&s.fence),"snapshot fence");check(s.device->CreateQuery(&q,&s.promotionFence),"snapshot promotion fence");

    for(const auto& r:s.resources)c->CopyResource(r.landing.Get(),r.source.Get());
}
void DrawSnapshot::after(ID3D11DeviceContext* c){auto& s=*state_;require(c==s.source&&s.fence&&!s.after,"snapshot after order");for(size_t i=0;i<9;++i)if(s.outputs[i]>=0)c->CopyResource(s.reference->landing[i].Get(),s.resources[size_t(s.outputs[i])].source.Get());c->End(s.fence.Get());s.after=true;}
void DrawSnapshot::bind_list(ID3D11DeviceContext* c,ID3D11CommandList* list){auto& s=*state_;require(c==s.source&&s.after&&!s.list&&list,"snapshot recording identity");ComPtr<ID3D11Device> d;list->GetDevice(&d);require(d.Get()==s.device.Get(),"snapshot list device");s.list=list;}
bool DrawSnapshot::execution_complete(ID3D11DeviceContext* c,ID3D11CommandList* list){
    auto& s=*state_;if(!s.after||!s.list||s.list.Get()!=list||s.executed)return false;s.context(c);require(c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE,"execution context");

    for(const auto& r:s.resources)c->CopyResource(r.frozen.Get(),r.landing.Get());
    for(size_t i=0;i<9;++i)if(s.outputs[i]>=0)c->CopyResource(s.reference->expected[i].Get(),s.reference->landing[i].Get());
    c->End(s.promotionFence.Get());s.executed=true;s.renderThread=GetCurrentThreadId();return true;
}
bool DrawSnapshot::poll(ID3D11DeviceContext* c){
    auto& s=*state_;if(s.ready)return true;if(!s.executed)return false;s.context(c);require(c->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE&&s.renderThread==GetCurrentThreadId(),"snapshot render context/thread");
    BOOL done{};const auto hr=c->GetData(s.promotionFence.Get(),&done,sizeof(done),D3D11_ASYNC_GETDATA_DONOTFLUSH);check(hr,"snapshot completion");if(hr!=S_OK||!done)return false;
    s.ready=true;s.list.Reset();s.fence.Reset();s.promotionFence.Reset();s.reference->landing={};for(auto& r:s.resources){r.source.Reset();r.landing.Reset();}return true;
}
bool DrawSnapshot::ready()const{return state_->ready;}
DrawSnapshot::Targets DrawSnapshot::targets(){auto& s=*state_;require(s.ready&&s.mode==Mode::ExactDraw,"exact snapshot not ready");Targets out;uint64_t total=s.total;
    for(size_t i=0;i<9;++i)if(s.outputs[i]>=0){auto r=clone(s.device.Get(),s.frozen(s.outputs[i]),total,s.budget*2);check(r.As(&out.images[i]),"replay output");if(i<8)check(s.device->CreateRenderTargetView(out.images[i].Get(),&s.rtvDesc[i],&out.colors[i]),"replay RTV");else check(s.device->CreateDepthStencilView(out.images[i].Get(),&s.dsvDesc,&out.depth),"replay DSV");}return out;
}
void DrawSnapshot::record_exact(ID3D11DeviceContext* c,const Targets& target){auto& s=*state_;require(s.ready&&s.mode==Mode::ExactDraw&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED,"exact replay state");s.context(c);s.inputs(c);
    for(size_t i=0;i<9;++i)if(s.outputs[i]>=0){require(target.images[i]!=nullptr,"missing exact output");c->CopyResource(target.images[i].Get(),s.frozen(s.outputs[i]));}
    ID3D11RenderTargetView* colors[8]{};for(size_t i=0;i<8;++i)colors[i]=target.colors[i].Get();c->OMSetRenderTargets(8,colors,target.depth.Get());c->RSSetState(s.raster.Get());c->RSSetViewports(s.viewportCount,s.viewports.data());c->RSSetScissorRects(s.scissorCount,s.scissors.data());c->OMSetBlendState(s.blend.Get(),s.blendFactor.data(),s.sampleMask);c->OMSetDepthStencilState(s.depth.Get(),s.stencil);s.draw(c);
}
bool DrawSnapshot::is_projected_ui(ID3D11Resource* target)const{const auto& s=*state_;return s.ready&&s.uiGeometry&&target&&s.outputs[0]>=0&&(s.uiCanvas?s.uiCanvas.Get():s.resources[size_t(s.outputs[0])].source.Get())==target;}
std::optional<DrawSnapshot::MotionGeometry> DrawSnapshot::motion_geometry()const{
    const auto& s=*state_;if(!s.layout||s.vcb[1].resource<0)return std::nullopt;
    InputLayoutDeclaration declaration;UINT bytes=sizeof(declaration);
    if(FAILED(s.layout->GetPrivateData(inputLayoutDeclarationGuid,&bytes,&declaration))||bytes!=sizeof(declaration)||declaration.magic!=InputLayoutDeclaration{}.magic||!declaration.complete||declaration.runtimeEntry!=1||declaration.count>declaration.elements.size())return std::nullopt;
    const InputLayoutDeclaration::Element* position{};const InputLayoutDeclaration::Element* old{};
    for(UINT i=0;i<declaration.count;++i){const auto& field=declaration.elements[i];if(!_strnicmp(field.semantic.data(),"POSITION",field.semantic.size())&&!field.semanticIndex){if(position)return std::nullopt;position=&field;}if(!_strnicmp(field.semantic.data(),"TEXCOORD",field.semantic.size())&&field.semanticIndex==10){if(old)return std::nullopt;old=&field;}}
    if(!position||position->slot>=32||position->format!=DXGI_FORMAT_R32G32B32_FLOAT||position->classification!=D3D11_INPUT_PER_VERTEX_DATA||position->step||s.vertices[position->slot]<0)return std::nullopt;
    auto buffer=[&](int index,bool source)->ID3D11Buffer*{return index>=0?static_cast<ID3D11Buffer*>(source?s.resources[size_t(index)].source.Get():s.frozen(index)):nullptr;};
    MotionGeometry output;output.vertices=buffer(s.vertices[position->slot],false);output.nativeVertices=buffer(s.vertices[position->slot],true);output.nativeIndices=buffer(s.indices,true);output.indices=buffer(s.indices,false);output.model=buffer(s.vcb[1].resource,false);output.layout=s.layout;output.shader=s.vs;output.args=s.args;output.stride=s.strides[position->slot];
    if(!output.vertices||!output.nativeVertices||!output.model||output.stride<12||uint64_t(s.offsets[position->slot])+position->offset>UINT32_MAX)return std::nullopt;
    output.offset=s.offsets[position->slot]+position->offset;D3D11_BUFFER_DESC vertices{},model{};output.vertices->GetDesc(&vertices);output.model->GetDesc(&model);
    if(output.offset>vertices.ByteWidth||vertices.ByteWidth-output.offset<12||output.stride%4||output.offset%4||uint64_t(s.vcb[1].first)*16+64>model.ByteWidth)return std::nullopt;
    output.modelOffset=s.vcb[1].first*16;output.count=1+(vertices.ByteWidth-output.offset-12)/output.stride;output.indexFormat=s.indexFormat;output.indexOffset=s.indexOffset;output.topology=s.topology;
    if(!output.count)return std::nullopt;
    if(old){if(old->slot>=32||old->format!=DXGI_FORMAT_R32G32B32_FLOAT||old->classification!=D3D11_INPUT_PER_VERTEX_DATA||old->step||old->offset||s.vertices[old->slot]<0)return std::nullopt;
        for(UINT i=0;i<declaration.count;++i)if(declaration.elements[i].slot==old->slot&& &declaration.elements[i]!=old)return std::nullopt;
        output.previousSlot=old->slot;output.previousStride=s.strides[old->slot];output.previousOffset=s.offsets[old->slot];output.nativePrevious=buffer(s.vertices[old->slot],true);if(!output.nativePrevious)return std::nullopt;
    }
    return output;
}
void DrawSnapshot::record_motion(ID3D11DeviceContext* c,const TemporalSurface& target,ID3D11PixelShader* pixel,MotionBindingTracker* tracker,const MotionEndpoint* endpoint){
    auto& s=*state_;require(s.ready&&c&&pixel&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED,"motion recording state");
    if(endpoint){
        require(unsigned(endpoint->rigidConstants!=nullptr)+unsigned(endpoint->previousWorld!=nullptr)+unsigned(endpoint->invalid)==1,"FG motion endpoint route");
        if(endpoint->invalid)pixel=target.invalid_motion_shader();
        auto same=[&](ID3D11Buffer* buffer){ComPtr<ID3D11Device> owner;buffer->GetDevice(&owner);require(tracker&&tracker->endpointDevices?tracker->endpointDevices->same(owner.Get(),s.device.Get()):same_device(owner.Get(),s.device.Get()),"FG motion endpoint device");};
        if(endpoint->rigidConstants){
            require(s.vcb[1].resource>=0,"FG motion model binding");same(endpoint->rigidConstants);
            D3D11_BUFFER_DESC original{},replacement{};static_cast<ID3D11Buffer*>(s.frozen(s.vcb[1].resource))->GetDesc(&original);endpoint->rigidConstants->GetDesc(&replacement);
            require(original.ByteWidth==replacement.ByteWidth&&(replacement.BindFlags&D3D11_BIND_CONSTANT_BUFFER),"FG motion model shape");
        }else if(!endpoint->invalid){
            InputLayoutDeclaration declaration;UINT bytes=sizeof(declaration);
            require(s.layout&&SUCCEEDED(s.layout->GetPrivateData(inputLayoutDeclarationGuid,&bytes,&declaration))&&bytes==sizeof(declaration)&&declaration.magic==InputLayoutDeclaration{}.magic&&declaration.complete&&declaration.runtimeEntry==1&&declaration.count<=declaration.elements.size(),"FG historical input declaration");
            UINT fields{};for(UINT i=0;i<declaration.count;++i){const auto& field=declaration.elements[i];if(field.slot!=endpoint->previousSlot)continue;++fields;require(!_strnicmp(field.semantic.data(),"TEXCOORD",field.semantic.size())&&field.semanticIndex==10&&field.format==DXGI_FORMAT_R32G32B32_FLOAT&&field.offset==0&&field.classification==D3D11_INPUT_PER_VERTEX_DATA&&field.step==0,"FG historical input role");}require(fields==1,"FG historical input slot must be dedicated");
            require(endpoint->previousSlot<32&&s.vertices[endpoint->previousSlot]>=0&&endpoint->previousStride>=12&&!(endpoint->previousStride%4)&&!(endpoint->previousOffset%4),"FG motion historical vertex binding");same(endpoint->previousWorld);
            D3D11_BUFFER_DESC original{},replacement{};static_cast<ID3D11Buffer*>(s.frozen(s.vertices[endpoint->previousSlot]))->GetDesc(&original);endpoint->previousWorld->GetDesc(&replacement);
            require(s.strides[endpoint->previousSlot]>=12&&s.offsets[endpoint->previousSlot]<=original.ByteWidth&&original.ByteWidth-s.offsets[endpoint->previousSlot]>=12,"FG motion source vertex range");
            const auto count=1+(original.ByteWidth-s.offsets[endpoint->previousSlot]-12)/s.strides[endpoint->previousSlot];
            require(count&&uint64_t(endpoint->previousOffset)+uint64_t(count-1)*endpoint->previousStride+12<=replacement.ByteWidth&&(replacement.BindFlags&D3D11_BIND_VERTEX_BUFFER),"FG motion endpoint vertex range");
        }
    }
    auto historical=[&]{if(!endpoint||endpoint->invalid)return;if(endpoint->rigidConstants){auto buffer=endpoint->rigidConstants;const auto& binding=s.vcb[1];ComPtr<ID3D11DeviceContext1> local;auto* extended=tracker?tracker->inputs.extended.Get():nullptr;if(!extended){check(c->QueryInterface(IID_PPV_ARGS(&local)),"FG motion context1");extended=local.Get();}extended->VSSetConstantBuffers1(1,1,&buffer,&binding.first,&binding.count);}else{auto buffer=endpoint->previousWorld;c->IASetVertexBuffers(endpoint->previousSlot,1,&buffer,&endpoint->previousStride,&endpoint->previousOffset);}};
    if(!tracker){s.context(c);s.inputs(c);historical();ID3D11RenderTargetView* colors[]={target.motion_target(),target.coverage_target()};c->OMSetRenderTargets(2,colors,target.read_only_depth());c->RSSetState(s.raster.Get());c->RSSetViewports(s.viewportCount,s.viewports.data());c->RSSetScissorRects(s.scissorCount,s.scissors.data());c->OMSetBlendState(nullptr,nullptr,~0u);c->OMSetDepthStencilState(target.equal_depth_state(),0);c->PSSetShader(pixel,nullptr,0);auto buffer=target.constants();c->PSSetConstantBuffers(13,1,&buffer);s.draw(c);c->ClearState();return;}
    auto& inputs=tracker->inputs;
    if(inputs.context!=c){s.context(c);tracker->reset();inputs.extended.Reset();check(c->QueryInterface(IID_PPV_ARGS(&inputs.extended)),"motion Context1");inputs.context=c;inputs.device=s.device.Get();}
    require(inputs.device==s.device.Get(),"motion recording device mismatch");
    if(tracker->target!=&target)tracker->reset();
    const auto previous=inputs.previous?inputs.previous->state_.get():nullptr;
    if(!previous){
        c->ClearState();ID3D11RenderTargetView* colors[]={target.motion_target(),target.coverage_target()};c->OMSetRenderTargets(2,colors,target.read_only_depth());
        c->OMSetBlendState(nullptr,nullptr,~0u);c->OMSetDepthStencilState(target.equal_depth_state(),0);auto buffer=target.constants();c->PSSetConstantBuffers(13,1,&buffer);tracker->target=&target;
    }

    s.compact_inputs(c,previous,false,inputs.extended.Get(),true);
    if(!previous||s.raster!=previous->raster)c->RSSetState(s.raster.Get());
    if(!previous||s.viewportCount!=previous->viewportCount||memcmp(s.viewports.data(),previous->viewports.data(),sizeof(D3D11_VIEWPORT)*s.viewportCount))c->RSSetViewports(s.viewportCount,s.viewports.data());
    if(!previous||s.scissorCount!=previous->scissorCount||memcmp(s.scissors.data(),previous->scissors.data(),sizeof(D3D11_RECT)*s.scissorCount))c->RSSetScissorRects(s.scissorCount,s.scissors.data());
    if(!previous||tracker->pixel!=pixel)c->PSSetShader(pixel,nullptr,0);
    historical();s.draw(c);

    if(endpoint&&!endpoint->invalid){if(endpoint->rigidConstants){const auto& binding=s.vcb[1];auto* buffer=static_cast<ID3D11Buffer*>(s.frozen(binding.resource));inputs.extended->VSSetConstantBuffers1(1,1,&buffer,&binding.first,&binding.count);}else{const auto slot=endpoint->previousSlot;auto* buffer=static_cast<ID3D11Buffer*>(s.frozen(s.vertices[slot]));c->IASetVertexBuffers(slot,1,&buffer,&s.strides[slot],&s.offsets[slot]);}}
    inputs.previous=this;tracker->pixel=pixel;if(s.replayBefore)tracker->reset();
}

void DrawSnapshot::record_routed(ID3D11DeviceContext* c,ID3D11Resource* uiTarget,BindingTracker* tracker){
    auto& s=*state_;require(s.ready&&s.mode==Mode::FramePipeline&&c&&c->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED,"frame replay state");
    const bool projectUi=is_projected_ui(uiTarget);
    if(!tracker){s.context(c);s.inputs(c,nullptr,0,projectUi);ID3D11RenderTargetView* colors[8]{};for(size_t i=0;i<8;++i)colors[i]=s.routedColors[i].Get();c->OMSetRenderTargets(8,colors,projectUi&&s.uiDepthView?s.uiDepthView.Get():s.routedDepth.Get());c->RSSetState(projectUi?s.uiRaster.Get():s.raster.Get());c->RSSetViewports(s.viewportCount,s.viewports.data());c->RSSetScissorRects(s.scissorCount,s.scissors.data());c->OMSetBlendState(s.blend.Get(),s.blendFactor.data(),projectUi?((s.sampleMask&1)?~0u:0u):s.sampleMask);c->OMSetDepthStencilState(projectUi?s.uiDepth.Get():s.depth.Get(),s.stencil);if(projectUi){c->GSSetShader(s.uiGeometry.Get(),nullptr,0);ID3D11Buffer* buffers[]={s.uiMatrix.Get(),s.uiClip.Get()};c->GSSetConstantBuffers(0,2,buffers);}s.draw(c);return;}
    if(tracker->resized)tracker->reset();
    if(tracker->context!=c){s.context(c);tracker->reset();tracker->extended.Reset();check(c->QueryInterface(IID_PPV_ARGS(&tracker->extended)),"compact recording Context1");tracker->context=c;tracker->device=s.device.Get();}require(tracker->device==s.device.Get(),"compact recording device mismatch");
    const auto previous=tracker->previous?tracker->previous->state_.get():nullptr;const bool previousUi=previous&&tracker->projected;
    const auto depth=projectUi&&s.uiDepthView?s.uiDepthView.Get():s.routedDepth.Get();const auto oldDepth=previous?(previousUi&&previous->uiDepthView?previous->uiDepthView.Get():previous->routedDepth.Get()):nullptr;
    bool outputsChanged=!previous||depth!=oldDepth;for(UINT i=0;i<8&&previous;++i)outputsChanged|=s.routedColors[i]!=previous->routedColors[i];
    if(!previous)c->ClearState();
    if(outputsChanged){

        if(previous){ID3D11ShaderResourceView* empty[128]{};const auto vsCount=UINT(previous->vsrv.size()),psCount=UINT(previous->psrv.size());if(vsCount)c->VSSetShaderResources(0,vsCount,empty);if(psCount)c->PSSetShaderResources(0,psCount,empty);}
        ID3D11RenderTargetView* colors[8]{};for(UINT i=0;i<8;++i)colors[i]=s.routedColors[i].Get();c->OMSetRenderTargets(8,colors,depth);
    }
    s.compact_inputs(c,previous,outputsChanged,tracker->extended.Get(),false,projectUi,previousUi);
    const auto raster=projectUi?s.uiRaster.Get():s.raster.Get(),oldRaster=previous?(previousUi?previous->uiRaster.Get():previous->raster.Get()):nullptr;if(!previous||raster!=oldRaster)c->RSSetState(raster);
    if(!previous||s.viewportCount!=previous->viewportCount||memcmp(s.viewports.data(),previous->viewports.data(),sizeof(D3D11_VIEWPORT)*s.viewportCount))c->RSSetViewports(s.viewportCount,s.viewports.data());
    if(!previous||s.scissorCount!=previous->scissorCount||memcmp(s.scissors.data(),previous->scissors.data(),sizeof(D3D11_RECT)*s.scissorCount))c->RSSetScissorRects(s.scissorCount,s.scissors.data());
    const auto sampleMask=projectUi?((s.sampleMask&1)?~0u:0u):s.sampleMask;const auto previousMask=previous?(previousUi?((previous->sampleMask&1)?~0u:0u):previous->sampleMask):0u;if(!previous||s.blend!=previous->blend||s.blendFactor!=previous->blendFactor||sampleMask!=previousMask)c->OMSetBlendState(s.blend.Get(),s.blendFactor.data(),sampleMask);
    const auto depthState=projectUi?s.uiDepth.Get():s.depth.Get(),oldDepthState=previous?(previousUi?previous->uiDepth.Get():previous->depth.Get()):nullptr;if(!previous||depthState!=oldDepthState||s.stencil!=previous->stencil)c->OMSetDepthStencilState(depthState,s.stencil);
    const auto geometry=projectUi?s.uiGeometry.Get():nullptr,oldGeometry=previousUi?previous->uiGeometry.Get():nullptr;if(!previous||geometry!=oldGeometry)c->GSSetShader(geometry,nullptr,0);
    if(projectUi&&(!previousUi||s.uiMatrix!=previous->uiMatrix||s.uiClip!=previous->uiClip)){ID3D11Buffer* buffers[]={s.uiMatrix.Get(),s.uiClip.Get()};c->GSSetConstantBuffers(0,2,buffers);}
    s.draw(c);tracker->previous=this;tracker->projected=projectUi;if(s.replayBefore)tracker->reset();
}
ID3D11SamplerState* DrawSnapshot::pixel_sampler(UINT slot)const{return slot<state_->psamp.values.size()?state_->psamp.values[slot]:nullptr;}
std::optional<fp::battle_hud::DrawAnchor> DrawSnapshot::battle_hud_anchor()const{return state_->battleAnchor;}
bool DrawSnapshot::samples_resource(ID3D11Resource* native,ID3D11Resource* captured)const{const auto& s=*state_;for(const auto* stage:{&s.vsrv,&s.psrv})for(const auto& view:*stage)if(view.resource>=0){const auto& resource=s.resources[size_t(view.resource)];if(resource.source.Get()==native||resource.frozen.Get()==captured)return true;}return false;}
DrawSnapshot::UiState DrawSnapshot::ui_state()const{const auto& s=*state_;return {s.uiGeometry.Get(),s.uiMatrix.Get(),s.uiClip.Get(),s.uiRaster.Get(),s.uiDepth.Get(),s.canvasOperation,s.uiPixel.Get()};}
UINT DrawSnapshot::stencil_reference()const{return state_->stencil;}
bool DrawSnapshot::canvas_copy_state(UINT textureSlot,UINT samplerSlot,UINT vertexCount,bool allowResampling)const{

    const auto& s=*state_;if(!s.ready||s.mode!=Mode::FramePipeline||s.replayBefore||!s.sequentialCanvasQuad||s.args.count!=vertexCount||!(s.sampleMask&1u)||s.viewportCount!=1||s.outputs[0]<0)return false;
    if(vertexCount==4){if(s.topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return false;}
    else if(vertexCount!=3||s.args.kind!=Kind::Draw||s.topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)return false;
    for(UINT i=1;i<8;++i)if(s.outputs[i]>=0)return false;
    if(textureSlot>=s.psrv.size()||s.psrv[textureSlot].resource<0||samplerSlot>=16||!s.psamp.values[samplerSlot])return false;
    D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;if(s.depth)s.depth->GetDesc(&depth);
    if(s.nativeDepth&&(depth.StencilEnable||(depth.DepthEnable&&(depth.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO||depth.DepthFunc!=D3D11_COMPARISON_ALWAYS))))return false;
    D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_BACK;if(s.raster)s.raster->GetDesc(&raster);if(raster.FillMode!=D3D11_FILL_SOLID||raster.CullMode!=D3D11_CULL_NONE)return false;
    D3D11_BLEND_DESC blend{};blend.RenderTarget[0].RenderTargetWriteMask=15;if(s.blend){s.blend->GetDesc(&blend);ComPtr<ID3D11BlendState1> extended;if(SUCCEEDED(s.blend->QueryInterface(IID_PPV_ARGS(&extended)))){D3D11_BLEND_DESC1 desc{};extended->GetDesc1(&desc);if(desc.RenderTarget[0].LogicOpEnable)return false;}}
    if(blend.AlphaToCoverageEnable||blend.RenderTarget[0].BlendEnable||blend.RenderTarget[0].RenderTargetWriteMask!=15)return false;
    ComPtr<ID3D11Texture2D> output,input;if(FAILED(s.resources[size_t(s.outputs[0])].source.Get()->QueryInterface(IID_PPV_ARGS(&output)))||FAILED(s.resources[size_t(s.psrv[textureSlot].resource)].source.Get()->QueryInterface(IID_PPV_ARGS(&input))))return false;
    D3D11_TEXTURE2D_DESC a{},b{};output->GetDesc(&a);input->GetDesc(&b);for(const auto& desc:{a,b})if(!desc.Width||!desc.Height||desc.ArraySize!=1||desc.MipLevels!=1||desc.SampleDesc.Count!=1)return false;
    if(!allowResampling&&(a.Width!=b.Width||a.Height!=b.Height))return false;
    const auto& viewport=s.viewports[0];if(viewport.TopLeftX||viewport.TopLeftY||viewport.Width!=float(a.Width)||viewport.Height!=float(a.Height)||viewport.MinDepth!=0||viewport.MaxDepth!=1)return false;
    if(raster.ScissorEnable&&(s.scissorCount!=1||s.scissors[0].left>0||s.scissors[0].top>0||s.scissors[0].right<LONG(a.Width)||s.scissors[0].bottom<LONG(a.Height)))return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};s.psrv[textureSlot].frozen.Get()->GetDesc(&view);if(view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||view.Texture2D.MostDetailedMip||view.Texture2D.MipLevels!=1||fullscreen::color_components(view.Format)!=15)return false;
    return s.rtvDesc[0].ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2D&&s.rtvDesc[0].Texture2D.MipSlice==0&&fullscreen::color_components(s.rtvDesc[0].Format)==15;
}
DrawSnapshot::NativeState DrawSnapshot::native_state()const{const auto& s=*state_;require(s.ready&&s.mode==Mode::FramePipeline,"native frame state unavailable");return {s.outputs[0]>=0?s.resources[size_t(s.outputs[0])].source.Get():nullptr,s.nativeDepth.Get(),s.raster.Get(),s.depth.Get(),s.viewports.data(),s.viewportCount,s.scissors.data(),s.scissorCount,s.topology,s.outputs[8]>=0?s.resources[size_t(s.outputs[8])].source.Get():nullptr,s.vs.Get(),s.ps.Get(),s.blend.Get()};}
UINT DrawSnapshot::pixel_resource_slots()const{return UINT(state_->psrv.size());}
ID3D11Resource* DrawSnapshot::pixel_resource(UINT slot)const{const auto& s=*state_;require(s.ready,"Pixel resource snapshot unavailable");if(slot>=s.psrv.size()||s.psrv[slot].resource<0)return nullptr;return s.resources[size_t(s.psrv[slot].resource)].source.Get();}
ID3D11Resource* DrawSnapshot::captured_pixel_resource(UINT slot)const{const auto& s=*state_;if(slot>=s.psrv.size()||s.psrv[slot].resource<0)return nullptr;return s.frozen(s.psrv[slot].resource);}
std::array<ID3D11Resource*,8> DrawSnapshot::native_colors()const{const auto& s=*state_;std::array<ID3D11Resource*,8> result{};for(UINT slot=0;slot<8;++slot)if(s.outputs[slot]>=0)result[slot]=s.resources[size_t(s.outputs[slot])].source.Get();return result;}
ID3D11Resource* DrawSnapshot::captured_color_resource(UINT slot)const{const auto& s=*state_;return slot<8&&s.outputs[slot]>=0?s.frozen(s.outputs[slot]):nullptr;}
D3D11_RENDER_TARGET_VIEW_DESC DrawSnapshot::color_target_desc(UINT slot)const{const auto& s=*state_;require(s.ready&&slot<8&&s.outputs[slot]>=0,"Color target unavailable");return s.rtvDesc[slot];}
void DrawSnapshot::record_resized_target(ID3D11DeviceContext* c,ID3D11Resource* uiTarget,ID3D11RenderTargetView* target,UINT nativeWidth,UINT nativeHeight,UINT width,UINT height,BindingTracker* tracker){
    auto& s=*state_;require(s.ready&&s.mode==Mode::FramePipeline&&target&&nativeWidth&&nativeHeight&&width&&height,"Resized final target admission");
    ID3D11RenderTargetView* colors[8]{target};UINT colorCount=1;
    for(UINT i=1;i<8;++i)if(s.routedColors[i]){
        ComPtr<ID3D11Resource> a,b;ComPtr<ID3D11Texture2D> at,bt;target->GetResource(&a);s.routedColors[i]->GetResource(&b);check(a.As(&at),"Resized MRT primary texture");check(b.As(&bt),"Resized MRT auxiliary texture");D3D11_TEXTURE2D_DESC x{},y{};at->GetDesc(&x);bt->GetDesc(&y);
        require(x.Width==y.Width&&x.Height==y.Height&&x.SampleDesc.Count==y.SampleDesc.Count,("Resized MRT requires matching auxiliary extent source="+std::to_string(y.Width)+","+std::to_string(y.Height)+" target="+std::to_string(x.Width)+","+std::to_string(x.Height)).c_str());
        colors[i]=s.routedColors[i].Get();colorCount=i+1;
    }

    if(colorCount>1&&tracker){tracker->reset();tracker=nullptr;}

    const bool ui=is_projected_ui(uiTarget);
    auto effectiveDepth=[](const State& state,bool projected)->ID3D11DepthStencilView*{auto* image=projected&&state.uiDepthView?state.uiDepthView.Get():state.resizedDepth?state.resizedDepth.Get():state.routedDepth.Get();auto* test=projected?state.uiDepth.Get():state.depth.Get();if(image&&test){D3D11_DEPTH_STENCIL_DESC desc{};test->GetDesc(&desc);if(!uses_depth_stencil(desc))return nullptr;}return image;};
    auto* depth=effectiveDepth(s,ui);
    if(tracker&&tracker->context!=c){s.context(c);tracker->reset();tracker->extended.Reset();check(c->QueryInterface(IID_PPV_ARGS(&tracker->extended)),"resized compact Context1");tracker->context=c;tracker->device=s.device.Get();}
    if(tracker&&tracker->previous&&!tracker->resized)tracker->reset();
    const auto previous=tracker&&tracker->previous?tracker->previous->state_.get():nullptr;const bool previousUi=previous&&tracker->projected;
    const auto oldDepth=previous?effectiveDepth(*previous,previousUi):nullptr;
    if(depth&&(!previous||depth!=oldDepth||tracker->resizedWidth!=width||tracker->resizedHeight!=height)){ComPtr<ID3D11Resource> resource;ComPtr<ID3D11Texture2D> image;depth->GetResource(&resource);check(resource.As(&image),"Resized final depth type");D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);if(desc.Width!=width||desc.Height!=height){D3D11_DEPTH_STENCIL_DESC test{};auto* state=ui?s.uiDepth.Get():s.depth.Get();if(state)state->GetDesc(&test);throw std::runtime_error("Resized final depth extent source="+std::to_string(desc.Width)+","+std::to_string(desc.Height)+" target="+std::to_string(width)+","+std::to_string(height)+" ui="+std::to_string(ui)+" depth="+std::to_string(test.DepthEnable)+" stencil="+std::to_string(test.StencilEnable));}}
    const float sx=float(width)/nativeWidth,sy=float(height)/nativeHeight;auto viewports=s.viewports;auto scissors=s.scissors;
    for(UINT i=0;i<s.viewportCount;++i){viewports[i].TopLeftX*=sx;viewports[i].TopLeftY*=sy;viewports[i].Width*=sx;viewports[i].Height*=sy;}
    for(UINT i=0;i<s.scissorCount;++i){scissors[i].left=LONG(std::floor(scissors[i].left*sx));scissors[i].right=LONG(std::ceil(scissors[i].right*sx));scissors[i].top=LONG(std::floor(scissors[i].top*sy));scissors[i].bottom=LONG(std::ceil(scissors[i].bottom*sy));}
    if(!tracker){s.context(c);s.inputs(c,nullptr,0,ui);c->OMSetRenderTargets(colorCount,colors,depth);c->RSSetState(ui?s.uiRaster.Get():s.raster.Get());c->RSSetViewports(s.viewportCount,viewports.data());c->RSSetScissorRects(s.scissorCount,scissors.data());c->OMSetBlendState(s.blend.Get(),s.blendFactor.data(),ui?((s.sampleMask&1)?~0u:0u):s.sampleMask);c->OMSetDepthStencilState(ui?s.uiDepth.Get():s.depth.Get(),s.stencil);if(ui){c->GSSetShader(s.uiGeometry.Get(),nullptr,0);ID3D11Buffer* buffers[]={s.uiMatrix.Get(),s.uiClip.Get()};c->GSSetConstantBuffers(0,2,buffers);}if(s.resized_inputs_present())s.resized_inputs(c);s.draw(c);return;}
    require(tracker->device==s.device.Get(),"Resized compact device mismatch");
    const bool outputsChanged=!previous||target!=tracker->resizedColor||depth!=oldDepth;if(!previous)c->ClearState();
    if(outputsChanged){if(previous){ID3D11ShaderResourceView* empty[128]{};if(!previous->vsrv.empty())c->VSSetShaderResources(0,UINT(previous->vsrv.size()),empty);if(!previous->psrv.empty())c->PSSetShaderResources(0,UINT(previous->psrv.size()),empty);}c->OMSetRenderTargets(1,&target,depth);}
    s.compact_inputs(c,previous,outputsChanged,tracker->extended.Get(),false,ui,previousUi);
    const auto raster=ui?s.uiRaster.Get():s.raster.Get(),oldRaster=previous?(previousUi?previous->uiRaster.Get():previous->raster.Get()):nullptr;if(!previous||raster!=oldRaster)c->RSSetState(raster);
    if(!previous||s.viewportCount!=tracker->viewportCount||memcmp(viewports.data(),tracker->viewports.data(),s.viewportCount*sizeof(D3D11_VIEWPORT)))c->RSSetViewports(s.viewportCount,viewports.data());
    if(!previous||s.scissorCount!=tracker->scissorCount||memcmp(scissors.data(),tracker->scissors.data(),s.scissorCount*sizeof(D3D11_RECT)))c->RSSetScissorRects(s.scissorCount,scissors.data());
    const auto sampleMask=ui?((s.sampleMask&1)?~0u:0u):s.sampleMask;const auto previousMask=previous?(previousUi?((previous->sampleMask&1)?~0u:0u):previous->sampleMask):0u;if(!previous||s.blend!=previous->blend||s.blendFactor!=previous->blendFactor||sampleMask!=previousMask)c->OMSetBlendState(s.blend.Get(),s.blendFactor.data(),sampleMask);
    const auto depthState=ui?s.uiDepth.Get():s.depth.Get(),oldDepthState=previous?(previousUi?previous->uiDepth.Get():previous->depth.Get()):nullptr;if(!previous||depthState!=oldDepthState||s.stencil!=previous->stencil)c->OMSetDepthStencilState(depthState,s.stencil);
    const auto geometry=ui?s.uiGeometry.Get():nullptr,oldGeometry=previousUi?previous->uiGeometry.Get():nullptr;if(!previous||geometry!=oldGeometry)c->GSSetShader(geometry,nullptr,0);
    if(ui&&(!previousUi||s.uiMatrix!=previous->uiMatrix||s.uiClip!=previous->uiClip)){ID3D11Buffer* buffers[]={s.uiMatrix.Get(),s.uiClip.Get()};c->GSSetConstantBuffers(0,2,buffers);}if(s.resized_inputs_present())s.resized_inputs(c);s.draw(c);
    tracker->previous=this;tracker->projected=ui;tracker->resized=true;tracker->resizedColor=target;tracker->resizedWidth=width;tracker->resizedHeight=height;tracker->viewports=viewports;tracker->scissors=scissors;tracker->viewportCount=s.viewportCount;tracker->scissorCount=s.scissorCount;if(s.replayBefore||s.resized_inputs_present())tracker->reset();
}
void DrawSnapshot::record_canvas(ID3D11DeviceContext* c,Router router,Extent logical,Extent native,ID3D11Resource* projectedUiTarget){
    auto& s=*state_;require(s.ready&&s.mode==Mode::FramePipeline&&router.view&&logical.width&&logical.height&&native.width&&native.height,"Native canvas draw admission");const bool ui=is_projected_ui(projectedUiTarget);s.context(c);s.inputs(c,nullptr,0,ui);
    auto route=[&](ID3D11View* input)->ID3D11View*{return input?router.view(router.state,input,nullptr):nullptr;};
    for(unsigned stage=0;stage<2;++stage){const auto& srvs=stage?s.psrv:s.vsrv;ID3D11ShaderResourceView* views[128]{};for(size_t i=0;i<srvs.size();++i)views[i]=static_cast<ID3D11ShaderResourceView*>(route(srvs[i].frozen.Get()));if(!srvs.empty()){if(stage)c->PSSetShaderResources(0,UINT(srvs.size()),views);else c->VSSetShaderResources(0,UINT(srvs.size()),views);}}
    ID3D11RenderTargetView* colors[8]{};UINT count{};bool resized{};
    for(UINT i=0;i<8;++i)if(s.routedColors[i]){colors[i]=static_cast<ID3D11RenderTargetView*>(route(s.routedColors[i].Get()));resized|=colors[i]!=s.routedColors[i].Get();count=i+1;}
    auto* depth=ui&&s.uiDepthView?s.uiDepthView.Get():static_cast<ID3D11DepthStencilView*>(route(s.routedDepth.Get()));
    c->OMSetRenderTargets(count,colors,depth);auto viewports=s.viewports;auto scissors=s.scissors;
    if(resized){const float sx=float(native.width)/logical.width,sy=float(native.height)/logical.height;for(UINT i=0;i<s.viewportCount;++i){viewports[i].TopLeftX*=sx;viewports[i].TopLeftY*=sy;viewports[i].Width*=sx;viewports[i].Height*=sy;}for(UINT i=0;i<s.scissorCount;++i){scissors[i].left=LONG(std::floor(scissors[i].left*sx));scissors[i].right=LONG(std::ceil(scissors[i].right*sx));scissors[i].top=LONG(std::floor(scissors[i].top*sy));scissors[i].bottom=LONG(std::ceil(scissors[i].bottom*sy));}}
    c->RSSetState(ui?s.uiRaster.Get():s.raster.Get());c->RSSetViewports(s.viewportCount,viewports.data());c->RSSetScissorRects(s.scissorCount,scissors.data());c->OMSetBlendState(s.blend.Get(),s.blendFactor.data(),s.sampleMask);c->OMSetDepthStencilState(ui?s.uiDepth.Get():s.depth.Get(),s.stencil);if(ui){c->GSSetShader(s.uiGeometry.Get(),nullptr,0);ID3D11Buffer* constants[]{s.uiMatrix.Get(),s.uiClip.Get()};c->GSSetConstantBuffers(0,2,constants);}if(s.resized_inputs_present())s.resized_inputs(c);s.draw(c);
}
ReplayAccess DrawSnapshot::replay_access(ID3D11Resource* uiTarget)const{
    const auto& s=*state_;ReplayAccess result;result.eye=s.replayBefore!=nullptr;result.reads.reserve(32);result.writes.reserve(9);result.known=true;
    auto read=[&](int index){if(index>=0)result.reads.push_back(s.frozen(index));};
    for(UINT i=0;i<s.vertexSlots;++i)read(s.vertices[i]);read(s.indices);for(UINT i=0;i<s.constantSlots[0];++i)read(s.vcb[i].resource);for(UINT i=0;i<s.constantSlots[1];++i)read(s.pcb[i].resource);for(const auto& view:s.vsrv)read(view.resource);for(const auto& view:s.psrv)read(view.resource);
    const bool projected=is_projected_ui(uiTarget);result.eye|=projected;
    for(size_t i=0;i<8;++i)if(s.outputs[i]>=0){const auto resource=s.frozen(s.outputs[i]);result.reads.push_back(resource);result.writes.push_back(resource);}
    auto* depth=projected&&s.uiDepthView?s.uiDepthImage.Get():s.resizedDepth?s.resizedDepthImage.Get():(s.outputs[8]>=0?s.frozen(s.outputs[8]):nullptr);if(depth){result.reads.push_back(depth);result.writes.push_back(depth);}
    return result;
}
void DrawSnapshot::override_resized_pixel(ID3D11PixelShader* pixel){auto& s=*state_;require(s.mode==Mode::FramePipeline&&s.ready&&pixel,"Resized pixel program ownership");s.resizedPixelProgram=pixel;}
void DrawSnapshot::override_ui_canvas(ID3D11Resource* canvas){auto& s=*state_;require(s.ready&&s.mode==Mode::FramePipeline&&s.uiGeometry&&canvas,"UI canvas alias ownership");s.uiCanvas=canvas;}
void DrawSnapshot::override_ui_pixel(ID3D11PixelShader* pixel){auto& s=*state_;require(s.mode==Mode::FramePipeline&&s.ready&&s.uiGeometry,"UI pixel override");s.uiPixel=pixel;}
void DrawSnapshot::override_ui(ID3D11GeometryShader* geometry,ID3D11Buffer* matrix,ID3D11Buffer* clipping,ID3D11RasterizerState* raster,ID3D11DepthStencilState* depth,bool canvasOperation){auto& s=*state_;s.canvasOperation=canvasOperation;require(s.mode==Mode::FramePipeline&&s.ready&&geometry&&matrix&&clipping&&raster&&depth,"UI replay override");s.uiGeometry=geometry;s.uiMatrix=matrix;s.uiClip=clipping;s.uiRaster=raster;s.uiDepth=depth;s.uiPixel.Reset();}
bool DrawSnapshot::is_ui_content(ID3D11Resource* target)const{return is_projected_ui(target)&&!state_->canvasOperation;}
ID3D11Resource* DrawSnapshot::render_depth_resource()const{const auto& s=*state_;require(s.ready&&s.mode==Mode::FramePipeline,"rendered depth state");return s.resizedDepth?s.resizedDepthImage.Get():s.outputs[8]>=0?s.frozen(s.outputs[8]):nullptr;}
void DrawSnapshot::override_resized_depth(ID3D11DepthStencilView* view){require(view!=nullptr,"Resized depth view");state_->resizedDepth=view;view->GetResource(&state_->resizedDepthImage);}
void DrawSnapshot::override_ui_depth(ID3D11DepthStencilView* depth){auto& s=*state_;require(s.mode==Mode::FramePipeline&&s.ready&&s.uiGeometry&&depth,"UI depth override");s.uiDepthView=depth;depth->GetResource(&s.uiDepthImage);}
DrawSnapshot::Constant DrawSnapshot::vertex_constant(UINT slot)const{const auto& s=*state_;require(slot<14,"vertex constant slot");const auto& binding=s.vcb[slot];if(binding.resource<0)return {};const auto& r=s.resources[size_t(binding.resource)];return {static_cast<ID3D11Buffer*>(r.source.Get()),static_cast<ID3D11Buffer*>(r.frozen.Get()),binding.first,binding.count};}
DrawSnapshot::Constant DrawSnapshot::pixel_constant(UINT slot)const{const auto& s=*state_;require(slot<14,"pixel constant slot");const auto& binding=s.pcb[slot];if(binding.resource<0)return {};const auto& r=s.resources[size_t(binding.resource)];return {static_cast<ID3D11Buffer*>(r.source.Get()),static_cast<ID3D11Buffer*>(r.frozen.Get()),binding.first,binding.count};}
void DrawSnapshot::replay_hook(void* user,void(*beforeDraw)(void*,ID3D11DeviceContext*)){auto& s=*state_;require(s.mode==Mode::FramePipeline&&s.ready,"Replay hook state");s.replayUser=user;s.replayBefore=beforeDraw;}
void DrawSnapshot::override_pixel_resource(UINT slot,ID3D11Resource* resource){
    auto& s=*state_;require(s.mode==Mode::FramePipeline&&s.ready&&resource&&slot<s.psrv.size()&&s.psrv[slot].resource>=0,"Pixel image override");
    ComPtr<ID3D11Device> device;resource->GetDevice(&device);require(same_device(device.Get(),s.device.Get()),"Pixel image device");
    auto& input=s.psrv[slot];D3D11_SHADER_RESOURCE_VIEW_DESC desc{};input.frozen->GetDesc(&desc);
    ComPtr<ID3D11ShaderResourceView> view;check(s.device->CreateShaderResourceView(resource,&desc,&view),"Native screen image view");
    const auto original=s.resources[size_t(input.resource)].source.Get();
    s.resources.push_back({original,{},resource});input.resource=int(s.resources.size()-1);input.frozen=SnapshotRef<ID3D11ShaderResourceView>(view);
}
void DrawSnapshot::override_vertex_constant(UINT slot,ID3D11Buffer* buffer,DeviceIdentityCache* devices){auto& s=*state_;require(s.mode==Mode::FramePipeline&&s.ready&&slot<14&&buffer&&s.vcb[slot].resource>=0,"frame camera override");ComPtr<ID3D11Device> d;buffer->GetDevice(&d);require(devices?devices->same(d.Get(),s.device.Get()):same_device(d.Get(),s.device.Get()),"camera override device");D3D11_BUFFER_DESC original{},replacement{};static_cast<ID3D11Buffer*>(s.frozen(s.vcb[slot].resource))->GetDesc(&original);buffer->GetDesc(&replacement);require(original.ByteWidth==replacement.ByteWidth&&(replacement.BindFlags&D3D11_BIND_CONSTANT_BUFFER),"camera override shape");s.resources.push_back({{},{},s.borrowResources?SnapshotResourceRef::borrow(buffer):SnapshotResourceRef(buffer)});s.vcb[slot].resource=int(s.resources.size()-1);}
void DrawSnapshot::override_resized_views(Router router){auto& s=*state_;require(router.view!=nullptr,"Resized input router");s.resizedViews.clear();for(UINT stage=0;stage<2;++stage){const auto& views=stage?s.psrv:s.vsrv;for(UINT slot=0;slot<views.size();++slot){auto original=views[slot].frozen.Get();if(!original)continue;auto routed=router.view(router.state,original,nullptr);if(routed&&routed!=original){ComPtr<ID3D11ShaderResourceView> replacement;check(routed->QueryInterface(IID_PPV_ARGS(&replacement)),"Resized canvas input view");s.resizedViews.emplace_back(stage,slot,replacement);}}}}
void DrawSnapshot::override_resized_vertex_constant(ID3D11Buffer* buffer){require(buffer!=nullptr,"Resized vertex constant");state_->resizedVertexConstant=buffer;}
void DrawSnapshot::override_pixel_constant(UINT slot,ID3D11Buffer* buffer){auto& s=*state_;require(slot==0&&buffer&&s.pcb[slot].resource>=0,"Pixel constant override");D3D11_BUFFER_DESC before{},after{};static_cast<ID3D11Buffer*>(s.frozen(s.pcb[slot].resource))->GetDesc(&before);buffer->GetDesc(&after);require(before.ByteWidth==after.ByteWidth&&after.BindFlags==D3D11_BIND_CONSTANT_BUFFER,"Pixel constant override shape");s.resizedPixelConstant=buffer;}
void DrawSnapshot::override_pixel_texture(UINT slot,ID3D11Resource* image){auto& s=*state_;require(slot==0&&slot<s.psrv.size()&&s.psrv[slot].frozen&&image,"Pixel texture override");D3D11_SHADER_RESOURCE_VIEW_DESC desc{};s.psrv[slot].frozen->GetDesc(&desc);check(s.device->CreateShaderResourceView(image,&desc,&s.resizedPixelView),"Native UI filter input view");}
void DrawSnapshot::record_geometry(const StereoReplay::Recording& target,ID3D11Buffer* camera,UINT slot,ID3D11PixelShader* pixel){auto& s=*state_;require(s.ready&&target.context&&camera&&pixel,"geometry replay arguments");s.context(target.context);s.inputs(target.context,camera,slot);
    auto c=target.context;auto color=target.color;c->OMSetRenderTargets(1,&color,target.depth);const D3D11_VIEWPORT vp{0,0,float(target.extent.width),float(target.extent.height),0,1};c->RSSetViewports(1,&vp);
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;ComPtr<ID3D11RasterizerState> raster;check(s.device->CreateRasterizerState(&rd,&raster),"geometry raster");c->RSSetState(raster.Get());c->OMSetBlendState(nullptr,nullptr,~0u);
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;ComPtr<ID3D11DepthStencilState> depth;check(s.device->CreateDepthStencilState(&dd,&depth),"geometry depth");c->OMSetDepthStencilState(depth.Get(),0);c->PSSetShader(pixel,nullptr,0);s.draw(c);
}
std::vector<unsigned char> DrawSnapshot::constant_bytes(ID3D11DeviceContext* c,UINT slot){auto& s=*state_;require(s.ready&&slot<14&&s.vcb[slot].resource>=0,"camera constant snapshot");s.context(c);auto b=static_cast<ID3D11Buffer*>(s.frozen(s.vcb[slot].resource));D3D11_BUFFER_DESC d{};b->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=d.StructureByteStride=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ComPtr<ID3D11Buffer> staging;check(s.device->CreateBuffer(&d,nullptr,&staging),"constant readback");c->CopyResource(staging.Get(),b);D3D11_MAPPED_SUBRESOURCE m{};check(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"constant map");std::vector<unsigned char> bytes(d.ByteWidth);memcpy(bytes.data(),m.pData,bytes.size());c->Unmap(staging.Get(),0);return bytes;}
UINT DrawSnapshot::constant_first(UINT slot)const{require(slot<14,"constant slot");return state_->vcb[slot].first;}
DrawSnapshot::Difference DrawSnapshot::compare(ID3D11DeviceContext* c,const Targets& target){auto& s=*state_;require(s.ready&&s.mode==Mode::ExactDraw,"exact comparison readiness");s.context(c);Difference out;
    for(size_t i=0;i<9;++i)if(s.outputs[i]>=0){ComPtr<ID3D11Texture2D> before;check(s.resources[size_t(s.outputs[i])].frozen.Get()->QueryInterface(IID_PPV_ARGS(&before)),"initial output");const auto a=texture_bytes(s.device.Get(),c,before.Get()),b=texture_bytes(s.device.Get(),c,s.reference->expected[i].Get()),actual=texture_bytes(s.device.Get(),c,target.images[i].Get());require(a.size()==b.size()&&a.size()==actual.size(),"comparison shape");D3D11_TEXTURE2D_DESC d{};before->GetDesc(&d);const auto bpp=pixel_bytes(d.Format),meaningful=d.Format==DXGI_FORMAT_R32G8X24_TYPELESS?5u:bpp;
        for(size_t p=0;p<a.size();p+=bpp){++out.compared;out.different+=memcmp(actual.data()+p,b.data()+p,meaningful)!=0;out.changedBySource+=memcmp(a.data()+p,b.data()+p,meaningful)!=0;}
    }return out;
}
uint64_t DrawSnapshot::bytes()const{return state_->total;}UINT DrawSnapshot::elements()const{return state_->args.count;}
}
