#pragma once
#ifdef P5RVR_DEBUG_VR_ANALYZER
#include "src/settings/live_render_settings.h"
#include <string>

namespace p5rvr {

class DebugRenderSettings {
    struct Signature {
        DWORD timeLow{},timeHigh{},sizeLow{},sizeHigh{};
        bool operator==(const Signature&)const=default;
    };
    Signature seen_{};
    bool haveSignature_{},active_{};
    ULONGLONG polled_{};
    uint64_t serial_{},revision_{},hostRevision_{};
    LaunchRenderSettings selected_;
    std::string error_;
public:
    enum class Result { Unchanged, Accepted, Removed, Rejected };
    const std::string& error()const{return error_;}
    Result apply(const std::filesystem::path& folder,LiveRenderSettings& native,ULONGLONG now=GetTickCount64()){
        Result result=Result::Unchanged;
        if(!polled_||now-polled_>=250){
            polled_=now;
            const auto path=folder/L"perf-render-settings.ini";
            WIN32_FILE_ATTRIBUTE_DATA info{};
            if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&info)){
                const auto failure=GetLastError();
                if(failure==ERROR_FILE_NOT_FOUND||failure==ERROR_PATH_NOT_FOUND){
                    if(active_)result=Result::Removed;
                    active_=false;haveSignature_=false;error_.clear();
                }
            }else{
                const Signature signature{info.ftLastWriteTime.dwLowDateTime,info.ftLastWriteTime.dwHighDateTime,info.nFileSizeLow,info.nFileSizeHigh};
                if(!haveSignature_||!(signature==seen_)){
                    haveSignature_=true;seen_=signature;
                    try{
                        if(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY||info.nFileSizeHigh||!info.nFileSizeLow||info.nFileSizeLow>1024*1024)throw std::invalid_argument("Invalid private settings file size");
                        auto candidate=read_launch_render_settings(path);
                        if(candidate.experimentalFgInvalid)throw std::invalid_argument("Invalid private frame-generation settings");

                        if(!candidate.vrEnabled||candidate.alternateEyeRendering)throw std::invalid_argument("Private matrix requires VR and simultaneous stereo");
                        selected_=candidate;active_=true;revision_=(uint64_t{1}<<63)|++serial_;hostRevision_=native.revision;
                        error_.clear();result=Result::Accepted;
                    }catch(const std::exception& e){error_=e.what();result=Result::Rejected;}
                }
            }
        }
        if(active_){
            if(hostRevision_!=native.revision){hostRevision_=native.revision;revision_=(uint64_t{1}<<63)|++serial_;}
            native.rendering=selected_;native.revision=revision_;
        }
        return result;
    }
};
}
#endif
