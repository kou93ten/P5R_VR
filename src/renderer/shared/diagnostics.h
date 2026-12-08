#pragma once
#include <windows.h>
#include <filesystem>
#include <cstdint>
#include <atomic>
namespace p5rvr {
bool init_log(HMODULE self);
void log(const char* fmt, ...);
void close_log();

class LogBatch {
    bool enabled_;
public:
    explicit LogBatch(bool enabled=true) noexcept;
    ~LogBatch() noexcept;
    LogBatch(const LogBatch&)=delete;LogBatch& operator=(const LogBatch&)=delete;
};
std::filesystem::path module_dir();
bool safe_copy(void* dst, const void* src, size_t bytes) noexcept;
bool validated_host();
void observe_cameras();
bool install_d3d_observer();
void drain_d3d_events();
void inventory_xr();
class StereoReplay;
void set_frame_stereo_replay_service(StereoReplay*);
extern uintptr_t game_base;
extern std::atomic<bool> capture_enabled;
}
