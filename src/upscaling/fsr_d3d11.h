#pragma once
#include "src/renderer/shared/vr_math.h"
#include <d3d11.h>
#include <memory>
#include <string>
namespace p5rvr {

class FsrD3D11 {
public:
    enum class Quality {NativeAA,Quality,Balanced,Performance,UltraPerformance};
    struct Options {Quality quality{Quality::Quality};bool sharpening{true};float sharpness{.2f};bool hdr{},depthInverted{};bool operator==(const Options&)const=default;};
    struct Frame {ID3D11Texture2D *color{},*depth{},*motion{},*reactive{},*output{};uint64_t sequence{},historyEpoch{};float jitterX{},jitterY{},frameTimeMs{13.8889f},nearZ{.1f},farZ{1000},verticalFov{1.2f},unitsPerMeter{1};bool reset{};};
    struct Status {bool supported{},configured{},draining{},fault{};uint32_t result{};std::string reason;uint64_t generation{},evaluations[2]{},resets[2]{};};
    FsrD3D11();~FsrD3D11();
    FsrD3D11(const FsrD3D11&)=delete;FsrD3D11& operator=(const FsrD3D11&)=delete;
    bool initialize(ID3D11Device*);
    static Extent input_extent(Extent output,Quality);
    static std::array<float,2> jitter(uint64_t sequence,Extent input,Extent output);
    static const char* name(Quality);
    bool configure(std::array<Extent,2> output,Options);
    bool evaluate(UINT eye,const Frame&);
    bool poll();void request_shutdown();bool shutdown();
    Extent input(UINT eye)const;Status status()const;
private:struct State;std::unique_ptr<State> state_;
};
}
