#include "ie/base/runtime.h"

#include <algorithm>
#include <cmath>

namespace ie::base {
namespace {
double fract(double x) { return x - std::floor(x); }
// Float32 like the shaders. Every operation is a single correctly rounded float op, which equals the
// reference's Math.fround after each double op; the build disables FMA contraction (-ffp-contract=off).
float fract32(float x) { return x - std::floor(x); }

int levelForValue(double v, const std::array<double, 4>& t, double scale) {
  for (int k = 0; k < 4; ++k)
    if (v >= t[k] * scale) return k;
  return kLevelCulled;
}

Result<void> checkCommon(double h, double tr) {
  if (!(h >= 0 && h < 0.5)) return fail("lod.hysteresis must be in [0, 0.5)");
  if (!(tr >= 0 && tr <= 10)) return fail("lod.transitionSeconds must be in [0, 10]");
  return {};
}
}  // namespace

int poseLayerSize(const PoseLayerLayout& l) { return l.gridSize * (l.frameSize + 2 * l.gutter); }

Vec2 poseLayerUV(int view, const Vec2& uv, const PoseLayerLayout& l) {
  const double tile = l.frameSize + 2 * l.gutter;
  const double size = poseLayerSize(l);
  const int i = view % l.gridSize;
  const int j = view / l.gridSize;
  return {(i * tile + l.gutter + uv[0] * l.frameSize) / size, (j * tile + l.gutter + uv[1] * l.frameSize) / size};
}

int animationLayer(const AnimationParams& a, double time) {
  if (a.sampleCount <= 0) return 0;
  const double phase = fract(a.phase0 + time * a.cyclesPerSecond);
  return a.firstSample + std::min(static_cast<int>(std::floor(phase * a.sampleCount)), a.sampleCount - 1);
}

double crossFadeWeight(double time, double fadeStart, double invDuration) {
  if (!(invDuration > 0)) return 1;
  return std::clamp((time - fadeStart) * invDuration, 0.0, 1.0);
}

float lodDither(double x, double y) {
  const float d = 0.06711056f * static_cast<float>(std::floor(x)) + 0.00583715f * static_cast<float>(std::floor(y));
  return fract32(52.9829189f * fract32(d));
}

float clipDither(double x, double y) {
  const float k = 0.1031f;
  const float c = 33.33f;
  float p0 = fract32(static_cast<float>(std::floor(x)) * k);
  float p1 = fract32(static_cast<float>(std::floor(y)) * k);
  float p2 = p0;
  const float d = p0 * (p1 + c) + p1 * (p2 + c) + p2 * (p0 + c);
  p0 += d;
  p1 += d;
  p2 += d;
  return fract32((p0 + p1) * p2);
}

Result<LodPolicy> lodPolicy(const LodScreenConfig& c) {
  IE_TRY(checkCommon(c.hysteresis, c.transitionSeconds));
  const std::array<double, 4> t{c.meshPixels, c.simplifiedPixels, c.advancedPixels, c.cullPixels};
  for (double v : t)
    if (!std::isfinite(v) || v < 0) return fail("lod pixel thresholds must be finite and >= 0");
  if (!(t[0] > t[1] && t[1] > t[2] && t[2] > t[3]))
    return fail("lod pixel thresholds must descend strictly: mesh > simplified > advanced > cull");
  return LodPolicy{false, t, c.hysteresis, c.transitionSeconds};
}

Result<LodPolicy> lodPolicy(const LodDistanceConfig& c) {
  IE_TRY(checkCommon(c.hysteresis, c.transitionSeconds));
  const std::array<double, 4> d{c.meshMax, c.simplifiedMax, c.advancedMax, c.lightweightMax};
  for (double v : d)
    if (!std::isfinite(v) || !(v > 0)) return fail("lod distances must be finite and > 0");
  if (!(d[0] < d[1] && d[1] < d[2] && d[2] < d[3]))
    return fail("lod distances must ascend strictly: mesh < simplified < advanced < lightweight");
  return LodPolicy{true, {1 / d[0], 1 / d[1], 1 / d[2], 1 / d[3]}, c.hysteresis, c.transitionSeconds};
}

int decideLevel(double value, int current, const LodPolicy& p) {
  const int coarser = levelForValue(value, p.thresholds, 1 - p.hysteresis);
  if (coarser > current) return coarser;
  const int finer = levelForValue(value, p.thresholds, 1 + p.hysteresis);
  if (finer < current) return finer;
  return current;
}

int initialLevel(double value, const LodPolicy& p) { return levelForValue(value, p.thresholds, 1); }

double projectedDiameter(double r, double viewDepth, double pixelScale, bool orthographic) {
  if (orthographic) return 2 * r * pixelScale;
  return (2 * r * pixelScale) / std::max(viewDepth - r, std::max(r * 0.05, 1e-6));
}

}  // namespace ie::base
