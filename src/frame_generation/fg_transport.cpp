#include "src/frame_generation/fg_transport.h"
#include "src/frame_generation/frame_generation_resource_error.h"
#include "src/renderer/shared/device_identity_cache.h"
#include <d3d11_4.h>
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace p5rvr {
namespace {
void check(HRESULT hr, const char *label) {
  if (FAILED(hr)) {
    std::ostringstream s;
    s << label << " HRESULT 0x" << std::hex << uint32_t(hr);
    if(hr==E_OUTOFMEMORY)throw FrameGenerationResourceUnavailable(s.str());
    throw std::runtime_error(s.str());
  }
}
void require(bool ok, const char *label) {
  if (!ok)
    throw std::runtime_error(label);
}
void transition(ID3D12GraphicsCommandList *commands, ID3D12Resource *resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
  if (before == after)
    return;
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before,
                  after};
  commands->ResourceBarrier(1, &b);
}
}
struct FgTransport::State {
  struct Channel {
    Surface spec;
    ComPtr<ID3D11Texture2D> shared11;
    ComPtr<ID3D12Resource> shared12, private12;
  };
  ComPtr<ID3D11Device> device11;
  DeviceIdentityCache identities;
  ComPtr<ID3D11DeviceContext> context11;
  ComPtr<ID3D11DeviceContext4> context4;
  ComPtr<ID3D11Fence> fence11;
  ComPtr<ID3D12Fence> producer11;
  ComPtr<ID3D11Fence> consumer12;
  uint64_t value11{};
  ComPtr<ID3D12Device> device12;
  ComPtr<ID3D12CommandQueue> queue;
  ComPtr<ID3D12CommandAllocator> allocator;
  ComPtr<ID3D12GraphicsCommandList> commands;
  ComPtr<ID3D12Fence> fence12;
  uint64_t value12{};
  std::vector<Channel> channels;
  std::vector<ComPtr<ID3D11Texture2D>> retained;
  DWORD owner{GetCurrentThreadId()};
  bool poisoned{}, pending11{}, pending12{}, gpuChain{}, directShared{}, transaction{}, downloadPending{};
  ULONGLONG downloadStarted{};
  HANDLE completion{};
  ~State(){if(completion)CloseHandle(completion);}
  void own() {
    require(owner == GetCurrentThreadId(), "FG transport thread ownership");
    require(!poisoned, "FG transport has a terminal fault");
  }
  void complete11() {
    pending11 = true;
    check(context4->Signal(fence11.Get(), ++value11), "FG DX11 signal");
    context11->Flush();
    if(fence11->GetCompletedValue()<value11){
      ResetEvent(completion);check(fence11->SetEventOnCompletion(value11,completion),"FG DX11 fence event");
      if(WaitForSingleObject(completion,500)!=WAIT_OBJECT_0){
        poisoned=true;throw std::runtime_error("FG DX11 completion timeout/device loss; transport disabled");
      }
    }
    if (fence11->GetCompletedValue() == UINT64_MAX) {
      poisoned = true;
      throw std::runtime_error("FG DX11 device removed");
    }
    pending11 = false;
    retained.clear();
  }
  void complete12(UINT timeout) {
    pending12 = true;
    check(commands->Close(), "FG DX12 close");
    ID3D12CommandList *lists[]{commands.Get()};
    queue->ExecuteCommandLists(1, lists);
    check(queue->Signal(fence12.Get(), ++value12), "FG DX12 signal");
    if(fence12->GetCompletedValue()<value12){
      ResetEvent(completion);check(fence12->SetEventOnCompletion(value12,completion),"FG DX12 fence event");
      if(WaitForSingleObject(completion,timeout)!=WAIT_OBJECT_0){
        poisoned=true;throw std::runtime_error("FG DX12 completion timeout/device loss; transport disabled");
      }
    }
    if (fence12->GetCompletedValue() == UINT64_MAX) {
      poisoned = true;
      throw std::runtime_error("FG DX12 device removed");
    }
    pending12 = false;
    check(allocator->Reset(), "FG allocator reset");
    check(commands->Reset(allocator.Get(), nullptr), "FG command list reset");
  }
  void validate(ID3D11Texture2D *image, const Surface &expected) {
    require(image != nullptr, "FG transport null image");
    ComPtr<ID3D11Device> actual;
    image->GetDevice(&actual);
    require(identities.same(actual.Get(),device11.Get()), "FG transport source device mismatch");
    D3D11_TEXTURE2D_DESC d{};
    image->GetDesc(&d);
    require(d.Width == expected.width && d.Height == expected.height &&
                d.Format == expected.format && d.MipLevels == 1 &&
                d.ArraySize == 1 && d.SampleDesc.Count == 1,
            "FG transport source shape/format mismatch");
  }
};
FgTransport::FgTransport(ID3D11Device *device,
                         std::span<const Surface> surfaces, bool debug,
                         bool gpuChain, bool directShared)
    : state_(std::make_unique<State>()) {
  auto &s = *state_;
  s.completion=CreateEventW(nullptr,FALSE,FALSE,nullptr);
  require(s.completion!=nullptr,"FG completion event");
  s.gpuChain = gpuChain;
  require(!directShared || gpuChain, "FG direct sharing requires GPU fence chain");
  s.directShared = directShared;
  require(device != nullptr, "FG transport device");
  s.device11 = device;
  device->GetImmediateContext(&s.context11);
  check(s.context11.As(&s.context4), "FG DX11.4 context");
  ComPtr<ID3D11Device5> device5;
  check(device->QueryInterface(IID_PPV_ARGS(&device5)), "FG DX11.5 device");
  check(device5->CreateFence(
            0, gpuChain ? D3D11_FENCE_FLAG_SHARED : D3D11_FENCE_FLAG_NONE,
            IID_PPV_ARGS(&s.fence11)),
        "FG DX11 fence");
  ComPtr<IDXGIDevice> dxgi;
  check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "FG DXGI device");
  ComPtr<IDXGIAdapter> adapter;
  check(dxgi->GetAdapter(&adapter), "FG source adapter");
  if (debug) {
    ComPtr<ID3D12Debug> layer;
    check(D3D12GetDebugInterface(IID_PPV_ARGS(&layer)), "FG DX12 debug layer");
    layer->EnableDebugLayer();
  }
  check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                          IID_PPV_ARGS(&s.device12)),
        "FG same-adapter DX12 device");
  D3D12_COMMAND_QUEUE_DESC queue{};
  check(s.device12->CreateCommandQueue(&queue, IID_PPV_ARGS(&s.queue)),
        "FG queue");
  check(s.device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                           IID_PPV_ARGS(&s.allocator)),
        "FG allocator");
  check(s.device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                      s.allocator.Get(), nullptr,
                                      IID_PPV_ARGS(&s.commands)),
        "FG command list");
  check(s.device12->CreateFence(
            0, gpuChain ? D3D12_FENCE_FLAG_SHARED : D3D12_FENCE_FLAG_NONE,
            IID_PPV_ARGS(&s.fence12)),
        "FG DX12 fence");
  if (gpuChain) {
    HANDLE handle = nullptr;
    check(s.fence11->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &handle),
          "FG producer fence handle");
    auto r = s.device12->OpenSharedHandle(handle, IID_PPV_ARGS(&s.producer11));
    CloseHandle(handle);
    check(r, "FG DX12 producer fence");
    handle = nullptr;
    check(s.device12->CreateSharedHandle(s.fence12.Get(), nullptr, GENERIC_ALL,
                                         nullptr, &handle),
          "FG consumer fence handle");
    r = device5->OpenSharedFence(handle, IID_PPV_ARGS(&s.consumer12));
    CloseHandle(handle);
    check(r, "FG DX11 consumer fence");
  }
  configure_surfaces(surfaces);
}
void FgTransport::configure_surfaces(std::span<const Surface> surfaces) {
  auto &s = *state_;
  s.own();
  require(s.channels.empty() && !s.pending11 && !s.pending12,
          "FG surfaces already configured or in use");
  auto *device = s.device11.Get();
  for (const auto &spec : surfaces) {
    require(spec.width && spec.height, "FG surface dimensions");
    require(spec.format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                spec.format == DXGI_FORMAT_R32_FLOAT ||
                spec.format == DXGI_FORMAT_R16G16_FLOAT,
            "FG shareable surface format");
    State::Channel c;
    c.spec = spec;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = spec.width;
    desc.Height = spec.height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = spec.format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if(s.directShared)desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags =
        D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    check(device->CreateTexture2D(&desc, nullptr, &c.shared11),
          "FG shared texture");
    ComPtr<IDXGIResource1> shared;
    check(c.shared11.As(&shared), "FG shared DXGI texture");
    HANDLE handle = nullptr;
    check(shared->CreateSharedHandle(
              nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
              nullptr, &handle),
          "FG texture NT handle");
    const auto opened =
        s.device12->OpenSharedHandle(handle, IID_PPV_ARGS(&c.shared12));
    CloseHandle(handle);
    check(opened, "FG shared DX12 texture");
    if(s.directShared){
      require((c.shared12->GetDesc().Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)!=0,
              "FG direct shared image missing UAV capability");
      c.private12=c.shared12;
      s.channels.push_back(std::move(c));
      continue;
    }
    auto native = c.shared12->GetDesc();
    native.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    check(s.device12->CreateCommittedResource(
              &heap, D3D12_HEAP_FLAG_NONE, &native,
              spec.output ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                          : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
              nullptr, IID_PPV_ARGS(&c.private12)),
          "FG private DX12 texture");
    s.channels.push_back(std::move(c));
  }
}
FgTransport::~FgTransport() {
  if (state_ && (state_->pending11 || state_->pending12))
    state_.release();
}
ID3D12Device *FgTransport::device12() const { return state_->device12.Get(); }
ID3D12GraphicsCommandList *FgTransport::commands12() const {
  require(!state_->downloadPending,"FG commands still in flight");
  return state_->commands.Get();
}
ID3D12Resource *FgTransport::private_image(UINT index) const {
  require(index < state_->channels.size(), "FG transport surface index");
  return state_->channels[index].private12.Get();
}
ID3D11Texture2D *FgTransport::shared_image11(UINT index) const {
  require(index < state_->channels.size(), "FG transport surface index");
  return state_->directShared ? state_->channels[index].shared11.Get() : nullptr;
}
bool FgTransport::faulted() const { return state_->poisoned; }
uint64_t FgTransport::timestamp_frequency() const {
  state_->own();
  UINT64 frequency{};
  check(state_->queue->GetTimestampFrequency(&frequency), "FG timestamp frequency");
  return frequency;
}
void FgTransport::submit(UINT timeout) {
  state_->own();
  if(state_->downloadPending){poll_download(true);return;}
  state_->complete12(timeout);
  if (state_->transaction && state_->gpuChain) {
    state_->pending11 = false;
    state_->retained.clear();
    state_->transaction = false;
  }
}
void FgTransport::upload(std::span<ID3D11Texture2D *const> sources) {
  auto &s = *state_;
  s.own();
  require(!s.transaction, "FG transport already has pending inputs");
  size_t count = 0;
  for (auto &c : s.channels)
    if (!c.spec.output)
      ++count;
  require(sources.size() == count, "FG upload surface count");
  size_t index = 0;
  for (auto &c : s.channels)
    if (!c.spec.output)
      s.validate(sources[index++], c.spec);
  index = 0;
  s.pending11 = true;
  for (auto &c : s.channels)
    if (!c.spec.output) {
      auto *src = sources[index++];
      s.validate(src, c.spec);
      s.retained.emplace_back(src);
      if(c.shared11.Get()!=src)s.context11->CopyResource(c.shared11.Get(), src);
    }
  if (s.gpuChain) {
    check(s.context4->Signal(s.fence11.Get(), ++s.value11),
          "FG producer signal");
    s.context11->Flush();
    s.pending12 = true;
    check(s.queue->Wait(s.producer11.Get(), s.value11),
          "FG submitted producer wait");
  } else
    s.complete11();
  for (auto &c : s.channels)
    if (!c.spec.output) {
      if(s.directShared){
        transition(s.commands.Get(),c.shared12.Get(),D3D12_RESOURCE_STATE_COMMON,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        continue;
      }
      transition(s.commands.Get(), c.shared12.Get(),
                 D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
      transition(s.commands.Get(), c.private12.Get(),
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                 D3D12_RESOURCE_STATE_COPY_DEST);
      s.commands->CopyResource(c.private12.Get(), c.shared12.Get());
      transition(s.commands.Get(), c.private12.Get(),
                 D3D12_RESOURCE_STATE_COPY_DEST,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
      transition(s.commands.Get(), c.shared12.Get(),
                 D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    }
  if(s.directShared)for(auto& c:s.channels)if(c.spec.output)
    transition(s.commands.Get(),c.shared12.Get(),D3D12_RESOURCE_STATE_COMMON,
               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  if (!s.gpuChain)
    s.complete12(500);
  s.transaction = true;
}
void FgTransport::download(std::span<ID3D11Texture2D *const> destinations) {
  download_async(destinations);
  require(poll_download(true),"FG download completion");
}
void FgTransport::download_async(std::span<ID3D11Texture2D *const> destinations) {
  auto &s = *state_;
  s.own();
  require(s.transaction&&!s.downloadPending,"FG download transaction state");
  size_t count = 0;
  for (auto &c : s.channels)
    if (c.spec.output)
      ++count;
  require(destinations.size() == count, "FG download surface count");
  size_t index = 0;
  for (auto &c : s.channels)
    if (c.spec.output)
      s.validate(destinations[index++], c.spec);
  index = 0;
  for (auto &c : s.channels)
    if (c.spec.output) {
      s.validate(destinations[index++], c.spec);
      if(s.directShared){
        transition(s.commands.Get(),c.shared12.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_COMMON);
        continue;
      }
      transition(s.commands.Get(), c.private12.Get(),
                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_COPY_SOURCE);
      transition(s.commands.Get(), c.shared12.Get(),
                 D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
      s.commands->CopyResource(c.shared12.Get(), c.private12.Get());
      transition(s.commands.Get(), c.private12.Get(),
                 D3D12_RESOURCE_STATE_COPY_SOURCE,
                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
      transition(s.commands.Get(), c.shared12.Get(),
                 D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    }
  if(s.directShared)for(auto& c:s.channels)if(!c.spec.output)
    transition(s.commands.Get(),c.shared12.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
               D3D12_RESOURCE_STATE_COMMON);
  if (s.gpuChain) {
    s.pending12 = true;
    check(s.commands->Close(), "FG chain close");
    ID3D12CommandList *lists[]{s.commands.Get()};
    s.queue->ExecuteCommandLists(1, lists);
    check(s.queue->Signal(s.fence12.Get(), ++s.value12), "FG consumer signal");
    check(s.context4->Wait(s.consumer12.Get(), s.value12),
          "FG submitted consumer wait");
  } else
    s.complete12(500);
  index = 0;
  for (auto &c : s.channels)
    if (c.spec.output) {
      auto *dst = destinations[index++];
      s.retained.emplace_back(dst);
      if(dst!=c.shared11.Get())s.context11->CopyResource(dst, c.shared11.Get());
    }
  s.pending11=true;
  check(s.context4->Signal(s.fence11.Get(),++s.value11),"FG asynchronous tail signal");
  s.context11->Flush();
  s.downloadStarted=GetTickCount64();s.downloadPending=true;
}
bool FgTransport::poll_download(bool wait){
  auto& s=*state_;s.own();
  require(s.downloadPending,"FG download poll without pending transaction");
  auto completed=s.fence11->GetCompletedValue();
  if(completed==UINT64_MAX){s.poisoned=true;throw std::runtime_error("FG DX11 device removed");}
  if(completed<s.value11){
    if(!wait&&GetTickCount64()-s.downloadStarted<500)return false;
    ResetEvent(s.completion);check(s.fence11->SetEventOnCompletion(s.value11,s.completion),"FG async completion event");
    const DWORD timeout=wait?500:0;
    if(WaitForSingleObject(s.completion,timeout)!=WAIT_OBJECT_0){s.poisoned=true;throw std::runtime_error("FG asynchronous completion timeout/device loss");}
    completed=s.fence11->GetCompletedValue();
    if(completed==UINT64_MAX||completed<s.value11){s.poisoned=true;throw std::runtime_error("FG asynchronous fence completion invalid");}
  }
  s.pending11=false;s.retained.clear();
  if (s.gpuChain) {
    require(s.fence12->GetCompletedValue() != UINT64_MAX &&
                s.fence12->GetCompletedValue() >= s.value12,
            "FG chain tail did not cover DX12 completion");
    s.pending12 = false;
    check(s.allocator->Reset(), "FG chain allocator reset");
    check(s.commands->Reset(s.allocator.Get(), nullptr),
          "FG chain command reset");
  }
  s.transaction = false;
  s.downloadPending=false;
  return true;
}
void FgTransport::validate_debug_messages() {
  auto &s = *state_;
  s.own();
  ComPtr<ID3D11InfoQueue> q11;
  if (SUCCEEDED(s.device11.As(&q11))) {
    for (UINT64 i = 0; i < q11->GetNumStoredMessages(); ++i) {
      SIZE_T bytes = 0;
      q11->GetMessage(i, nullptr, &bytes);
      std::vector<char> storage(bytes);
      auto *m = reinterpret_cast<D3D11_MESSAGE *>(storage.data());
      check(q11->GetMessage(i, m, &bytes), "FG DX11 debug message");
      if (m->Severity <= D3D11_MESSAGE_SEVERITY_ERROR)
        throw std::runtime_error(m->pDescription);
    }
    q11->ClearStoredMessages();
  }
  ComPtr<ID3D12InfoQueue> q12;
  if (SUCCEEDED(s.device12.As(&q12))) {
    for (UINT64 i = 0; i < q12->GetNumStoredMessages(); ++i) {
      SIZE_T bytes = 0;
      q12->GetMessage(i, nullptr, &bytes);
      std::vector<char> storage(bytes);
      auto *m = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
      check(q12->GetMessage(i, m, &bytes), "FG DX12 debug message");
      if (m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        throw std::runtime_error(m->pDescription);
    }
    q12->ClearStoredMessages();
  }
}
}
