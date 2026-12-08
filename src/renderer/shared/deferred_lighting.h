#pragma once
#include "src/game/gfd_camera.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <optional>
#include <memory>

namespace p5rvr {
struct DeferredLightLayout {UINT vertexSlot{},pixelSlot{};bool gbuffer{},spot{},weight{};};

struct DeferredLightSource {std::array<unsigned char,80> vertex{},pixel{};};
struct DeferredLightPatch {std::array<unsigned char,80> vertex{};std::array<unsigned char,96> pixel{};};
std::optional<DeferredLightLayout> deferred_light_layout(std::span<const unsigned char> vertex,std::span<const unsigned char> pixel);
DeferredLightPatch patch_deferred_light(const DeferredLightSource&,const gfd::Rows& viewDelta,const Fov* fov=nullptr,const gfd::PixelJitter* jitter=nullptr);
Microsoft::WRL::ComPtr<ID3D11PixelShader> deferred_light_shader(ID3D11Device*,DeferredLightLayout);

struct DeferredLightBinding {
    DeferredLightLayout layout;DeferredLightSource source;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertex,pixel;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    void update(ID3D11DeviceContext*,const gfd::Rows&,const Fov*,const gfd::PixelJitter*);
    void bind(ID3D11DeviceContext*)const;
};
}
