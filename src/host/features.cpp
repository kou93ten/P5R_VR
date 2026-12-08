#include "src/host/feature_api.h"
#include <new>
#include <cstdio>
#ifndef P5RVR_FEATURE_BUILD
#define P5RVR_FEATURE_BUILD 800
#endif
#ifndef P5RVR_FEATURE_TEST_MODE
#define P5RVR_FEATURE_TEST_MODE 0
#endif
namespace {
using namespace p5rvr::features;
struct State {HostApi host;uint64_t ticks{},frames{},hostBuild{},gpuCompletionBaseline{};uint32_t width{},height{};bool frameLogged{},gpuQueued{},gpuLogged{};v2::PrivateGpu gpu{};};
uint32_t WINAPI create(const HostApi* host,void** output) noexcept {
    if(!host||host->size!=sizeof(HostApi)||host->version!=abiVersion||!output)return 0;
    *output=nullptr;
    if constexpr(P5RVR_FEATURE_TEST_MODE==2)return 0;
    auto state=new(std::nothrow) State{*host};if(!state)return 0;*output=state;return 1;
}
void WINAPI tick(void* context,const Tick* info) noexcept {
    auto state=static_cast<State*>(context);if(!state||!info||info->size!=sizeof(Tick)||info->version!=abiVersion)return;
    ++state->ticks;
    if(state->gpu.queueClear&&!state->gpuQueued){v2::GpuStatus before{};if(state->gpu.status(state->gpu.context,&before))state->gpuCompletionBaseline=before.completed;v2::ProbeClear clear{};clear.color[P5RVR_FEATURE_BUILD%2?2:0]=1;clear.color[3]=1;
        state->gpuQueued=state->gpu.queueClear(state->gpu.context,&clear)!=0;}
    if(state->gpuQueued&&!state->gpuLogged&&state->gpu.status){v2::GpuStatus status{};
        if(state->gpu.status(state->gpu.context,&status)&&status.completed>state->gpuCompletionBaseline){state->gpuLogged=true;if(state->host.log){char text[200]{};
            sprintf_s(text,"private GPU service submitted=%llu completed=%llu last_generation=%llu fault=%u; host-owned offscreen only",status.submitted,status.completed,status.lastGeneration,status.fault);state->host.log(text);}}}
    if(state->host.log){if constexpr(P5RVR_FEATURE_TEST_MODE==3)state->host.log("TEST_CALLBACK_BLOCK");
        else if(state->ticks==1){char text[128]{};sprintf_s(text,"worker feature build %llu active; no graphics or game writes",uint64_t(P5RVR_FEATURE_BUILD));state->host.log(text);}
        if(state->frames&&!state->frameLogged){char text[160]{};sprintf_s(text,"render observer active framebuffer=%ux%u host_build=%llu; metadata only",state->width,state->height,state->hostBuild);state->host.log(text);state->frameLogged=true;}
    }
}
uint32_t WINAPI create2(const v2::HostApi* host,void** output) noexcept {
    if(!host||host->size!=sizeof(*host)||host->version!=v2::abiVersion)return 0;
    HostApi legacy{sizeof(HostApi),abiVersion,host->log};if(!create(&legacy,output))return 0;
    if(host->queryService){v2::HostInfo info{};if(host->queryService(&v2::hostInfoId,1,sizeof(info),&info)&&info.size==sizeof(info)&&info.version==1)static_cast<State*>(*output)->hostBuild=info.build;}
    if(host->queryService){v2::PrivateGpu gpu{};if(host->queryService(&v2::privateGpuId,1,sizeof(gpu),&gpu)&&gpu.size==sizeof(gpu)&&gpu.version==1&&gpu.context&&gpu.queueClear&&gpu.status){
        static_cast<State*>(*output)->gpu=gpu;
        if constexpr(P5RVR_FEATURE_TEST_MODE==8){v2::ProbeClear clear{};if(gpu.queueClear(gpu.context,&clear)){delete static_cast<State*>(*output);*output=nullptr;return 0;}}
    }}
    return 1;
}
void WINAPI observe(void* context,const v2::Frame* frame) noexcept {
    auto state=static_cast<State*>(context);if(!state||!frame||frame->size<sizeof(*frame)||frame->version!=v2::abiVersion)return;
    ++state->frames;state->width=frame->width;state->height=frame->height;
    if constexpr(P5RVR_FEATURE_TEST_MODE==6){if(state->host.log)state->host.log("TEST_FRAME_BLOCK");}
}
Ready WINAPI prepare(void*) noexcept {
    if constexpr(P5RVR_FEATURE_TEST_MODE==4)return Ready::Busy;
    if constexpr(P5RVR_FEATURE_TEST_MODE==5)return Ready::RestartRequired;
    return Ready::Yes;
}
void WINAPI destroy(void* context) noexcept {delete static_cast<State*>(context);}
}
extern "C" __declspec(dllexport) uint32_t WINAPI P5RVrGetFeatureApi(uint32_t requested,uint32_t bytes,p5rvr::features::Api* output) noexcept {
    using namespace p5rvr::features;
    if(requested!=abiVersion||bytes!=sizeof(Api)||!output)return 0;
    *output={sizeof(Api),P5RVR_FEATURE_TEST_MODE==1?99u:abiVersion,workerOnly,0,P5RVR_FEATURE_BUILD,"P5R VR worker features",&create,&tick,&prepare,&destroy};return 1;
}
#ifndef P5RVR_FEATURE_LEGACY_ONLY
extern "C" __declspec(dllexport) uint32_t WINAPI P5RVrGetFeatureApi2(uint32_t requested,uint32_t bytes,p5rvr::features::v2::Api* output) noexcept {
    using namespace p5rvr::features;
    if(requested!=v2::abiVersion||bytes!=sizeof(v2::Api)||!output)return 0;
    *output={sizeof(v2::Api),P5RVR_FEATURE_TEST_MODE==1?99u:v2::abiVersion,v2::supported|(P5RVR_FEATURE_TEST_MODE==7?4u:0u),0,P5RVR_FEATURE_BUILD,"P5R VR render observer",&create2,&tick,&prepare,&destroy,&observe};return 1;
}
#endif
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH)DisableThreadLibraryCalls(instance);return TRUE;}
