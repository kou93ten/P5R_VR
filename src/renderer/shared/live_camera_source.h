#pragma once
#include "src/renderer/shared/effective_camera.h"
#include "src/renderer/shared/diagnostics.h"
#include <optional>
namespace p5rvr {

inline std::optional<gfd::Rows> read_camera_parent(std::span<const unsigned char> source) {
    if(source.size()<16)throw std::invalid_argument("Camera source bounds");
    uintptr_t parent{};std::memcpy(&parent,source.data()+8,8);if(!parent)return {};
    std::array<unsigned char,64> bytes{};
    if(parent>UINTPTR_MAX-0x60||!safe_copy(bytes.data(),reinterpret_cast<void*>(parent+0x20),bytes.size()))throw std::runtime_error("Camera parent read");
    return camera_rows(bytes.data());
}
}
