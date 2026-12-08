#pragma once
#include <d3d11.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include "src/host/feature_api.h"
namespace p5rvr {

class GpuService {
public:
    class ClientScope {
    public: ClientScope(GpuService*,uint64_t);~ClientScope();
    private:GpuService* previous_{};uint64_t generation_{};
    };
    using Poll=HRESULT(*)(ID3D11DeviceContext*,ID3D11Query*,BOOL*);
    explicit GpuService(Poll=nullptr);
    ~GpuService();
    GpuService(const GpuService&)=delete;GpuService& operator=(const GpuService&)=delete;
    features::v2::PrivateGpu api();
    bool queue(const features::v2::ProbeClear&);
    features::v2::GpuStatus status()const;
    bool needs_pump()const;
    void retire(uint64_t generation);
    void request_drain();
    bool pump(ID3D11Device*,ID3D11DeviceContext*,bool allowSubmit=true);
    ID3D11Texture2D* test_target()const;
private:
    struct State;std::unique_ptr<State> state_;
    struct Work {uint64_t generation{};std::array<float,4> color{};};
    mutable std::mutex lock_;std::array<Work,16> queue_{};size_t count_{};
    std::atomic<uint64_t> submitted_{},completed_{},lastGeneration_{};
    std::atomic<uint32_t> pending_{},draining_{},drained_{},fault_{};
    Poll poll_{};
};
}
