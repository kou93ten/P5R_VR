#pragma once
#include <windows.h>
#include <Xinput.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <filesystem>
#include <string>

namespace p5rvr::controllers {
enum class Source:uint32_t { Auto,Gamepad,VR };
enum class Control:uint32_t { LeftLower,LeftUpper,RightLower,RightUpper,LeftClick,RightClick,LeftGrip,RightGrip,LeftTrigger,RightTrigger,Count };
constexpr size_t controlCount=size_t(Control::Count);
enum Output:uint32_t {None=0,Up=1,Down=2,Left=4,Right=8,Start=16,Back=32,L3=64,R3=128,LB=256,RB=512,A=4096,B=8192,X=16384,Y=32768,LT=65536,RT=131072};
struct Settings {
    uint32_t size{sizeof(Settings)},abi{1},enabled{0};Source source{Source::Auto};
    Control modifier{Control::LeftGrip};
    float stickDeadzone{.18f},activityThreshold{.35f},gripPress{.65f},gripRelease{.45f},dpadPress{.55f},dpadRelease{.35f};
    uint32_t tapMaxMs{250},timeoutMs{250},rumble{1},swapSticks{},switchGuardMs{100};
    Output tap{LB};
    std::array<Output,controlCount> normal{X,Y,A,B,L3,R3,None,RB,LT,RT};
    std::array<Output,controlCount> modified{X,Y,Start,Back,L3,R3,None,RB,LB,RT};
    bool operator==(const Settings&)const=default;
};
Settings read_settings(const std::filesystem::path&);
struct Hand {uint32_t active{};float x{},y{},trigger{},grip{};uint32_t lower{},upper{},click{};};
struct Raw {std::array<Hand,2> hand;};
struct Sample {
    uint32_t size{sizeof(Sample)},abi{1},connected{},reserved{};
    uint64_t activity{};XINPUT_GAMEPAD pad{};
};
using Publish=DWORD(WINAPI*)(const Sample*);
using GetSettings=DWORD(WINAPI*)(Settings*);
struct Rumble {uint32_t size{sizeof(Rumble)},abi{1};float left{},right{};};
using GetRumble=DWORD(WINAPI*)(Rumble*);
struct Status {uint32_t size{sizeof(Status)},abi{1},ready{},focused{};int32_t result{};uint32_t reserved{};uint64_t samples{};char profiles[2][128]{};};
using Report=DWORD(WINAPI*)(const Status*);
inline bool same(const XINPUT_GAMEPAD& a,const XINPUT_GAMEPAD& b){return a.wButtons==b.wButtons&&a.bLeftTrigger==b.bLeftTrigger&&a.bRightTrigger==b.bRightTrigger&&a.sThumbLX==b.sThumbLX&&a.sThumbLY==b.sThumbLY&&a.sThumbRX==b.sThumbRX&&a.sThumbRY==b.sThumbRY;}
inline float finite_axis(float value){return std::isfinite(value)?std::clamp(value,-1.f,1.f):0.f;}
inline SHORT axis(float value){value=finite_axis(value);return SHORT(std::lround(value*(value<0?32768.f:32767.f)));}
inline float unit(SHORT value){return value/(value<0?32768.f:32767.f);}
inline bool active_axes(const XINPUT_GAMEPAD& p,float threshold){return std::hypot(unit(p.sThumbLX),unit(p.sThumbLY))>=threshold||std::hypot(unit(p.sThumbRX),unit(p.sThumbRY))>=threshold;}
class Mapper {
    Settings settings_;std::array<bool,2> present_{},axesArmed_{};
    uint32_t previous_{},armed_{},blocked_{};bool previousAxisActivity_{},modifierDown_{},modifierUsed_{},leftBlocked_{};
    uint64_t pressedAt_{},activity_{};uint16_t dpad_{};
    static bool latch(float value,bool old,float press,float release){return std::isfinite(value)&&value>=(old?release:press);}
public:
    explicit Mapper(Settings settings={}):settings_(settings){}
    void reset(){present_={};axesArmed_={};previous_=armed_=blocked_=0;previousAxisActivity_=modifierDown_=modifierUsed_=leftBlocked_=false;pressedAt_=0;dpad_=0;}
    Sample update(const Raw&,uint64_t now);
};

class Arbiter {
    Settings settings_;Source selected_{Source::Gamepad},pending_{Source::Auto};
    XINPUT_GAMEPAD previousPhysical_{},latestVR_{},pendingPhysical_{};
    bool physicalAxes_{},vrConnected_{};uint64_t vrAt_{},vrActivity_{},seenActivity_{},lastVrActivityAt_{};
    WORD pendingButtons_{},blockedPhysical_{},blockedVR_{};BYTE pendingLT_{},pendingRT_{};
    BYTE blockedPhysicalTriggers_{},blockedVRTriggers_{};
    bool handoff_{};uint64_t switches_{};
public:
    struct Result {XINPUT_GAMEPAD pad{};Source source{Source::Gamepad};bool connected{},passthrough{true};};
    explicit Arbiter(Settings settings={}):settings_(settings){}
    void publish(const Sample& sample,uint64_t now){
        if(!sample.connected){vrConnected_=false;latestVR_={};pendingButtons_=0;pendingLT_=pendingRT_=0;vrActivity_=seenActivity_=sample.activity;return;}

        pendingButtons_|=sample.pad.wButtons&~latestVR_.wButtons;
        if(sample.pad.bLeftTrigger>30&&latestVR_.bLeftTrigger<=30)pendingLT_=sample.pad.bLeftTrigger;
        if(sample.pad.bRightTrigger>30&&latestVR_.bRightTrigger<=30)pendingRT_=sample.pad.bRightTrigger;
        latestVR_=sample.pad;vrConnected_=true;vrAt_=now;vrActivity_=sample.activity;
    }
    Result poll(bool physicalConnected,const XINPUT_GAMEPAD& physical,uint64_t now);
    Source selected()const{return selected_;}uint64_t switches()const{return switches_;}
};

using NativePad=std::array<uint16_t,5>;
struct NativeButton {WORD xbox;uint16_t native;};
inline constexpr std::array<NativeButton,14> nativeButtons{{{Start,8},{Back,1},{Up,0x10},{Down,0x40},{Left,0x80},{Right,0x20},{A,0x4000},{B,0x2000},{X,0x8000},{Y,0x1000},{LB,0x400},{RB,0x800},{L3,2},{R3,4}}};
inline uint16_t native_axis(SHORT v,bool invert=false){float f=unit(v);if(invert)f=-f;return uint16_t(std::lround(128+f*(f<0?128:127)));}
inline NativePad native(const XINPUT_GAMEPAD& p){NativePad n{0,native_axis(p.sThumbRX),native_axis(p.sThumbRY,true),native_axis(p.sThumbLX),native_axis(p.sThumbLY,true)};for(auto [x,b]:nativeButtons)if(p.wButtons&x)n[0]|=b;if(p.bLeftTrigger>30)n[0]|=0x100;if(p.bRightTrigger>30)n[0]|=0x200;return n;}
inline XINPUT_GAMEPAD canonical(const NativePad& n){XINPUT_GAMEPAD p{};for(auto [x,b]:nativeButtons)if(n[0]&b)p.wButtons|=x;p.bLeftTrigger=(n[0]&0x100)?255:0;p.bRightTrigger=(n[0]&0x200)?255:0;auto a=[](uint16_t v,bool invert=false){float f=(std::clamp<int>(v,0,255)-128.f)/(v<128?128.f:127.f);return axis(invert?-f:f);};p.sThumbRX=a(n[1]);p.sThumbRY=a(n[2],true);p.sThumbLX=a(n[3]);p.sThumbLY=a(n[4],true);return p;}
}
