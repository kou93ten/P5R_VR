#pragma once
#include "src/renderer/shared/frame_resource_pool.h"

#include <optional>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>
namespace p5rvr {

class FrameInputCache {
    using Resource=Microsoft::WRL::ComPtr<ID3D11Resource>;
    inline static constexpr GUID listGuid{0x518b18f9,0x40a9,0x49dc,{0xa4,0x76,0xad,0xec,0x34,0x50,0x9d,0x92}};
    struct Marker: IUnknown {
        std::atomic<ULONG> refs{1};uint64_t generation;const void* authority;std::vector<Resource> writes;
        Marker(uint64_t gen,const void* owner,std::vector<Resource> values):generation(gen),authority(owner),writes(std::move(values)){}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{if(!out)return E_POINTER;*out=nullptr;if(id!=IID_IUnknown)return E_NOINTERFACE;*out=this;AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef()override{return ++refs;}
        ULONG STDMETHODCALLTYPE Release()override{auto n=--refs;if(!n)delete this;return n;}
    };
public:
    struct Entry {Resource source,frozen;std::weak_ptr<FrameResourcePool> pool;FrameResourcePool::ReturnToken token;uint64_t bytes{};bool ready{},safe{};
        ~Entry(){if(safe)if(auto owner=pool.lock())try{owner->release(std::move(frozen),bytes,false,&token);}catch(...){}}
    };
    using Lease=std::shared_ptr<Entry>;
    struct PrefixLease{Resource source;uint64_t version{},generation{};};
    std::optional<PrefixLease> prefix_candidate(ID3D11Resource* source){std::lock_guard lock(mutex_);if(disabled_||!tracked_volatile(source)||overflow_volatile(source)||prefixBlocked_.contains(source))return {};auto found=prefixVersions_.find(source);if(found==prefixVersions_.end())return {};return PrefixLease{source,found->second,prefixGeneration_};}
    bool prefix_valid(const PrefixLease& lease){std::lock_guard lock(mutex_);if(disabled_||!tracked_volatile(lease.source.Get())||overflow_volatile(lease.source.Get())||lease.generation!=prefixGeneration_)return false;auto found=prefixVersions_.find(lease.source.Get());if(found!=prefixVersions_.end()&&found->second==lease.version&&!prefixBlocked_.contains(lease.source.Get()))return true;prefixBlocked_.insert(lease.source.Get());return false;}

    explicit FrameInputCache(uint64_t maxBytes=1024ull*1024*1024,bool geometry=false,bool dynamicGeometry=false,bool cacheDescriptions=false):limit_(maxBytes),generation_(next_.fetch_add(1)),geometry_(geometry),dynamicGeometry_(dynamicGeometry),cacheDescriptions_(cacheDescriptions){}
    bool eligible_for_cache(ID3D11Resource* resource)const{return cacheDescriptions_?eligible_cached(resource,geometry_,dynamicGeometry_):eligible(resource,geometry_,dynamicGeometry_);}

    bool may_retain(ID3D11Resource* resource){if(!eligible_for_cache(resource))return false;std::lock_guard lock(mutex_);return !disabled_&&!tracked_volatile(resource)&&!overflow_volatile(resource);}

