// imposter: headless command line for impostors.zip packs.
//   imposter validate <pack.zip>                 full read: limits, schema, semantics, digests, decode
//   imposter info <pack.zip>                     manifest summary (no image decode)
//   imposter convert <in.zip> <out.zip> [--codec png|webp-lossless] [--effort 0..6]
//   imposter bake <model.glb|.gltf> <out.zip> [options]   GPU bake; see usage() for options
// Exit codes: 0 ok, 1 pack/model rejected or I/O failure, 2 usage error, 3 no usable GPU (bake).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <chrono>
#include <map>

#include "ie/bake/bake.h"
#include "ie/format/pack.h"

namespace fs = std::filesystem;
using ie::base::Result;
using namespace ie::format;

namespace {

int usage() {
  std::fputs(
      "usage:\n"
      "  imposter validate <pack.zip>\n"
      "  imposter info <pack.zip>\n"
      "  imposter convert <in.zip> <out.zip> [--codec png|webp-lossless] [--effort 0..6]\n"
      "  imposter bake <model.glb|.gltf> <out.zip> [--id ID] [--name NAME] [--preset lightweight|balanced|high]\n"
      "        [--grid 4..16] [--frame 16..512] [--gutter 0..32] [--supersample 1..4] [--projection auto|hemisphere|sphere]\n"
      "        [--proxy strips|quad] [--strips 1..64] [--cutoff 0..1] [--emissive auto|on|off]\n"
      "        [--clip NAME|all] (repeatable) [--fps N] [--max-samples N] [--allow-over-budget]\n"
      "        [--codec png|webp-lossless] [--effort 0..6] [--report report.json]\n",
      stderr);
  return 2;
}

Result<std::vector<uint8_t>> readFile(const fs::path& p, uint64_t limit) {
  std::error_code ec;
  const uint64_t size = fs::file_size(p, ec);
  if (ec) return ie::base::fail("cannot read " + p.string() + ": " + ec.message());
  if (size > limit) return ie::base::fail(p.string() + " is " + std::to_string(size) + " bytes; the pack limit is " + std::to_string(limit));
  std::ifstream in(p, std::ios::binary);
  std::vector<uint8_t> data(size);
  if (!in.read(reinterpret_cast<char*>(data.data()), std::streamsize(size))) return ie::base::fail("cannot read " + p.string());
  return data;
}

// Atomic write: temp file next to the target, then rename over it (AGENTS.md §4).
Result<void> writeFileAtomic(const fs::path& target, const std::vector<uint8_t>& data) {
  const fs::path tmp = target.string() + ".tmp-imposter";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size())) || !out.flush())
      return ie::base::fail("cannot write " + tmp.string());
  }
  std::error_code ec;
  fs::rename(tmp, target, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return ie::base::fail("cannot replace " + target.string());
  }
  return {};
}

int rejected(const std::string& what, const std::string& msg) {
  std::fprintf(stderr, "%s: %s\n", what.c_str(), msg.c_str());
  return 1;
}

int validate(const fs::path& path) {
  const ReadOptions opts;
  auto bytes = readFile(path, opts.zip.maxArchiveBytes);
  if (!bytes) return rejected("error", bytes.error().message);
  auto pack = readPack(*bytes, opts);
  if (!pack) return rejected("pack rejected", pack.error().message);
  std::printf("OK %s: format %s, %zu asset(s)\n", path.string().c_str(), versionString(pack->sourceVersion), pack->assets.size());
  return 0;
}

int info(const fs::path& path) {
  const ReadOptions opts;
  auto bytes = readFile(path, opts.zip.maxArchiveBytes);
  if (!bytes) return rejected("error", bytes.error().message);
  auto zip = ZipArchive::open(*bytes, opts.zip);
  if (!zip) return rejected("pack rejected", zip.error().message);
  auto text = zip->read("manifest.json");
  if (!text) return rejected("pack rejected", text.error().message);
  auto utf8 = decodeUtf8Strict(*text);
  if (!utf8) return rejected("pack rejected", utf8.error().message);
  auto json = parseStrictJson(*utf8);
  if (!json) return rejected("pack rejected", json.error().message);
  auto m = readManifest(*json);
  if (!m) return rejected("pack rejected", m.error().message);
  std::printf("format %s, producer %s %s, %zu asset(s)\n", versionString(m->sourceVersion), m->manifest.producerName.c_str(),
              m->manifest.producerVersion.c_str(), m->manifest.assets.size());
  for (const AssetEntry& a : m->manifest.assets) {
    std::printf("  %s \"%s\": %s %dx%d views, frame %d px + gutter %d, %d frames on %zu page(s), %zu clip(s), %s, proxy %s%s\n",
                a.id.c_str(), a.name.c_str(), a.projection == Projection::Sphere ? "sphere" : "hemisphere", a.gridSize, a.gridSize,
                a.frameSize, a.gutter, a.frameCount, a.pages.size(), a.clips.size(), codecName(a.textureCodec),
                a.stripsProxy ? "strips" : "quad", a.pages[0].maps[size_t(MapKind::Emissive)] ? ", emissive" : "");
  }
  return 0;
}

