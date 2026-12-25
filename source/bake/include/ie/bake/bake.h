#pragma once
// Bake coordinator (port of packages/baker/src/pipeline.ts and settings.ts): validate settings →
// shared bounds over all poses → capture (pose × view) → resolve + dilate → silhouette bands →
// NeutralAsset, ready for format::writePack. Not thread-safe; runs on the caller's thread with its
// own rhi::Device (the editor runs it on the bake thread). Cancellation is checked between frames.

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "ie/format/pack.h"
#include "ie/rhi/device.h"
#include "ie/sceneio/scene.h"

namespace ie::bake {

using base::Result;

enum class ProjectionChoice { Auto, Hemisphere, Sphere };
enum class EmissiveChoice { Auto, On, Off };

/// Bake settings (docs/01 "Default controls"); defaults are the "balanced" preset.
struct BakeSettings {
  std::string id;    ///< [a-z0-9][a-z0-9_-]{0,63}
  std::string name;
  int gridSize = 8, frameSize = 128, gutter = 8;
  int supersample = 2;  ///< 1..4
  ProjectionChoice projection = ProjectionChoice::Auto;
  bool strips = true;
  int stripCount = 8;
  double alphaCutoff = 0.5;
  EmissiveChoice emissive = EmissiveChoice::Auto;
  std::vector<int> clips;  ///< animation indices to bake; empty = static rest pose
  double animationFps = 12;
  int maxSamplesPerClip = 24;
  uint64_t maxBytes = 256ull << 20;  ///< decoded texture budget per asset
  bool allowOverBudget = false;
};

/// Applies a named preset ("lightweight", "balanced", "high"); false for an unknown name.
bool applyPreset(BakeSettings& s, const std::string& preset);
/// Turns a display or file name into a valid asset id.
std::string slugId(const std::string& name);

/// Errors block the bake; warnings go to the report.
struct Preflight {
  std::vector<std::string> errors, warnings;
  uint64_t textureBytes = 0;
};
Preflight preflight(const BakeSettings& s, int frames, bool emissive, uint32_t maxTextureSize);

struct BakeProgress {
  int completed = 0, total = 0;
  std::string phase;  ///< "bounds", "capture", "ready"
};

struct BakeResult {
  format::NeutralAsset asset;
  std::vector<std::string> warnings;
  double bakeSeconds = 0;
};

/// Bakes `model` into a neutral asset. `cancel` (optional) is polled between frames.
Result<BakeResult> bakeModel(rhi::Device& device, const sceneio::Model& model, const BakeSettings& settings,
                             const std::function<void(const BakeProgress&)>& onProgress = {},
                             const std::atomic<bool>* cancel = nullptr);

}  // namespace ie::bake
