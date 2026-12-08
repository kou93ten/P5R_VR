#pragma once
#include <windows.h>
#include <cstdint>
#include "src/renderer/shared/frame_timeline.h"
#include <string_view>
namespace p5rvr {
#ifdef P5RVR_DEBUG_VR_ANALYZER
inline const char* analyzer_perf_scope(const char* name){
    for(const auto selected:{"Read camera state","Queue snapshot copies","Seal snapshot","Record eye command list"})
        if(std::string_view(name)==selected)return name;
    return nullptr;
}
#endif
struct PerfScope {
    uint64_t& total;LARGE_INTEGER start{};const char* label;std::source_location site;
#ifdef P5RVR_DEBUG_VR_ANALYZER
    vrperf::CpuScope analyzer;
#endif
    explicit PerfScope(uint64_t& value,const char* name="Timed scope",std::source_location location=std::source_location::current()):total(value),label(name),site(location)
#ifdef P5RVR_DEBUG_VR_ANALYZER
    ,analyzer(analyzer_perf_scope(name),location)
#endif
    {
#ifndef P5R_FRAME_FAST
        QueryPerformanceCounter(&start);
#endif
    }
    ~PerfScope(){
#ifndef P5R_FRAME_FAST
        LARGE_INTEGER end{};QueryPerformanceCounter(&end);static const auto frequency=[](){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);return uint64_t(f.QuadPart);}();total+=uint64_t(end.QuadPart-start.QuadPart)*1000000/frequency;timeline::span(label,uint64_t(start.QuadPart),uint64_t(end.QuadPart),0,site);
#endif
    }
};
}
