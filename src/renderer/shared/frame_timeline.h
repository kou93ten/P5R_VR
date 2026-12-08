#pragma once
#include <windows.h>
#include <cstdint>
#include <source_location>
#include "src/renderer/shared/vr_performance.h"
#ifdef P5R_FRAME_TIMELINE
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>
#include <stdexcept>
#include <atomic>
#include <algorithm>
#include <map>
#include <thread>
#include <tuple>
#endif

namespace p5rvr::timeline {
inline uint64_t now(){LARGE_INTEGER value{};QueryPerformanceCounter(&value);return uint64_t(value.QuadPart);}
#ifdef P5R_FRAME_TIMELINE
#ifndef P5R_TIMELINE_CAPACITY
#define P5R_TIMELINE_CAPACITY 2000000
#endif
struct Event {const char* name;const char* file;const char* function;uint64_t begin,end,value;DWORD thread;uint32_t line;};
inline std::mutex mutex;
inline std::vector<Event> events;
inline std::atomic<bool> enabled{};
inline std::atomic<uint64_t> dropped{},omitted{};inline uint64_t minimumTicks{1};
inline void start(){std::lock_guard lock(mutex);events.clear();events.reserve(P5R_TIMELINE_CAPACITY);dropped=0;omitted=0;LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);minimumTicks=std::max<uint64_t>(1,uint64_t(frequency.QuadPart)/1000000);enabled=true;}
inline void span(const char* name,uint64_t begin,uint64_t end,uint64_t value=0,std::source_location site=std::source_location::current()) noexcept {
    vrperf::span(name,begin,end,value,site);
    if(!enabled.load(std::memory_order_acquire))return;if(end>begin&&end-begin<minimumTicks){omitted.fetch_add(1,std::memory_order_relaxed);return;}
    try{std::lock_guard lock(mutex);if(!enabled)return;if(events.size()==events.capacity()){++dropped;return;}
        events.push_back({name,site.file_name(),site.function_name(),begin,end,value,GetCurrentThreadId(),site.line()});
    }catch(...){++dropped;}
}
inline void string(std::ofstream& out,const char* text){out<<'"';for(;*text;++text){const auto c=static_cast<unsigned char>(*text);if(c=='"'||c=='\\')out<<'\\'<<char(c);else if(c=='\n')out<<"\\n";else if(c=='\r')out<<"\\r";else if(c=='\t')out<<"\\t";else if(c>=32)out<<char(c);}out<<'"';}
inline std::atomic<bool> writerRunning{};
inline void save(const std::filesystem::path& path){
    std::vector<Event> snapshot;uint64_t lost{},shortScopes{};{std::lock_guard lock(mutex);enabled=false;snapshot.swap(events);lost=dropped.load();shortScopes=omitted.load();}
    LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);writerRunning=true;

    std::thread([path,snapshot=std::move(snapshot),lost,shortScopes,frequency]() mutable {
        try{
            std::filesystem::create_directories(path.parent_path());auto partial=path;partial+=L".partial";
            std::ofstream out(partial);using Key=std::tuple<uintptr_t,uintptr_t,uintptr_t,uint32_t>;
            std::map<Key,size_t> indices;std::vector<Event> sites;
            auto key=[](const Event& event){return Key{reinterpret_cast<uintptr_t>(event.name),reinterpret_cast<uintptr_t>(event.file),reinterpret_cast<uintptr_t>(event.function),event.line};};
            for(const auto& event:snapshot){if(indices.emplace(key(event),sites.size()).second)sites.push_back(event);}
            out<<"{\"frequency\":"<<frequency.QuadPart<<",\"dropped\":"<<lost<<",\"minimum_span_us\":1,\"short_scopes_omitted\":"<<shortScopes<<",\"sites\":[";bool first=true;
            for(const auto& site:sites){if(!first)out<<',';first=false;out<<"{\"name\":";string(out,site.name);out<<",\"file\":";string(out,site.file);out<<",\"function\":";string(out,site.function);out<<",\"line\":"<<site.line<<'}';}
            out<<"],\"events\":[";first=true;for(const auto& event:snapshot){if(!first)out<<',';first=false;out<<'['<<indices.at(key(event))<<','<<event.begin<<','<<event.end<<','<<event.thread<<','<<event.value<<']';}
            out<<"]}\n";out.close();if(!out||!MoveFileExW(partial.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))throw std::runtime_error("frame timeline write failed");
        }catch(const std::exception& error){auto failure=path;failure+=L".error";std::ofstream(failure)<<error.what();}
        writerRunning=false;
    }).detach();
}

struct Scope {
    vrperf::CpuScope profile;
    const char* name;std::source_location site;uint64_t begin;
    explicit Scope(const char* label,std::source_location location=std::source_location::current()):profile(label,location),name(label),site(location),begin(enabled.load(std::memory_order_relaxed)?now():0){}
    ~Scope(){if(begin)span(name,begin,now(),0,site);}
};
#else
inline void span(const char* name,uint64_t begin,uint64_t end,uint64_t value=0,std::source_location site=std::source_location::current()) noexcept {vrperf::span(name,begin,end,value,site);}
struct Scope {vrperf::CpuScope profile;explicit Scope(const char* name,std::source_location site=std::source_location::current()):profile(name,site){};};
#endif
}
