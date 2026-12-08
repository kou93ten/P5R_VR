#pragma once
#include <d3d11.h>
#include <memory>
#include <wrl/client.h>

namespace p5rvr {

class FgEndpointGeometry {
public:
  explicit FgEndpointGeometry(ID3D11Device *);
  ~FgEndpointGeometry();
  FgEndpointGeometry(const FgEndpointGeometry &) = delete;
  FgEndpointGeometry &operator=(const FgEndpointGeometry &) = delete;

  void begin_batch(ID3D11DeviceContext*);
  void finish_batch(ID3D11DeviceContext*);
  void cancel_batch() noexcept;
  struct Stats {uint64_t dispatches{},submissions{},positionSourceCopies{};};
  Stats stats()const;
  struct Positions {
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    UINT count{};
    static constexpr UINT stride = 16;
  };

  Positions positions(ID3D11DeviceContext *, ID3D11Buffer *immutableVertices,
                      UINT stride, UINT offset, UINT count,
                      ID3D11Buffer *immutableModel, UINT modelOffset);

  Microsoft::WRL::ComPtr<ID3D11Buffer>
  rigid_constants(ID3D11DeviceContext *, ID3D11Buffer *current,
                  UINT currentOffset, ID3D11Buffer *previousEndpoint,
                  UINT previousOffset);

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
