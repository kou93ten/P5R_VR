#pragma once
#include "src/game/gfd_camera.h"
#include <d3d11.h>
#include <memory>
#include <wrl/client.h>

namespace p5rvr {

class TemporalSurface {
public:
  struct Camera {
    gfd::Rows current{}, inverseCurrent{}, previous{};
    Extent extent{};
    float jitterX{}, jitterY{};
    bool sameSnapshot{};
  };
  struct Coverage {
    uint64_t world{}, missing{};
  };
  using TextureAllocator=Microsoft::WRL::ComPtr<ID3D11Resource>(*)(void*,const D3D11_TEXTURE2D_DESC&,uint64_t&,uint64_t);
  TemporalSurface(ID3D11Device *, ID3D11Texture2D *nativeDepth,
                  DXGI_FORMAT dsvFormat,TextureAllocator=nullptr,void* allocatorState=nullptr,uint64_t* used=nullptr,uint64_t budget=0,bool fgMotion=false,bool endpointSr=false);
  ~TemporalSurface();
  TemporalSurface(const TemporalSurface &) = delete;
  TemporalSurface &operator=(const TemporalSurface &) = delete;

  void update(ID3D11DeviceContext *, const Camera &);

  void record_begin(ID3D11DeviceContext *,bool frozenWorld=false);
  void record_finalize(ID3D11DeviceContext *);
  ID3D11Texture2D *depth() const;
  ID3D11Texture2D *motion() const;
  ID3D11Texture2D *bias() const;
  ID3D11Texture2D *sr_motion() const;
  ID3D11Texture2D *sr_bias() const;
  ID3D11DepthStencilView *read_only_depth() const;
  ID3D11DepthStencilState *equal_depth_state() const;
  static Microsoft::WRL::ComPtr<ID3D11PixelShader>
  motion_shader(ID3D11Device *, std::span<const unsigned char> vertexCode);
  ID3D11Buffer *constants() const;
  ID3D11RenderTargetView *motion_target() const;
  ID3D11RenderTargetView *coverage_target() const;

  static constexpr float invalidMotion = 65504.f;
  ID3D11PixelShader *invalid_motion_shader() const;

  Coverage read_coverage(ID3D11DeviceContext *) const;

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
