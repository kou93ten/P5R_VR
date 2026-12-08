#pragma once
#include <d3d11.h>
#include <d3d12.h>
#include <memory>
#include <span>
#include <vector>

namespace p5rvr {

class FgTransport {
public:
  struct Surface {
    UINT width{}, height{};
    DXGI_FORMAT format{};
    bool output{};
  };
  explicit FgTransport(ID3D11Device *, std::span<const Surface>,
                       bool debug = false, bool gpuChain = false,
                       bool directShared = false);
  ~FgTransport();
  FgTransport(const FgTransport &) = delete;
  FgTransport &operator=(const FgTransport &) = delete;
  ID3D12Device *device12() const;
  ID3D12GraphicsCommandList *commands12() const;
  uint64_t timestamp_frequency() const;
  ID3D12Resource *private_image(UINT) const;

  ID3D11Texture2D *shared_image11(UINT) const;

  void configure_surfaces(std::span<const Surface>);

  void upload(std::span<ID3D11Texture2D *const>);

  void download(std::span<ID3D11Texture2D *const>);

  void download_async(std::span<ID3D11Texture2D *const>);
  bool poll_download(bool wait = false);
  void submit(UINT timeoutMs = 500);
  void validate_debug_messages();
  bool faulted() const;

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
