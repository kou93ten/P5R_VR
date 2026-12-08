#pragma once
#include "src/host/feature_api.h"
#include <filesystem>
#include <mutex>
#include <shared_mutex>
namespace p5rvr {
class GpuService;
enum class FeatureResult {Loaded,Stopped,Missing,CopyFailed,LoadFailed,InvalidAbi,CreateFailed,Busy,RestartRequired};
const char* feature_result_name(FeatureResult);
class FeatureHost {
public:
    explicit FeatureHost(features::HostApi api,features::v2::QueryService query=nullptr,GpuService* gpu=nullptr):hostApi_(api),hostApi2_{sizeof(hostApi2_),features::v2::abiVersion,api.log,query},gpu_(gpu){}
    ~FeatureHost();
    FeatureHost(const FeatureHost&)=delete;FeatureHost& operator=(const FeatureHost&)=delete;
    FeatureResult reload(const std::filesystem::path& source);
    FeatureResult shutdown();
    void tick(const features::Tick&);
    bool observe_frame(const features::v2::Frame&);
    uint64_t generation()const;
    uint64_t build()const;
private:
    struct Module {HMODULE library{};features::Api api{};features::v2::Api api2{};void* context{};bool created{},modern{};std::filesystem::path shadow;};
    static void discard(Module&);
    static features::Ready readiness(const Module&);
    features::HostApi hostApi_;
    features::v2::HostApi hostApi2_;
    mutable std::shared_mutex callbacks_;
    std::mutex transaction_;
    std::mutex invocation_;
    Module active_{};uint64_t generation_{};
    GpuService* gpu_{};
};
void set_frame_feature_host(FeatureHost*);
void set_frame_gpu_service(GpuService*);
}
