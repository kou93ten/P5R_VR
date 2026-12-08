#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
namespace p5rvr {
Microsoft::WRL::ComPtr<ID3D11Resource> clone_snapshot_resource(ID3D11Device*,ID3D11Resource*,uint64_t& used,uint64_t budget);
UINT snapshot_pixel_bytes(DXGI_FORMAT);
}
