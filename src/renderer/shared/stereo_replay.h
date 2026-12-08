#pragma once
#include "src/renderer/shared/vr_math.h"
#include <d3d11.h>
#include <array>
#include <atomic>
#include <memory>

namespace p5rvr {

class StereoReplay {
public:
    static constexpr unsigned eyeCount=2,slotCount=3;
    enum class Result {Ok,Invalid,NotConfigured,WrongThread,WrongDevice,Busy,Stale,NotReady,Incomplete,Draining,Fault};
    struct Stamp {
        uint64_t sourceFrame{},simulation{},camera{},tracking{},sceneEpoch{};
        bool operator==(const Stamp&)const=default;
    };
    struct Camera {Matrix view{};Fov fov{};float nearZ{.05f},farZ{1000};};
    struct Frame {Stamp stamp;std::array<Camera,2> eyes;};
    struct Config {
        std::array<Extent,2> eyes{};
        DXGI_FORMAT color{DXGI_FORMAT_R8G8B8A8_UNORM};
        uint64_t budgetBytes{1024ull*1024*1024};
        uint32_t presentationDelay{1};
    };
    struct Token {
        uint64_t generation{},serial{};uint32_t slot{};
        bool operator==(const Token&)const=default;
    };
    struct Uniforms {Matrix view,projection;};
    struct Recording {
        Token token;Stamp stamp;unsigned eye{};
        ID3D11DeviceContext* context{};
        ID3D11RenderTargetView* color{};ID3D11DepthStencilView* depth{};
        ID3D11Buffer* camera{};
        ID3D11ShaderResourceView* historyColor{};ID3D11ShaderResourceView* historyDepth{};
        Uniforms uniforms;Extent extent{};
    };
    struct Output {ID3D11Texture2D* color{};ID3D11ShaderResourceView* sampled{};Extent extent{};};
    struct Lease {Token token;Stamp stamp;uint64_t serial{},presentationFrame{};std::array<Output,2> eyes;};
    struct Status {uint64_t generation{},submitted{},completed{},consumed{};uint32_t active{},pending{},leased{},historyPins{},fault{};bool draining{},drained{};};
    using Poll=HRESULT(*)(ID3D11DeviceContext*,ID3D11Query*,BOOL*);
    using BeforeConfigureCommit=void(*)();
    explicit StereoReplay(Poll=nullptr,BeforeConfigureCommit=nullptr);
    ~StereoReplay();
    StereoReplay(const StereoReplay&)=delete;StereoReplay& operator=(const StereoReplay&)=delete;

    Result configure(ID3D11Device*,ID3D11DeviceContext*,const Config&);
    Result begin(const Frame&,Token&,const Token* history=nullptr);
    Result recording(Token,unsigned eye,Recording&);
    Result seal(Token,unsigned eye);
    Result submit(Token);
    Result cancel(Token);
    Result retire(Token);
    Result acquire(Stamp expected,uint64_t presentationFrame,Lease&);

    Result release(const Lease&,bool keepHistory=false);
    Result pump(ID3D11DeviceContext*);
    void request_drain()noexcept;
    bool needs_pump()const;
    Status status()const;
private:
    struct State;std::unique_ptr<State> state_;
    Poll poll_{};BeforeConfigureCommit beforeCommit_{};DWORD owner_{};uint64_t generation_{},serial_{},leaseSerial_{};
    uint64_t submitted_{},completed_{},consumed_{};
    uint32_t fault_{};std::atomic<uint64_t> control_{};bool drained_{true};
    bool draining()const noexcept{return (control_.load()&1)!=0;}
    Result owner()const;
    Result token(Token,unsigned&)const;
    void release_history(unsigned);
    void collect();
    Result discard(unsigned);
};
}
