#pragma once
// Asset viewport: the source mesh and its impostor under one orbit camera and the same lighting, as
// Mesh, Impostor or Split (compare) views. Renders on the view device into textures that ImGui shows.
// UI thread only.

#include <memory>
#include <optional>
#include <string>

#include "ie/bake/capture.h"
#include "ie/render/impostor.h"
#include "ie/sceneio/scene.h"

namespace ie::editor {

enum class ViewMode { Mesh = 0, Impostor = 1, Split = 2 };

class Viewport {
 public:
  explicit Viewport(rhi::Device& device);

  /// Shows `model` and `baked` (either may be null), uploading only what changed. CPU preparation
  /// (mip chains, layer re-pack) is done by the caller off the UI thread.
  void setContent(std::shared_ptr<const sceneio::Model> model, std::shared_ptr<const bake::PreparedTextures> textures,
                  std::shared_ptr<const render::PreparedImpostor> baked, double alphaCutoff);
  /// Draws the viewport window contents (toolbar + image) and handles camera input.
  void draw(double time);
  void frame();  ///< recentres the camera on the content
  ViewMode mode = ViewMode::Split;
  float split = 0.5f;  ///< compare divider position, 0..1
  int lastFrameDraws = 0;  ///< renders issued in the last draw (for tests)
  std::string lastError;

 private:
  void renderImages(uint32_t w, uint32_t h, double time);

  rhi::Device& dev_;
  std::shared_ptr<const sceneio::Model> model_;
  std::shared_ptr<const render::PreparedImpostor> baked_;
  std::optional<bake::CaptureRenderer> mesh_;  // created once (pipelines compiled at startup), model swapped
  sceneio::Model emptyModel_;
  std::optional<render::ImpostorRenderer> impostor_;
  std::optional<render::LightingPass> meshLight_, impLight_;
  render::GBuffer meshGb_, impGb_;
  wgpu::TextureView meshView_, impView_;
  base::Vec3 center_{0, 0, 0};
  double radius_ = 1, alphaCutoff_ = 0.5;
  bool hasImpostor_ = false;
  std::vector<std::string> clipNames_;  // impostor clips (pose layers), matched to model animations by name
  int clip_ = -1;
  bool playing_ = true;
  double yaw_ = 0.6, pitch_ = 0.35, distance_ = 3;
  bool texturesReady_ = false;
  int posedClip_ = -2;
  double posedTime_ = -1;
};

}  // namespace ie::editor
