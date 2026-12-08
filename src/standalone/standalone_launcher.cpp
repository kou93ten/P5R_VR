#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <filesystem>
#include <array>
#include <string>
namespace {
struct Handle {HANDLE value{};~Handle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}operator HANDLE()const{return value;}};
uintptr_t module(DWORD pid,const wchar_t* name){
    for(unsigned attempt=0;attempt<40;++attempt){
        Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32,pid)};
        if(snapshot.value==INVALID_HANDLE_VALUE){if(GetLastError()==ERROR_BAD_LENGTH){Sleep(25);continue;}return 0;}
        MODULEENTRY32W entry{};entry.dwSize=sizeof(entry);
        if(Module32FirstW(snapshot,&entry))do{if(!_wcsicmp(entry.szModule,name))return reinterpret_cast<uintptr_t>(entry.modBaseAddr);}while(Module32NextW(snapshot,&entry));
        if(GetLastError()!=ERROR_BAD_LENGTH)return 0;Sleep(25);
    }return 0;
}
bool remote_call(HANDLE process,uintptr_t address,void* argument,bool checkResult=false){
    Handle thread{CreateRemoteThread(process,nullptr,0,reinterpret_cast<LPTHREAD_START_ROUTINE>(address),argument,0,nullptr)};
    if(!thread.value||WaitForSingleObject(thread,15000)!=WAIT_OBJECT_0)return false;
    DWORD result{};return GetExitCodeThread(thread,&result)&&(!checkResult||!result);
}
DWORD attach(DWORD pid,const wchar_t* expectedGame,const wchar_t* core){
    if(!pid||!expectedGame||!core)return 1;
    const auto game=std::filesystem::canonical(expectedGame),dll=std::filesystem::canonical(core);
    if(_wcsicmp(game.filename().c_str(),L"P5R.exe")||_wcsicmp(dll.filename().c_str(),L"P5R_VR.dll"))return 1;
    Handle process{OpenProcess(PROCESS_CREATE_THREAD|PROCESS_QUERY_INFORMATION|PROCESS_VM_OPERATION|PROCESS_VM_WRITE|PROCESS_VM_READ|SYNCHRONIZE,FALSE,pid)};
    if(!process.value)return 2;
    wchar_t path[32768]{};DWORD size=32768;USHORT machine{},native{};
    if(!QueryFullProcessImageNameW(process,0,path,&size)||_wcsicmp(std::filesystem::canonical(path).c_str(),game.c_str())||
       !IsWow64Process2(process,&machine,&native)||machine!=IMAGE_FILE_MACHINE_UNKNOWN||native!=IMAGE_FILE_MACHINE_AMD64)return 2;

    constexpr std::array<unsigned char,7> profile{0x48,0x8d,0x1d,0xf9,0x31,0x3b,0x02};
    const auto deadline=GetTickCount64()+10000;uintptr_t base{};bool ready{};
    while(GetTickCount64()<deadline){
        if(!base)base=module(pid,L"P5R.exe");std::array<unsigned char,7> bytes{};SIZE_T got{};
        if(base&&ReadProcessMemory(process,reinterpret_cast<void*>(base+0x17b1b0),bytes.data(),bytes.size(),&got)&&got==bytes.size()&&bytes==profile&&module(pid,L"KERNELBASE.dll")){ready=true;break;}
        if(WaitForSingleObject(process,0)==WAIT_OBJECT_0)break;Sleep(25);
    }
    if(!ready)return 8;
    auto existing=module(pid,L"P5R_VR.dll");
    if(existing){
        if(!GetModuleFileNameExW(process,reinterpret_cast<HMODULE>(existing),path,32768)||_wcsicmp(std::filesystem::canonical(path).c_str(),dll.c_str()))return 3;
    }else{
        auto load=GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"LoadLibraryW");HMODULE owner{};
        if(!load||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(load),&owner)||!GetModuleFileNameW(owner,path,32768))return 4;
        const auto remoteOwner=module(pid,std::filesystem::path(path).filename().c_str());if(!remoteOwner)return 4;
        const auto length=(dll.wstring().size()+1)*sizeof(wchar_t);void* argument=VirtualAllocEx(process,nullptr,length,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);if(!argument)return 4;
        SIZE_T wrote{};if(!WriteProcessMemory(process,argument,dll.c_str(),length,&wrote)||wrote!=length){VirtualFreeEx(process,argument,0,MEM_RELEASE);return 4;}
        const auto address=remoteOwner+(reinterpret_cast<uintptr_t>(load)-reinterpret_cast<uintptr_t>(owner));

        if(!remote_call(process,address,argument))return 5;
        VirtualFreeEx(process,argument,0,MEM_RELEASE);
    }
    auto remote=module(pid,L"P5R_VR.dll");if(!remote)return 6;
    if(!GetModuleFileNameExW(process,reinterpret_cast<HMODULE>(remote),path,32768)||_wcsicmp(std::filesystem::canonical(path).c_str(),dll.c_str()))return 3;
    HMODULE local=LoadLibraryExW(dll.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES);if(!local)return 6;
    const auto start=GetProcAddress(local,"P5RVrStart");const auto offset=start?reinterpret_cast<uintptr_t>(start)-reinterpret_cast<uintptr_t>(local):0;FreeLibrary(local);
    if(!start)return 7;
    return remote_call(process,remote+offset,nullptr,true)?0:7;
}
}
extern "C" __declspec(dllexport) DWORD WINAPI P5RVrAttachEarly(DWORD pid,const wchar_t* game,const wchar_t* core)noexcept{
    try{return attach(pid,game,core);}catch(...){return 1;}
}
