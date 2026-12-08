#pragma once
#include "src/renderer/shared/resource_copy.h"
#include <array>
#include <mutex>
#include <vector>
#include <memory>
#include <unordered_map>
#include <unordered_set>
namespace p5rvr {

class FrameResourcePool {
    struct ViewSet;
public:
    using Key=std::array<UINT,16>;
    class Description {
        friend class FrameResourcePool;
        Microsoft::WRL::ComPtr<ID3D11Resource> source_;Key shape_{};
    public:
        D3D11_RESOURCE_DIMENSION type()const{return D3D11_RESOURCE_DIMENSION(shape_[0]);}
        bool immutable()const{return shape_[type()==D3D11_RESOURCE_DIMENSION_BUFFER?2:8]==D3D11_USAGE_IMMUTABLE;}
        D3D11_BUFFER_DESC buffer()const;
        UINT bindings()const{return shape_[type()==D3D11_RESOURCE_DIMENSION_BUFFER?3:9];}
    };
    class ReturnToken {
        friend class FrameResourcePool;
        Microsoft::WRL::ComPtr<ID3D11Resource> resource_;Key shape_{};std::shared_ptr<ViewSet> views_;
    };

    static Description describe(ID3D11Resource*,bool cacheDescription=false);
    explicit FrameResourcePool(ID3D11Device*,uint64_t retainedLimit=512ull*1024*1024,bool retainMetadata=true,bool cacheViews=true);
    struct MemoryPolicy {uint64_t retainedLimit{512ull*1024*1024},budget{},usage{};};
    static uint64_t retention_budget(uint64_t budget,uint64_t usage,uint64_t ceiling=2ull*1024*1024*1024);
    static MemoryPolicy memory_policy(ID3D11Device*,uint64_t ceiling=2ull*1024*1024*1024);
    Microsoft::WRL::ComPtr<ID3D11Resource> acquire(ID3D11Resource*,uint64_t& used,uint64_t budget,bool& reused,bool cpuUpload=false);
    Microsoft::WRL::ComPtr<ID3D11Resource> acquire(const Description&,uint64_t& used,uint64_t budget,bool& reused,bool cpuUpload,ReturnToken*);
    Microsoft::WRL::ComPtr<ID3D11Resource> acquire_snapshot_texture(D3D11_TEXTURE2D_DESC,uint64_t& used,uint64_t budget,bool& reused,ReturnToken*);

    Microsoft::WRL::ComPtr<ID3D11Resource> acquire_texture(const D3D11_TEXTURE2D_DESC&,uint64_t& used,uint64_t budget,bool& reused,ReturnToken*);
    Microsoft::WRL::ComPtr<ID3D11Resource> acquire_constant(UINT bytes,uint64_t& used,uint64_t budget,bool& reused,ReturnToken*,bool cpuUpload=false);
    void release(Microsoft::WRL::ComPtr<ID3D11Resource>,uint64_t bytes,bool retiredLanding=false,const ReturnToken* token=nullptr);
    Microsoft::WRL::ComPtr<ID3D11View> view(ID3D11View* original,ID3D11Resource* target,bool& reused);
    bool device(ID3D11Device*)const;
    struct Stats {uint64_t created{},reused{},retainedBytes{},retainedResources{},retiredLandings{},metadataReuses{},shapeBuckets{},identityEntries{},viewCreates{},viewHits{};};
    Stats stats()const;
private:
    static Key key(ID3D11Resource*,bool normalize=true);
    struct KeyHash {size_t operator()(const Key& key)const noexcept{size_t hash=1469598103934665603ull;for(auto value:key){hash^=value;hash*=1099511628211ull;}return hash;}};

    struct Entry {
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;uint64_t bytes{},returned{};std::shared_ptr<ViewSet> views;
        Entry()=default;
        Entry(Entry&&) noexcept=default;
        Entry& operator=(Entry&&) noexcept=default;
        Entry(const Entry&)=delete;Entry& operator=(const Entry&)=delete;
    };
    Entry take(const Key&,uint64_t remaining);
    void remember(const Microsoft::WRL::ComPtr<ID3D11Resource>&,const Key&,ReturnToken*,std::shared_ptr<ViewSet> existing={});
    std::unordered_map<ID3D11Resource*,std::weak_ptr<ViewSet>> viewSets_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    uint64_t limit_{},returnOrdinal_{};bool retainMetadata_{},cacheViews_{};mutable std::mutex mutex_;std::unordered_map<Key,std::vector<Entry>,KeyHash> free_;std::unordered_map<ID3D11Resource*,bool> available_;Stats stats_;
};
struct LandingResource {Microsoft::WRL::ComPtr<ID3D11Resource> resource;uint64_t bytes;FrameResourcePool::ReturnToken token;};

bool retire_landings_with_native_list(ID3D11CommandList*,const std::shared_ptr<FrameResourcePool>&,std::vector<LandingResource>);
}
