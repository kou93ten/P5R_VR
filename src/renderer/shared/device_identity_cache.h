#pragma once
#include "src/renderer/shared/native_d3d11.h"
#include <unordered_map>
#include <vector>
namespace p5rvr {

class DeviceIdentityCache {
public:
    using Resolver=Microsoft::WRL::ComPtr<ID3D11Device>(*)(IUnknown*);
    explicit DeviceIdentityCache(Resolver resolve=&resolve_native):resolve_(resolve){}
    uint64_t checks()const{return checks_;}
    uint64_t resolutions()const{return resolutions_;}
    bool same(IUnknown* a,IUnknown* b){
        ++checks_;
        if(!a||!b)return false;if(a==b)return true;
        for(const auto& relation:relations_)if((relation.a.Get()==a&&relation.b.Get()==b)||(relation.a.Get()==b&&relation.b.Get()==a))return relation.same;
        const auto result=resolve_same(a,b);
        if(relations_.size()<64)relations_.push_back({a,b,result});
        return result;
    }
private:
    bool resolve_same(IUnknown* a,IUnknown* b){
        Microsoft::WRL::ComPtr<IUnknown> x,y;
        if(SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&x)))&&SUCCEEDED(b->QueryInterface(IID_PPV_ARGS(&y)))&&x.Get()==y.Get())return true;
        const auto first=native(a),second=native(b);if(!first||!second)return false;
        x.Reset();y.Reset();return SUCCEEDED(first->QueryInterface(IID_PPV_ARGS(&x)))&&SUCCEEDED(second->QueryInterface(IID_PPV_ARGS(&y)))&&x.Get()==y.Get();
    }
    struct Relation{Microsoft::WRL::ComPtr<IUnknown> a,b;bool same{};};
    std::vector<Relation> relations_;
    struct Entry{Microsoft::WRL::ComPtr<IUnknown> source;Microsoft::WRL::ComPtr<ID3D11Device> native;};
    static Microsoft::WRL::ComPtr<ID3D11Device> resolve_native(IUnknown* value){return native_d3d11_device(value);}
    ID3D11Device* native(IUnknown* value){auto it=entries_.find(value);if(it!=entries_.end())return it->second.native.Get();Entry entry;entry.source=value;++resolutions_;entry.native=resolve_(value);return entries_.emplace(value,std::move(entry)).first->second.native.Get();}
    Resolver resolve_;std::unordered_map<IUnknown*,Entry> entries_;
    uint64_t checks_{},resolutions_{};
};
}
