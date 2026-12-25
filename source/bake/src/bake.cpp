#include "ie/bake/bake.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

#include "ie/bake/capture.h"

namespace ie::bake {
namespace {

using base::fail;

std::string mib(uint64_t bytes) {
  char b[32];
  std::snprintf(b, sizeof b, "%.1f", double(bytes) / 1048576.0);
  return b;
}

// packages/core layout.ts: raw RGBA8 bytes of all pages of all maps.
uint64_t textureBytes(int frames, int gridSize, int tile, int maps) {
  const int maxRows = std::max(1, 4096 / tile);
  uint64_t bytes = 0;
  for (int first = 0; first < frames;) {
    const int rows = std::min(maxRows, (frames - first + gridSize - 1) / gridSize);
    bytes += uint64_t(gridSize) * tile * uint64_t(rows) * tile * 4;
    first += std::min(frames - first, rows * gridSize);
  }
  return bytes * uint64_t(maps);
}

}  // namespace

bool applyPreset(BakeSettings& s, const std::string& preset) {
  if (preset == "lightweight") s.gridSize = 4, s.frameSize = 128, s.gutter = 8;
  else if (preset == "balanced") s.gridSize = 8, s.frameSize = 128, s.gutter = 8;
  else if (preset == "high") s.gridSize = 8, s.frameSize = 256, s.gutter = 8;
  else return false;
  return true;
}

std::string slugId(const std::string& name) {
  std::string s;
  for (char c : name) s += char(c >= 'A' && c <= 'Z' ? c + 32 : c);
  for (const char* ext : {".glb", ".gltf"})
    if (s.size() > 5 && s.substr(s.size() - std::strlen(ext)) == ext) s.resize(s.size() - std::strlen(ext));
  std::string out;
  for (char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (ok) out += c;
    else if (out.empty() || out.back() != '-') out += '-';
  }
  while (!out.empty() && (out.front() == '-' || out.front() == '_')) out.erase(out.begin());
  while (!out.empty() && (out.back() == '-' || out.back() == '_')) out.pop_back();
  out = out.substr(0, 64);
  if (out.empty() || !((out[0] >= 'a' && out[0] <= 'z') || (out[0] >= '0' && out[0] <= '9'))) out = ("asset-" + (out.empty() ? std::string("0") : out)).substr(0, 64);
  return out;
}

Preflight preflight(const BakeSettings& s, int frames, bool emissive, uint32_t maxTextureSize) {
  Preflight p;
  if (!format::isAssetId(s.id)) p.errors.push_back("asset id \"" + s.id + "\" must match [a-z0-9][a-z0-9_-]{0,63}");
  if (s.gridSize < 4 || s.gridSize > 16) p.errors.push_back("views per axis must be 4..16");
  if (s.frameSize < 16 || s.frameSize > 512) p.errors.push_back("frame size must be 16..512 px");
  if (s.gutter < 0 || s.gutter > 32) p.errors.push_back("gutter must be 0..32 px");
  if (s.supersample < 1 || s.supersample > 4) p.errors.push_back("supersampling must be 1..4");
  if (s.strips && (s.stripCount < 1 || s.stripCount > 64)) p.errors.push_back("strip count must be 1..64");
  if (!(s.alphaCutoff >= 0 && s.alphaCutoff <= 1)) p.errors.push_back("alpha cutoff must be 0..1");
  const int tile = s.frameSize + 2 * s.gutter;
  if (uint32_t(tile * s.supersample) > maxTextureSize)
    p.errors.push_back("capture target " + std::to_string(tile * s.supersample) + " px exceeds the GPU limit " + std::to_string(maxTextureSize));
  const uint32_t pageLimit = std::min<uint32_t>(maxTextureSize, 4096);
  if (uint32_t(s.gridSize * tile) > pageLimit)
    p.errors.push_back("a page row of " + std::to_string(s.gridSize * tile) + " px exceeds " + std::to_string(pageLimit) + " px; lower views or frame size");
  if (s.gutter < 4) p.warnings.push_back("gutters below 4 px can bleed between views when the impostor is minified");
  if (!p.errors.empty()) return p;
  p.textureBytes = textureBytes(frames, s.gridSize, tile, emissive ? 5 : 4);
  if (p.textureBytes > s.maxBytes && !s.allowOverBudget)
    p.errors.push_back("needs " + mib(p.textureBytes) + " MiB of textures, over the " + mib(s.maxBytes) +
                       " MiB per-asset limit (allow over budget to continue)");
  else if (p.textureBytes > (128ull << 20))
    p.warnings.push_back("large asset: " + mib(p.textureBytes) + " MiB of textures");
  return p;
}

Result<BakeResult> bakeModel(rhi::Device& device, const sceneio::Model& model, const BakeSettings& s,
                             const std::function<void(const BakeProgress&)>& onProgress, const std::atomic<bool>* cancel) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto cancelled = [&] { return cancel && cancel->load(); };
  const auto progress = [&](const char* phase, int done, int total) {
    if (onProgress) onProgress({done, total, phase});
  };
  std::set<std::string> warnings(model.warnings.begin(), model.warnings.end());

