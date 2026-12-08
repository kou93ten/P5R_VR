#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>

namespace p5rvr {

inline uint32_t frame_generation_multiplier(uint32_t requested,
                                            bool fgSupported,
                                            uint32_t maximumGenerated = 1) {
  if (!fgSupported || requested <= 1)
    return 1;
  const auto maximum = maximumGenerated && maximumGenerated < UINT32_MAX
                           ? maximumGenerated + 1
                           : 2u;
  return std::clamp(requested, 1u, std::max(2u, maximum));
}
}
