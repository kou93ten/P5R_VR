#pragma once
#include "src/frame_generation/fg_endpoint_join.h"
#include <atomic>
#include <map>
#include <memory>

namespace p5rvr {

class FgEndpointStore {
public:
  struct Budget {
    const uint64_t limit;
    std::atomic<uint64_t> used{};
    explicit Budget(uint64_t bytes) : limit(bytes) {}
  };
  struct Allocation;
  struct Positions {
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    UINT offset{}, available{};
    std::shared_ptr<Allocation> allocation;
  };
  struct Object {
    std::array<float, 16> model{};
    bool skinned{};
    Positions positions;
  };
  struct Snapshot {
    uint64_t sequence{}, epoch{}, nativeEpoch{};
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    std::shared_ptr<const void> authority;
    std::map<uint64_t, Object> objects;
  };
  struct Batch {
    bool motionValid{};
    std::string reason;
    std::shared_ptr<Snapshot> current;
    std::shared_ptr<const Snapshot> previous;
    std::vector<FrameReplay::EndpointBinding> bindings;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> constants;
    std::vector<std::shared_ptr<Allocation>> constantAllocations;
    uint64_t positionDispatches{}, rigidDispatches{};
    uint64_t cpuRigidPages{};
    uint64_t matchedDraws{}, invalidDraws{};

  private:
    friend class FgEndpointStore;
    std::shared_ptr<Allocation> scratch;
    Microsoft::WRL::ComPtr<ID3D11Query> fence;
    std::vector<Positions> stagedPositions;
  };
  FgEndpointStore(ID3D11Device *, std::shared_ptr<Budget>);
  ~FgEndpointStore();

  std::shared_ptr<Batch> prepare(FrameReplay &, ID3D11DeviceContext *,
                                 const FgEndpointJoin &, uint64_t sequence,
                                 uint64_t epoch,
                                 std::shared_ptr<const Snapshot> previous = {},
                                 bool invalidateUnmatchedFgMotion = false,
                                 bool batchGeometry = true);

  static bool apply(FrameReplay &, const std::shared_ptr<Batch> &);

  bool poll(ID3D11DeviceContext *);
  uint64_t used_bytes() const;

private:
  struct State;
  std::unique_ptr<State> state_;
};
}