  // Poses: the rest pose, or evenly spaced samples of each clip (duplicate end point excluded).
  struct PoseRef {
    int clip;
    double time;
  };
  std::vector<PoseRef> poses;
  std::vector<format::NeutralAsset::Clip> clips;
  std::set<std::string> clipIds;
  for (size_t i = 0; i < s.clips.size(); ++i) {
    const int ci = s.clips[i];
    if (ci < 0 || size_t(ci) >= model.animations.size()) return fail("animation clip " + std::to_string(ci) + " does not exist");
    const sceneio::Animation& a = model.animations[size_t(ci)];
    if (!(a.duration > 0)) return fail("clip \"" + a.name + "\" has no duration");
    const int samples = std::max(1, std::min(s.maxSamplesPerClip, int(std::ceil(a.duration * s.animationFps))));
    for (int k = 0; k < samples; ++k) poses.push_back({ci, a.duration * k / samples});
    std::string id = slugId(a.name.empty() ? "clip-" + std::to_string(i) : a.name);
    while (clipIds.count(id)) id = id.substr(0, 60) + "-" + std::to_string(i);
    clipIds.insert(id);
    clips.push_back({id, a.name.empty() ? "Clip " + std::to_string(i + 1) : a.name, a.duration, samples});
  }
  if (poses.empty()) poses.push_back({-1, 0});

  // Shared bounds over every pose before capturing (common C, R, H; no per-frame centre jumps).
  base::Vec3 mn{INFINITY, INFINITY, INFINITY}, mx{-INFINITY, -INFINITY, -INFINITY};
  for (size_t k = 0; k < poses.size(); ++k) {
    if (cancelled()) return fail("bake cancelled");
    progress("bounds", int(k), int(poses.size()));
    IE_TRY_ASSIGN(const sceneio::PosedScene ps, sceneio::poseModel(model, poses[k].clip, poses[k].time));
    for (int c = 0; c < 3; ++c) mn[size_t(c)] = std::min(mn[size_t(c)], ps.min[size_t(c)]), mx[size_t(c)] = std::max(mx[size_t(c)], ps.max[size_t(c)]);
  }
  const base::Vec3 center{(mn[0] + mx[0]) * 0.5, (mn[1] + mx[1]) * 0.5, (mn[2] + mx[2]) * 0.5};
  double radius = 0;
  for (const PoseRef& p : poses) {
    IE_TRY_ASSIGN(const sceneio::PosedScene ps, sceneio::poseModel(model, p.clip, p.time));
    radius = std::max(radius, sceneio::sphereRadius(ps, center));
  }
  const double H = radius * 1.01;

