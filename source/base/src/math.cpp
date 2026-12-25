#include "ie/base/math.h"

#include <algorithm>
#include <cmath>

namespace ie::base {
namespace {
double signNotZero(double v) { return v < 0 ? -1.0 : 1.0; }
}  // namespace

double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vec3 cross(const Vec3& a, const Vec3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double length(const Vec3& a) { return std::hypot(a[0], a[1], a[2]); }

Result<Vec3> normalize(const Vec3& a) {
  const double l = length(a);
  if (!(l > 0) || !std::isfinite(l)) return fail("zero or non-finite direction");
  return Vec3{a[0] / l, a[1] / l, a[2] / l};
}

Result<Vec2> octEncode(const Vec3& d, Projection projection) {
  if (projection == Projection::Hemisphere) {
    const double y = std::max(d[1], 0.0);
    const double s = std::abs(d[0]) + y + std::abs(d[2]);
    if (!(s > 0)) return fail("zero direction");
    const double px = d[0] / s;
    const double pz = d[2] / s;
    return Vec2{0.5 * (px + pz) + 0.5, 0.5 * (px - pz) + 0.5};
  }
  const double s = std::abs(d[0]) + std::abs(d[1]) + std::abs(d[2]);
  if (!(s > 0)) return fail("zero direction");
  double ax = d[0] / s;
  double az = d[2] / s;
  if (d[1] / s < 0) {
    const double nx = (1 - std::abs(az)) * signNotZero(ax);
    const double nz = (1 - std::abs(ax)) * signNotZero(az);
    ax = nx;
    az = nz;
  }
  return Vec2{(ax + 1) / 2, (az + 1) / 2};
}

Vec3 octDecode(const Vec2& uv, Projection projection) {
  double x, y, z;
  if (projection == Projection::Hemisphere) {
    const double ex = 2 * uv[0] - 1;
    const double ey = 2 * uv[1] - 1;
    x = (ex + ey) / 2;
    z = (ex - ey) / 2;
    y = std::max(1 - std::abs(x) - std::abs(z), 0.0);
  } else {
    x = 2 * uv[0] - 1;
    z = 2 * uv[1] - 1;
    y = 1 - std::abs(x) - std::abs(z);
    if (y < 0) {
      const double ox = x;
      const double oz = z;
      x = (1 - std::abs(oz)) * signNotZero(ox);
      z = (1 - std::abs(ox)) * signNotZero(oz);
    }
  }
  // Never zero: |x|+|y|+|z| ≥ 1 on both domains.
  const double l = std::hypot(x, y, z);
  return {x / l, y / l, z / l};
}

bool belowHorizon(const Vec3& d, Projection projection) { return projection == Projection::Hemisphere && d[1] < 0; }

Basis captureBasis(const Vec3& d) {
  const Vec3 ref = std::abs(d[1]) <= kBasisPoleThreshold ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
  const Vec3 c = cross(ref, d);
  const double l = length(c);  // ≥ sqrt(1 − 0.99²) for a unit d, so never zero
  const Vec3 right{c[0] / l, c[1] / l, c[2] / l};
  return {right, cross(d, right), d};
}

Vec3 viewDirection(int view, int gridSize, Projection projection) {
  const double n1 = gridSize - 1;
  return octDecode({(view % gridSize) / n1, (view / gridSize) / n1}, projection);
}

FrameSelection selectFramesUV(const Vec2& uv, int n) {
  const double n1 = n - 1;
  const double gx = uv[0] * n1;
  const double gy = uv[1] * n1;
  const int bx = std::clamp(static_cast<int>(std::floor(gx)), 0, n - 2);
  const int by = std::clamp(static_cast<int>(std::floor(gy)), 0, n - 2);
  const double tx = std::clamp(gx - bx, 0.0, 1.0);
  const double ty = std::clamp(gy - by, 0.0, 1.0);
  if (tx + ty <= 1) return {{by * n + bx, by * n + bx + 1, (by + 1) * n + bx}, {1 - tx - ty, tx, ty}};
  return {{(by + 1) * n + bx + 1, (by + 1) * n + bx, by * n + bx + 1}, {tx + ty - 1, 1 - tx, 1 - ty}};
}

Result<FrameSelection> selectFrames(const Vec3& d, int gridSize, Projection projection) {
  IE_TRY_ASSIGN(const Vec2 uv, octEncode(d, projection));
  return selectFramesUV(uv, gridSize);
}

Result<int> nearestView(const Vec3& d, int n, Projection projection) {
  IE_TRY_ASSIGN(const Vec2 uv, octEncode(d, projection));
  const double n1 = n - 1;
  // JS Math.round rounds .5 up (toward +inf); floor(x + 0.5) matches it for these non-negative values.
  const int i = std::clamp(static_cast<int>(std::floor(uv[0] * n1 + 0.5)), 0, n - 1);
  const int j = std::clamp(static_cast<int>(std::floor(uv[1] * n1 + 0.5)), 0, n - 1);
  return j * n + i;
}

FramePoint projectToFrame(const Vec3& p, const Vec3& c, double h, const Basis& b) {
  const Vec3 q{p[0] - c[0], p[1] - c[1], p[2] - c[2]};
  return {0.5 + dot(q, b.right) / (2 * h), 0.5 - dot(q, b.up) / (2 * h), dot(q, b.forward)};
}

uint16_t encodeDepth(double z, double h) {
  const double t = std::clamp((z / h + 1) / 2, 0.0, 1.0);
  return static_cast<uint16_t>(std::floor(t * 65535 + 0.5));  // JS Math.round
}

double decodeDepth(uint16_t q, double h) { return h * ((2.0 * q) / 65535 - 1); }

}  // namespace ie::base
