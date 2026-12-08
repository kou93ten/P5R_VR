#include "src/frame_generation/fg_native_observer.h"
#include "src/renderer/shared/input_layout_declaration.h"
#include "src/renderer/shared/p5r_temporal_shaders.h"
#include "src/host/shader_capture.h"
#include <atomic>
#include <cstring>
#include <d3d11_1.h>
#include <mutex>
#include <tuple>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
constexpr GUID listGuid{0x5fae18c9,
                        0xe7d4,
                        0x4421,
                        {0x99, 0x80, 0x7b, 0x43, 0x93, 0xcb, 0x41, 0xe9}};
bool read_bytes(void *destination, const void *source, size_t bytes) noexcept {
  __try {
    memcpy(destination, source, bytes);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
std::shared_ptr<void> retain(IUnknown *value) {
  value->AddRef();
  return {value,
          [](void *object) { static_cast<IUnknown *>(object)->Release(); }};
}
void require(bool good, const char *why) {
  if (!good)
    throw std::runtime_error(why);
}
}
struct FgNativeObserver::State : std::enable_shared_from_this<State> {
  mutable std::recursive_mutex mutex;
  uint64_t budget{}, nextId{}, resourceBytes{}, shadowCapacityBytes{};
  Verify verify{};
  ContextId resolver{};
  Stats status;
  FgNativeHistory history;
  struct Object {
    uint64_t id{},lastSeen{};
    std::shared_ptr<void> lifetime;
    D3D11_BUFFER_DESC buffer{};
    ComPtr<ID3D11DeviceContext1> extended;
    bool extendedQueried{};
  };
  std::map<IUnknown *, Object> objects;

  struct Alias {Object* object{};std::shared_ptr<void> lifetime;};
  std::map<IUnknown*,Alias> aliases;
  struct Context {
    uint64_t id{}, ordinal{};
    bool recording{}, knownBoundary{};
  };
  std::map<std::pair<bool, uint64_t>, Context> contexts;
  struct Shadow {
    std::vector<unsigned char> bytes;
    const void *mapped{};
    bool known{}, unmapped{};
  };
  std::map<std::pair<uint64_t, uint64_t>, Shadow> shadows;
  std::set<std::pair<uint64_t, uint64_t>> pendingUnmaps;
  struct Geometry {
    uint64_t layout{};
    UINT stride{}, offset{}, previousSlot{}, previousStride{}, previousOffset{},
        topology{}, format{}, indexOffset{};
    DrawSnapshot::Kind kind{};
    UINT count{}, start{}, instances{}, startInstance{};
    INT base{};
    bool skinned{};
    auto operator<=>(const Geometry &) const = default;
  };
  std::map<Geometry, uint64_t> geometries;
  std::map<std::tuple<UINT, UINT, UINT>, uint64_t> ranges;
  struct Shader {
    bool world{};
  };
  std::map<uint64_t, Shader> shaders;
  struct Declaration {
    InputLayoutDeclaration value;
    bool valid{};
  };
  std::map<uint64_t, Declaration> declarations;
  struct Marker final : IUnknown {
    std::atomic<ULONG> refs{1};
    std::weak_ptr<State> owner;
    uint64_t id{};
    Marker(std::shared_ptr<State> state, uint64_t value)
        : owner(state), id(value) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
      if (!out)
        return E_POINTER;
      *out = nullptr;
      if (iid != IID_IUnknown)
        return E_NOINTERFACE;
      *out = this;
      AddRef();
      return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    Marker *retiredNext{};
    ULONG STDMETHODCALLTYPE Release() override {
      const auto value = --refs;
      if (!value) {
        if (auto state = owner.lock())
          state->retire(this);
        else
          delete this;
      }
      return value;
    }
  };
  std::atomic<Marker *> retired{};
  void retire(Marker *marker) noexcept {

    auto *head = retired.load(std::memory_order_relaxed);
    do {
      marker->retiredNext = head;
    } while (!retired.compare_exchange_weak(
        head, marker, std::memory_order_release, std::memory_order_relaxed));
  }
  void drain_retired() noexcept {
    auto *marker = retired.exchange(nullptr, std::memory_order_acq_rel);
    while (marker) {
      auto *next = marker->retiredNext;
      history.retire_list(marker->id);
      delete marker;
      marker = next;
    }
  }
  ~State() { drain_retired(); }
  State(uint64_t bytes, Verify proof, ContextId resolve)
      : budget(bytes), verify(proof ? proof : &p5r_temporal_world_shader),
        resolver(resolve), history(bytes / 2) {
    require(bytes >= 1024 * 1024, "FG native observer minimum byte budget");
  }
  template <class Fn> void run(Fn action) noexcept {
    std::lock_guard guard(mutex);
    if (status.fault)
      return;
    try {
      drain_retired();
      action();
      memory();
    } catch (const std::exception &error) {
      status.fault = true;
      status.reason = error.what();
    } catch (...) {
      status.fault = true;
      status.reason = "Native observer exception";
    }
  }
  void memory() {
    uint64_t total = resourceBytes + shadowCapacityBytes + history.estimated_bytes() +
                     objects.size() * (sizeof(Object) + 192) +
                     aliases.size() * (sizeof(Alias) + 128) +
                     contexts.size() * 192 + shadows.size() * 192 +
                     geometries.size() * (sizeof(Geometry) + 128) +
                     declarations.size() * (sizeof(Declaration) + 128) +
                     ranges.size() * 192 + shaders.size() * 192;
    status.estimatedBytes = total;
    require(total <= budget, "FG native observer byte budget exhausted");
  }
  uint64_t id() {
    require(nextId != UINT64_MAX, "FG native observer ID exhaustion");
    return ++nextId;
  }
  Object &object(IUnknown *input) {
    require(input != nullptr, "FG native object missing");
    if(auto found=aliases.find(input);found!=aliases.end()){
      found->second.object->lastSeen=status.frames;return *found->second.object;
    }
    ComPtr<IUnknown> identity;
    require(SUCCEEDED(input->QueryInterface(IID_PPV_ARGS(&identity))),
            "FG native COM identity");
    if (auto found = objects.find(identity.Get()); found != objects.end()){
      found->second.lastSeen=status.frames;aliases.emplace(input,Alias{&found->second,retain(input)});return found->second;
    }
    Object value;
    value.id = id();
    value.lastSeen=status.frames;
    value.lifetime = retain(identity.Get());
    ComPtr<ID3D11Buffer> buffer;
    if (SUCCEEDED(input->QueryInterface(IID_PPV_ARGS(&buffer)))) {
      buffer->GetDesc(&value.buffer);
      resourceBytes += value.buffer.ByteWidth;
    }
    auto [entry, _] = objects.emplace(identity.Get(), std::move(value));
    aliases.emplace(input,Alias{&entry->second,retain(input)});
    memory();
    return entry->second;
  }
  void prune_buffers(){

    std::set<uint64_t> mapped,retiring;
    for(const auto& [key,shadow]:shadows)if(shadow.mapped)mapped.insert(key.second);
    for(const auto& key:pendingUnmaps)mapped.insert(key.second);
    for(const auto& [_,value]:objects)
      if(value.buffer.ByteWidth&&value.lastSeen+1<status.frames&&value.lifetime.use_count()==1&&!mapped.contains(value.id))
        retiring.insert(value.id);
    if(retiring.empty())return;
    for(auto at=shadows.begin();at!=shadows.end();){
      if(retiring.contains(at->first.second)){
        shadowCapacityBytes-=at->second.bytes.capacity();at=shadows.erase(at);
      }else ++at;
    }
    std::erase_if(pendingUnmaps,[&](const auto& row){return retiring.contains(row.second);});
    std::erase_if(aliases,[&](const auto& row){return retiring.contains(row.second.object->id);});
    std::erase_if(objects,[&](const auto& row){if(!retiring.contains(row.second.id))return false;
      resourceBytes-=row.second.buffer.ByteWidth;return true;});
  }
  Context &context(ID3D11DeviceContext *c) {
    auto &obj = object(c);
    const auto resolved = resolver ? resolver(c) : 0;
    auto &value = contexts[{resolved != 0, resolved ? resolved : obj.id}];
    if (!value.id)
      value.id = id();
    if (c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED && !value.recording) {
      history.begin(value.id);
      if (!value.knownBoundary)
        history.unknown(value.id);
      value.recording = true;
      value.ordinal = 0;
    }
    return value;
  }
  FgNativeHistory::Resource resource(const Object &value) {
    return {value.id, value.lifetime};
  }
  void invalidate(uint64_t buffer) {
    for (auto &[key, value] : shadows)
      if (key.second == buffer) {
        value.known = false;
        value.mapped = nullptr;
      }
  }
  void write(ID3D11DeviceContext *c, ID3D11Resource *r,
             bool invalidateModel = true) {
    if (!r)
      return;
    D3D11_RESOURCE_DIMENSION type{};
    r->GetType(&type);
    if (type != D3D11_RESOURCE_DIMENSION_BUFFER)
      return;
    auto &value = object(r);
    auto &ctx = context(c);
    if (invalidateModel &&
        (value.buffer.BindFlags & D3D11_BIND_CONSTANT_BUFFER))
      invalidate(value.id);
    if (value.buffer.BindFlags &
        (D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER))
      ++status.geometryWrites;
    if (c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
      history.write(ctx.id, resource(value));
    else
      history.immediate_write(resource(value));
  }
  void unknown(ID3D11DeviceContext *c) {
    auto &ctx = context(c);
    if (c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
      history.unknown(ctx.id);
    else
      history.execute(0);
  }
  bool constant(ID3D11Resource *r) {
    if (!r)
      return false;
    D3D11_RESOURCE_DIMENSION type{};
    r->GetType(&type);
    return type == D3D11_RESOURCE_DIMENSION_BUFFER &&
           (object(r).buffer.BindFlags & D3D11_BIND_CONSTANT_BUFFER);
  }
  Shadow &shadow(ID3D11DeviceContext *c, ID3D11Resource *r) {
    auto &value = object(r);
    require(value.buffer.ByteWidth && value.buffer.ByteWidth <= 65536,
            "FG native constant range");
    auto &result = shadows[{context(c).id, value.id}];
    if (result.bytes.size() != value.buffer.ByteWidth) {
      const auto previousCapacity=result.bytes.capacity();
      result.bytes.resize(value.buffer.ByteWidth);

      shadowCapacityBytes+=result.bytes.capacity()-previousCapacity;
      memory();
    }
    return result;
  }
  void uav_write(ID3D11DeviceContext *c, ID3D11UnorderedAccessView *view) {
    if (view) {
      ComPtr<ID3D11Resource> value;
      view->GetResource(&value);
      write(c, value.Get());
    }
  }
  void draw(ID3D11DeviceContext *c, DrawSnapshot::Args args) {
    if (!args.count || !args.instances)
      return;
    auto &ctx = context(c);
    const auto ordinal = ++ctx.ordinal;
    ++status.draws;
    ComPtr<ID3D11VertexShader> vertex;
    c->VSGetShader(&vertex, nullptr, nullptr);
    if (vertex) {
      const auto shaderId = object(vertex.Get()).id;
      auto found = shaders.find(shaderId);
      if (found == shaders.end()) {
        Shader value;
        UINT size{};
        const auto queried =
            vertex->GetPrivateData(shaderBytecodeGuid, &size, nullptr);
        if ((SUCCEEDED(queried) || queried == DXGI_ERROR_MORE_DATA) && size &&
            size <= 16 * 1024 * 1024) {
          std::vector<unsigned char> code(size);
          if (SUCCEEDED(vertex->GetPrivateData(shaderBytecodeGuid, &size,
                                               code.data())))
            value.world = verify(code);
        }
        found = shaders.emplace(shaderId, value).first;
      }
      if (found->second.world) {
        if (c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
          world(c, ctx, ordinal, args);
        else
          unknown(c);
      }
    }

    ID3D11Buffer *output[4]{};
    c->SOGetTargets(4, output);
    for (auto *buffer : output)
      if (buffer) {
        ComPtr<ID3D11Buffer> owner;
        owner.Attach(buffer);
        write(c, buffer);
      }
    ID3D11UnorderedAccessView *views[8]{};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 8,
                                                 views);
    for (auto *view : views)
      if (view) {
        ComPtr<ID3D11UnorderedAccessView> owner;
        owner.Attach(view);
        uav_write(c, view);
      }
  }
  void world(ID3D11DeviceContext *c, Context &ctx, uint64_t ordinal,
             DrawSnapshot::Args args) {
    ++status.worldDraws;
    ComPtr<ID3D11InputLayout> layout;
    c->IAGetInputLayout(&layout);
    if (!layout) {
      ++status.missingDeclarations;
      unknown(c);
      return;
    }
    const auto layoutId = object(layout.Get()).id;
    auto known = declarations.find(layoutId);
    if (known == declarations.end()) {
      Declaration entry;
      UINT bytes = sizeof(entry.value);
      entry.valid = SUCCEEDED(layout->GetPrivateData(inputLayoutDeclarationGuid,
                                                     &bytes, &entry.value)) &&
                    bytes == sizeof(entry.value) &&
                    entry.value.magic == InputLayoutDeclaration{}.magic &&
                    entry.value.complete && entry.value.runtimeEntry == 1 &&
                    entry.value.count <= entry.value.elements.size();
      known = declarations.emplace(layoutId, entry).first;
    }
    const InputLayoutDeclaration::Element *position{}, *previous{};
    if (known->second.valid)
      for (UINT i = 0; i < known->second.value.count; ++i) {
        const auto &element = known->second.value.elements[i];
        if (!_stricmp(element.semantic.data(), "POSITION") &&
            !element.semanticIndex)
          position = &element;
        if (!_stricmp(element.semantic.data(), "TEXCOORD") &&
            element.semanticIndex == 10)
          previous = &element;
      }
    auto valid = [](const auto *e) {
      return e && e->format == DXGI_FORMAT_R32G32B32_FLOAT && e->slot < 32 &&
             e->classification == D3D11_INPUT_PER_VERTEX_DATA && !e->step;
    };
    if (!valid(position) || (previous && !valid(previous))) {
      ++status.missingDeclarations;
      unknown(c);
      return;
    }
    FgNativeHistory::Draw draw;
    draw.drawOrdinal = ordinal;
    draw.skinned = previous != nullptr;
    Geometry geometry;
    geometry.layout = layoutId;
    geometry.kind = args.kind;
    geometry.count = args.count;
    geometry.start = args.start;
    geometry.instances = args.instances;
    geometry.startInstance = args.startInstance;
    geometry.base = args.baseVertex;
    geometry.skinned = draw.skinned;
    ComPtr<ID3D11Buffer> vb, ib, cb, old;
    c->IAGetVertexBuffers(position->slot, 1, &vb, &geometry.stride,
                          &geometry.offset);
    geometry.offset += position->offset;
    DXGI_FORMAT indexFormat{};
    c->IAGetIndexBuffer(&ib, &indexFormat, &geometry.indexOffset);
    geometry.format = UINT(indexFormat);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    c->IAGetPrimitiveTopology(&topology);
    geometry.topology = UINT(topology);
    UINT first{}, count{};
    auto& contextObject=object(c);
    if(!contextObject.extendedQueried){c->QueryInterface(IID_PPV_ARGS(&contextObject.extended));contextObject.extendedQueried=true;}
    if (contextObject.extended)
      contextObject.extended->VSGetConstantBuffers1(1, 1, &cb, &first, &count);
    else
      c->VSGetConstantBuffers(1, 1, &cb);
    if (!vb || !cb) {
      ++status.missingModels;
      unknown(c);
      return;
    }
    const auto matrix = shadows.find({ctx.id, object(cb.Get()).id});
    const uint64_t offset = uint64_t(first) * 16;
    if (matrix == shadows.end() || !matrix->second.known ||
        offset + 128 > matrix->second.bytes.size() || (count && count < 8)) {
      ++status.missingModels;
      unknown(c);
      return;
    }
    ++status.knownModels;
    memcpy(draw.current.data(), matrix->second.bytes.data() + offset, 64);
    memcpy(draw.nativePrevious.data(),
           matrix->second.bytes.data() + offset + 64, 64);
    draw.vertices = resource(object(vb.Get()));
    if (ib)
      draw.indices = resource(object(ib.Get()));
    if (previous) {
      geometry.previousSlot = previous->slot;
      c->IAGetVertexBuffers(previous->slot, 1, &old, &geometry.previousStride,
                            &geometry.previousOffset);
      geometry.previousOffset += previous->offset;

      FgObjectHistory::Matrix identity{};
      identity[0] = identity[5] = identity[10] = identity[15] = 1;
      draw.worldStreamVerified = old && draw.current == identity;
      if (old)
        draw.previousWorld = resource(object(old.Get()));
      auto range = [&](UINT stride, UINT offset, UINT slot) {
        auto [found, inserted] = ranges.try_emplace({stride, offset, slot}, 0);
        if (inserted)
          found->second = id();
        return found->second;
      };

      draw.currentStreamRange = range(geometry.stride, geometry.offset, 0);
      draw.previousStreamRange =
          range(geometry.previousStride, geometry.previousOffset, 0);
    }
    auto [found, inserted] = geometries.try_emplace(geometry, 0);
    if (inserted)
      found->second = id();
    draw.geometry[0] = found->second;
    history.draw(ctx.id, std::move(draw));
  }
};
FgNativeObserver::FgNativeObserver(uint64_t budget, Verify verify,
                                   ContextId resolver)
    : state_(std::make_shared<State>(budget, verify, resolver)) {}
FgNativeObserver::~FgNativeObserver() = default;
void FgNativeObserver::draw(ID3D11DeviceContext *c,
                            DrawSnapshot::Args args) noexcept {
  state_->run([&] { state_->draw(c, args); });
}
void FgNativeObserver::gpu_write(ID3D11DeviceContext *c,
                                 ID3D11Resource *r) noexcept {
  state_->run([&] { state_->write(c, r); });
}
void FgNativeObserver::copy(ID3D11DeviceContext *c, ID3D11Resource *destination,
                            ID3D11Resource *source) noexcept {
  state_->run([&] {
    D3D11_RESOURCE_DIMENSION targetType{}, sourceType{};
    if (destination)
      destination->GetType(&targetType);
    if (source)
      source->GetType(&sourceType);
    if (targetType != D3D11_RESOURCE_DIMENSION_BUFFER)
      return;
    if (sourceType != D3D11_RESOURCE_DIMENSION_BUFFER) {
      state_->write(c, destination);
      return;
    }
    auto &target = state_->object(destination);
    auto &input = state_->object(source);
    auto &ctx = state_->context(c);
    if (target.buffer.ByteWidth != input.buffer.ByteWidth) {
      state_->write(c, destination);
      return;
    }
    state_->invalidate(target.id);
    if (target.buffer.BindFlags &
        (D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER))
      ++state_->status.geometryWrites;
    ++state_->status.fullBufferCopies;
    if (c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
      state_->history.copy(ctx.id, state_->resource(target),
                           state_->resource(input));
    else
      state_->history.immediate_copy(state_->resource(target),
                                     state_->resource(input));
  });
}
void FgNativeObserver::copy_region(ID3D11DeviceContext *c,
                                   ID3D11Resource *destination, UINT sub,
                                   UINT x, UINT y, UINT z,
                                   ID3D11Resource *source, UINT sourceSub,
                                   const D3D11_BOX *box) noexcept {
  state_->run([&] {
    D3D11_RESOURCE_DIMENSION type{};
    if (source)
      source->GetType(&type);
    if (!sub && !sourceSub && !x && !y && !z &&
        type == D3D11_RESOURCE_DIMENSION_BUFFER) {
      const auto width = state_->object(source).buffer.ByteWidth;
      if (!box || (!box->left && !box->top && !box->front &&
                   box->right == width && box->bottom == 1 && box->back == 1)) {
        copy(c, destination, source);
        return;
      }
    }
    state_->write(c, destination);
  });
}
void FgNativeObserver::update(ID3D11DeviceContext *c, ID3D11Resource *r,
                              UINT sub, const D3D11_BOX *box,
                              const void *data) noexcept {
  state_->run([&] {
    state_->write(c, r);
    if (!sub && state_->constant(r)) {
      auto &shadow = state_->shadow(c, r);
      shadow.mapped = nullptr;
      shadow.known = !box && data &&
                     read_bytes(shadow.bytes.data(), data, shadow.bytes.size());
    }
  });
}
void FgNativeObserver::mapped(ID3D11DeviceContext *c, ID3D11Resource *r,
                              UINT sub, D3D11_MAP type,
                              const D3D11_MAPPED_SUBRESOURCE *data,
                              HRESULT hr) noexcept {
  state_->run([&] {
    if (!sub && state_->constant(r)) {
      auto &shadow = state_->shadow(c, r);
      shadow.known = false;
      shadow.unmapped = false;
      shadow.mapped = nullptr;
      if (SUCCEEDED(hr) && data &&
          (type == D3D11_MAP_WRITE || type == D3D11_MAP_WRITE_DISCARD ||
           type == D3D11_MAP_WRITE_NO_OVERWRITE))
        shadow.mapped = data->pData;
    }
  });
}
void FgNativeObserver::before_unmap(ID3D11DeviceContext *c, ID3D11Resource *r,
                                    UINT sub) noexcept {
  state_->run([&] {
    state_->write(c, r, false);
    D3D11_RESOURCE_DIMENSION type{};
    if (r)
      r->GetType(&type);
    if (type == D3D11_RESOURCE_DIMENSION_BUFFER)
      state_->pendingUnmaps.insert(
          {state_->context(c).id, state_->object(r).id});
    if (!sub && state_->constant(r)) {
      auto &shadow = state_->shadow(c, r);
      shadow.known =
          shadow.mapped &&
          read_bytes(shadow.bytes.data(), shadow.mapped, shadow.bytes.size());
      shadow.mapped = nullptr;
      shadow.unmapped = true;
    }
  });
}
void FgNativeObserver::committed_write(ID3D11DeviceContext *c,
                                       ID3D11Resource *r) noexcept {
  state_->run([&] {
    D3D11_RESOURCE_DIMENSION type{};
    if (r)
      r->GetType(&type);
    if (type == D3D11_RESOURCE_DIMENSION_BUFFER &&
        state_->pendingUnmaps.erase(
            {state_->context(c).id, state_->object(r).id}))
      return;
    state_->write(c, r);
  });
}
void FgNativeObserver::dispatch(ID3D11DeviceContext *c) noexcept {
  state_->run([&] {
    ID3D11UnorderedAccessView *views[8]{};
    c->CSGetUnorderedAccessViews(0, 8, views);
    for (auto *view : views)
      if (view) {
        ComPtr<ID3D11UnorderedAccessView> owner;
        owner.Attach(view);
        state_->uav_write(c, view);
      }
  });
}
void FgNativeObserver::clear(ID3D11DeviceContext *c,
                             ID3D11UnorderedAccessView *view) noexcept {
  state_->run([&] { state_->uav_write(c, view); });
}
void FgNativeObserver::unknown(ID3D11DeviceContext *c) noexcept {
  state_->run([&] { state_->unknown(c); });
}
void FgNativeObserver::finish(ID3D11DeviceContext *c, ID3D11CommandList *list,
                              HRESULT result) noexcept {
  state_->run([&] {
    auto &ctx = state_->context(c);
    if (c->GetType() != D3D11_DEVICE_CONTEXT_DEFERRED)
      return;
    if (FAILED(result) || !list) {
      state_->history.discard(ctx.id);
      ctx.recording = false;
      return;
    }
    const auto id = state_->id();
    auto marker = new State::Marker(state_, id);
    const auto attached = list->SetPrivateDataInterface(listGuid, marker);
    marker->Release();
    require(SUCCEEDED(attached), "FG native list lifetime marker");
    state_->history.finish(ctx.id, id, std::make_shared<uint64_t>(id));
    ctx.recording = false;
    ctx.knownBoundary = true;
    ++state_->status.lists;
    for (auto &[key, shadow] : state_->shadows)
      if (key.first == ctx.id) {
        shadow.known = false;
        shadow.mapped = nullptr;
      }
  });
}
FgNativeObserver::Execution FgNativeObserver::execute(ID3D11DeviceContext *c,
                               ID3D11CommandList *list) noexcept {
  Execution observed;
  state_->run([&] {
    require(c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE,
            "FG native execution context");
    State::Marker *raw{};
    UINT bytes = sizeof(raw);
    ComPtr<IUnknown> marker;
    const auto result =
        list ? list->GetPrivateData(listGuid, &bytes, &raw) : E_INVALIDARG;
    marker.Attach(raw);
    uint64_t id{};
    if (SUCCEEDED(result) && bytes == sizeof(raw) && raw)
      if (auto owner = raw->owner.lock(); owner == state_)
        id = raw->id;
    state_->history.execute(id);observed={state_->history.execution_serial(),id};
    ++state_->status.executions;
  });return observed;
}
FgNativeHistory::Frame FgNativeObserver::present(uint64_t sequence,
                                                 uint64_t epoch) noexcept {
  FgNativeHistory::Frame result;
  state_->run([&] {
    result = state_->history.present(sequence, epoch);
    ++state_->status.frames;
    state_->prune_buffers();
    if (result.complete)
      ++state_->status.completeFrames;
    else
      ++state_->status.incompleteFrames;
    for (const auto &draw : result.draws)
      if (draw.match.continued) {
        if (draw.input.skinned)
          ++state_->status.skinContinued;
        else
          ++state_->status.rigidContinued;
      } else if (draw.match.object)
        ++state_->status.freshObjects;
  });
  return result;
}
FgNativeObserver::Stats FgNativeObserver::stats() const {
  std::lock_guard guard(state_->mutex);
  state_->drain_retired();
  state_->memory();
  return state_->status;
}
}
