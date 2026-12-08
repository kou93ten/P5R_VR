#pragma once
#include <d3d11.h>
#include <span>
#include <wrl/client.h>
namespace p5rvr {

struct UiDepthProgram {
    Microsoft::WRL::ComPtr<ID3D11GeometryShader> geometry;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;
    static UiDepthProgram create(ID3D11Device*,std::span<const unsigned char> vertex,std::span<const unsigned char> pixel,D3D11_PRIMITIVE_TOPOLOGY,bool projectiveScreen=false);
    static bool camera_independent_sprite(std::span<const unsigned char> pixel,bool allowMrt=false);
    void bind(ID3D11DeviceContext* context)const{context->PSSetShader(pixel.Get(),nullptr,0);}
};
}
