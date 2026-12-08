#pragma once
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <wrl/client.h>
namespace p5rvr {

class DepthStencilBlit {
public:
  using Allocate = Microsoft::WRL::ComPtr<ID3D11Resource> (*)(
      void *, const D3D11_TEXTURE2D_DESC &, uint64_t &, uint64_t);
  explicit DepthStencilBlit(ID3D11Device *);
  ~DepthStencilBlit();
  void record(ID3D11DeviceContext *, ID3D11Texture2D *source,
              ID3D11Texture2D *destination, uint64_t &used, uint64_t budget,
              Allocate = nullptr, void *state = nullptr);

private:
  struct Programs;
  struct State;
  std::unique_ptr<State> state_;
  static std::shared_ptr<Programs> programs(ID3D11Device *);
};
}
