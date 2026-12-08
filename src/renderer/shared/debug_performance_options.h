#pragma once
#ifdef P5RVR_DEBUG_VR_ANALYZER
#include <windows.h>
#include <filesystem>
namespace p5rvr {
struct DebugPerformanceOptions {bool exceptionalCameraScan{},nativeGpuTimers{},disableOutputBindingCache{true};};

inline DebugPerformanceOptions debug_performance_options(const std::filesystem::path& folder){
    thread_local ULONGLONG loaded{};thread_local DebugPerformanceOptions options{};
    const auto now=GetTickCount64();if(!loaded||now-loaded>=1000){
        const auto path=folder/L"perf-overrides.ini";
        options.exceptionalCameraScan=GetPrivateProfileIntW(L"Performance",L"ExceptionCameraScan",0,path.c_str())!=0;
        options.nativeGpuTimers=GetPrivateProfileIntW(L"Performance",L"NativeGpuTimers",0,path.c_str())!=0;
        options.disableOutputBindingCache=GetPrivateProfileIntW(L"Performance",L"DisableOutputBindingCache",1,path.c_str())!=0;
        loaded=now;
    }return options;
}
}
#endif
