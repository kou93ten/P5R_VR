#pragma once
#include <windows.h>
#include <cstdint>

namespace p5rvr::features {
inline constexpr uint32_t abiVersion=1,workerOnly=1;
struct HostApi {uint32_t size{},version{};void(WINAPI* log)(const char*){};};
struct Tick {uint32_t size{sizeof(Tick)},version{abiVersion};uint64_t number{},qpc{};};
enum class Ready:uint32_t {Busy=0,Yes=1,RestartRequired=2};
struct Api {
    uint32_t size{},version{},capabilities{},reserved{};
    uint64_t build{};char name[64]{};

    uint32_t(WINAPI* create)(const HostApi*,void**){};
    void(WINAPI* tick)(void*,const Tick*){};
    Ready(WINAPI* prepareUnload)(void*){};
    void(WINAPI* destroy)(void*){};
};
using GetApi=uint32_t(WINAPI*)(uint32_t,uint32_t,Api*);
namespace v2 {
inline constexpr uint32_t abiVersion=2,worker=1,presentObserver=2,supported=worker|presentObserver;
using QueryService=uint32_t(WINAPI*)(const GUID*,uint32_t,uint32_t,void*);
struct HostApi {uint32_t size{},version{};void(WINAPI* log)(const char*){};QueryService queryService{};};
inline constexpr GUID hostInfoId{0xe9adc475,0x1d22,0x4527,{0xa8,0x09,0x9b,0x77,0xcc,0x5c,0x25,0x80}};
struct HostInfo {uint32_t size{},version{};uint64_t build{};uint32_t capabilities{},reserved{};
    uint32_t(WINAPI* modDirectory)(wchar_t*,uint32_t,uint32_t*){};};

inline constexpr GUID privateGpuId{0xf2c41d53,0x6281,0x4aca,{0x89,0x35,0x51,0xa3,0x20,0x8b,0x2c,0x90}};
struct ProbeClear {uint32_t size{sizeof(ProbeClear)},version{1};float color[4]{};};
struct GpuStatus {uint32_t size{sizeof(GpuStatus)},version{1};uint64_t submitted{},completed{},lastGeneration{};
    uint32_t pending{},draining{},drained{},fault{};};
struct PrivateGpu {uint32_t size{},version{};void* context{};
    uint32_t(WINAPI* queueClear)(void*,const ProbeClear*){};
    uint32_t(WINAPI* status)(void*,GpuStatus*){};};

struct Frame {uint32_t size{sizeof(Frame)},version{abiVersion};uint64_t number{},qpc{};
    uint32_t thread{},width{},height{},format{},flags{},nativeVerified{},adapterLow{};int32_t adapterHigh{};};
struct Api {
    uint32_t size{},version{},capabilities{},reserved{};uint64_t build{};char name[64]{};
    uint32_t(WINAPI* create)(const HostApi*,void**){};
    void(WINAPI* tick)(void*,const Tick*){};
    Ready(WINAPI* prepareUnload)(void*){};
    void(WINAPI* destroy)(void*){};
    void(WINAPI* observeFrame)(void*,const Frame*){};
};
using GetApi=uint32_t(WINAPI*)(uint32_t,uint32_t,Api*);
}
}
