#pragma once
#include <mutex>
namespace p5rvr {

inline std::recursive_mutex& host_hook_mutex(){static std::recursive_mutex mutex;return mutex;}
}
