#include "src/renderer/shared/frame_resource_pool.h"
#include "src/renderer/shared/snapshot_texture.h"
#include <cstring>
#include <stdexcept>
#include <atomic>
#include <dxgi1_4.h>
#include <algorithm>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}

struct FrameResourcePool::ViewSet {
    struct Entry {UINT kind;std::array<unsigned char,32> descriptor;std::shared_ptr<ComPtr<ID3D11View>> view;};
    std::mutex mutex;std::vector<Entry> entries;
};
void FrameResourcePool::remember(const ComPtr<ID3D11Resource>& resource,const Key& shape,ReturnToken* token,std::shared_ptr<ViewSet> existing){
    if(!token)return;
    ReturnToken replacement;replacement.resource_=resource;replacement.shape_=shape;
    const UINT bindings=shape[0]==D3D11_RESOURCE_DIMENSION_BUFFER?shape[3]:shape[9];
    if(cacheViews_&&(bindings&(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_UNORDERED_ACCESS))){
        replacement.views_=existing?std::move(existing):std::make_shared<ViewSet>();
        std::lock_guard lock(mutex_);
        viewSets_[resource.Get()]=replacement.views_;
        if(viewSets_.size()>std::max<uint64_t>(128,limit_/(16*1024)))for(auto it=viewSets_.begin();it!=viewSets_.end();)if(it->second.expired())it=viewSets_.erase(it);else ++it;
    }

    *token=std::move(replacement);
}
FrameResourcePool::Entry FrameResourcePool::take(const Key& shape,uint64_t remaining){
    Entry result;
    {
        std::lock_guard lock(mutex_);
        if(auto found=free_.find(shape);found!=free_.end()&&!found->second.empty()){
            auto& entry=found->second.back();require(entry.bytes<=remaining,"snapshot pool byte budget");
            result=std::move(entry);
            stats_.retainedBytes-=result.bytes;--stats_.retainedResources;
            if(retainMetadata_)available_.at(result.resource.Get())=false;else available_.erase(result.resource.Get());
            found->second.pop_back();
            if(found->second.empty()&&(!retainMetadata_||free_.size()>std::max<uint64_t>(64,limit_/(64*1024))))free_.erase(found);
            ++stats_.reused;
        }
    }
    return result;
}
ComPtr<ID3D11View> FrameResourcePool::view(ID3D11View* original,ID3D11Resource* target,bool& reused){
    reused=false;std::shared_ptr<ViewSet> cache;{std::lock_guard lock(mutex_);if(auto it=viewSets_.find(target);it!=viewSets_.end())cache=it->second.lock();}if(!cache)return {};
    UINT kind{};std::array<unsigned char,32> descriptor{};
    ComPtr<ID3D11ShaderResourceView> srv;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;ComPtr<ID3D11UnorderedAccessView> uav;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};D3D11_RENDER_TARGET_VIEW_DESC rd{};D3D11_DEPTH_STENCIL_VIEW_DESC dd{};D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    static_assert(sizeof(sd)<=32&&sizeof(rd)<=32&&sizeof(dd)<=32&&sizeof(ud)<=32);
    if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&srv)))){kind=1;srv->GetDesc(&sd);memcpy(descriptor.data(),&sd,sizeof(sd));}
    else if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&rtv)))){kind=2;rtv->GetDesc(&rd);memcpy(descriptor.data(),&rd,sizeof(rd));}
    else if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&dsv)))){kind=3;dsv->GetDesc(&dd);memcpy(descriptor.data(),&dd,sizeof(dd));}
    else if(SUCCEEDED(original->QueryInterface(IID_PPV_ARGS(&uav)))){kind=4;uav->GetDesc(&ud);memcpy(descriptor.data(),&ud,sizeof(ud));}
    else throw std::runtime_error("unsupported pooled view interface");
    std::shared_ptr<ComPtr<ID3D11View>> selected;
    auto lookup=[&]{for(const auto& entry:cache->entries)if(entry.kind==kind&&entry.descriptor==descriptor)return entry.view;return std::shared_ptr<ComPtr<ID3D11View>>{};};
    {std::lock_guard lock(cache->mutex);selected=lookup();}
    reused=bool(selected);
    if(!selected){
        ComPtr<ID3D11View> created;HRESULT hr=E_FAIL;
        if(kind==1){ComPtr<ID3D11ShaderResourceView> value;hr=device_->CreateShaderResourceView(target,&sd,&value);created=value;}
        else if(kind==2){ComPtr<ID3D11RenderTargetView> value;hr=device_->CreateRenderTargetView(target,&rd,&value);created=value;}
        else if(kind==3){ComPtr<ID3D11DepthStencilView> value;hr=device_->CreateDepthStencilView(target,&dd,&value);created=value;}
        else {ComPtr<ID3D11UnorderedAccessView> value;hr=device_->CreateUnorderedAccessView(target,&ud,&value);created=value;}
        require(SUCCEEDED(hr),"pooled resource view creation");
        auto candidate=std::make_shared<ComPtr<ID3D11View>>(std::move(created));
        {std::lock_guard lock(cache->mutex);selected=lookup();if(selected)reused=true;else{cache->entries.push_back({kind,descriptor,candidate});selected=candidate;}}

    }
    ComPtr<ID3D11View> result=*selected;
    {std::lock_guard lock(mutex_);if(reused)++stats_.viewHits;else ++stats_.viewCreates;}return result;
}
FrameResourcePool::FrameResourcePool(ID3D11Device* device,uint64_t limit,bool retainMetadata,bool cacheViews):device_(device),limit_(limit),retainMetadata_(retainMetadata),cacheViews_(cacheViews){require(device&&limit,"resource pool device/budget");}
uint64_t FrameResourcePool::retention_budget(uint64_t budget,uint64_t usage,uint64_t ceiling){
    require(ceiling>=16ull*1024*1024&&ceiling<=8ull*1024*1024*1024,"retained memory ceiling");
    return std::clamp<uint64_t>((budget>usage?budget-usage:0)/4,16ull*1024*1024,ceiling);
}
FrameResourcePool::MemoryPolicy FrameResourcePool::memory_policy(ID3D11Device* device,uint64_t ceiling){
    (void)retention_budget(0,0,ceiling);MemoryPolicy result;result.retainedLimit=std::min(result.retainedLimit,ceiling);ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIAdapter3> memory;DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if(device&&SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))&&SUCCEEDED(dxgi->GetAdapter(&adapter))&&SUCCEEDED(adapter.As(&memory))&&SUCCEEDED(memory->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))){
        result.budget=info.Budget;result.usage=info.CurrentUsage;
        result.retainedLimit=retention_budget(info.Budget,info.CurrentUsage,ceiling);
    }return result;
}
FrameResourcePool::Key FrameResourcePool::key(ID3D11Resource* resource,bool normalize){
    require(resource,"missing pool source");D3D11_RESOURCE_DIMENSION type{};resource->GetType(&type);Key result{};result[0]=type;
    if(type==D3D11_RESOURCE_DIMENSION_BUFFER){ComPtr<ID3D11Buffer> buffer;require(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&buffer))),"pool buffer type");D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);if(normalize){d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;}static_assert(sizeof(d)==6*sizeof(UINT));memcpy(result.data()+1,&d,sizeof(d));}
    else if(type==D3D11_RESOURCE_DIMENSION_TEXTURE2D){ComPtr<ID3D11Texture2D> image;require(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&image))),"pool texture type");D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);if(normalize){d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;}static_assert(sizeof(d)==11*sizeof(UINT));memcpy(result.data()+1,&d,sizeof(d));}
    else throw std::runtime_error("unsupported pool resource type");return result;
}
FrameResourcePool::Description FrameResourcePool::describe(ID3D11Resource* source,bool cached){
    Description result;result.source_=source;
    if(!cached){result.shape_=key(source,false);return result;}
    require(source,"missing cached description source");

    constexpr GUID guid{0x98cdd267,0x2ba8,0x4c31,{0x85,0x4f,0x0d,0x97,0x6e,0xd2,0xf1,0x6a}};
    struct Facts {uint64_t magic{0x5035525244534331ull};Key shape{};} facts;
    UINT size=sizeof(facts);const auto hr=source->GetPrivateData(guid,&size,&facts);
    if(FAILED(hr)||size!=sizeof(facts)||facts.magic!=0x5035525244534331ull||(facts.shape[0]!=D3D11_RESOURCE_DIMENSION_BUFFER&&facts.shape[0]!=D3D11_RESOURCE_DIMENSION_TEXTURE2D)){
        facts={};facts.shape=key(source,false);(void)source->SetPrivateData(guid,sizeof(facts),&facts);
    }
    result.shape_=facts.shape;return result;
}
D3D11_BUFFER_DESC FrameResourcePool::Description::buffer()const{require(type()==D3D11_RESOURCE_DIMENSION_BUFFER,"description is not a buffer");D3D11_BUFFER_DESC result{};memcpy(&result,shape_.data()+1,sizeof(result));return result;}
bool FrameResourcePool::device(ID3D11Device* candidate)const{ComPtr<IUnknown> a,b;return candidate&&SUCCEEDED(candidate->QueryInterface(IID_PPV_ARGS(&a)))&&SUCCEEDED(device_->QueryInterface(IID_PPV_ARGS(&b)))&&a.Get()==b.Get();}
ComPtr<ID3D11Resource> FrameResourcePool::acquire(ID3D11Resource* source,uint64_t& used,uint64_t budget,bool& reused,bool cpuUpload){return acquire(describe(source),used,budget,reused,cpuUpload,nullptr);}
ComPtr<ID3D11Resource> FrameResourcePool::acquire(const Description& description,uint64_t& used,uint64_t budget,bool& reused,bool cpuUpload,ReturnToken* token){
    require(description.source_!=nullptr,"missing pool description");auto shape=description.shape_;if(shape[0]==D3D11_RESOURCE_DIMENSION_BUFFER){shape[2]=D3D11_USAGE_DEFAULT;shape[4]=0;}else{shape[8]=D3D11_USAGE_DEFAULT;shape[10]=0;}
    if(cpuUpload){require(shape[0]==D3D11_RESOURCE_DIMENSION_BUFFER&&shape[3]==D3D11_BIND_CONSTANT_BUFFER,"upload pool constant shape");shape[2]=D3D11_USAGE_DYNAMIC;shape[4]=D3D11_CPU_ACCESS_WRITE;}
reused=false;require(used<=budget,"resource pool accounting");
    auto entry=take(shape,budget-used);if(entry.resource){used+=entry.bytes;reused=true;remember(entry.resource,shape,token,std::move(entry.views));return std::move(entry.resource);}
    ComPtr<ID3D11Resource> result;if(cpuUpload){D3D11_BUFFER_DESC desc{};memcpy(&desc,shape.data()+1,sizeof(desc));require(desc.ByteWidth<=budget-used,"upload byte budget");ComPtr<ID3D11Buffer> value;require(SUCCEEDED(device_->CreateBuffer(&desc,nullptr,&value)),"upload buffer allocation");require(SUCCEEDED(value.As(&result)),"upload resource");used+=desc.ByteWidth;}else result=clone_snapshot_resource(device_.Get(),description.source_.Get(),used,budget);{std::lock_guard lock(mutex_);++stats_.created;}remember(result,shape,token);return result;
}
ComPtr<ID3D11Resource> FrameResourcePool::acquire_snapshot_texture(D3D11_TEXTURE2D_DESC desc,uint64_t& used,uint64_t budget,bool& reused,ReturnToken* token){
    desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;const auto bytes=snapshot_texture::bytes(desc);require(used<=budget&&bytes<=budget-used,"snapshot texture pool budget");
    Key shape{};shape[0]=D3D11_RESOURCE_DIMENSION_TEXTURE2D;memcpy(shape.data()+1,&desc,sizeof(desc));reused=false;

    auto entry=take(shape,budget-used);if(entry.resource){require(entry.bytes==bytes,"pool shape accounting");used+=bytes;reused=true;remember(entry.resource,shape,token,std::move(entry.views));return std::move(entry.resource);}
    auto result=snapshot_texture::clone(device_.Get(),desc,used,budget);{std::lock_guard lock(mutex_);++stats_.created;}remember(result,shape,token);return result;
}
ComPtr<ID3D11Resource> FrameResourcePool::acquire_texture(const D3D11_TEXTURE2D_DESC& desc,uint64_t& used,uint64_t budget,bool& reused,ReturnToken* token){
    const auto bpp=snapshot_pixel_bytes(desc.Format);const UINT allowed=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET|D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_UNORDERED_ACCESS;
    require(desc.Width&&desc.Height&&desc.Width<=16384&&desc.Height<=16384&&desc.MipLevels==1&&desc.ArraySize==1&&(desc.SampleDesc.Count==1||desc.SampleDesc.Count==2||desc.SampleDesc.Count==4||desc.SampleDesc.Count==8)&&!desc.SampleDesc.Quality&&desc.Usage==D3D11_USAGE_DEFAULT&&!desc.CPUAccessFlags&&!desc.MiscFlags&&desc.BindFlags&&!(desc.BindFlags&~allowed)&&bpp,"private workspace texture shape");
    const uint64_t bytes=uint64_t(desc.Width)*desc.Height*bpp*desc.SampleDesc.Count;require(used<=budget&&bytes<=budget-used,"private workspace texture budget");Key shape{};shape[0]=D3D11_RESOURCE_DIMENSION_TEXTURE2D;memcpy(shape.data()+1,&desc,sizeof(desc));reused=false;

    auto entry=take(shape,budget-used);if(entry.resource){require(entry.bytes==bytes,"pool shape accounting");used+=bytes;reused=true;remember(entry.resource,shape,token,std::move(entry.views));return std::move(entry.resource);}
    ComPtr<ID3D11Texture2D> image;require(SUCCEEDED(device_->CreateTexture2D(&desc,nullptr,&image)),"private workspace texture allocation");ComPtr<ID3D11Resource> resource=image;used+=bytes;{std::lock_guard lock(mutex_);++stats_.created;}remember(resource,shape,token);return resource;
}
ComPtr<ID3D11Resource> FrameResourcePool::acquire_constant(UINT bytes,uint64_t& used,uint64_t budget,bool& reused,ReturnToken* token,bool cpuUpload){
    require(bytes&&bytes%16==0&&bytes<=65536&&used<=budget&&bytes<=budget-used,"private constant buffer budget/shape");
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=bytes;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;if(cpuUpload){desc.Usage=D3D11_USAGE_DYNAMIC;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;}Key shape{};shape[0]=D3D11_RESOURCE_DIMENSION_BUFFER;memcpy(shape.data()+1,&desc,sizeof(desc));reused=false;

    auto entry=take(shape,budget-used);if(entry.resource){require(entry.bytes==bytes,"pool shape accounting");used+=bytes;reused=true;remember(entry.resource,shape,token,std::move(entry.views));return std::move(entry.resource);}
    ComPtr<ID3D11Buffer> value;require(SUCCEEDED(device_->CreateBuffer(&desc,nullptr,&value)),"private constant allocation");ComPtr<ID3D11Resource> result=value;used+=bytes;{std::lock_guard lock(mutex_);++stats_.created;}remember(result,shape,token);return result;
}
void FrameResourcePool::release(ComPtr<ID3D11Resource> resource,uint64_t bytes,bool retiredLanding,const ReturnToken* token){
    if(!resource||!bytes)return;
    const auto shape=token&&token->resource_.Get()==resource.Get()?token->shape_:key(resource.Get(),false);

    Entry incoming;incoming.resource=std::move(resource);incoming.bytes=bytes;
    std::vector<Entry> evicted;
    std::lock_guard lock(mutex_);
    auto* pointer=incoming.resource.Get();auto known=available_.find(pointer);
    require(known==available_.end()||!known->second,"duplicate resource pool return");
    stats_.retiredLandings+=retiredLanding;
    if(bytes>limit_){available_.erase(pointer);return;}

    {
        while(bytes>limit_-stats_.retainedBytes){
            auto victim=free_.end();uint64_t oldest=UINT64_MAX;
            for(auto it=free_.begin();it!=free_.end();++it)if(it->first[0]==D3D11_RESOURCE_DIMENSION_TEXTURE2D&&!it->second.empty()&&it->second.front().returned<oldest){victim=it;oldest=it->second.front().returned;}
            if(victim==free_.end())break;
            evicted.push_back(std::move(victim->second.front()));
            const auto& old=evicted.back();available_.erase(old.resource.Get());
            stats_.retainedBytes-=old.bytes;--stats_.retainedResources;
            victim->second.erase(victim->second.begin());if(victim->second.empty())free_.erase(victim);
        }
    }
    if(bytes>limit_-stats_.retainedBytes){available_.erase(pointer);return;}
    auto bucket=free_.try_emplace(shape).first;
    auto [identity,inserted]=available_.try_emplace(pointer,false);if(!inserted)++stats_.metadataReuses;
    try{
        if(cacheViews_){if(token&&token->resource_.Get()==pointer)incoming.views=token->views_;else if(auto found=viewSets_.find(pointer);found!=viewSets_.end())incoming.views=found->second.lock();}
        incoming.returned=++returnOrdinal_;bucket->second.push_back(std::move(incoming));identity->second=true;
    }catch(...){if(inserted)available_.erase(identity);if(bucket->second.empty())free_.erase(bucket);throw;}
    stats_.retainedBytes+=bytes;++stats_.retainedResources;
    if(available_.size()>std::max<uint64_t>(64,limit_/(16*1024)))for(auto it=available_.begin();it!=available_.end();)if(!it->second)it=available_.erase(it);else ++it;
}

