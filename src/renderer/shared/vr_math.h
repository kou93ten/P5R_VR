#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace p5rvr {
using Matrix = std::array<float, 16>;
enum class DepthRange { OpenGL, D3D };
struct Fov { float left, right, down, up; };
struct Extent { uint32_t width, height; };
struct Pose {std::array<float,4> orientation{0,0,0,1};std::array<float,3> position{};};

inline Matrix projection(Fov f, float nearZ, float farZ, DepthRange depth) {
    if (!(std::isfinite(nearZ) && std::isfinite(farZ) && nearZ > 0 && farZ > nearZ))
        throw std::invalid_argument("Invalid clip distances");
    for (float a : {f.left, f.right, f.down, f.up})
        if (!std::isfinite(a) || std::abs(a) >= 1.5707963f)
            throw std::invalid_argument("Invalid eye FOV");
    const auto l = std::tan(f.left), r = std::tan(f.right);
    const auto b = std::tan(f.down), t = std::tan(f.up);
    if (!(r > l && t > b)) throw std::invalid_argument("Inverted eye FOV");
    Matrix m{};
    m[0] = 2 / (r-l); m[5] = 2 / (t-b);
    m[8] = (r+l)/(r-l); m[9] = (t+b)/(t-b); m[11] = -1;
    m[10] = depth == DepthRange::OpenGL ? -(farZ+nearZ)/(farZ-nearZ) : -farZ/(farZ-nearZ);
    m[14] = depth == DepthRange::OpenGL ? -2*farZ*nearZ/(farZ-nearZ) : -farZ*nearZ/(farZ-nearZ);
    return m;
}

inline Extent eye_extent(Extent recommended, float scale, Extent limits) {
    if (!recommended.width || !recommended.height || !limits.width || !limits.height ||
        !std::isfinite(scale) || scale <= 0) throw std::invalid_argument("Invalid eye dimensions");
    const double s = std::min({double(scale), double(limits.width)/recommended.width,
                              double(limits.height)/recommended.height});
    return {std::clamp(uint32_t(std::lround(recommended.width*s)), 1u, limits.width),
            std::clamp(uint32_t(std::lround(recommended.height*s)), 1u, limits.height)};
}

struct Rect { float x, y, width, height; };
inline Rect fit_canvas(float designW, float designH, Rect safe) {
    if (!(designW > 0 && designH > 0 && safe.width > 0 && safe.height > 0))
        throw std::invalid_argument("Invalid UI canvas");
    const float s = std::min(safe.width/designW, safe.height/designH);
    return {safe.x+(safe.width-designW*s)/2, safe.y+(safe.height-designH*s)/2, designW*s, designH*s};
}
}
