#include "src/frame_generation/fg_endpoint_store.h"
#include "src/frame_generation/fg_endpoint_geometry.h"
#include "src/renderer/shared/device_identity_cache.h"
#include "src/frame_generation/fg_constant_pages.h"
#include <bit>
#include <cstring>
#include <deque>
#include <tuple>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void require(bool value, const char *why) {
  if (!value)
    throw std::invalid_argument(why);
}
void check(HRESULT result, const char *why) {
  if (FAILED(result))
    throw std::runtime_error(why);
}
using Bits = std::array<uint32_t, 16>;
Bits bits(const std::array<float, 16> &value) {
  Bits result;
  memcpy(result.data(), value.data(), 64);
  return result;
}
}
struct FgEndpointStore::Allocation {
  std::shared_ptr<Budget> budget;
  uint64_t bytes{};
  Allocation(std::shared_ptr<Budget> owner, uint64_t count)
      : budget(std::move(owner)), bytes(count) {
    auto used = budget->used.load();
    do {
      if (used > budget->limit || count > budget->limit - used)
        throw std::length_error("FG endpoint byte budget exhausted");
    } while (!budget->used.compare_exchange_weak(used, used + count));
  }
  ~Allocation() { budget->used.fetch_sub(bytes); }
};
struct FgEndpointStore::State {
  ComPtr<ID3D11Device> device;
  DeviceIdentityCache identities;
  ComPtr<ID3D11DeviceContext> immediate;
  std::shared_ptr<Budget> budget;
  FgEndpointGeometry generator;
  DWORD owner{};
  std::deque<std::shared_ptr<Batch>> pending;
  State(ID3D11Device *d, std::shared_ptr<Budget> b)
      : device(d), budget(std::move(b)), generator(d) {
    require(budget && budget->limit, "FG endpoint memory policy");
  }
  void context(ID3D11DeviceContext *c) {
    require(c && c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE,
            "FG endpoint immediate owner");
    ComPtr<ID3D11Device> actual;
    c->GetDevice(&actual);
    require(identities.same(actual.Get(), device.Get()), "FG endpoint source device");
    if (!owner) {
      owner = GetCurrentThreadId();
      immediate = c;
    }
    require(owner == GetCurrentThreadId() && immediate.Get() == c,
            "FG endpoint serialized owner");
  }
  bool poll(ID3D11DeviceContext *c) {
    context(c);
    for (auto at = pending.begin(); at != pending.end();) {
      BOOL done{};
      const auto result = c->GetData((*at)->fence.Get(), &done, sizeof(done),
                                     D3D11_ASYNC_GETDATA_DONOTFLUSH);
      check(result, "FG endpoint staging retirement");
      if (result == S_OK && done) {
        (*at)->scratch.reset();
        (*at)->stagedPositions.clear();
        at = pending.erase(at);
      } else
        ++at;
    }
    return pending.empty();
  }
  std::shared_ptr<Allocation> reserve(uint64_t bytes) {
    return std::make_shared<Allocation>(budget, bytes);
  }
  ComPtr<ID3D11Buffer> model(const std::array<float, 16> &matrix) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = 64;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{matrix.data()};
    ComPtr<ID3D11Buffer> result;
    check(device->CreateBuffer(&desc, &data, &result),
          "FG private endpoint model");
    return result;
  }
};
FgEndpointStore::FgEndpointStore(ID3D11Device *device,
                                 std::shared_ptr<Budget> budget)
    : state_(std::make_unique<State>(device, std::move(budget))) {}
