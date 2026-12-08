#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "src/first_person/first_person.h"
#include "src/renderer/shared/ini_file_lock.h"
#include <atomic>
#include <fstream>
#include <sstream>

namespace fp {
namespace {
std::string contents(const std::filesystem::path& path){
    std::ifstream input(path,std::ios::binary);
    if(!input)throw std::runtime_error("cannot open configuration INI for saving");
    std::ostringstream bytes;bytes<<input.rdbuf();
    if(input.bad())throw std::runtime_error("cannot read configuration INI for saving");
    return bytes.str();
}
struct Temporary {
    std::filesystem::path path;HANDLE handle=INVALID_HANDLE_VALUE;
    ~Temporary(){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);if(!path.empty())DeleteFileW(path.c_str());}
};
}
void save_eye_forward(const std::filesystem::path& path,float value,bool vrSettings){
    p5rvr::IniFileLock lock(path);
    const auto before=contents(path);const auto after=vrSettings?update_vr_eye_forward_ini(before,value):update_eye_forward_ini(before,value);
    if(before==after)return;
    static std::atomic<uint64_t> serial{};
    Temporary temporary;
    for(unsigned attempt=0;attempt<16;++attempt){
        temporary.path=path;temporary.path+=L".p5rfp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++serial)+L".tmp";
        temporary.handle=CreateFileW(temporary.path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(temporary.handle!=INVALID_HANDLE_VALUE)break;
        const auto error=GetLastError();temporary.path.clear();
        if(error!=ERROR_FILE_EXISTS&&error!=ERROR_ALREADY_EXISTS)throw std::runtime_error("cannot create INI temporary file: "+std::to_string(error));
    }
    if(temporary.handle==INVALID_HANDLE_VALUE)throw std::runtime_error("cannot allocate INI temporary file");
    DWORD written{};
    if(after.size()>MAXDWORD||!WriteFile(temporary.handle,after.data(),DWORD(after.size()),&written,nullptr)||written!=after.size()||!FlushFileBuffers(temporary.handle))
        throw std::runtime_error("cannot flush INI temporary file: "+std::to_string(GetLastError()));
    CloseHandle(temporary.handle);temporary.handle=INVALID_HANDLE_VALUE;

    if(contents(path)!=before)throw std::runtime_error("INI changed while saving; retrying latest contents");
    if(!ReplaceFileW(path.c_str(),temporary.path.c_str(),nullptr,0,nullptr,nullptr))
        throw std::runtime_error("cannot replace configuration INI: "+std::to_string(GetLastError()));
    temporary.path.clear();
}
}
