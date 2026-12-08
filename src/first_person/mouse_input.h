#pragma once
#include <cstdint>
namespace fp::mouse_input {
struct Delta {float x{},y{};};

void update(bool active,bool confine) noexcept;

Delta take() noexcept;
void discard() noexcept;
bool ready() noexcept;
uint64_t events() noexcept;
}
