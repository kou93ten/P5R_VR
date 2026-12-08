#pragma once
#include "src/renderer/shared/vr_math.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <array>
#include <vector>
#include <filesystem>
namespace p5rvr::synthetic {
using Pose=p5rvr::Pose;
struct Object {std::array<float,3> position{},scale{1,1,1};std::array<float,4> color{1,1,1,1};float yaw{};};
struct Snapshot {uint64_t id{};std::vector<Object> objects;};
DirectX::XMMATRIX view_matrix(const Pose&);
Snapshot room(uint64_t id,float seconds,float floor=-1.5f);
struct Target {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture,depthTexture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> color;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sampled;
    uint32_t width{},height{};DXGI_FORMAT format{};
};
class Scene {
public:
    explicit Scene(ID3D11Device*);
    Target target(ID3D11Texture2D*,DXGI_FORMAT,bool sampled=false);
    void render(const Target&,const Pose&,Fov,const Snapshot&);
    void mirror(ID3D11RenderTargetView*,uint32_t,uint32_t,const std::array<Target*,2>&);
    void unbind();
private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_,full_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_,copy_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> layout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertices_,indices_,constants_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
};

void save_png(ID3D11Device*,ID3D11Texture2D*,DXGI_FORMAT,const std::filesystem::path&,bool linearColor=false);
}
