// Byte parity of ie::bake resolve/dilate/bands with packages/core on reference cases written by
// tests/cross/imageops_ref.mjs. usage: ie_bake_parity <caseDir>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "ie/bake/imageops.h"
#include "ie/format/json.h"

namespace fs = std::filesystem;
using namespace ie::bake;

namespace {
std::vector<uint8_t> load(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const fs::path dir = argv[1];
  int failures = 0, cases = 0;
  for (const char* name : {"ss2", "ss1", "ss3", "empty"}) {
    const auto meta = load(dir / (std::string(name) + ".json"));
    auto json = ie::format::parseStrictJson(std::string_view(reinterpret_cast<const char*>(meta.data()), meta.size()));
    if (!json) { std::printf("FAIL %s: cannot read case (%s)\n", name, json.error().message.c_str()); ++failures; continue; }
    const auto num = [&](const char* k) { return int(json->find(k)->number); };
    const int T = num("tileSize"), ss = num("ss"), gutter = num("gutter"), frame = num("frameSize"), strips = num("strips");
    const bool emissive = json->find("emissive")->boolean;
    const auto in = load(dir / (std::string(name) + ".in.bin"));
    const auto want = load(dir / (std::string(name) + ".out.bin"));
    const size_t bigBytes = size_t(T) * ss * T * ss * 4, tileBytes = size_t(T) * T * 4;
    const int maps = emissive ? 5 : 4;
    if (in.size() != bigBytes * maps || want.size() != tileBytes * maps) { std::printf("FAIL %s: size mismatch\n", name); ++failures; continue; }
    FrameCapture cap;
    for (int k = 0; k < maps; ++k) cap.maps[size_t(k)].assign(in.begin() + long(bigBytes * k), in.begin() + long(bigBytes * (k + 1)));
    FrameCapture tile = resolveFrame(cap, T, ss);
    dilateFrame(tile, T);
    std::vector<uint8_t> got;
    for (int k = 0; k < maps; ++k) got.insert(got.end(), tile.maps[size_t(k)].begin(), tile.maps[size_t(k)].end());
    size_t diff = 0;
    for (size_t i = 0; i < got.size(); ++i) diff += got[i] != want[i];
    const auto bands = analyzeBands(tile[MapKind::Albedo].data(), T, gutter, frame, strips);
    const auto& wantBands = json->find("bands")->array;
    bool bandsOk = wantBands.size() == bands.size();
    for (size_t b = 0; bandsOk && b < bands.size(); ++b)
      bandsOk = bands[b].occupied == wantBands[b].find("occupied")->boolean && bands[b].minU == wantBands[b].find("minU")->number &&
                bands[b].maxU == wantBands[b].find("maxU")->number;
    std::printf("%s %s: %zu of %zu bytes differ, bands %s\n", diff == 0 && bandsOk ? "PASS" : "FAIL", name, diff, got.size(),
                bandsOk ? "equal" : "differ");
    failures += !(diff == 0 && bandsOk);
    ++cases;
  }
  return failures == 0 && cases == 4 ? 0 : 1;
}
