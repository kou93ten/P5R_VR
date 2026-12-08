#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
namespace p5rvr {
struct LiveSceneMemory {uint64_t systemAvailable{},gpuBudget{},gpuUsage{},reusable{},captureBytes{},retainedBytes{};bool gpuReported{};};
inline LiveSceneMemory live_scene_memory_policy(uint64_t systemAvailable,uint64_t gpuBudget,uint64_t gpuUsage,uint64_t reusable,bool gpuReported=true){
    LiveSceneMemory result{systemAvailable,gpuBudget,gpuUsage,reusable,0,0,gpuReported};

    const auto gpuAvailable=gpuReported?(gpuBudget>gpuUsage?gpuBudget-gpuUsage:0):systemAvailable;
    const auto fresh=std::min(systemAvailable-systemAvailable/8,gpuAvailable-gpuAvailable/8);
    result.captureBytes=fresh+std::min(reusable,systemAvailable-fresh);
    result.retainedBytes=fresh/4;return result;
}
inline LiveSceneMemory live_scene_memory(ID3D11Device* device,uint64_t reusable=0){
    MEMORYSTATUSEX ram{sizeof(ram)};GlobalMemoryStatusEx(&ram);
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;Microsoft::WRL::ComPtr<IDXGIAdapter3> memory;DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    const bool reported=device&&SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))&&SUCCEEDED(dxgi->GetAdapter(&adapter))&&SUCCEEDED(adapter.As(&memory))&&SUCCEEDED(memory->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))&&info.Budget!=0;
    return live_scene_memory_policy(ram.ullAvailPhys,info.Budget,info.CurrentUsage,reusable,reported);
}
template<class Config>void apply_live_scene_limits(Config& config,ID3D11Device* device,uint64_t reusable=0){
    config.maxDraws=std::numeric_limits<uint32_t>::max();
    config.budgetBytes=live_scene_memory(device,reusable).captureBytes;
}
}
