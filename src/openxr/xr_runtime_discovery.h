#pragma once
#include <windows.h>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <stdexcept>
#include <fstream>
#include <iterator>
#include <tlhelp32.h>
namespace p5rvr::xr_discovery {
inline std::mutex& selection_mutex(){

    static auto* value=new std::mutex;return *value;
}
inline std::wstring environment(){
    const auto size=GetEnvironmentVariableW(L"XR_RUNTIME_JSON",nullptr,0);
    if(!size)return {};
    std::wstring result(size,L'\0');const auto written=GetEnvironmentVariableW(L"XR_RUNTIME_JSON",result.data(),size);
    if(!written||written>=size)throw std::runtime_error("OpenXR runtime override changed during discovery");
    result.resize(written);return result;
}

class Environment {
    std::wstring previous;bool changed{};
public:
    explicit Environment(const std::filesystem::path& manifest):previous(environment()){
        if(!manifest.empty()){
            if(!SetEnvironmentVariableW(L"XR_RUNTIME_JSON",manifest.c_str()))throw std::runtime_error("OpenXR runtime selection failed");
            changed=true;
        }
    }
    ~Environment(){if(changed)SetEnvironmentVariableW(L"XR_RUNTIME_JSON",previous.empty()?nullptr:previous.c_str());}
    Environment(const Environment&)=delete;
};
inline void append(std::vector<std::filesystem::path>& result,const std::filesystem::path& file){
    std::error_code error;
    if(!file.is_absolute()||_wcsicmp(file.extension().c_str(),L".json")||!std::filesystem::is_regular_file(file,error))return;
    auto normalized=file.lexically_normal();
    for(const auto& old:result)if(!_wcsicmp(old.c_str(),normalized.c_str()))return;
    result.push_back(std::move(normalized));
}
inline std::vector<std::filesystem::path> candidates(){

    std::vector<std::filesystem::path> result(1);
    HKEY key{};
    if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Khronos\\OpenXR\\1\\AvailableRuntimes",0,KEY_QUERY_VALUE|KEY_WOW64_64KEY,&key)!=ERROR_SUCCESS)return result;
    struct Close {HKEY key;~Close(){RegCloseKey(key);}}close{key};
    DWORD count{},longest{};if(RegQueryInfoKeyW(key,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,&count,&longest,nullptr,nullptr,nullptr)!=ERROR_SUCCESS)return result;
    std::wstring name(size_t(longest)+1,L'\0');
    for(DWORD index=0;index<count;++index){
        DWORD length=DWORD(name.size()),type{},value{},bytes=sizeof(value);
        auto status=RegEnumValueW(key,index,name.data(),&length,nullptr,&type,reinterpret_cast<BYTE*>(&value),&bytes);
        if(status==ERROR_NO_MORE_ITEMS)break;
        if(status!=ERROR_SUCCESS&&status!=ERROR_MORE_DATA)break;
        if(status==ERROR_SUCCESS&&type==REG_DWORD&&bytes==sizeof(value)&&!value)append(result,std::wstring(name.data(),length));
    }
    return result;
}
inline std::filesystem::path active_manifest(){
    DWORD bytes{};
    if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Khronos\\OpenXR\\1",L"ActiveRuntime",RRF_RT_REG_SZ,nullptr,nullptr,&bytes)!=ERROR_SUCCESS||bytes<sizeof(wchar_t))return {};
    std::wstring value(bytes/sizeof(wchar_t),L'\0');
    if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Khronos\\OpenXR\\1",L"ActiveRuntime",RRF_RT_REG_SZ,nullptr,value.data(),&bytes)!=ERROR_SUCCESS)return {};
    value.resize(wcsnlen(value.c_str(),value.size()));return value;
}
inline bool steamvr_manifest(const std::filesystem::path& manifest){
    const auto path=manifest.empty()?active_manifest():manifest;
    std::ifstream file(path,std::ios::binary);if(!file)return false;
    const std::string json{std::istreambuf_iterator<char>(file),{}};
    auto key=json.find("\"VALVE_runtime_is_steamvr\"");if(key==std::string::npos)return false;
    auto colon=json.find(':',key+26);if(colon==std::string::npos)return false;
    auto value=json.find_first_not_of(" \t\r\n",colon+1);return value!=std::string::npos&&json.compare(value,4,"true")==0;
}
inline bool compositor_running(){
    const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);if(snapshot==INVALID_HANDLE_VALUE)return false;
    PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);bool found{};
    for(BOOL more=Process32FirstW(snapshot,&entry);more;more=Process32NextW(snapshot,&entry))if(!_wcsicmp(entry.szExeFile,L"vrcompositor.exe")){found=true;break;}
    CloseHandle(snapshot);return found;
}
inline bool provider_ready(const std::filesystem::path& path,bool compositor){return !steamvr_manifest(path)||compositor;}
inline bool provider_ready(const std::filesystem::path& path){return provider_ready(path,compositor_running());}
}
