#pragma once
#include "src/renderer/shared/vertex_fetch.h"
#include <wrl/client.h>
#include <memory>
#include <mutex>
#include <map>
#include <unordered_map>
#include <vector>
#include <tuple>
#include <cstring>
namespace p5rvr {

class FrameIndexCache {
    using Buffer=Microsoft::WRL::ComPtr<ID3D11Buffer>;
public:
    struct Entry {Buffer source,readback;std::vector<unsigned char> bytes;bool ready{};};
    using Ticket=std::shared_ptr<Entry>;
    explicit FrameIndexCache(uint64_t limit=64ull*1024*1024,bool hashRanges=false):limit_(limit),hashRanges_(hashRanges){}
    Ticket request(ID3D11DeviceContext* context,ID3D11Buffer* buffer){
        D3D11_BUFFER_DESC desc{};buffer->GetDesc(&desc);
        if(desc.Usage!=D3D11_USAGE_IMMUTABLE||!(desc.BindFlags&D3D11_BIND_INDEX_BUFFER)||desc.CPUAccessFlags||desc.MiscFlags||!desc.ByteWidth)return {};
        std::lock_guard lock(mutex_);if(entries_.contains(buffer)||entries_.size()>=2048||desc.ByteWidth>limit_-retained_)return {};
        Microsoft::WRL::ComPtr<ID3D11Device> device;context->GetDevice(&device);
        auto entry=std::make_shared<Entry>();entry->source=buffer;entry->bytes.resize(desc.ByteWidth);
        desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateBuffer(&desc,nullptr,&entry->readback)))return {};
        entries_.emplace(buffer,entry);retained_+=desc.ByteWidth;
        context->CopyResource(entry->readback.Get(),buffer);return entry;
    }

    bool complete(ID3D11DeviceContext* context,const Ticket& entry){
        std::lock_guard lock(mutex_);if(entry->ready)return true;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(context->Map(entry->readback.Get(),0,D3D11_MAP_READ,0,&mapped)))return false;
        std::memcpy(entry->bytes.data(),mapped.pData,entry->bytes.size());context->Unmap(entry->readback.Get(),0);
        entry->ready=true;entry->readback.Reset();return true;
    }
    bool query(ID3D11Buffer* buffer,DXGI_FORMAT format,UINT offset,UINT count,VertexIndexBounds& output){
        const UINT stride=format==DXGI_FORMAT_R16_UINT?2u:format==DXGI_FORMAT_R32_UINT?4u:0u;
        if(!stride||!count)return false;std::lock_guard lock(mutex_);
        const auto key=std::make_tuple(buffer,format,offset,count);

        if(hashRanges_)if(auto known=hashedRanges_.find(key);known!=hashedRanges_.end()){output=known->second;return true;}
        auto found=entries_.find(buffer);if(found==entries_.end()||!found->second->ready)return false;
        const auto& data=found->second->bytes;
        if(uint64_t(offset)+uint64_t(count)*stride>data.size())return false;
        if(!hashRanges_)if(auto known=ranges_.find(key);known!=ranges_.end()){output=known->second;return true;}
        VertexIndexBounds result{UINT32_MAX,0};
        for(UINT i=0;i<count;++i){uint32_t index{};std::memcpy(&index,data.data()+offset+size_t(i)*stride,stride);result.minimum=std::min(result.minimum,index);result.maximum=std::max(result.maximum,index);}
        if(hashRanges_){if(hashedRanges_.size()<65536)hashedRanges_.emplace(key,result);}else if(ranges_.size()<65536)ranges_.emplace(key,result);output=result;return true;
    }
    bool sequential_quad(ID3D11Buffer* buffer,DXGI_FORMAT format,UINT offset){
        std::lock_guard lock(mutex_);auto found=entries_.find(buffer);
        return found!=entries_.end()&&found->second->ready&&sequential_quad_indices(found->second->bytes,format,offset);
    }
    struct Stats{uint64_t buffers{},bytes{},ranges{};};
    Stats stats(){std::lock_guard lock(mutex_);return {entries_.size(),retained_,hashRanges_?hashedRanges_.size():ranges_.size()};}
private:
    std::mutex mutex_;uint64_t limit_,retained_{};bool hashRanges_{};
    std::map<ID3D11Buffer*,Ticket> entries_;
    using RangeKey=std::tuple<ID3D11Buffer*,DXGI_FORMAT,UINT,UINT>;
    struct RangeHash {size_t operator()(const RangeKey& key)const noexcept {size_t value=std::hash<ID3D11Buffer*>{}(std::get<0>(key));for(size_t part:{size_t(std::get<1>(key)),size_t(std::get<2>(key)),size_t(std::get<3>(key))})value^=part+size_t(0x9e3779b97f4a7c15ull)+(value<<6)+(value>>2);return value;}};
    std::map<RangeKey,VertexIndexBounds> ranges_;
    std::unordered_map<RangeKey,VertexIndexBounds,RangeHash> hashedRanges_;
};
}
