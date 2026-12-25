#include "viewport.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace ie::editor {
namespace {
ImTextureRef textureRef(const wgpu::TextureView& v) { return ImTextureRef(ImTextureID(reinterpret_cast<intptr_t>(v.Get()))); }
}  // namespace

Viewport::Viewport(rhi::Device& device) : dev_(device) {
  if (auto r = render::ImpostorRenderer::create(device)) impostor_.emplace(std::move(r).value());
  else lastError = r.error().message;
  if (auto l = render::LightingPass::create(device)) meshLight_.emplace(std::move(l).value());
  // Compile the mesh pipelines now, not when the first model is shown (that stalled the UI ~0.5 s).
  if (auto r = bake::CaptureRenderer::create(device, emptyModel_)) mesh_.emplace(std::move(r).value());
  else lastError = r.error().message;
  if (auto l = render::LightingPass::create(device)) impLight_.emplace(std::move(l).value());
}

void Viewport::setContent(std::shared_ptr<const sceneio::Model> model, std::shared_ptr<const bake::PreparedTextures> textures,
                          std::shared_ptr<const render::PreparedImpostor> baked, double alphaCutoff) {
  lastError.clear();
  if (alphaCutoff != alphaCutoff_) posedClip_ = -2;  // the material alpha test follows the asset cutoff
  alphaCutoff_ = alphaCutoff;
  if (model != model_) {
    model_ = std::move(model);
    posedClip_ = -2;
    if (mesh_) mesh_->setModel(model_ ? *model_ : emptyModel_, std::move(textures));
    texturesReady_ = false;
    if (model_) {
      if (auto p = sceneio::poseModel(*model_, -1, 0)) {
        for (int k = 0; k < 3; ++k) center_[size_t(k)] = (p->min[size_t(k)] + p->max[size_t(k)]) * 0.5;
        radius_ = sceneio::sphereRadius(*p, center_);
        frame();
      }
    }
  }
  if (baked != baked_) {
    baked_ = std::move(baked);
    hasImpostor_ = false;
    clipNames_.clear();
    if (baked_ && impostor_) {
      if (auto r = impostor_->setAsset(*baked_); !r) lastError = r.error().message;
      else hasImpostor_ = true;
      for (const auto& c : baked_->meta.clips) clipNames_.push_back(c.name);
      if (!model_) {
        center_ = baked_->meta.center;
        radius_ = baked_->meta.bounds.sphereRadius;
        frame();
      }
    }
  }
  clip_ = clipNames_.empty() ? -1 : std::min(std::max(clip_, 0), int(clipNames_.size()) - 1);
}

void Viewport::frame() { distance_ = std::max(radius_ * 3.0, 1e-3); }

void Viewport::renderImages(uint32_t w, uint32_t h, double time) {
  lastFrameDraws = 0;
  lastError.clear();  // errors are per frame; a fixed problem must not stay on screen
  const base::Vec3 eye{center_[0] + distance_ * std::cos(pitch_) * std::sin(yaw_), center_[1] + distance_ * std::sin(pitch_),
                       center_[2] + distance_ * std::cos(pitch_) * std::cos(yaw_)};
  const double nearZ = std::max(distance_ - radius_ * 1.5, distance_ * 0.01), farZ = distance_ + radius_ * 2;
  const base::Mat4 vp = render::perspective(40.0 * M_PI / 180.0, double(w) / h, nearZ, farZ) * render::lookAt(eye, center_, {0, 1, 0});
  const wgpu::Device& d = dev_.get();
  const double clipTime = time;
  // Textures of a new model upload one per frame (a 2048² texture with mips is tens of MB).
  if (mesh_ && model_ && !texturesReady_) texturesReady_ = !mesh_->uploadNextTexture();
  if (mode != ViewMode::Impostor && mesh_ && model_ && texturesReady_) {
    // Pose the mesh: the selected clip (by name) at the playback time, else the rest pose.
    int animIndex = -1;
    if (clip_ >= 0 && size_t(clip_) < clipNames_.size())
      for (size_t k = 0; k < model_->animations.size(); ++k)
        if (model_->animations[k].name == clipNames_[size_t(clip_)]) animIndex = int(k);
    const double t = animIndex >= 0 ? std::fmod(clipTime, model_->animations[size_t(animIndex)].duration) : 0.0;
    if (animIndex != posedClip_ || (animIndex >= 0 && t != posedTime_)) {
      if (auto pose = sceneio::poseModel(*model_, animIndex, t)) {
        bake::CaptureContext ctx;
        ctx.center = center_;
        ctx.halfExtent = radius_ * 1.01;
        ctx.alphaCutoff = alphaCutoff_;
        if (auto r = mesh_->beginPose(*pose, ctx); !r) lastError = r.error().message;
      } else {
        lastError = pose.error().message;
      }
      posedClip_ = animIndex;
      posedTime_ = t;
    }
    meshGb_.ensure(d, w, h);
    if (auto r = mesh_->renderView(vp, eye, meshGb_.albedo, meshGb_.normal, meshGb_.depth, w, h); !r) lastError = r.error().message;
    if (meshLight_) {
      if (auto r = meshLight_->run(meshGb_.albedo, meshGb_.normal, w, h); !r) lastError = r.error().message;
      meshView_ = meshLight_->output().CreateView();
    }
    ++lastFrameDraws;
  }
  if (mode != ViewMode::Mesh && impostor_ && impLight_) {
    render::View view{vp, eye, w, h};
    render::Instance inst;
    inst.clip = clip_;
    inst.time = clipTime;
    if (hasImpostor_) {
      if (auto r = impostor_->render(impGb_, view, inst); !r) lastError = r.error().message;
    } else {
      impGb_.ensure(d, w, h);
      // Nothing baked yet: an empty (background) image.
      if (auto r = impostor_->render(impGb_, view, inst); !r) lastError = r.error().message;
    }
    if (auto r = impLight_->run(impGb_.albedo, impGb_.normal, w, h); !r) lastError = r.error().message;
    impView_ = impLight_->output().CreateView();
    ++lastFrameDraws;
  }
}

