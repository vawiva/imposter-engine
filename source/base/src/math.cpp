#include "ie/base/math.h"

#include <algorithm>
#include <cmath>
#include <limits>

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

Mat4 Mat4::compose(const Vec3& t, const Quat& q, const Vec3& s) {
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  const double x2 = x + x, y2 = y + y, z2 = z + z;
  const double xx = x * x2, xy = x * y2, xz = x * z2, yy = y * y2, yz = y * z2, zz = z * z2;
  const double wx = w * x2, wy = w * y2, wz = w * z2;
  Mat4 r;
  r.m = {(1 - (yy + zz)) * s[0], (xy + wz) * s[0], (xz - wy) * s[0], 0,
         (xy - wz) * s[1], (1 - (xx + zz)) * s[1], (yz + wx) * s[1], 0,
         (xz + wy) * s[2], (yz - wx) * s[2], (1 - (xx + yy)) * s[2], 0,
         t[0], t[1], t[2], 1};
  return r;
}

Mat4 Mat4::operator*(const Mat4& b) const {
  Mat4 r;
  for (int c = 0; c < 4; ++c)
    for (int row = 0; row < 4; ++row) {
      double v = 0;
      for (int k = 0; k < 4; ++k) v += m[size_t(k * 4 + row)] * b.m[size_t(c * 4 + k)];
      r.m[size_t(c * 4 + row)] = v;
    }
  return r;
}

Vec3 Mat4::transformPoint(const Vec3& p) const {
  const double w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
  const double iw = w != 0 ? 1 / w : 1;
  return {(m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12]) * iw, (m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13]) * iw,
          (m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]) * iw};
}

Vec3 Mat4::transformDirection(const Vec3& v) const {
  return {m[0] * v[0] + m[4] * v[1] + m[8] * v[2], m[1] * v[0] + m[5] * v[1] + m[9] * v[2], m[2] * v[0] + m[6] * v[1] + m[10] * v[2]};
}

double Mat4::determinant() const {
  const Mat4& a = *this;
  const auto e = [&](int row, int col) { return a.m[size_t(col * 4 + row)]; };
  double det = 0;
  for (int c = 0; c < 4; ++c) {
    double minor[9];
    int k = 0;
    for (int r = 1; r < 4; ++r)
      for (int cc = 0; cc < 4; ++cc)
        if (cc != c) minor[k++] = e(r, cc);
    const double m3 = minor[0] * (minor[4] * minor[8] - minor[5] * minor[7]) - minor[1] * (minor[3] * minor[8] - minor[5] * minor[6]) +
                      minor[2] * (minor[3] * minor[7] - minor[4] * minor[6]);
    det += ((c % 2) ? -1 : 1) * e(0, c) * m3;
  }
  return det;
}

Mat4 Mat4::inverse() const {
  // Cofactor expansion (Gauss-Jordan free), matching three.js Matrix4.invert's zero-matrix fallback.
  const double* a = m.data();
  double inv[16];
  inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
  inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
  inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
  inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
  inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
  inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
  inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
  inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
  inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
  inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
  inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
  inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
  inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
  inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
  inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
  inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
  const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
  Mat4 r;
  if (det == 0) {
    r.m.fill(0);
    return r;
  }
  for (int i = 0; i < 16; ++i) r.m[size_t(i)] = inv[i] / det;
  return r;
}

Mat4 Mat4::normalMatrix() const {
  const Mat4 inv = inverse();
  Mat4 r;
  for (int c = 0; c < 3; ++c)
    for (int row = 0; row < 3; ++row) r.m[size_t(c * 4 + row)] = inv.m[size_t(row * 4 + c)];
  return r;
}

Quat normalizeQuat(const Quat& q) {
  const double l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  if (l == 0) return {0, 0, 0, 1};
  return {q[0] / l, q[1] / l, q[2] / l, q[3] / l};
}

Quat slerp(const Quat& a, const Quat& bIn, double t) {
  Quat b = bIn;
  double cosHalf = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
  if (cosHalf < 0) {
    for (double& v : b) v = -v;
    cosHalf = -cosHalf;
  }
  if (cosHalf >= 1.0) return a;
  const double sqrSin = 1.0 - cosHalf * cosHalf;
  if (sqrSin <= std::numeric_limits<double>::epsilon()) {
    const double s = 1 - t;
    return normalizeQuat({s * a[0] + t * b[0], s * a[1] + t * b[1], s * a[2] + t * b[2], s * a[3] + t * b[3]});
  }
  const double sinHalf = std::sqrt(sqrSin);
  const double halfTheta = std::atan2(sinHalf, cosHalf);
  const double ra = std::sin((1 - t) * halfTheta) / sinHalf, rb = std::sin(t * halfTheta) / sinHalf;
  return {a[0] * ra + b[0] * rb, a[1] * ra + b[1] * rb, a[2] * ra + b[2] * rb, a[3] * ra + b[3] * rb};
}

uint16_t encodeDepth(double z, double h) {
  const double t = std::clamp((z / h + 1) / 2, 0.0, 1.0);
  return static_cast<uint16_t>(std::floor(t * 65535 + 0.5));  // JS Math.round
}

double decodeDepth(uint16_t q, double h) { return h * ((2.0 * q) / 65535 - 1); }

}  // namespace ie::base
