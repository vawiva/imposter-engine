// imposter: headless command line for impostors.zip packs.
//   imposter validate <pack.zip>                 full read: limits, schema, semantics, digests, decode
//   imposter info <pack.zip>                     manifest summary (no image decode)
//   imposter convert <in.zip> <out.zip> [--codec png|webp-lossless] [--effort 0..6]
// Exit codes: 0 ok, 1 pack rejected or I/O failure, 2 usage error.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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
      "  imposter convert <in.zip> <out.zip> [--codec png|webp-lossless] [--effort 0..6]\n",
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

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args.size() == 2 && args[0] == "validate") return validate(fs::path(args[1]));
  if (args.size() == 2 && args[0] == "info") return info(fs::path(args[1]));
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