void Viewport::draw(double time) {
  static double playTime = 0, lastTime = 0;
  if (playing_) playTime += time - lastTime;
  lastTime = time;
  ImGui::RadioButton("Mesh", reinterpret_cast<int*>(&mode), int(ViewMode::Mesh));
  ImGui::SameLine();
  ImGui::RadioButton("Impostor", reinterpret_cast<int*>(&mode), int(ViewMode::Impostor));
  ImGui::SameLine();
  ImGui::RadioButton("Compare", reinterpret_cast<int*>(&mode), int(ViewMode::Split));
  if (!clipNames_.empty()) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140);
    if (ImGui::BeginCombo("##clip", clipNames_[size_t(std::max(clip_, 0))].c_str())) {
      for (int k = 0; k < int(clipNames_.size()); ++k)
        if (ImGui::Selectable(clipNames_[size_t(k)].c_str(), k == clip_)) clip_ = k;
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Play", &playing_);
  }
  ImGui::SameLine();
  if (ImGui::Button("Frame (F)") || (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_F, false))) frame();
  if (!hasImpostor_) {
    ImGui::SameLine();
    ImGui::TextDisabled("not baked yet: bake to see the impostor");
  }
  if (!lastError.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", lastError.c_str());

  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const uint32_t w = uint32_t(std::max(avail.x, 16.0f)), h = uint32_t(std::max(avail.y, 16.0f));
  if (!model_ && !hasImpostor_) {
    ImGui::TextDisabled("Import a glTF model (File > Import Model, Ctrl+I) and select it in Content.");
    return;
  }
  renderImages(w, h, playTime);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##viewport", ImVec2(float(w), float(h)), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 end(origin.x + float(w), origin.y + float(h));
  if (mode == ViewMode::Mesh && meshView_) dl->AddImage(textureRef(meshView_), origin, end);
  if (mode == ViewMode::Impostor && impView_) dl->AddImage(textureRef(impView_), origin, end);
  if (mode == ViewMode::Split && meshView_ && impView_) {
    const float sx = origin.x + float(w) * split;
    dl->AddImage(textureRef(meshView_), origin, ImVec2(sx, end.y), ImVec2(0, 0), ImVec2(split, 1));
    dl->AddImage(textureRef(impView_), ImVec2(sx, origin.y), end, ImVec2(split, 0), ImVec2(1, 1));
    dl->AddLine(ImVec2(sx, origin.y), ImVec2(sx, end.y), IM_COL32(255, 200, 60, 255), 2.0f);
    dl->AddText(ImVec2(origin.x + 8, origin.y + 6), IM_COL32(230, 230, 230, 255), "mesh");
    dl->AddText(ImVec2(end.x - 70, origin.y + 6), IM_COL32(230, 230, 230, 255), "impostor");
  }
  // Camera: left drag orbits (near the divider in Compare: moves it), wheel zooms.
  const ImGuiIO& io = ImGui::GetIO();
  static bool draggingSplit = false;
  if (ImGui::IsItemActivated())
    draggingSplit = mode == ViewMode::Split && std::abs(io.MousePos.x - (origin.x + float(w) * split)) < 8;
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) {
    if (draggingSplit) {
      split = std::clamp((io.MousePos.x - origin.x) / float(w), 0.02f, 0.98f);
    } else {
      yaw_ -= io.MouseDelta.x * 0.01;
      pitch_ = std::clamp(pitch_ + io.MouseDelta.y * 0.01, -1.5, 1.5);
    }
  }
  if (ImGui::IsItemHovered() && io.MouseWheel != 0) distance_ = std::max(distance_ * std::pow(0.9, io.MouseWheel), radius_ * 0.2);
}

}  // namespace ie::editor
