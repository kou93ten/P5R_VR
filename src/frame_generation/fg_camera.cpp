#include "src/frame_generation/fg_camera.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace p5rvr {
namespace {
using Wide = std::array<double, 16>;
void require(bool okay,const char* why="FG render camera data") {
  if (!okay)
    throw std::invalid_argument(why);
}
Wide wide(const gfd::Rows &value) {
  Wide result;
  std::copy(value.begin(), value.end(), result.begin());
  for (auto n : result)
    require(std::isfinite(n));
  return result;
}
Wide inverse(const Wide &m) {
  double a[4][8]{};
  for (unsigned r = 0; r < 4; ++r)
    for (unsigned c = 0; c < 4; ++c) {
      a[r][c] = m[r * 4 + c];
      a[r][c + 4] = r == c ? 1. : 0.;
    }
  for (unsigned c = 0; c < 4; ++c) {
    unsigned pivot = c;
    for (unsigned r = c + 1; r < 4; ++r)
      if (std::abs(a[r][c]) > std::abs(a[pivot][c]))
        pivot = r;
    require(std::abs(a[pivot][c]) > 1e-12);
    if (pivot != c)
      for (unsigned k = 0; k < 8; ++k)
        std::swap(a[pivot][k], a[c][k]);
    const double scale = a[c][c];
    for (auto &v : a[c])
      v /= scale;
    for (unsigned r = 0; r < 4; ++r)
      if (r != c) {
        const double factor = a[r][c];
        for (unsigned k = 0; k < 8; ++k)
          a[r][k] -= factor * a[c][k];
      }
  }
  Wide result;
  for (unsigned r = 0; r < 4; ++r)
    for (unsigned c = 0; c < 4; ++c)
      result[r * 4 + c] = a[r][c + 4];
  return result;
}
Wide multiply(const Wide &a, const Wide &b) {
  Wide result{};
  for (unsigned r = 0; r < 4; ++r)
    for (unsigned c = 0; c < 4; ++c)
      for (unsigned k = 0; k < 4; ++k)
        result[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
  return result;
}
std::array<float, 16> rows_for_ngx(const Wide &value) {
  std::array<float, 16> result;
  for (unsigned r = 0; r < 4; ++r)
    for (unsigned c = 0; c < 4; ++c) {
      result[r * 4 + c] = float(value[c * 4 + r]);
      require(std::isfinite(result[r * 4 + c]));
    }
  return result;
}
std::array<float, 3> axis(const Wide &world, unsigned column, double sign = 1) {
  double length{};
  for (unsigned r = 0; r < 3; ++r)
    length += world[r * 4 + column] * world[r * 4 + column];
  length = std::sqrt(length);
  require(std::isfinite(length) && length > 1e-8);
  std::array<float, 3> result;
  for (unsigned r = 0; r < 3; ++r)
    result[r] = float(sign * world[r * 4 + column] / length);
  return result;
}
double dot(const std::array<float, 3> &a, const std::array<float, 3> &b) {
  double value{};
  for (unsigned i = 0; i < 3; ++i)
    value += double(a[i]) * b[i];
  return value;
}
}
DlssFrameGeneration::Camera fg_camera(const gfd::Rows &view,
                                      const gfd::Rows &projected,
                                      const gfd::Rows &previous, Fov fov,
                                      float nearZ, float farZ, float jitterX,
                                      float jitterY, bool inverted) {
  require(std::isfinite(nearZ) && std::isfinite(farZ) && nearZ > 0 &&
          farZ > nearZ && std::isfinite(jitterX) && std::isfinite(jitterY),"FG camera clip distances/jitter");
  for (float angle : {fov.left, fov.right, fov.down, fov.up})
    require(std::isfinite(angle) && std::abs(angle) < 1.5707963f);
  require(fov.right > fov.left && fov.up > fov.down);
  const auto projection = wide(projected), currentView = wide(view);
  require(std::abs(view[12]) + std::abs(view[13]) + std::abs(view[14]) < 1e-5 &&
          std::abs(view[15] - 1) < 1e-5,"FG view affine row");
  require(std::abs(projected[0]) > 1e-8 && std::abs(projected[5]) > 1e-8 &&
          std::abs(projected[14]) > 1e-8 &&
          std::abs(projected[15]) <= std::max(1e-6, double(nearZ)*std::abs(projected[14])*.001),"FG projection perspective row");

  const auto current = wide(gfd::multiply(projected, view));
  const auto clipToPrevious = multiply(wide(previous), inverse(current));
  const auto world = inverse(currentView);
  DlssFrameGeneration::Camera result;
  result.projection = rows_for_ngx(projection);
  result.inverseProjection = rows_for_ngx(inverse(projection));
  result.clipToPrevious = rows_for_ngx(clipToPrevious);
  result.previousToClip = rows_for_ngx(inverse(clipToPrevious));
  for (unsigned i = 0; i < 3; ++i)
    result.position[i] = float(world[i * 4 + 3]);
  result.right = axis(world, 0);
  result.up = axis(world, 1);
  result.forward = axis(world, 2, projected[14] < 0 ? -1 : 1);
  require(std::abs(dot(result.right, result.up)) < .001 &&
          std::abs(dot(result.right, result.forward)) < .001 &&
          std::abs(dot(result.up, result.forward)) < .001,"FG camera orthogonal axes");
  result.nearZ = nearZ;
  result.farZ = farZ;
  result.verticalFov = fov.up - fov.down;
  result.aspect = std::abs(projected[5] / projected[0]);
  result.jitterX = jitterX;
  result.jitterY = jitterY;
  result.invertedDepth = inverted;
  return result;
}
}
