#pragma once
// GPU capture of one view (docs/03 §3): orthographic camera at C + 2H·d oriented by the shared
// capture basis, window ±H over the core pixels (±H·tileSize/frameSize over the tile), near/far
// covering [−H, H]. One draw writes all maps at once (albedo sRGB, asset-local normal, 16-bit signed
// depth, ORM, emissive sRGB) as raw RGBA8 with no lighting or tone mapping, a WGSL port of the
// TypeScript baker's capture material (packages/baker/src/webgpu). Rows are top-down.
// Not thread-safe; owns GPU resources tied to one rhi::Device.

#include <map>
#include <memory>
#include <vector>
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

/// CPU-side texture preparation (mip chains per texture and colour space) that can run on any
/// thread, so a UI thread only uploads. Key: (texture index, sRGB).
struct PreparedTextures {
  std::map<std::pair<int, bool>, std::vector<std::vector<uint8_t>>> mips;
};
/// Builds the mip chains of every texture use in `model`'s materials. Pure, thread-safe.
std::shared_ptr<const PreparedTextures> prepareTextures(const sceneio::Model& model);

class CaptureRenderer {
 public:
  /// Uploads the model's textures and materials. `model` (and `prepared`, optional) must outlive the
  /// renderer; without `prepared`, mip chains are built on the calling thread on first use.
  static Result<CaptureRenderer> create(rhi::Device& device, const sceneio::Model& model,
                                        std::shared_ptr<const PreparedTextures> prepared = nullptr);
  CaptureRenderer(CaptureRenderer&&) noexcept;
  CaptureRenderer& operator=(CaptureRenderer&&) noexcept;
  ~CaptureRenderer();

  /// Switches to another model (and its prepared textures), keeping the compiled pipelines; textures
  /// upload on the next beginPose. `model` must outlive its use.
  void setModel(const sceneio::Model& model, std::shared_ptr<const PreparedTextures> prepared = nullptr);
  /// Uploads one not-yet-resident texture of the model (from `prepared` when given); returns false
  /// once all are resident. Lets a UI spread uploads over frames before the first beginPose.
  bool uploadNextTexture();
  /// Uploads the geometry of one pose and sets the capture context.
  Result<void> beginPose(const sceneio::PosedScene& pose, const CaptureContext& ctx);
  /// Renders all maps of view direction `d` with basis `b`; maps[Emissive] only when ctx.emissive.
  Result<FrameCapture> capture(const base::Vec3& d, const base::Basis& b);
  /// Viewport preview: renders the current pose with any camera into `albedo` and `normal`
  /// (RGBA8Unorm, RenderAttachment) and `depth` (Depth32Float), all `width`×`height`. Same material
  /// code as the capture, so the mesh preview and the bake agree.
  Result<void> renderView(const base::Mat4& viewProj, const base::Vec3& eye, const wgpu::Texture& albedo,
                          const wgpu::Texture& normal, const wgpu::Texture& depth, uint32_t width, uint32_t height);

 private:
  struct Impl;
  explicit CaptureRenderer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace ie::bake
