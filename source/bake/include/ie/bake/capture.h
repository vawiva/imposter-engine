#pragma once
// GPU capture of one view (docs/03 §3): orthographic camera at C + 2H·d oriented by the shared
// capture basis, window ±H over the core pixels (±H·tileSize/frameSize over the tile), near/far
// covering [−H, H]. One draw writes all maps at once (albedo sRGB, asset-local normal, 16-bit signed
// depth, ORM, emissive sRGB) as raw RGBA8 with no lighting or tone mapping, a WGSL port of the
// TypeScript baker's capture material (packages/baker/src/webgpu). Rows are top-down.
// Not thread-safe; owns GPU resources tied to one rhi::Device.

#include <memory>
#include <string>

#include "ie/bake/imageops.h"
#include "ie/base/math.h"
#include "ie/rhi/device.h"
#include "ie/sceneio/scene.h"

namespace ie::bake {

struct CaptureContext {
  base::Vec3 center{};
  double halfExtent = 1;
  int size = 0;  ///< capture target size in pixels (tileSize · supersample)
  int tileSize = 0;
  int frameSize = 0;
  double alphaCutoff = 0.5;
  bool emissive = false;
};

class CaptureRenderer {
 public:
  /// Uploads the model's textures and materials. `model` must outlive the renderer.
  static Result<CaptureRenderer> create(rhi::Device& device, const sceneio::Model& model);
  CaptureRenderer(CaptureRenderer&&) noexcept;
  CaptureRenderer& operator=(CaptureRenderer&&) noexcept;
  ~CaptureRenderer();

  /// Uploads the geometry of one pose and sets the capture context.
  Result<void> beginPose(const sceneio::PosedScene& pose, const CaptureContext& ctx);
  /// Renders all maps of view direction `d` with basis `b`; maps[Emissive] only when ctx.emissive.
  Result<FrameCapture> capture(const base::Vec3& d, const base::Basis& b);

 private:
  struct Impl;
  explicit CaptureRenderer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace ie::bake
