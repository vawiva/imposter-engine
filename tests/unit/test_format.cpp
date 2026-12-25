// ie::format against the reference packs, the 1.0.0 fixture, round trips and hostile inputs.
#include <doctest/doctest.h>

#include <functional>

#include "ie/base/sha256.h"
#include "ie/format/image.h"
#include "ie/format/pack.h"
#include "test_support.h"

using namespace ie::format;
using ie::test::readRepoFile;

namespace {

const char* const kPacks[] = {"conformance/packs/alpha-cutout.zip", "conformance/packs/animated.zip",
                              "conformance/packs/hemi-strips.zip", "conformance/packs/sphere-quad.zip"};

std::vector<uint8_t> bytesOf(const std::string& s) { return {s.begin(), s.end()}; }

// Rebuilds an archive with its manifest changed by `edit` (other entries copied unchanged).
std::vector<uint8_t> withManifest(const std::vector<uint8_t>& pack, const std::function<void(Json&)>& edit) {
  auto zip = ZipArchive::open(pack);
  REQUIRE(zip);
  std::vector<std::pair<std::string, std::vector<uint8_t>>> entries;
  for (const ZipEntry& e : zip->entries()) {
    auto data = zip->read(e.name);
    REQUIRE(data);
    entries.emplace_back(e.name, std::move(data).value());
  }
  for (auto& [name, data] : entries)
    if (name == "manifest.json") {
      auto json = parseStrictJson(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
      REQUIRE(json);
      edit(*json);
      data = bytesOf(toJsonText(*json));
    }
  std::vector<ZipFile> files;
  for (const auto& [name, data] : entries) files.push_back({name, data});
  auto out = writeZip(files);
  REQUIRE(out);
  return std::move(out).value();
}

Json& firstAsset(Json& m) {
  for (auto& [k, v] : m.object)
    if (k == "assets") return v.array[0];
  FAIL("no assets");
  return m;
}

void set(Json& o, const std::string& key, Json value) {
  for (auto& [k, v] : o.object)
    if (k == key) { v = std::move(value); return; }
  o.add(key, std::move(value));
}

std::string rejection(const std::vector<uint8_t>& pack) {
  auto r = readPack(pack);
  return r ? std::string("accepted") : r.error().message;
}

bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

}  // namespace

TEST_CASE("sha256 known answers") {
  CHECK(ie::base::sha256Hex({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  const auto abc = bytesOf("abc");
  CHECK(ie::base::sha256Hex(abc) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const auto two = bytesOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");  // two-block padding
  CHECK(ie::base::sha256Hex(two) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST_CASE("json: strictness") {
  const std::string bs(1, '\\');  // built at runtime: MSVC expands \u even in raw string literals
  CHECK(parseStrictJson("{\"a\":1,\"b\":[true,false,null],\"c\":\"x" + bs + "u00e9" + bs + "ud83d" + bs + "ude00\"}"));
  CHECK(parseStrictJson("{\"c\":\"x" + bs + "u00e9\"}")->find("c")->string == "x\xc3\xa9");
  CHECK_FALSE(parseStrictJson(R"({"a":1,"a":2})"));         // duplicate key
  CHECK_FALSE(parseStrictJson(R"({"__proto__":1})"));       // unsafe key
  CHECK_FALSE(parseStrictJson(R"({"a":1} x)"));             // trailing characters
  CHECK_FALSE(parseStrictJson(R"({"a":1e999})"));           // not finite
  CHECK_FALSE(parseStrictJson(R"({"a":NaN})"));
  CHECK_FALSE(parseStrictJson(R"({"a":01})"));
  CHECK_FALSE(parseStrictJson("{\"a\":\"\x01\"}"));         // control character
  CHECK_FALSE(parseStrictJson("{\"a\":\"" + bs + "ud800\"}"));  // lone surrogate
  CHECK_FALSE(parseStrictJson(R"([1,])"));
  CHECK_FALSE(parseStrictJson(std::string(100, '[') + std::string(100, ']')));  // too deep
  const uint8_t bom[] = {0xef, 0xbb, 0xbf, '{', '}'};
  CHECK_FALSE(decodeUtf8Strict(bom));
  const uint8_t badUtf8[] = {'"', 0xc0, 0xaf, '"'};
  CHECK_FALSE(decodeUtf8Strict(badUtf8));
  const uint8_t truncated[] = {'"', 0xe2, 0x82};
  CHECK_FALSE(decodeUtf8Strict(truncated));
  CHECK(utf16Length("a\xc3\xa9\xf0\x9f\x98\x80") == 4);
}

TEST_CASE("json: numbers print like JavaScript") {
  const std::pair<double, const char*> cases[] = {{0, "0"},         {-0.0, "0"},       {1, "1"},           {-0.5, "-0.5"},
                                                  {0.1, "0.1"},     {1e21, "1e+21"},   {1e20, "100000000000000000000"},
                                                  {1e-7, "1e-7"},   {1.5e-6, "0.0000015"}, {123.456, "123.456"},
                                                  {0.30000000000000004, "0.30000000000000004"}};
  for (const auto& [v, want] : cases) CHECK(toJsonText(Json::makeNumber(v)) == want);
}

TEST_CASE("repo: reference packs read, and C++-written packs read back byte-exactly (png and webp)") {
  for (const char* path : kPacks) {
    CAPTURE(path);
    const auto bytes = readRepoFile(path);
    auto pack = readPack(bytes);
    REQUIRE_MESSAGE(pack, (pack ? "" : pack.error().message));
    CHECK(pack->sourceVersion == PackVersion::V1_1_0);
    for (TextureCodec codec : {TextureCodec::Png, TextureCodec::WebpLossless}) {
      WriteOptions w;
      w.codec = codec;
      w.webpEffort = 0;
      auto written = writePack(pack->assets, w);
      REQUIRE_MESSAGE(written, (written ? "" : written.error().message));
      auto again = readPack(written->bytes);
      REQUIRE_MESSAGE(again, (again ? "" : again.error().message));
      CHECK(again->sourceVersion == (codec == TextureCodec::Png ? PackVersion::V1_1_0 : PackVersion::V1_2_0));
      REQUIRE(again->assets.size() == pack->assets.size());
      for (size_t i = 0; i < pack->assets.size(); ++i) {
        const NeutralAsset& a = pack->assets[i];
        const NeutralAsset& b = again->assets[i];
        CHECK(a.id == b.id);
        CHECK(a.frameCount == b.frameCount);
        CHECK(a.stripsProxy == b.stripsProxy);
        CHECK(a.clips.size() == b.clips.size());
        for (int k = 0; k < kMapKinds; ++k) CHECK_MESSAGE(a.maps[size_t(k)] == b.maps[size_t(k)], mapName(MapKind(k)));
        CHECK(a.silhouette.has_value() == b.silhouette.has_value());
      }
    }
  }
}

TEST_CASE("repo: 1.0.0 fixture migrates in memory") {
  const auto bytes = readRepoFile("fixtures/synthetic-impostors.zip");
  auto pack = readPack(bytes);
  REQUIRE_MESSAGE(pack, (pack ? "" : pack.error().message));
  CHECK(pack->sourceVersion == PackVersion::V1_0_0);
  REQUIRE(pack->manifest.assets.size() >= 1);
  const AssetEntry& a = pack->manifest.assets[0];
  CHECK(a.textureCodec == TextureCodec::Png);
  CHECK(a.gridSize == 4);
  CHECK(a.frameSize == 16);
  CHECK(a.gutter == 2);
  // Written back, the migrated manifest is a valid 1.1.0 pack.
  auto written = writePack(pack->assets);
  REQUIRE_MESSAGE(written, (written ? "" : written.error().message));
  auto again = readPack(written->bytes);
  REQUIRE(again);
  CHECK(again->sourceVersion == PackVersion::V1_1_0);
  CHECK(again->assets[0].maps == pack->assets[0].maps);
}

TEST_CASE("repo: hostile and invalid packs are rejected with a reason") {
  const auto good = readRepoFile(kPacks[3]);
  REQUIRE(readPack(good));

  SUBCASE("unsupported version") {
    const auto p = withManifest(good, [](Json& m) { set(m, "version", Json::makeString("9.9.9")); });
    CHECK(contains(rejection(p), "unsupported format version"));
  }
  SUBCASE("unknown property") {
    const auto p = withManifest(good, [](Json& m) { set(firstAsset(m), "extra", Json::makeNumber(1)); });
    CHECK(contains(rejection(p), "unknown property \"extra\""));
  }
  SUBCASE("1.2.0 field in a 1.1.0 manifest") {
    const auto p = withManifest(good, [](Json& m) { set(firstAsset(m), "textureCodec", Json::makeString("png")); });
    CHECK(contains(rejection(p), "unknown property \"textureCodec\""));
  }
  SUBCASE("tileSize arithmetic") {
    const auto p = withManifest(good, [](Json& m) {
      Json& a = firstAsset(m);
      set(a, "gutter", Json::makeNumber(a.find("gutter")->number + 1));
    });
    CHECK(contains(rejection(p), "tileSize"));
  }
  SUBCASE("digest mismatch") {
    const auto p = withManifest(good, [](Json& m) {
      Json& a = firstAsset(m);
      for (auto& [k, v] : a.object)
        if (k == "pages") set(v.array[0].object[6].second.object[0].second, "sha256", Json::makeString(std::string(64, '0')));
    });
    CHECK(contains(rejection(p), "SHA-256 mismatch"));
  }
  SUBCASE("flipped byte in the archive") {
    auto p = good;
    p[p.size() / 2] ^= 0x40;
    CHECK(rejection(p) != "accepted");
  }
  SUBCASE("truncated archive") {
    const std::vector<uint8_t> p(good.begin(), good.begin() + long(good.size() / 3));
    CHECK(contains(rejection(p), "not a ZIP archive"));
  }
  SUBCASE("archive limits") {
    ReadOptions o;
    o.zip.maxArchiveBytes = 1000;
    auto r = readPack(good, o);
    REQUIRE_FALSE(r);
    CHECK(contains(r.error().message, "limit"));
    ReadOptions d;
    d.maxDecodedBytes = 1000;
    auto r2 = readPack(good, d);
    REQUIRE_FALSE(r2);
    CHECK(contains(r2.error().message, "decoding needs"));
  }
}

TEST_CASE("zip entry names") {
  CHECK(checkEntryName("assets/a/pages/000-albedo.png"));
  CHECK_FALSE(checkEntryName("../evil"));
  CHECK_FALSE(checkEntryName("assets/../evil"));
  CHECK_FALSE(checkEntryName("assets//x"));
  CHECK_FALSE(checkEntryName("/abs"));
  CHECK_FALSE(checkEntryName("C:evil"));
  CHECK_FALSE(checkEntryName("assets\\x"));
  CHECK_FALSE(checkEntryName("caf\xc3\xa9"));
  const std::vector<uint8_t> d{1, 2, 3};
  const ZipFile dup[] = {{"a.json", d}, {"A.json", d}};
  CHECK_FALSE(writeZip(dup));
}

TEST_CASE("image codecs reject what the format does not allow") {
  std::vector<uint8_t> rgba(4 * 3 * 4);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(i * 37);
  auto png = encodePng(rgba, 4, 3);
  REQUIRE(png);
  auto img = decodePng(*png);
  REQUIRE(img);
  CHECK(img->rgba == rgba);
  CHECK_FALSE(decodePng(*png, 11));  // over the pixel limit
  auto webp = encodeWebpLossless(rgba, 4, 3, 0);
  REQUIRE(webp);
  auto back = decodeWebp(*webp);
  REQUIRE(back);
  CHECK(back->rgba == rgba);  // exact, including RGB under alpha 0
  auto extra = *webp;
  extra.push_back(0);
  CHECK_FALSE(readWebpHeader(extra));  // RIFF size mismatch
  auto lossy = *webp;
  lossy[15] = ' ';  // "VP8L" -> "VP8 "
  CHECK_FALSE(readWebpHeader(lossy));
}
