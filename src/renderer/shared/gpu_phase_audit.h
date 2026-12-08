#pragma once
#include "src/renderer/shared/vr_performance.h"

#ifdef P5R_FRAME_GPU_PHASE_AUDIT
#include "src/renderer/shared/diagnostics.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <span>
#include <stdexcept>
namespace p5rvr::gpu_phase {
inline uint64_t hash(std::span<const unsigned char> code){uint64_t value=1469598103934665603ull;for(auto byte:code)value=(value^byte)*1099511628211ull;return value;}
struct Audit {
    struct Mark{std::string name;Microsoft::WRL::ComPtr<ID3D11Query> query;};
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    std::vector<Mark> marks;std::string domain;uint64_t ordinal{};mutable bool dumped{};
    Audit(ID3D11Device* d,const char* label,uint64_t id):device(d),domain(label),ordinal(id){}
    void mark(ID3D11DeviceContext* c,std::string name){
        if(!marks.empty()&&marks.back().name==name)return;
        if(marks.size()>=8192)throw std::runtime_error("GPU phase diagnostic query bound");
        Mark item;item.name=std::move(name);const D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP,0};
        if(FAILED(device->CreateQuery(&desc,&item.query)))throw std::runtime_error("GPU phase timestamp");
        c->End(item.query.Get());marks.push_back(std::move(item));
    }
    bool dump(ID3D11DeviceContext* c,uint64_t frequency,uint64_t end)const{
        if(dumped||!frequency||marks.empty())return dumped;
        std::vector<UINT64> times(marks.size());
        for(size_t i=0;i<marks.size();++i)if(c->GetData(marks[i].query.Get(),&times[i],sizeof(UINT64),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return false;
        for(size_t i=0;i<marks.size();++i){const auto finish=i+1<times.size()?times[i+1]:end;if(finish<times[i])return false;}
        for(size_t i=0;i<marks.size();++i){const auto finish=i+1<times.size()?times[i+1]:end;log("GPU_PHASE domain=%s sample=%llu region=%s ms=%.6f",domain.c_str(),static_cast<unsigned long long>(ordinal),marks[i].name.c_str(),double(finish-times[i])*1000/double(frequency));}
        dumped=true;return true;
    }
};
inline thread_local Audit* active{};
inline void mark(ID3D11DeviceContext* c,const char* name,std::source_location site=std::source_location::current()){vrperf::gpu_mark(c,name,site);if(active)active->mark(c,name);}
struct Scope{Audit* previous{};explicit Scope(Audit* audit):previous(active){active=audit;}~Scope(){active=previous;}};
inline std::atomic<uint64_t> nativeOrdinal{};
}
#else
namespace p5rvr::gpu_phase {inline void mark(void* c,const char* name,std::source_location site=std::source_location::current()){vrperf::gpu_mark(static_cast<ID3D11DeviceContext*>(c),name,site);}}
#endif
