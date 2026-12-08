#pragma once
#include <d3d11.h>
#include <array>
#include <cstdint>
namespace p5rvr {
inline constexpr GUID shaderBytecodeGuid{0x77bdf706,0xdd09,0x40ec,{0xb9,0x1f,0x20,0xb1,0xef,0x83,0x40,0x37}};
struct ShaderFacts {
    uint64_t magic{0x5035525348445231ull};
    std::array<unsigned char,32> hash{};
    uint32_t stage{},runtimeEntry{},conflict{};
};
struct LayoutFacts {
    uint64_t magic{0x5035524c41594f31ull};
    std::array<unsigned char,32> shaderHash{};
    uint32_t vertexSlots{},complete{},runtimeEntry{};
    std::array<unsigned char,32> signatureHash{};
};
bool install_shader_capture(ID3D11Device* device);
bool install_shader_factory_capture();
bool shader_factory_seen();
ShaderFacts shader_facts(ID3D11DeviceChild* shader);
LayoutFacts layout_facts(ID3D11InputLayout*);
void drain_shader_capture();
void stop_shader_capture_writer();
struct ShaderCaptureStats {uint64_t queued{},deduplicated{},enqueueRejected{},metadataAttached{},archiveFailed{},pending{},fault{};};
ShaderCaptureStats shader_capture_stats();
#ifdef P5RVR_TRACE_TESTING
void test_reject_next_shader_archive();
void test_reject_next_shader_snapshot();
bool test_bootstrap_shader_capture(decltype(&D3D11CreateDevice) factory);
#endif
}