FrameResourcePool::Stats FrameResourcePool::stats()const{std::lock_guard lock(mutex_);auto result=stats_;result.shapeBuckets=free_.size();result.identityEntries=available_.size();return result;}
namespace {
constexpr GUID landingGuid{0x7d6ad6e3,0x08c1,0x4c46,{0xa4,0xbb,0x20,0x59,0x82,0x6f,0x15,0x37}};
class LandingRetirement final:public IUnknown {
    std::atomic<ULONG> references_{1};std::weak_ptr<FrameResourcePool> pool_;std::vector<LandingResource> resources_;bool armed_{};
    ~LandingRetirement(){if(armed_)if(auto pool=pool_.lock())for(auto& entry:resources_){try{pool->release(std::move(entry.resource),entry.bytes,true,&entry.token);}catch(...){}}}
public:
    LandingRetirement(const std::shared_ptr<FrameResourcePool>& pool,std::vector<LandingResource> resources):pool_(pool),resources_(std::move(resources)){}
    void arm(){armed_=true;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** result)override{if(!result)return E_POINTER;*result=nullptr;if(iid!=__uuidof(IUnknown))return E_NOINTERFACE;*result=static_cast<IUnknown*>(this);AddRef();return S_OK;}
    ULONG STDMETHODCALLTYPE AddRef()override{return references_.fetch_add(1)+1;}
    ULONG STDMETHODCALLTYPE Release()override{const auto remaining=references_.fetch_sub(1)-1;if(!remaining)delete this;return remaining;}
};
}
bool retire_landings_with_native_list(ID3D11CommandList* list,const std::shared_ptr<FrameResourcePool>& pool,std::vector<LandingResource> resources){
    if(!list||!pool||resources.empty())return false;ComPtr<ID3D11CommandList> retained=list;UINT previousSize{};

    if(list->GetPrivateData(landingGuid,&previousSize,nullptr)!=DXGI_ERROR_NOT_FOUND)return false;
    auto* marker=new LandingRetirement(pool,std::move(resources));const auto result=list->SetPrivateDataInterface(landingGuid,marker);if(SUCCEEDED(result))marker->arm();marker->Release();return SUCCEEDED(result);
}
}
