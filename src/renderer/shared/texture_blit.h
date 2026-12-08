#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include "src/game/gfd_camera.h"
namespace p5rvr {

class TextureBlit {
public:
    enum class ColorTarget { DisplayEncoded, LinearCompositor };
    explicit TextureBlit(ID3D11Device*);
    void render(ID3D11DeviceContext*,ID3D11Texture2D* input,ID3D11Texture2D* output,DXGI_FORMAT outputFormat,bool preserveDestinationAlpha=false,ColorTarget=ColorTarget::DisplayEncoded,const gfd::Rows* panelProjection=nullptr);
    void record(ID3D11DeviceContext*,ID3D11Texture2D* input,ID3D11Texture2D* output,DXGI_FORMAT outputFormat,bool preserveDestinationAlpha=false,ColorTarget=ColorTarget::DisplayEncoded,const gfd::Rows* panelProjection=nullptr);

    void render_canvas_overlay(ID3D11DeviceContext*,ID3D11Texture2D* input,ID3D11Texture2D* depth,DXGI_FORMAT depthFormat,ID3D11Texture2D* output,DXGI_FORMAT outputFormat,const gfd::Rows& panelProjection,ColorTarget=ColorTarget::LinearCompositor);
    void render_rgb_alpha(ID3D11DeviceContext*,ID3D11Texture2D* rgb,ID3D11Texture2D* nativeAlpha,ID3D11Texture2D* output);
private:
    struct Programs;static std::shared_ptr<Programs> programs(ID3D11Device*);
    std::shared_ptr<Programs> programs_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> recording_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> panelConstants_,overlayConstants_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_,srgbPixel_,encodePixel_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> rgbOnly_;
};
}
