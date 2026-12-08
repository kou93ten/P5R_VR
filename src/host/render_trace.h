#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <cstdint>
namespace p5rvr {
bool install_camera_trace();
bool install_context_trace(void** vtable,unsigned contextType);
bool install_context1_trace(void** vtable,unsigned contextType);
void cancel_context_trace_hooks();
void trace_observation_failed();
struct ExecutionToken {uint64_t seq{},generation{};};
struct Presentation {
    uint64_t generation{},beginSeq{},beginQpc{},chain{},resource{},context{},frame{};
    uint64_t drawsBefore{},sampledBefore{},drawsAfter{},sampledAfter{};
    uint32_t width{},height{},format{},index{},indexKnown{},flags{};
    uint32_t afterKnown{},nativeChain{};
};
ExecutionToken trace_execute(ID3D11DeviceContext* context,ID3D11CommandList* list,BOOL restore);
void trace_execute_complete(ID3D11DeviceContext* context,BOOL restore,ExecutionToken token={});
Presentation trace_present_begin(IDXGISwapChain* chain,uint64_t frame,UINT flags);
void trace_present_end(const Presentation& token,HRESULT result);
using TargetObservation=void(*)(ID3D11DeviceContext*,UINT,ID3D11RenderTargetView* const*,ID3D11DepthStencilView*,unsigned);
void trace_target_observer(TargetObservation callback);
void drain_trace();
bool start_trace_writer();
void stop_trace_writer();
bool arm_trace();
void trace_context_ready(bool ready);
void trace_capture_disabled();
bool trace_busy();
}