  const bool emissive = s.emissive == EmissiveChoice::On || (s.emissive == EmissiveChoice::Auto && sceneio::hasEmissive(model));
  const base::Projection projection =
      s.projection == ProjectionChoice::Hemisphere ? base::Projection::Hemisphere
      : s.projection == ProjectionChoice::Sphere   ? base::Projection::Sphere
      : (mn[1] >= -0.02 * (mx[1] - mn[1]) ? base::Projection::Hemisphere : base::Projection::Sphere);
  const int N = s.gridSize, views = N * N, frames = views * int(poses.size());
  const Preflight pf = preflight(s, frames, emissive, device.info().maxTextureDimension2D);
  if (!pf.errors.empty()) {
    std::string all;
    for (const auto& e : pf.errors) all += (all.empty() ? "" : "; ") + e;
    return fail(all);
  }
  warnings.insert(pf.warnings.begin(), pf.warnings.end());

  const int T = s.frameSize + 2 * s.gutter;
  const size_t tileBytes = size_t(T) * T * 4;
  format::NeutralAsset asset;
  for (int k = 0; k < kMapKinds; ++k)
    if (k != int(MapKind::Emissive) || emissive) asset.maps[size_t(k)].resize(size_t(frames) * tileBytes);
  std::vector<std::vector<Band>> silhouette;
  if (s.strips) silhouette.resize(size_t(frames));
  std::vector<base::Vec3> dirs;
  std::vector<base::Basis> bases;
  for (int v = 0; v < views; ++v) {
    dirs.push_back(base::viewDirection(v, N, projection));
    bases.push_back(base::captureBasis(dirs.back()));
  }
  IE_TRY_ASSIGN(CaptureRenderer renderer, CaptureRenderer::create(device, model));
  const CaptureContext ctx{center, H, T * s.supersample, T, s.frameSize, s.alphaCutoff, emissive};
  int done = 0;
  for (size_t k = 0; k < poses.size(); ++k) {
    IE_TRY_ASSIGN(const sceneio::PosedScene ps, sceneio::poseModel(model, poses[k].clip, poses[k].time));
    IE_TRY(renderer.beginPose(ps, ctx));
    for (int v = 0; v < views; ++v) {
      if (cancelled()) return fail("bake cancelled");
      IE_TRY_ASSIGN(const FrameCapture raw, renderer.capture(dirs[size_t(v)], bases[size_t(v)]));
      FrameCapture tile = resolveFrame(raw, T, s.supersample);
      dilateFrame(tile, T);
      const size_t f = k * size_t(views) + size_t(v);
      for (int m = 0; m < kMapKinds; ++m)
        if (!tile.maps[size_t(m)].empty()) std::copy(tile.maps[size_t(m)].begin(), tile.maps[size_t(m)].end(), asset.maps[size_t(m)].begin() + long(f * tileBytes));
      if (s.strips) silhouette[f] = analyzeBands(tile[MapKind::Albedo].data(), T, s.gutter, s.frameSize, s.stripCount);
      progress("capture", ++done, frames);
    }
  }
  const auto& albedo = asset.maps[size_t(MapKind::Albedo)];
  bool covered = false;
  for (size_t i = 3; i < albedo.size() && !covered; i += 4) covered = albedo[i] > 0;
  if (!covered) return fail("the bake produced no visible pixels (is the model empty, fully transparent or invisible?)");

  asset.id = s.id;
  asset.name = s.name.empty() ? s.id : s.name;
  asset.projection = projection;
  asset.gridSize = N;
  asset.frameSize = s.frameSize;
  asset.gutter = s.gutter;
  asset.center = center;
  asset.bounds = {mn, mx, radius, H};
  asset.alphaCutoff = s.alphaCutoff;
  asset.stripsProxy = s.strips;
  asset.stripCount = s.strips ? s.stripCount : 1;
  asset.clips = clips;
  asset.frameCount = frames;
  if (s.strips) asset.silhouette = std::move(silhouette);
  progress("ready", frames, frames);
  BakeResult r{std::move(asset), {warnings.begin(), warnings.end()},
               std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()};
  return r;
}

}  // namespace ie::bake