    static bool eligible(ID3D11Resource* resource,bool geometry=false,bool dynamicGeometry=false){if(!resource)return false;D3D11_RESOURCE_DIMENSION type{};resource->GetType(&type);if(type==D3D11_RESOURCE_DIMENSION_BUFFER){
        if(!geometry&&!dynamicGeometry)return false;Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&buffer))))return false;D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);
        if(!d.ByteWidth||!d.BindFlags||d.MiscFlags||d.StructureByteStride)return false;
        if(dynamicGeometry&&d.Usage==D3D11_USAGE_DYNAMIC&&d.CPUAccessFlags==D3D11_CPU_ACCESS_WRITE&&!(d.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER)))return true;
        return geometry&&d.Usage==D3D11_USAGE_DEFAULT&&!(d.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER|D3D11_BIND_SHADER_RESOURCE))&&!d.CPUAccessFlags;
    }if(type!=D3D11_RESOURCE_DIMENSION_TEXTURE2D)return false;Microsoft::WRL::ComPtr<ID3D11Texture2D> image;if(FAILED(resource->QueryInterface(IID_PPV_ARGS(&image))))return false;D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);const bool cube=(d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE)!=0;return d.Usage==D3D11_USAGE_DEFAULT&&d.BindFlags==D3D11_BIND_SHADER_RESOURCE&&!d.CPUAccessFlags&&!(d.MiscFlags&~D3D11_RESOURCE_MISC_TEXTURECUBE)&&d.Width&&d.Height&&d.MipLevels&&d.MipLevels<=15&&d.ArraySize&&d.ArraySize<=2048&&(!cube||(d.Width==d.Height&&d.ArraySize%6==0))&&d.SampleDesc.Count==1&&!d.SampleDesc.Quality;}

    static bool eligible_cached(ID3D11Resource* resource,bool geometry=false,bool dynamicGeometry=false){
        if(!resource)return false;
        constexpr GUID factsGuid{0x0b7382d4,0x5ec7,0x49ad,{0x8b,0x41,0x91,0x29,0x4a,0x6a,0xa3,0xd9}};
        struct Facts {UINT magic{0x50494631},flags{};} facts;
        UINT bytes=sizeof(facts);const auto hr=resource->GetPrivateData(factsGuid,&bytes,&facts);
        if(FAILED(hr)||bytes!=sizeof(facts)||facts.magic!=0x50494631||facts.flags&~7u){
            facts={};D3D11_RESOURCE_DIMENSION type{};resource->GetType(&type);
            if(type==D3D11_RESOURCE_DIMENSION_BUFFER){Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;if(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&buffer)))){D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);if(d.ByteWidth&&d.BindFlags&&!d.MiscFlags&&!d.StructureByteStride){if(d.Usage==D3D11_USAGE_DEFAULT&&!d.CPUAccessFlags&&!(d.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER|D3D11_BIND_SHADER_RESOURCE)))facts.flags|=2;if(d.Usage==D3D11_USAGE_DYNAMIC&&d.CPUAccessFlags==D3D11_CPU_ACCESS_WRITE&&!(d.BindFlags&~(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER)))facts.flags|=4;}}}
            else if(eligible(resource))facts.flags|=1;
            (void)resource->SetPrivateData(factsGuid,sizeof(facts),&facts);
        }
        return (facts.flags&(1u|(geometry?2u:0u)|(dynamicGeometry?4u:0u)))!=0;
    }

    bool can_seed_geometry(ID3D11Resource* source,uint64_t bytes){
        if((!geometry_&&!dynamicGeometry_)||!eligible_for_cache(source))return false;
        std::lock_guard lock(mutex_);if(disabled_||tracked_volatile(source)||overflow_volatile(source))return false;
        if(auto it=entries_.find(source);it!=entries_.end())return it->second->ready;
        return bytes<=limit_-retained_;
    }
    Lease borrow(ID3D11Resource* source){std::lock_guard lock(mutex_);if(disabled_||overflow_volatile(source))return {};auto it=entries_.find(source);return it!=entries_.end()&&it->second->ready?it->second:Lease{};}
    Lease remember(ID3D11Resource* source,Resource frozen,uint64_t bytes,const std::shared_ptr<FrameResourcePool>& pool,const FrameResourcePool::ReturnToken* token=nullptr){if(!eligible_for_cache(source))return {};std::lock_guard lock(mutex_);if(disabled_||tracked_volatile(source)||overflow_volatile(source)||entries_.contains(source)||bytes>limit_-retained_)return {};auto entry=std::make_shared<Entry>();entry->source=source;entry->frozen=std::move(frozen);entry->pool=pool;if(token)entry->token=*token;entry->bytes=bytes;if(auto old=entries_.find(source);old!=entries_.end()){retained_-=old->second->bytes;entries_.erase(old);}entries_[source]=entry;retained_+=bytes;return entry;}
    bool valid(const std::vector<Lease>& leases){std::lock_guard lock(mutex_);for(auto& entry:leases){auto it=entries_.find(entry->source.Get());if(disabled_||it==entries_.end()||it->second!=entry||!entry->ready)return false;}return true;}
    void complete(const Lease& entry,bool cancelled){std::lock_guard lock(mutex_);entry->safe=true;if(cancelled){auto it=entries_.find(entry->source.Get());if(it!=entries_.end()&&it->second==entry)invalidate(entry->source.Get());return;}entry->ready=true;}
    void observe_write(ID3D11DeviceContext* context,ID3D11Resource* resource){if(!eligible_for_cache(resource))return;const bool deferred=context->GetType()==D3D11_DEVICE_CONTEXT_DEFERRED;Microsoft::WRL::ComPtr<IUnknown> identity;if(deferred&&FAILED(context->QueryInterface(IID_PPV_ARGS(&identity)))){disable();return;}std::lock_guard lock(mutex_);if(disabled_)return;if(deferred&&!contexts_.contains(identity.Get())&&contexts_.size()>=32){disable_locked();return;}

        const bool known=tracked_volatile(resource);
        if(!known&&volatile_.size()>=4096){if(!mark_overflow_volatile(resource)){disable_locked();return;}}
        else{
            if(!known){const auto token=++writeIdentity_;const WriteIdentity proof{generation_,reinterpret_cast<uintptr_t>(&next_),token};if(FAILED(resource->SetPrivateData(writeGuid,sizeof(proof),&proof))){disable_locked();return;}volatile_[resource]=token;}
            ++prefixVersions_[resource];
        }
        invalidate(resource);

        if(!deferred)return;
        auto& recording=contexts_[identity.Get()];recording.context=identity;if(std::none_of(recording.writes.begin(),recording.writes.end(),[&](const auto& item){return item.Get()==resource;}))recording.writes.emplace_back(resource);}
    void finish(ID3D11DeviceContext* context,ID3D11CommandList* list){Microsoft::WRL::ComPtr<IUnknown> identity;if(FAILED(context->QueryInterface(IID_PPV_ARGS(&identity)))){disable();return;}std::vector<Resource> writes;{std::lock_guard lock(mutex_);if(disabled_)return;if(!contexts_.contains(identity.Get())&&contexts_.size()>=32){disable_locked();return;}auto& recording=contexts_[identity.Get()];recording.context=identity;if(!recording.begun){recording.begun=true;recording.writes.clear();return;}writes.swap(recording.writes);}auto marker=new Marker(generation_,&next_,std::move(writes));const auto result=list->SetPrivateDataInterface(listGuid,marker);marker->Release();if(FAILED(result))disable();}
    void before_execute(ID3D11CommandList* list){IUnknown* raw{};UINT bytes=sizeof(raw);const auto result=list->GetPrivateData(listGuid,&bytes,&raw);Microsoft::WRL::ComPtr<IUnknown> lease;lease.Attach(raw);std::lock_guard lock(mutex_);if(disabled_)return;if(FAILED(result)||bytes!=sizeof(raw)||!raw){entries_.clear();retained_=0;++prefixGeneration_;if(++unknown_>=32)disable_locked();return;}auto marker=static_cast<Marker*>(raw);if(marker->authority!=&next_||marker->generation!=generation_){entries_.clear();retained_=0;++prefixGeneration_;if(++unknown_>=32)disable_locked();return;}for(auto& resource:marker->writes){if(!overflow_volatile(resource.Get())){if(tracked_volatile(resource.Get()))++prefixVersions_[resource.Get()];else if(!mark_overflow_volatile(resource.Get())){disable_locked();return;}}invalidate(resource.Get());}}
    void disable(){std::lock_guard lock(mutex_);disable_locked();}
    struct Stats{uint64_t retained{},entries{},volatileResources{},unknown{};bool disabled{};uint64_t overflowVolatile{},versionEntries{};};
    Stats stats(){std::lock_guard lock(mutex_);return {retained_,entries_.size(),volatile_.size(),unknown_,disabled_,overflowVolatile_,prefixVersions_.size()};}
