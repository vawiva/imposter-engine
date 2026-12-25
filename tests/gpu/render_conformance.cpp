// Render conformance (conformance/README.md §2): draws every case of conformance/cases.json with
// ie::render's impostor renderer and compares the debug view with the reference image using the
// suite's tolerances. With a pack directory argument, the packs are taken from there instead (the
// C++ bakes of the same sources), checking C++-baked packs against the TypeScript references.
// usage: ie_render_conformance <repoRoot> <artifactDir> [packDir]
// Exit codes: 0 pass, 1 fail, 77 no GPU (blocked).
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "ie/format/image.h"
#include "ie/format/json.h"
#include "ie/format/pack.h"
#include "ie/render/impostor.h"

namespace fs = std::filesystem;
using namespace ie;
using format::Json;

namespace {

std::vector<uint8_t> load(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
base::Vec3 vec3(const Json& a) { return {a.array[0].number, a.array[1].number, a.array[2].number}; }

struct Metrics {
  double iou, mean, bad;
  int covered;
};

// Same comparison as the TypeScript suite (tests/e2e/conformance.spec.ts compareImages).
Metrics compare(const std::vector<uint8_t>& ref, const std::vector<uint8_t>& img, double badThreshold) {
  int inter = 0, uni = 0, bad = 0;
  double sum = 0;
  for (size_t i = 0; i + 3 < ref.size(); i += 4) {
    const bool a = ref[i + 3] > 0, b = img[i + 3] > 0;
    if (a || b) ++uni;
    if (!(a && b)) continue;
    ++inter;
    int mx = 0;
    for (int k = 0; k < 3; ++k) {
      const int d = std::abs(int(ref[i + size_t(k)]) - int(img[i + size_t(k)]));
      sum += d;
      mx = std::max(mx, d);
    }
    if (mx > badThreshold) ++bad;
  }
  return {uni ? double(inter) / uni : 1.0, inter ? sum / (3.0 * inter) : 0.0, inter ? double(bad) / inter : 0.0, inter};
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const fs::path root = argv[1], art = argv[2];
  const fs::path packDir = argc > 3 ? fs::path(argv[3]) : fs::path();
  fs::create_directories(art);
  const auto specBytes = load(root / "conformance/cases.json");
  auto spec = format::parseStrictJson(std::string_view(reinterpret_cast<const char*>(specBytes.data()), specBytes.size()));
  if (!spec) { std::printf("FAIL: cases.json: %s\n", spec.error().message.c_str()); return 1; }
  const Json& tol = *spec->find("tolerance");
  const double minIoU = tol.find("minCoverageIoU")->number, maxMean = tol.find("maxMeanAbsDiff")->number;
  const double maxBad = tol.find("maxBadPixelFraction")->number, badThreshold = tol.find("badPixelThreshold")->number;

  auto device = rhi::Device::createHeadless();
  if (!device) { std::printf("BLOCKED: %s\n", device.error().message.c_str()); return 77; }
  std::printf("adapter: %s | %s | %s%s\n", device->info().device.c_str(), device->info().driver.c_str(), device->info().backend.c_str(),
              device->info().software ? " (software)" : "");
  auto renderer = render::ImpostorRenderer::create(*device);
  if (!renderer) { std::printf("FAIL: %s\n", renderer.error().message.c_str()); return 1; }
  render::GBuffer gb;
  std::map<std::string, format::PackContents> packs;
  std::string current;
  int failures = 0, count = 0;
  double worstIoU = 1, worstMean = 0, worstBad = 0;
  for (const Json& c : spec->find("cases")->array) {
    const std::string id = c.find("id")->string, packRel = c.find("pack")->string;
    const fs::path packFile = packDir.empty() ? root / "conformance" / packRel : packDir / fs::path(packRel).filename();
    if (!packs.count(packRel)) {
      auto pack = format::readPack(load(packFile));
      if (!pack) { std::printf("FAIL %s: %s: %s\n", id.c_str(), packFile.string().c_str(), pack.error().message.c_str()); ++failures; continue; }
      packs.emplace(packRel, std::move(pack).value());
    }
    const format::PackContents& pack = packs.at(packRel);
    if (current != packRel) {
      if (auto r = renderer->setAsset(pack.assets[0]); !r) { std::printf("FAIL %s: %s\n", id.c_str(), r.error().message.c_str()); return 1; }
      current = packRel;
    }
    const Json& cam = *c.find("camera");
    const uint32_t w = uint32_t(c.find("width")->number), h = uint32_t(c.find("height")->number);
    render::View view;
    view.cameraPos = vec3(*cam.find("position"));
    view.viewProj = render::perspective(cam.find("fovY")->number * M_PI / 180.0, double(w) / h, cam.find("near")->number, cam.find("far")->number) *
                    render::lookAt(view.cameraPos, vec3(*cam.find("target")), vec3(*cam.find("up")));
    view.width = w;
    view.height = h;
    const Json& in = *c.find("instance");
    render::Instance inst;
    inst.position = vec3(*in.find("position"));
    for (int k = 0; k < 4; ++k) inst.rotation[size_t(k)] = in.find("rotation")->array[size_t(k)].number;
    inst.scale = in.find("scale")->number;
    if (const Json* anim = c.find("animation")) {
      const std::string clip = anim->find("clip")->string;
      for (size_t k = 0; k < pack.assets[0].clips.size(); ++k)
        if (pack.assets[0].clips[k].id == clip || pack.assets[0].clips[k].name == clip) inst.clip = int(k);
      inst.phase = anim->find("phase")->number;
      inst.time = anim->find("time")->number;
    }
    const std::string v = c.find("view")->string;
    const render::DebugView dv = v == "normal" ? render::DebugView::Normal : v == "position" ? render::DebugView::Position
                                 : v == "orm" ? render::DebugView::Orm : render::DebugView::Albedo;
    const int steps = int(c.find("quality")->find("parallaxSteps")->number);
    const bool filter = c.find("quality")->find("depthFilter")->string != "nearest";
    if (auto r = renderer->render(gb, view, inst, dv, steps, filter); !r) { std::printf("FAIL %s: %s\n", id.c_str(), r.error().message.c_str()); ++failures; continue; }
    auto img = device->readRgba8(gb.albedo, w, h);
    if (!img) { std::printf("FAIL %s: %s\n", id.c_str(), img.error().message.c_str()); ++failures; continue; }
    auto ref = format::decodePng(load(root / "conformance" / c.find("reference")->string));
    if (!ref) { std::printf("FAIL %s: reference: %s\n", id.c_str(), ref.error().message.c_str()); ++failures; continue; }
    const Metrics m = compare(ref->rgba, *img, badThreshold);
    const bool ok = m.covered > 200 && m.iou >= minIoU && m.mean <= maxMean && m.bad <= maxBad;
    worstIoU = std::min(worstIoU, m.iou), worstMean = std::max(worstMean, m.mean), worstBad = std::max(worstBad, m.bad);
    if (auto png = format::encodePng(*img, w, h); png) {
      std::ofstream(art / (id + ".png"), std::ios::binary).write(reinterpret_cast<const char*>(png->data()), std::streamsize(png->size()));
    }
    if (!ok) {
      std::printf("FAIL %s: IoU %.4f, mean %.2f, bad %.4f, covered %d\n", id.c_str(), m.iou, m.mean, m.bad, m.covered);
      ++failures;
    }
    ++count;
  }
  std::printf("%s: %d cases, %d failed; worst IoU %.4f (min %.2f), mean |diff| %.2f (max %.0f), bad pixels %.4f (max %.2f)\n",
              failures ? "FAIL" : "PASS", count, failures, worstIoU, minIoU, worstMean, maxMean, worstBad, maxBad);
  return failures ? 1 : 0;
}
