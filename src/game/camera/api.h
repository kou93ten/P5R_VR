#pragma once
#include "src/game/gfd_camera.h"
#include "src/renderer/shared/stereo_culling.h"
#include <windows.h>
#include <type_traits>
namespace p5rvr::camera_driver {
inline constexpr uint32_t version=3;
struct Request {
    uint32_t size{sizeof(Request)},abi{version},enabled{},reserved{};
    uint64_t sequence{};
    gfd::Rows headViewDelta{gfd::identity()};
    Fov centerFov{};
    uint32_t stereo{},padding{};
    Pose head;
    std::array<CullingEye,2> eyes;
    float unitsPerMeter{100},translationGuardMeters{.02f},angularGuard{.052359878f};

    uint32_t predicted{};
    Pose predictedHead;
    std::array<CullingEye,2> predictedEyes;
};
struct Applied {
    uint32_t size{sizeof(Applied)},abi{version},valid{},thread{};
    uint64_t sequence{},source{},packet{},qpc{};
    gfd::Rows baseView{},view{},projection{},headViewDelta{};
    float nearZ{},farZ{};uint32_t sourceRestored{},visibilityChanged{};
};
struct Lookup {uint32_t size{sizeof(Lookup)},abi{version};gfd::Rows view{};Applied result;};
using Set=DWORD(WINAPI*)(const Request*);
using Get=DWORD(WINAPI*)(Applied*);
using Find=DWORD(WINAPI*)(Lookup*);
static_assert(std::is_trivially_copyable_v<Request>&&std::is_trivially_copyable_v<Applied>&&std::is_trivially_copyable_v<Lookup>);
}
