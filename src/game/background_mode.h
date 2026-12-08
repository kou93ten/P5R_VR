#pragma once
#include <windows.h>
#include <cstdint>
namespace p5rvr {
struct BackgroundStatus {HWND window{};DWORD thread{};bool installed{},enabled{};uint64_t suppressed{},foregroundQueries{};};
HWND find_game_window();

bool install_background_mode(HMODULE owner,HWND gameWindow,bool enabled=true);
bool request_background_mode(bool enabled);
BackgroundStatus background_status();
}
