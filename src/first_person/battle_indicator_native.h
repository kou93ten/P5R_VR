#pragma once
#include "src/first_person/battle_hud_api.h"
#include <array>
namespace fp::battle_hud {
struct Camera {std::array<float,16> view{},projection{};uint64_t sequence{};};
using CameraProvider=bool(*)(uintptr_t source,Camera&)noexcept;
bool install(uintptr_t gameBase,CameraProvider);
bool draw_anchor(DrawAnchor&)noexcept;
struct Stats {bool ready{};uint64_t projected{},clamped{},streams{},dispatched{};};
Stats stats()noexcept;
}
