#pragma once
#include "src/frame_generation/dlss_frame_generation.h"
#include "src/game/gfd_camera.h"

namespace p5rvr {

DlssFrameGeneration::Camera fg_camera(const gfd::Rows &view,
                                      const gfd::Rows &projection,
                                      const gfd::Rows &previousViewProjection,
                                      Fov renderedFov, float nearZ, float farZ,
                                      float jitterX = 0, float jitterY = 0,
                                      bool invertedDepth = false);
}