FgEndpointStore::~FgEndpointStore() {
  if (!state_)
    return;

  if (!state_->pending.empty())
    try {
      if (state_->owner == GetCurrentThreadId())
        state_->poll(state_->immediate.Get());
    } catch (...) {
    }
  if (!state_->pending.empty())
    state_.release();
}
std::shared_ptr<FgEndpointStore::Batch>
FgEndpointStore::prepare(FrameReplay &graph, ID3D11DeviceContext *context,
                         const FgEndpointJoin &joined, uint64_t sequence,
                         uint64_t epoch,
                         std::shared_ptr<const Snapshot> previous,
                         bool invalidateUnmatchedFgMotion,bool batchGeometry) {
  auto &s = *state_;
  s.context(context);
  s.poll(context);
  require(joined.valid && joined.authority && !joined.draws.empty() && sequence,
          "FG endpoint authoritative inputs");
  auto batch = std::make_shared<Batch>();
  batch->current = std::make_shared<Snapshot>();
  batch->current->sequence = sequence;
  batch->current->epoch = epoch;
  batch->current->nativeEpoch = joined.epoch;
  batch->current->authority = joined.authority;
  batch->current->device = s.device;
  batch->previous = std::move(previous);
  batch->motionValid = batch->previous &&
                       batch->previous->sequence != UINT64_MAX &&
                       sequence == batch->previous->sequence + 1 &&
                       batch->previous->epoch == epoch &&
                       batch->previous->nativeEpoch == joined.epoch &&
                       batch->previous->authority == joined.authority &&
                       s.identities.same(batch->previous->device.Get(), s.device.Get());
  if (!batch->motionValid)
    batch->reason = "Prime/reset endpoint history; ordinary stereo required";
  const bool historyValid=batch->motionValid;
  using PositionKey = std::tuple<uint64_t, UINT, UINT, Bits>;
  using RigidKey = std::tuple<ID3D11Buffer *, UINT, Bits>;
  struct Planned {
    const FgEndpointJoin::Draw *draw{};
    Object current;
    PositionKey position;
    UINT fullCount{}, offset{};
    const Object *older{};
    RigidKey rigid;
  };
  std::vector<Planned> plan;
  plan.reserve(joined.draws.size());
  std::set<PositionKey> positionKeys;
  std::set<RigidKey> rigidKeys;
  std::set<Bits> modelKeys;
  uint64_t scratch{};
  auto add = [&](uint64_t value) {
    require(value <= UINT64_MAX - scratch, "FG endpoint staging byte overflow");
    scratch += value;
  };
  for (const auto &draw : joined.draws) {
    require(draw.object && draw.snapshot.geometry &&
                draw.snapshot.drawPointCaptured &&
                draw.snapshot.modelBytes == 128,
            "FG endpoint immutable draw input");
    const auto &geometry = *draw.snapshot.geometry;
    require(geometry.vertices && geometry.model && geometry.stride >= 12 &&
                !(geometry.stride % 4),
            "FG endpoint position shape");
    Planned entry;
    entry.draw = &draw;
    entry.current.skinned = draw.skinned;
    memcpy(entry.current.model.data(), draw.snapshot.model.data(), 64);
    if (historyValid) {
      if (auto old = batch->previous->objects.find(draw.object);
          old != batch->previous->objects.end() &&
          old->second.skinned == draw.skinned)
        entry.older = &old->second;
      else {
        if(!invalidateUnmatchedFgMotion)batch->motionValid = false;
        batch->reason = invalidateUnmatchedFgMotion?
            "New/unmatched objects marked with invalid FG motion":
            "New/unmatched endpoint object; ordinary stereo required";
      }
    }
    D3D11_BUFFER_DESC vb{}, cb{};
    geometry.vertices->GetDesc(&vb);
    geometry.model->GetDesc(&cb);
    require(geometry.offset <= vb.ByteWidth &&
                vb.ByteWidth - geometry.offset >= 12 &&
                uint64_t(geometry.modelOffset) + 128 <= cb.ByteWidth,
            "FG endpoint snapshot byte ranges");
    if (draw.skinned) {
      const UINT base = geometry.offset % geometry.stride;
      require(!(base % 4) && vb.ByteWidth >= base + 12 && !(vb.ByteWidth % 4),
              "FG endpoint vertex extent");
      entry.fullCount = 1 + (vb.ByteWidth - base - 12) / geometry.stride;
      const uint64_t outputBytes = uint64_t(entry.fullCount) * 16;
      require(outputBytes <= UINT32_MAX, "FG endpoint position byte extent");
      entry.offset = ((geometry.offset - base) / geometry.stride) * 16;
      require(draw.vertexContent, "FG endpoint vertex content identity");
      entry.position = {draw.vertexContent, geometry.stride, base,
                        bits(entry.current.model)};
      if (positionKeys.insert(entry.position).second) {
        add(vb.ByteWidth + 64ull + 32);
        modelKeys.insert(bits(entry.current.model));
      }
      if (entry.older) {
        D3D11_BUFFER_DESC old{};
        require(geometry.nativePrevious && geometry.previousStride >= 12,
                "FG endpoint previous vertex extent");
        geometry.nativePrevious->GetDesc(&old);
        require(old.ByteWidth >= geometry.previousOffset + 12,
                "FG endpoint previous vertex offset");
        const UINT need = 1 + (old.ByteWidth - geometry.previousOffset - 12) /
                                  geometry.previousStride;
        if (!entry.older->positions.buffer ||
            entry.older->positions.available < need) {
          if(!invalidateUnmatchedFgMotion)batch->motionValid = false;
          batch->reason = "Previous endpoint position extent differs; ordinary "
                          "stereo required";
          entry.older = nullptr;
        }
      }
    } else if (entry.older) {
      entry.rigid = {geometry.model.Get(), geometry.modelOffset,
                     bits(entry.older->model)};
      if (rigidKeys.insert(entry.rigid).second) {
        add(uint64_t(cb.ByteWidth) + 64 + 32);
        modelKeys.insert(bits(entry.older->model));
      }
    }
    if(entry.older)++batch->matchedDraws;else ++batch->invalidDraws;
    plan.push_back(std::move(entry));
  }
  if(historyValid&&!batch->matchedDraws){batch->motionValid=false;batch->reason="No matched endpoint objects; ordinary stereo required";}
  FgConstantPages cpuPages;
  std::map<RigidKey,size_t> cpuRigid;
  if(batch->motionValid)for(const auto& entry:plan){
    if(!entry.older||entry.draw->skinned||cpuRigid.contains(entry.rigid))continue;
    const auto& geometry=*entry.draw->snapshot.geometry;
    const auto bytes=graph.endpoint_constant_bytes(geometry.model.Get());
    if(!bytes.empty())cpuRigid.emplace(entry.rigid,cpuPages.add(geometry.model.Get(),bytes,geometry.modelOffset+64,bits(entry.older->model)));
  }
  add(uint64_t(modelKeys.size()) * 64);
  batch->scratch = s.reserve(scratch);
  batch->constants.reserve(rigidKeys.size());
  batch->constantAllocations.reserve(rigidKeys.size());
  batch->stagedPositions.reserve(positionKeys.size());
  batch->bindings.reserve(plan.size());
  const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
  check(s.device->CreateQuery(&query, &batch->fence),
        "FG endpoint staging fence");
  std::map<RigidKey,ComPtr<ID3D11Buffer>> cpuConstants;
  for(size_t i=0;i<cpuPages.pages.size();++i){
    auto bytes=cpuPages.materialize(i);
    auto allocation=s.reserve(bytes.size());
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=UINT(bytes.size());desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{bytes.data()};ComPtr<ID3D11Buffer> value;
    check(s.device->CreateBuffer(&desc,&data,&value),"FG immutable CPU history page");
    batch->constants.push_back(value);batch->constantAllocations.push_back(std::move(allocation));++batch->cpuRigidPages;
    for(const auto& [key,page]:cpuRigid)if(page==i)cpuConstants.emplace(key,value);
  }
  s.pending.push_back(batch);
  struct Work {
    State &state;
    Batch &batch;
    const std::vector<Planned> &plan;
    const std::map<RigidKey,ComPtr<ID3D11Buffer>>& cpuConstants;
    bool batchGeometry{};
  };
  Work work{s, *batch, plan,cpuConstants,batchGeometry};
  try {
    graph.read_snapshot_inputs(
        context,
        +[](void *data, ID3D11DeviceContext *immediate) {
          auto &work = *static_cast<Work *>(data);
          auto &s = work.state;
          auto &out = work.batch;
          if(work.batchGeometry)s.generator.begin_batch(immediate);
          struct Cancel{FgEndpointGeometry& generator;~Cancel(){generator.cancel_batch();}}cancel{s.generator};
          std::map<Bits, ComPtr<ID3D11Buffer>> models;
          std::map<PositionKey, Positions> positions;
          auto constants=work.cpuConstants;
          auto model = [&](const std::array<float, 16> &matrix) {
            const auto key = bits(matrix);
            auto found = models.find(key);
            if (found == models.end())
              found = models.emplace(key, s.model(matrix)).first;
            return found->second;
          };
          for (const auto &entry : work.plan) {
            const auto &draw = *entry.draw;
            const auto &geometry = *draw.snapshot.geometry;
            Object current = entry.current;
            if (draw.skinned) {
              auto found = positions.find(entry.position);
              if (found == positions.end()) {
                auto allocation = s.reserve(uint64_t(entry.fullCount) * 16);
                auto values = s.generator.positions(
                    immediate, geometry.vertices.Get(), geometry.stride,
                    std::get<2>(entry.position), entry.fullCount,
                    model(current.model).Get(), 0);
                Positions owned{values.buffer, 0, entry.fullCount,
                                std::move(allocation)};
                out.stagedPositions.push_back(owned);
                found =
                    positions.emplace(entry.position, std::move(owned)).first;
                ++out.positionDispatches;
              }
              current.positions = found->second;
              current.positions.offset = entry.offset;
              current.positions.available = entry.fullCount - entry.offset / 16;
            }
            if (auto known = out.current->objects.find(draw.object);
                known != out.current->objects.end()) {
              require(known->second.skinned == current.skinned &&
                          bits(known->second.model) == bits(current.model) &&
                          known->second.positions.buffer ==
                              current.positions.buffer &&
                          known->second.positions.offset ==
                              current.positions.offset,
                      "Inconsistent duplicate endpoint object");
            } else
              out.current->objects.emplace(draw.object, std::move(current));
            if (!out.motionValid)
              continue;
            FrameReplay::EndpointBinding binding;
            binding.operation = draw.snapshot.operation;
            if(!entry.older){
              binding.endpoint.invalid=true;
            }else if (draw.skinned) {
              binding.endpoint.previousWorld =
                  entry.older->positions.buffer.Get();
              binding.endpoint.previousOffset = entry.older->positions.offset;
              binding.endpoint.previousSlot = geometry.previousSlot;
            } else {
              auto found = constants.find(entry.rigid);
              if (found == constants.end()) {
                D3D11_BUFFER_DESC desc{};
                geometry.model->GetDesc(&desc);
                auto allocation = s.reserve(desc.ByteWidth);
                out.constantAllocations.push_back(allocation);
                auto value = s.generator.rigid_constants(
                    immediate, geometry.model.Get(), geometry.modelOffset,
                    model(entry.older->model).Get(), 0);
                out.constants.push_back(value);
                found = constants.emplace(entry.rigid, value).first;
                ++out.rigidDispatches;
              }
              binding.endpoint.rigidConstants = found->second.Get();
            }
            out.bindings.push_back(binding);
          }
          if(work.batchGeometry)s.generator.finish_batch(immediate);
        },
        &work);
  } catch (...) {
    context->End(batch->fence.Get());
    throw;
  }
  context->End(batch->fence.Get());
  return batch;
}
bool FgEndpointStore::apply(FrameReplay &graph,
                            const std::shared_ptr<Batch> &batch) {
  if (!batch || !batch->motionValid)
    return false;
  graph.set_motion_endpoints(batch->bindings, batch);
  return true;
}
bool FgEndpointStore::poll(ID3D11DeviceContext *context) {
  return state_->poll(context);
}
uint64_t FgEndpointStore::used_bytes() const {
  return state_->budget->used.load();
}
}
