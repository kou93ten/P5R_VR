#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>

namespace p5rvr::camera_interop {
using Coordinator=void(*)();
using Builder=void(*)(void*,uint32_t,uint32_t);
using Visibility=uintptr_t(*)(void*,void*);
struct Client {
    uint32_t size{sizeof(Client)},abi{1};
    Coordinator coordinator{};
    Builder builder{};
    void (*before)(void*,uint64_t) noexcept{};
    void (*after)(void*,uint64_t,bool,bool) noexcept{};
    Visibility visibility{};
    void (*restoreVisibility)(void*,void*) noexcept{};
};
struct Host {
    uint32_t size{sizeof(Host)},abi{1};
    std::atomic<uint32_t> ready{};
    Coordinator coordinator{};
    Builder builder{};
    Visibility visibility{};
    std::atomic<const Client*> client{};
};
using Get=Host*(WINAPI*)();
inline Host* find(){
    auto module=GetModuleHandleW(L"P5R_VR.dll");
    auto get=module?reinterpret_cast<Get>(GetProcAddress(module,"P5RVRGetCameraInterop")):nullptr;
    auto host=get?get():nullptr;
    return host&&host->size==sizeof(Host)&&host->abi==1?host:nullptr;
}
inline const Client* client(Host* host){return host?host->client.load(std::memory_order_acquire):nullptr;}
inline bool shared_site(uintptr_t rva){
    return rva==0x17b160||rva==0x1b1c30||rva==0x1b1cc3||rva==0x1b250d||rva==0x15567b0||rva==0x155706d;
}
}