private:
    inline static constexpr GUID writeGuid{0x318503bc,0x8d2f,0x4ade,{0xb4,0xa5,0xe2,0xda,0x81,0x0d,0x48,0x13}};
    struct WriteIdentity {uint64_t generation{};uintptr_t authority{};uint64_t token{};};

    bool tracked_volatile(ID3D11Resource* resource){
        const auto found=volatile_.find(resource);if(found==volatile_.end())return false;
        WriteIdentity proof{};UINT bytes=sizeof(proof);const auto hr=resource->GetPrivateData(writeGuid,&bytes,&proof);
        if(SUCCEEDED(hr)&&bytes==sizeof(proof)&&proof.generation==generation_&&proof.authority==reinterpret_cast<uintptr_t>(&next_)&&proof.token==found->second)return true;
        if(hr!=DXGI_ERROR_NOT_FOUND){if(!mark_overflow_volatile(resource))disable_locked();return true;}
        volatile_.erase(found);prefixVersions_.erase(resource);prefixBlocked_.erase(resource);return false;
    }
    uint64_t writeIdentity_{};
    inline static constexpr GUID overflowGuid{0xc079984b,0xd0a1,0x4d78,{0xa9,0x43,0xb1,0xe7,0x36,0x3a,0x9c,0xe2}};
    struct OverflowFacts {uint64_t generation{};uintptr_t authority{};};

    bool overflow_volatile(ID3D11Resource* resource)const{
        if(!resource||!overflowVolatile_)return false;OverflowFacts facts{};UINT size=sizeof(facts);
        const auto result=resource->GetPrivateData(overflowGuid,&size,&facts);
        if(result==DXGI_ERROR_NOT_FOUND)return false;
        if(FAILED(result)||size!=sizeof(facts))return true;
        return facts.generation==generation_&&facts.authority==reinterpret_cast<uintptr_t>(&next_);
    }
    bool mark_overflow_volatile(ID3D11Resource* resource){
        OverflowFacts previous{};UINT size=sizeof(previous);
        if(SUCCEEDED(resource->GetPrivateData(overflowGuid,&size,&previous))&&size==sizeof(previous)&&previous.generation==generation_&&previous.authority==reinterpret_cast<uintptr_t>(&next_))return true;
        const OverflowFacts facts{generation_,reinterpret_cast<uintptr_t>(&next_)};
        if(FAILED(resource->SetPrivateData(overflowGuid,sizeof(facts),&facts)))return false;
        ++overflowVolatile_;return true;
    }
    uint64_t overflowVolatile_{};
    void invalidate(ID3D11Resource* source){if(auto it=entries_.find(source);it!=entries_.end()){retained_-=it->second->bytes;entries_.erase(it);}}
    void disable_locked(){disabled_=true;entries_.clear();retained_=0;}
    struct Recording{Microsoft::WRL::ComPtr<IUnknown> context;std::vector<Resource> writes;bool begun{};};
    std::mutex mutex_;uint64_t limit_,generation_,retained_{},unknown_{};bool disabled_{},geometry_{},dynamicGeometry_{},cacheDescriptions_{};inline static std::atomic<uint64_t> next_{1};
    uint64_t prefixGeneration_{};std::unordered_map<ID3D11Resource*,uint64_t> prefixVersions_;std::unordered_set<ID3D11Resource*> prefixBlocked_;
    std::unordered_map<ID3D11Resource*,Lease> entries_;std::unordered_map<ID3D11Resource*,uint64_t> volatile_;std::unordered_map<IUnknown*,Recording> contexts_;
};
}
