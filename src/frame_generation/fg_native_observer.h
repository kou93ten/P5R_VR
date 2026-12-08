#pragma once
#include "src/renderer/shared/draw_snapshot.h"
#include "src/frame_generation/fg_native_history.h"
#include <d3d11.h>
#include <memory>
#include <string>

namespace p5rvr {

class FgNativeObserver {
public:
  struct Stats {
    uint64_t frames{}, completeFrames{}, incompleteFrames{}, draws{},
        worldDraws{}, knownModels{}, missingModels{}, missingDeclarations{},
        lists{}, executions{}, geometryWrites{}, fullBufferCopies{},
        rigidContinued{}, skinContinued{}, freshObjects{};
    uint64_t estimatedBytes{};
    bool fault{};
    std::string reason;
  };
  using Verify = bool (*)(std::span<const unsigned char>);
  using ContextId = uint64_t (*)(ID3D11DeviceContext *);
  explicit FgNativeObserver(uint64_t budgetBytes, Verify = nullptr,
                            ContextId = nullptr);
  ~FgNativeObserver();
  void draw(ID3D11DeviceContext *, DrawSnapshot::Args) noexcept;
  void update(ID3D11DeviceContext *, ID3D11Resource *, UINT, const D3D11_BOX *,
              const void *) noexcept;
  void mapped(ID3D11DeviceContext *, ID3D11Resource *, UINT, D3D11_MAP,
              const D3D11_MAPPED_SUBRESOURCE *, HRESULT) noexcept;
  void before_unmap(ID3D11DeviceContext *, ID3D11Resource *, UINT) noexcept;

  void committed_write(ID3D11DeviceContext *, ID3D11Resource *) noexcept;
  void gpu_write(ID3D11DeviceContext *, ID3D11Resource *) noexcept;
  void copy(ID3D11DeviceContext *, ID3D11Resource *destination,
            ID3D11Resource *source) noexcept;
  void copy_region(ID3D11DeviceContext *, ID3D11Resource *, UINT, UINT, UINT,
                   UINT, ID3D11Resource *, UINT, const D3D11_BOX *) noexcept;
  void dispatch(ID3D11DeviceContext *) noexcept;
  void clear(ID3D11DeviceContext *, ID3D11UnorderedAccessView *) noexcept;
  void unknown(ID3D11DeviceContext *) noexcept;
  void finish(ID3D11DeviceContext *, ID3D11CommandList *, HRESULT) noexcept;
  struct Execution {uint64_t serial{},list{};};
  Execution execute(ID3D11DeviceContext *, ID3D11CommandList *) noexcept;
  FgNativeHistory::Frame present(uint64_t nativeSequence,
                                 uint64_t epoch) noexcept;
  Stats stats() const;

private:
  struct State;
  std::shared_ptr<State> state_;
};
}
