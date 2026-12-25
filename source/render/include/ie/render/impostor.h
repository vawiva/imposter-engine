#pragma once
// ie::render: the editor's reference impostor renderer (docs/IMPOSTOR-SHADING.md, advanced level:
// quad proxy, three-frame selection, depth march with secant/bisection refinement, reference-surface
// blending, reconstructed depth) and the shared lighting pass of the viewports.
//
// Per-instance work (frame selection, proxy basis, pose layer) runs on the CPU in double precision
// with ie::base, exactly as specified for the vertex stage; the per-pixel work runs in WGSL.
// Output is a G-buffer: albedo (sRGB-encoded RGBA8, alpha = coverage), world normal (n·0.5+0.5)
// and depth, the same encoding the mesh preview writes, so one lighting pass shades both.
// Not yet implemented here: strip proxies, LOD dither windows, clip cross-fades, emissive output. Not thread-safe; tied to one rhi::Device.

#include <array>
#include <memory>
#include <vector>

#include "ie/base/math.h"
#include "ie/format/pack.h"
#include "ie/rhi/device.h"

namespace ie::render {

using base::Result;

/// A color + normal + depth target set of one size.
struct GBuffer {
  wgpu::Texture albedo, normal, depth;
  uint32_t width = 0, height = 0;
  /// (Re)creates the textures when the size changed.
  void ensure(const wgpu::Device& device, uint32_t width, uint32_t height);
};

/// Camera of a render, in pack/world space (the editor places instances in pack space).
struct View {
  base::Mat4 viewProj;  ///< WebGPU clip space (depth 0..1)
  base::Vec3 cameraPos{};
  uint32_t width = 0, height = 0;
};

/// One impostor instance (docs/IMPOSTOR-SHADING.md §1, §9).
struct Instance {
  base::Vec3 position{0, 0, 0};
  base::Quat rotation{0, 0, 0, 1};
  double scale = 1;
  int clip = -1;     ///< clip index, -1 = first pose (static)
  double time = 0;   ///< runtime clock, seconds
  double phase = 0;  ///< clip phase at time 0
};

/// Unlit debug views of §10 (written into the albedo target, display-encoded).
enum class DebugView { None = 0, Albedo = 1, Normal = 2, Position = 3, Orm = 4 };

/// CPU-side re-pack of an asset into pose layers with mip chains (§2), buildable on any thread so a
/// UI thread only uploads. Maps: albedo, normal, depth (one level), ORM.
struct PreparedImpostor {
  format::NeutralAsset meta;  ///< asset parameters; maps cleared
  uint32_t size = 0, layers = 0;
  std::array<std::vector<std::vector<uint8_t>>, 4> levels;  ///< per map: mip levels, each with all layers
};
/// Pure, thread-safe.
Result<std::shared_ptr<const PreparedImpostor>> prepareImpostor(const format::NeutralAsset& asset, uint32_t maxTextureSize = 16384);

class ImpostorRenderer {
 public:
  static Result<ImpostorRenderer> create(rhi::Device& device);
  ImpostorRenderer(ImpostorRenderer&&) noexcept;
  ImpostorRenderer& operator=(ImpostorRenderer&&) noexcept;
  ~ImpostorRenderer();

  /// Re-packs the asset into one texture-array layer per pose (§2) and uploads it.
  Result<void> setAsset(const format::NeutralAsset& asset);
  /// Uploads an asset prepared with prepareImpostor (GPU work only).
  Result<void> setAsset(const PreparedImpostor& prepared);
  bool hasAsset() const;
  /// Clears `target` and draws one instance into it. Instances seen from straight below a
  /// hemisphere asset are not drawn (no horizon view exists there).
  /// `depthFilter` = quality.depthFilter 'auto' (true) or 'nearest' (false).
  Result<void> render(GBuffer& target, const View& view, const Instance& instance, DebugView debug = DebugView::None,
                      int parallaxSteps = 12, bool depthFilter = true);

 private:
  struct Impl;
  explicit ImpostorRenderer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

/// Shades a G-buffer into a displayable RGBA8 texture (sRGB-encoded): a fixed key light plus ambient,
/// background colour where coverage is zero.
class LightingPass {
 public:
  static Result<LightingPass> create(rhi::Device& device);
  LightingPass(LightingPass&&) noexcept;
  LightingPass& operator=(LightingPass&&) noexcept;
  ~LightingPass();
  /// Lights `albedo` + `normal` (same size) into the output texture.
  Result<void> run(const wgpu::Texture& albedo, const wgpu::Texture& normal, uint32_t width, uint32_t height);
  /// The lit image (TextureBinding usage), valid after run().
  const wgpu::Texture& output() const;

 private:
  struct Impl;
  explicit LightingPass(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

/// Perspective projection for WebGPU clip space (depth 0..1), right-handed view looking down −Z.
base::Mat4 perspective(double fovYRadians, double aspect, double nearZ, double farZ);
/// View matrix looking from `eye` at `target`.
base::Mat4 lookAt(const base::Vec3& eye, const base::Vec3& target, const base::Vec3& up);

}  // namespace ie::render
