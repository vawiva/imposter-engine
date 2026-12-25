#pragma once
// View math of the impostor format (docs/03-Asset-Format.md §3–§5), double precision, a port of
// packages/core/src/math.ts and checked against conformance/vectors.json.
// Conventions: right-handed, +Y up; `d` is a unit direction from the capture center toward the
// camera; lattice frame (i, j) of an N×N grid has view index v = j·N + i and uv (i/(N−1), j/(N−1)).
// All functions are pure and thread-safe.

#include <array>
#include <cstdint>

#include "ie/base/result.h"

namespace ie::base {

using Vec2 = std::array<double, 2>;
using Vec3 = std::array<double, 3>;

/// Projection domain of an asset.
enum class Projection { Hemisphere, Sphere };

double dot(const Vec3& a, const Vec3& b);
Vec3 cross(const Vec3& a, const Vec3& b);
double length(const Vec3& a);
/// Unit vector of `a`; fails for a zero or non-finite vector.
Result<Vec3> normalize(const Vec3& a);

/// Octahedral encode of direction `d` (need not be unit). Hemisphere: y < 0 is clamped to the horizon.
/// Fails for a zero direction (or, for the hemisphere, straight down, which has no horizon view).
Result<Vec2> octEncode(const Vec3& d, Projection projection);
/// Octahedral decode of lattice uv to a unit direction (hemisphere: y ≥ 0). Never fails.
Vec3 octDecode(const Vec2& uv, Projection projection);
/// True when a hemisphere asset is viewed from below its domain (y < 0).
bool belowHorizon(const Vec3& d, Projection projection);

/// |d.y| above this switches the capture basis reference axis from +Y to +Z.
inline constexpr double kBasisPoleThreshold = 0.99;

/// Capture basis: ref=(0,1,0) if |d.y| ≤ 0.99 else (0,0,1); right=normalize(ref×d); up=d×right.
struct Basis {
  Vec3 right;
  Vec3 up;
  Vec3 forward;
};
/// Precondition: `d` is a unit direction.
Basis captureBasis(const Vec3& d);

/// Direction of view index v of an N×N lattice.
Vec3 viewDirection(int view, int gridSize, Projection projection);

/// Three lattice views around a direction and their barycentric weights (fixed-diagonal triangles).
struct FrameSelection {
  std::array<int, 3> views;
  std::array<double, 3> weights;
};
FrameSelection selectFramesUV(const Vec2& uv, int gridSize);
Result<FrameSelection> selectFrames(const Vec3& d, int gridSize, Projection projection);
/// Nearest lattice view (lightweight LOD).
Result<int> nearestView(const Vec3& d, int gridSize, Projection projection);

/// Asset-local point → frame image: u = 0.5 + dot(P−C, r)/(2H), v = 0.5 − dot(P−C, up)/(2H), z = dot(P−C, d).
struct FramePoint {
  double u, v, z;
};
FramePoint projectToFrame(const Vec3& p, const Vec3& center, double halfExtent, const Basis& b);

/// Unit quaternion (x, y, z, w).
using Quat = std::array<double, 4>;

/// 4×4 matrix, column-major (m[col*4 + row]) like glTF and three.js.
struct Mat4 {
  std::array<double, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  static Mat4 identity() { return {}; }
  /// Translation · rotation · scale.
  static Mat4 compose(const Vec3& t, const Quat& r, const Vec3& s);
  Mat4 operator*(const Mat4& b) const;
  Vec3 transformPoint(const Vec3& p) const;
  Vec3 transformDirection(const Vec3& v) const;  ///< upper 3×3 only, not normalized
  double determinant() const;
  /// Inverse; returns the zero matrix for a singular input (as three.js does).
  Mat4 inverse() const;
  /// Inverse-transpose of the upper 3×3 (normal matrix), as a Mat4 without translation.
  Mat4 normalMatrix() const;
};

/// Spherical interpolation along the shortest arc (three.js Quaternion.slerpFlat semantics).
Quat slerp(const Quat& a, const Quat& b, double t);
Quat normalizeQuat(const Quat& q);

/// 16-bit signed depth: q = round(clamp((z/H + 1)/2, 0, 1)·65535).
uint16_t encodeDepth(double z, double halfExtent);
/// z = H·(2q/65535 − 1).
double decodeDepth(uint16_t q, double halfExtent);

}  // namespace ie::base
