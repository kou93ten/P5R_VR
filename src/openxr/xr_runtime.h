#pragma once
#include "src/renderer/shared/vr_math.h"
#include "src/input/controller_input.h"
#include <d3d11.h>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <vector>
#include <string>
namespace p5rvr {

class XrUnavailable:public std::runtime_error {public:using std::runtime_error::runtime_error;};

class XrRuntimeDiscovery {
public:
    struct Config {std::filesystem::path loader;std::vector<std::filesystem::path> candidates;uint32_t retryMs{2000};bool(*providerReady)(const std::filesystem::path&){};};
    struct Snapshot {bool ready{},failed{};uint64_t attempts{};std::filesystem::path manifest;std::string runtime,error;};
    explicit XrRuntimeDiscovery(Config);~XrRuntimeDiscovery();
    XrRuntimeDiscovery(const XrRuntimeDiscovery&)=delete;
    Snapshot snapshot()const;
private:struct State;std::shared_ptr<State> state_;
};
class XrRuntime {
public:

    struct Config {std::filesystem::path loader;float renderScale{1};bool alternateEyeRendering{},alternateEyeBlackFrames{true},monoscopic{};controllers::Settings controllerSettings{};controllers::Publish controllerSink{};controllers::GetRumble controllerRumble{};controllers::Report controllerReport{};bool interpolationTiming{};bool discoverRuntimes{};std::vector<std::filesystem::path> runtimeCandidates;};
    struct View {Pose pose;Fov fov;Extent extent;};

    struct Frame {uint64_t sequence{};int64_t predictedTime{};Pose head;std::array<View,2> views;uint64_t resolutionGeneration{};uint32_t renderMask{3},blackMask{};bool firstEye{true},lastEye{true},alternating{},monoscopic{};std::array<View,2> cullingViews{};bool cullingViewsKnown{};int64_t predictedPeriod{};std::array<View,2> nextViews{};Pose nextHead;bool nextViewsKnown{};int64_t nextPredictedTime{};uint64_t referenceSpaceGeneration{};std::array<View,2> generationViews{};bool generationViewsKnown{};int64_t generationTime{},deadlineQpc{},qpcFrequency{};};
    struct Resolution {std::array<Extent,2> recommended{},submitted{};uint64_t generation{};};
    using Render=void(*)(void*,const Frame&,UINT eye,ID3D11Texture2D*,DXGI_FORMAT);

    struct RenderedView {Pose pose;Fov fov;int64_t displayTime{};};
    using RenderWithPose=RenderedView(*)(void*,const Frame&,UINT,ID3D11Texture2D*,DXGI_FORMAT);
    XrRuntime();~XrRuntime();
    XrRuntime(const XrRuntime&)=delete;XrRuntime& operator=(const XrRuntime&)=delete;
    void initialize(ID3D11Device*,Config);

    bool tick(void* user,Render);

    bool tick_with_pose(void* user,RenderWithPose);

    void request_future_prediction(bool);
    void request_prediction_ahead(uint32_t displayPeriods);
    void ensure_prediction_ahead(uint32_t minimumDisplayPeriods);

    void request_interpolation_prediction_ahead(uint32_t displayPeriods);

    void request_interpolation_culling_ahead(uint32_t displayPeriods);

    void request_extra_frame(bool enabled);

    void request_wait_overlap(bool enabled);

    void request_render_scale(float);
    void request_stereo_refresh();

    void request_monoscopic(bool);
    void request_alternate_eye_rendering(bool enabled,bool blackFrames);
    void request_controller_settings(const controllers::Settings&);
    Resolution resolution()const;
    void request_exit();bool stopped()const;
    Extent recommended(UINT eye)const;Extent extent(UINT eye)const;
    const char* name()const;uint64_t submitted()const;
    std::array<uint64_t,2> rendered_views()const;
    std::array<uint64_t,2> black_views()const;

    void set_output_observer(void* user,Render observer);
    DXGI_FORMAT color_format()const;
    bool controllers_ready()const;
    const char* controller_error()const;
    const char* controller_profile(UINT hand)const;
private:void initialize_selected(ID3D11Device*,const Config&);bool tick_impl(void*,Render,RenderWithPose);struct State;std::unique_ptr<State> state_;
};
}
