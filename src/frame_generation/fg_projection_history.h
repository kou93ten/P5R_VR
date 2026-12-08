#pragma once
#include "src/game/gfd_camera.h"
#include <cmath>

namespace p5rvr {
using FgRenderProjections = std::array<gfd::Rows, 2>;
inline FgRenderProjections fg_render_projections(
    const gfd::Rows& native, const std::array<Fov, 2>& eyes) {
  return {gfd::with_fov(native, eyes[0]), gfd::with_fov(native, eyes[1])};
}
inline bool fg_projection_changed(const FgRenderProjections& previous,
                                  const FgRenderProjections& current) {
  for (unsigned eye = 0; eye < 2; ++eye)
    for (unsigned i = 0; i < 16; ++i)
      if (!std::isfinite(current[eye][i]) ||
          std::abs(previous[eye][i] - current[eye][i]) > .001f)
        return true;
  return false;
}
}
