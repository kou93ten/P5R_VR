#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
namespace p5rvr::input_interop {
using Observe=void(*)(unsigned,unsigned short*) noexcept;
struct Host {uint32_t size{sizeof(Host)},abi{1};std::atomic<uint32_t> ready{};std::atomic<Observe> observer{};};
using Get=Host*(WINAPI*)();
inline Host* find(){auto module=GetModuleHandleW(L"P5R_VR.dll");auto get=module?reinterpret_cast<Get>(GetProcAddress(module,"P5RVRGetInputInterop")):nullptr;auto host=get?get():nullptr;return host&&host->size==sizeof(Host)&&host->abi==1&&host->ready.load(std::memory_order_acquire)?host:nullptr;}
}
