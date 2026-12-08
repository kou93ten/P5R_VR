#pragma once
#include <cstdint>
#include <source_location>
#ifdef P5RVR_DEBUG_VR_ANALYZER
#include <memory>
#endif
struct ID3D11DeviceContext;
namespace p5rvr::vrperf {
struct Request {
    uint32_t size{sizeof(Request)},abi{1},operation{1},pid{};
    uint32_t durationMs{10000},warmupMs{250},capacity{200000},synthetic{};
    wchar_t output[1024]{};
};
#ifdef P5RVR_DEBUG_VR_ANALYZER
struct Session;
class CpuScope {
    std::shared_ptr<Session> session_;uint64_t index_{UINT64_MAX},previous_{};
public:
    explicit CpuScope(const char*,std::source_location=std::source_location::current()) noexcept;
    ~CpuScope();CpuScope(const CpuScope&)=delete;
};
class Frame {
    std::shared_ptr<Session> session_;uint64_t index_{UINT64_MAX};Frame* previous_{};
public:
    Frame(ID3D11DeviceContext*,uint64_t sequence) noexcept;
    ~Frame();
    void metadata(int64_t predictedTime,int64_t period,uint32_t mask,uint32_t black=0,bool mono=false,bool alternating=false) noexcept;
    void submission(int64_t presentationTime,int64_t deadlineQpc) noexcept;
    void complete() noexcept;
    friend void gpu_mark(ID3D11DeviceContext*,const char*,std::source_location) noexcept;
    friend void gpu_finish() noexcept;
    friend void scene(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t) noexcept;
};
struct Eye {int previous;explicit Eye(int) noexcept;~Eye();};
void instant(const char*,uint64_t,std::source_location=std::source_location::current()) noexcept;
void span(const char*,uint64_t,uint64_t,uint64_t,std::source_location=std::source_location::current()) noexcept;
void gpu_mark(ID3D11DeviceContext*,const char*,std::source_location=std::source_location::current()) noexcept;
void gpu_finish() noexcept;
void scene(uint64_t recording,uint64_t presentation,uint64_t ageMs,uint64_t draws,uint64_t bytes) noexcept;
uint32_t control(const Request&) noexcept;
uint32_t state() noexcept;
#else
struct CpuScope {explicit CpuScope(const char*,std::source_location=std::source_location::current()) noexcept{}};
struct Frame {Frame(ID3D11DeviceContext*,uint64_t) noexcept{};void metadata(int64_t,int64_t,uint32_t,uint32_t=0,bool=false,bool=false) noexcept{};void submission(int64_t,int64_t) noexcept{};void complete() noexcept{}};
struct Eye {explicit Eye(int) noexcept{}};
inline void instant(const char*,uint64_t,std::source_location=std::source_location::current()) noexcept{}
inline void span(const char*,uint64_t,uint64_t,uint64_t,std::source_location=std::source_location::current()) noexcept{}
inline void gpu_mark(ID3D11DeviceContext*,const char*,std::source_location=std::source_location::current()) noexcept{}
inline void gpu_finish() noexcept{}
inline void scene(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t) noexcept{}
#endif
template<class F>decltype(auto) call(const char* name,F&& function,std::source_location site=std::source_location::current()){CpuScope scope(name,site);return function();}
}
