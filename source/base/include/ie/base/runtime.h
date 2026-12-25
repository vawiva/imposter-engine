#pragma once
// Runtime scalar functions every impostor renderer implements (docs/IMPOSTOR-SHADING.md): pose-layer
// texture layout, animation sample, clip cross-fade, dither thresholds, LOD policy and projected
// size. Port of packages/core/src/shading.ts and lod.ts; checked against conformance/vectors.json.
// All functions are pure and thread-safe.

#include <array>

#include "ie/base/math.h"
#include "ie/base/result.h"

namespace ie::base {

/// Runtime texture layout: one array layer per pose, its N×N views as tiles in row-major order.
struct PoseLayerLayout {
  int gridSize;
  int frameSize;
  int gutter;
};
/// Width = height of one pose layer: N·(frameSize + 2·gutter).
int poseLayerSize(const PoseLayerLayout& l);
/// Top-left texture coordinate in a pose layer of core uv (top-left, [0,1]²) of view `view`.
Vec2 poseLayerUV(int view, const Vec2& uv, const PoseLayerLayout& l);

/// Per-instance animation state.
struct AnimationParams {
  double phase0;           ///< phase at time 0, cycles in [0, 1)
  double cyclesPerSecond;  ///< playback speed / clip duration
  int firstSample;         ///< first pose layer of the clip (clip.firstFrame / N²)
  int sampleCount;         ///< pose layers of the clip; 0 = static asset
};
/// Pose layer shown at `time`: firstSample + min(floor(fract(phase0 + time·rate)·count), count − 1).
int animationLayer(const AnimationParams& a, double time);
/// New-clip weight of a cross-fade: clamp((time − fadeStart)·invDuration, 0, 1); 1 when invDuration ≤ 0.
double crossFadeWeight(double time, double fadeStart, double invDuration);
/// LOD transition threshold of pixel (x, y), interleaved gradient noise in float32 (informative).
float lodDither(double x, double y);
/// Clip cross-fade threshold of pixel (x, y), Hoskins' hash12 in float32 (informative).
float clipDither(double x, double y);

/// LOD levels.
enum LodLevel : int { kLevelFull = 0, kLevelSimplified = 1, kLevelAdvanced = 2, kLevelLightweight = 3, kLevelCulled = 4 };

/// Screen-size LOD configuration (projected diameter in pixels).
struct LodScreenConfig {
  double meshPixels = 360, simplifiedPixels = 160, advancedPixels = 24, cullPixels = 2;
  double hysteresis = 0.1, transitionSeconds = 0.25;
};
/// Distance LOD configuration (world units).
struct LodDistanceConfig {
  double meshMax, simplifiedMax, advancedMax, lightweightMax;
  double hysteresis = 0.1, transitionSeconds = 0.25;
};
/// Normalized policy: descending thresholds on projected pixels or 1/distance for levels 0..3.
struct LodPolicy {
  bool distanceMetric;
  std::array<double, 4> thresholds;
  double hysteresis;
  double transitionSeconds;
};
/// Validates a configuration; fails with the rule it breaks.
Result<LodPolicy> lodPolicy(const LodScreenConfig& c);
Result<LodPolicy> lodPolicy(const LodDistanceConfig& c);
/// Level with hysteresis around the current level (boundary jitter never oscillates).
int decideLevel(double value, int current, const LodPolicy& p);
/// Level without hysteresis (first evaluation, teleports).
int initialLevel(double value, const LodPolicy& p);
/// Projected diameter of a sphere of radius r at view depth z (perspective, near side clamped) or orthographic.
double projectedDiameter(double r, double viewDepth, double pixelScale, bool orthographic);

}  // namespace ie::base