int convert(const fs::path& in, const fs::path& out, const WriteOptions& wopts) {
  const ReadOptions opts;
  auto bytes = readFile(in, opts.zip.maxArchiveBytes);
  if (!bytes) return rejected("error", bytes.error().message);
  auto pack = readPack(*bytes, opts);
  if (!pack) return rejected("pack rejected", pack.error().message);
  auto written = writePack(pack->assets, wopts);
  if (!written) return rejected("cannot write pack", written.error().message);
  if (auto w = writeFileAtomic(out, written->bytes); !w) return rejected("error", w.error().message);
  std::printf("wrote %s (%s, %zu bytes)\n", out.string().c_str(), codecName(wopts.codec), written->bytes.size());
  return 0;
}

std::string jsonEscape(const std::string& s) {
  Json j = Json::makeString(s);
  return toJsonText(j);
}

int bakeCommand(const std::vector<std::string>& args) {
  namespace ib = ie::bake;
  const fs::path modelPath(args[1]), outPath(args[2]);
  ib::BakeSettings s;
  s.id = ib::slugId(modelPath.filename().string());
  s.name = modelPath.stem().string();
  WriteOptions w;
  std::string reportPath;
  std::vector<std::string> clipNames;
  for (size_t i = 3; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a == "--allow-over-budget") { s.allowOverBudget = true; continue; }
    if (i + 1 >= args.size()) return usage();
    const std::string& v = args[++i];
    try {
      if (a == "--id") s.id = v;
      else if (a == "--name") s.name = v;
      else if (a == "--preset") { if (!ib::applyPreset(s, v)) return usage(); }
      else if (a == "--grid") s.gridSize = std::stoi(v);
      else if (a == "--frame") s.frameSize = std::stoi(v);
      else if (a == "--gutter") s.gutter = std::stoi(v);
      else if (a == "--supersample") s.supersample = std::stoi(v);
      else if (a == "--projection") s.projection = v == "hemisphere" ? ib::ProjectionChoice::Hemisphere : v == "sphere" ? ib::ProjectionChoice::Sphere : ib::ProjectionChoice::Auto;
      else if (a == "--proxy") s.strips = v != "quad";
      else if (a == "--strips") s.stripCount = std::stoi(v);
      else if (a == "--cutoff") s.alphaCutoff = std::stod(v);
      else if (a == "--emissive") s.emissive = v == "on" ? ib::EmissiveChoice::On : v == "off" ? ib::EmissiveChoice::Off : ib::EmissiveChoice::Auto;
      else if (a == "--clip") clipNames.push_back(v);
      else if (a == "--fps") s.animationFps = std::stod(v);
      else if (a == "--max-samples") s.maxSamplesPerClip = std::stoi(v);
      else if (a == "--codec") w.codec = v == "webp-lossless" ? TextureCodec::WebpLossless : TextureCodec::Png;
      else if (a == "--effort") w.webpEffort = std::stoi(v);
      else if (a == "--report") reportPath = v;
      else return usage();
    } catch (...) {  // std::stoi/stod on a bad number
      return usage();
    }
  }
  auto model = ie::sceneio::importGltf(modelPath);
  if (!model) return rejected("model rejected", model.error().message);
  for (const std::string& name : clipNames) {
    for (size_t k = 0; k < model->animations.size(); ++k)
      if (name == "all" || model->animations[k].name == name) s.clips.push_back(int(k));
    if (name != "all" && std::none_of(model->animations.begin(), model->animations.end(), [&](const auto& an) { return an.name == name; })) {
      std::string list;
      for (const auto& an : model->animations) list += (list.empty() ? "" : ", ") + an.name;
      return rejected("error", "the model has no clip \"" + name + "\" (clips: " + (list.empty() ? "none" : list) + ")");
    }
  }
  auto device = ie::rhi::Device::createHeadless();
  if (!device) {
    rejected("error", device.error().message);
    return 3;
  }
  const auto& gpu = device->info();
  std::fprintf(stderr, "GPU: %s | %s | %s%s\n", gpu.device.c_str(), gpu.driver.c_str(), gpu.backend.c_str(), gpu.software ? " (software)" : "");
  int lastPct = -1;
  auto baked = ib::bakeModel(*device, *model, s, [&](const ib::BakeProgress& p) {
    const int pct = p.total ? p.completed * 100 / p.total : 0;
    if (p.phase == "capture" && pct / 10 != lastPct / 10) { std::fprintf(stderr, "  capture %d%% (%d/%d frames)\n", pct, p.completed, p.total); lastPct = pct; }
  });
  if (!baked) return rejected("bake failed", baked.error().message);
  const auto t1 = std::chrono::steady_clock::now();
  w.producerName = "ImposterEngine";
  auto written = writePack(std::span<const NeutralAsset>(&baked->asset, 1), w);
  if (!written) return rejected("cannot write pack", written.error().message);
  const double encodeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
  if (auto r = writeFileAtomic(outPath, written->bytes); !r) return rejected("error", r.error().message);
  for (const auto& warning : baked->warnings) std::fprintf(stderr, "warning: %s\n", warning.c_str());
  std::printf("wrote %s: %s, %d frames, %zu bytes, bake %.2f s + encode %.2f s\n", outPath.string().c_str(), baked->asset.id.c_str(),
              baked->asset.frameCount, written->bytes.size(), baked->bakeSeconds, encodeSeconds);
  if (!reportPath.empty()) {
    std::string j = "{\n";
    j += "  \"model\": " + jsonEscape(modelPath.filename().string()) + ",\n";
    j += "  \"pack\": " + jsonEscape(outPath.filename().string()) + ",\n";
    j += "  \"gpu\": {\"device\": " + jsonEscape(gpu.device) + ", \"driver\": " + jsonEscape(gpu.driver) + ", \"backend\": " +
         jsonEscape(gpu.backend) + ", \"software\": " + (gpu.software ? "true" : "false") + "},\n";
    j += "  \"asset\": {\"id\": " + jsonEscape(baked->asset.id) + ", \"frames\": " + std::to_string(baked->asset.frameCount) +
         ", \"gridSize\": " + std::to_string(s.gridSize) + ", \"frameSize\": " + std::to_string(s.frameSize) + ", \"gutter\": " +
         std::to_string(s.gutter) + ", \"supersample\": " + std::to_string(s.supersample) + ", \"codec\": " + jsonEscape(codecName(w.codec)) + "},\n";
    j += "  \"bakeSeconds\": " + toJsonText(Json::makeNumber(baked->bakeSeconds)) + ",\n";
    j += "  \"encodeSeconds\": " + toJsonText(Json::makeNumber(encodeSeconds)) + ",\n";
    j += "  \"packBytes\": " + std::to_string(written->bytes.size()) + ",\n";
    j += "  \"warnings\": [";
    for (size_t k = 0; k < baked->warnings.size(); ++k) j += (k ? ", " : "") + jsonEscape(baked->warnings[k]);
    j += "]\n}\n";
    if (auto r = writeFileAtomic(reportPath, std::vector<uint8_t>(j.begin(), j.end())); !r) return rejected("error", r.error().message);
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args.size() == 2 && args[0] == "validate") return validate(fs::path(args[1]));
  if (args.size() == 2 && args[0] == "info") return info(fs::path(args[1]));
  if (args.size() >= 3 && args[0] == "bake") return bakeCommand(args);
  if (args.size() >= 3 && args[0] == "convert") {
    WriteOptions w;
    for (size_t i = 3; i < args.size(); i += 2) {
      if (i + 1 >= args.size()) return usage();
      if (args[i] == "--codec" && args[i + 1] == "png") w.codec = TextureCodec::Png;
      else if (args[i] == "--codec" && args[i + 1] == "webp-lossless") w.codec = TextureCodec::WebpLossless;
      else if (args[i] == "--effort" && args[i + 1].size() == 1 && args[i + 1][0] >= '0' && args[i + 1][0] <= '6') w.webpEffort = args[i + 1][0] - '0';
      else return usage();
    }
    return convert(fs::path(args[1]), fs::path(args[2]), w);
  }
  return usage();
}
