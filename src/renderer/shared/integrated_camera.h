#pragma once
#include <windows.h>
#include <filesystem>
namespace p5rvr {

inline DWORD start_integrated_camera(const std::filesystem::path& modDirectory){
    if(GetModuleHandleW(L"P5R_FP.dll"))return ERROR_ALREADY_EXISTS;
    auto module=LoadLibraryExW((modDirectory/L"camera"/L"P5R_FP.dll").c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if(!module)return GetLastError();
    auto start=reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(module,"P5RFPStart"));
    if(!start){FreeLibrary(module);return ERROR_PROC_NOT_FOUND;}
    return start(nullptr);
}
inline DWORD integrated_camera_startup_state(){
    auto camera=GetModuleHandleW(L"P5R_FP.dll");
    auto state=camera?reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(camera,"P5RFPStartupState")):nullptr;
    return state?state(nullptr):ERROR_NOT_SUPPORTED;
}
}
