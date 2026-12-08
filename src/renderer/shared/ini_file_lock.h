#pragma once
#include <windows.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <cstdint>
namespace p5rvr {

class IniFileLock {
    HANDLE handle_{};
public:
    explicit IniFileLock(const std::filesystem::path& path){
        auto normalized=std::filesystem::weakly_canonical(path).wstring();
        if(!normalized.empty())CharLowerBuffW(normalized.data(),DWORD(normalized.size()));
        uint64_t hash=14695981039346656037ull;for(wchar_t c:normalized){hash^=uint16_t(c);hash*=1099511628211ull;}
        const auto name=L"Local\\P5RVR_IniWrite_"+std::to_wstring(hash);
        handle_=CreateMutexW(nullptr,FALSE,name.c_str());if(!handle_)throw std::runtime_error("Cannot create INI writer lock");
        const auto wait=WaitForSingleObject(handle_,10000);if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED){CloseHandle(handle_);handle_=nullptr;throw std::runtime_error("INI writer is busy; retry Apply");}
    }
    ~IniFileLock(){if(handle_){ReleaseMutex(handle_);CloseHandle(handle_);}}
    IniFileLock(const IniFileLock&)=delete;IniFileLock& operator=(const IniFileLock&)=delete;
};
}
