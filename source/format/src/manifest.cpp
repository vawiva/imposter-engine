#include "ie/format/manifest.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>

namespace ie::format {
namespace {

using base::Error;
using base::fail;
using base::Result;
using Keys = std::initializer_list<const char*>;

constexpr const char* kMapNames[kMapKinds] = {"albedo", "normal", "depth", "orm", "emissive"};
constexpr const char* kColorSpaces[kMapKinds] = {"srgb", "linear", "linear", "linear", "srgb"};

std::string num(double v) {
  Json j = Json::makeNumber(v);
  return toJsonText(j);
}

bool isInt(const Json& v) { return v.type == Json::Type::Number && std::floor(v.number) == v.number; }

// Field-path-carrying validator; every failure reads "<path>: <message>".
class Check {
 public:
  explicit Check(std::string path) : path_(std::move(path)) {}
  Error fail(const std::string& msg) const { return Error{path_ + ": " + msg}; }
  Check at(const std::string& sub) const { return Check(path_ + "." + sub); }
  Check at(size_t i) const { return Check(path_ + "[" + std::to_string(i) + "]"); }

  Result<const Json*> object(const Json* v, Keys allowed, Keys required) const {
    if (!v || v->type != Json::Type::Object) return fail("must be an object");
    for (const auto& [k, x] : v->object)
      if (std::none_of(allowed.begin(), allowed.end(), [&](const char* a) { return k == a; }))
        return fail("unknown property \"" + k + "\"");
    for (const char* k : required)
      if (!v->find(k)) return fail(std::string("missing required property \"") + k + "\"");
    return v;
  }
  Result<std::string> string(const Json* v, size_t min, size_t max, bool (*pattern)(std::string_view) = nullptr,
                             const char* patternName = "") const {
    if (!v || v->type != Json::Type::String) return fail("must be a string");
    const size_t n = utf16Length(v->string);
    if (n < min || n > max) return fail("length must be " + std::to_string(min) + ".." + std::to_string(max));
    if (pattern && !pattern(v->string)) return fail(std::string("does not match ") + patternName);
    return v->string;
  }
  Result<int> integer(const Json* v, int min, int max) const {
    if (!v || !isInt(*v)) return fail("must be an integer");
    if (v->number < min || v->number > max) return fail("must be in " + std::to_string(min) + ".." + std::to_string(max));
    return int(v->number);
  }
  Result<double> number(const Json* v) const {
    if (!v || v->type != Json::Type::Number) return fail("must be a finite number");
    return v->number;
  }
  Result<double> positive(const Json* v) const {
    IE_TRY_ASSIGN(const double x, number(v));
    if (!(x > 0)) return fail("must be > 0");
    return x;
  }
  Result<Vec3> vec3(const Json* v) const {
    if (!v || v->type != Json::Type::Array || v->array.size() != 3) return fail("must be an array of 3 numbers");
    Vec3 out{};
    for (size_t i = 0; i < 3; ++i) {
      IE_TRY_ASSIGN(out[i], at(i).number(&v->array[i]));
    }
    return out;
  }
  Result<void> constant(const Json* v, const char* s) const {
    if (!v || v->type != Json::Type::String || v->string != s) return fail(std::string("must be \"") + s + "\"");
    return {};
  }
  Result<size_t> oneOf(const Json* v, Keys options) const {
    size_t k = 0;
    if (v && v->type == Json::Type::String)
      for (const char* o : options) {
        if (v->string == o) return k;
        ++k;
      }
    std::string list;
    for (const char* o : options) list += (list.empty() ? "" : ", ") + std::string(o);
    return fail("must be one of " + list);
  }
  Result<const std::vector<Json>*> array(const Json* v, size_t min, size_t max) const {
    if (!v || v->type != Json::Type::Array) return fail("must be an array");
    if (v->array.size() < min || v->array.size() > max)
      return fail("must have " + std::to_string(min) + ".." + std::to_string(max) + " items");
    return &v->array;
  }

 private:
  std::string path_;
};

Result<FileRef> checkFile(const Check& c, const Json* v) {
  IE_TRY_ASSIGN(const Json* o, c.object(v, {"path", "sha256"}, {"path", "sha256"}));
  FileRef f;
  IE_TRY_ASSIGN(f.path, c.at("path").string(o->find("path"), 0, 512, isPackFilePath, "the pack file path pattern"));
  IE_TRY_ASSIGN(f.sha256, c.at("sha256").string(o->find("sha256"), 64, 64, isSha256Hex, "the SHA-256 pattern"));
  return f;
}

Result<PageEntry> checkPage(const Check& c, const Json* v) {
  IE_TRY_ASSIGN(const Json* p, c.object(v, {"firstFrame", "frameCount", "columns", "rows", "width", "height", "maps"},
                                        {"firstFrame", "frameCount", "columns", "rows", "width", "height", "maps"}));
  PageEntry e;
  IE_TRY_ASSIGN(e.firstFrame, c.at("firstFrame").integer(p->find("firstFrame"), 0, 1'000'000));
  IE_TRY_ASSIGN(e.frameCount, c.at("frameCount").integer(p->find("frameCount"), 1, 1'000'000));
  IE_TRY_ASSIGN(e.columns, c.at("columns").integer(p->find("columns"), 1, 256));
  IE_TRY_ASSIGN(e.rows, c.at("rows").integer(p->find("rows"), 1, 256));
  IE_TRY_ASSIGN(e.width, c.at("width").integer(p->find("width"), 1, 32768));
  IE_TRY_ASSIGN(e.height, c.at("height").integer(p->find("height"), 1, 32768));
  const Check mc = c.at("maps");
  IE_TRY_ASSIGN(const Json* m, mc.object(p->find("maps"), {"albedo", "normal", "depth", "orm", "emissive"},
                                         {"albedo", "normal", "depth", "orm"}));
  for (int k = 0; k < kMapKinds; ++k)
    if (const Json* f = m->find(kMapNames[k])) {
      IE_TRY_ASSIGN(e.maps[size_t(k)], checkFile(mc.at(kMapNames[k]), f));
    }
  return e;
}

Result<ClipEntry> checkClip(const Check& c, const Json* v) {
  IE_TRY_ASSIGN(const Json* k, c.object(v, {"id", "name", "durationSeconds", "sampleCount", "firstFrame", "loop"},
                                        {"id", "name", "durationSeconds", "sampleCount", "firstFrame", "loop"}));
  ClipEntry e;
  IE_TRY_ASSIGN(e.id, c.at("id").string(k->find("id"), 0, 64, isAssetId, "the id pattern"));
  IE_TRY_ASSIGN(e.name, c.at("name").string(k->find("name"), 1, 256));
  IE_TRY_ASSIGN(e.durationSeconds, c.at("durationSeconds").positive(k->find("durationSeconds")));
  if (e.durationSeconds > 3600) return c.at("durationSeconds").fail("must be <= 3600");
  IE_TRY_ASSIGN(e.sampleCount, c.at("sampleCount").integer(k->find("sampleCount"), 1, 1'000'000));
  IE_TRY_ASSIGN(e.firstFrame, c.at("firstFrame").integer(k->find("firstFrame"), 0, 1'000'000));
  const Json* loop = k->find("loop");
  if (loop->type != Json::Type::Bool || !loop->boolean) return c.at("loop").fail("must be true");
  return e;
}

Result<AssetEntry> checkAsset(const Check& c, const Json* v, PackVersion ver) {
  const bool v11 = ver != PackVersion::V1_0_0;
  const bool v12 = ver == PackVersion::V1_2_0;
#define IE_ASSET_KEYS "id", "name", "projection", "gridSize", "frameSize", "gutter", "tileSize", "pivot", "center", \
                      "bounds", "units", "alphaCutoff", "depthConvention", "layout", "proxy", "frameCount", "pages", "clips"
  Result<const Json*> obj = v12   ? c.object(v, {IE_ASSET_KEYS, "source", "sourceSettingsHash", "colorSpaces", "normalSpace", "textureCodec"},
                                             {IE_ASSET_KEYS, "colorSpaces", "normalSpace", "textureCodec"})
                            : v11 ? c.object(v, {IE_ASSET_KEYS, "source", "sourceSettingsHash", "colorSpaces", "normalSpace"},
                                             {IE_ASSET_KEYS, "colorSpaces", "normalSpace"})
                                  : c.object(v, {IE_ASSET_KEYS, "source", "sourceSettingsHash"}, {IE_ASSET_KEYS});
#undef IE_ASSET_KEYS
  if (!obj) return obj.error();
  const Json& a = **obj;
  AssetEntry e;
  if (v12) {
    IE_TRY_ASSIGN(const size_t codec, c.at("textureCodec").oneOf(a.find("textureCodec"), {"png", "webp-lossless"}));
    e.textureCodec = codec == 0 ? TextureCodec::Png : TextureCodec::WebpLossless;
  }
  if (v11) {
    const Check cc = c.at("colorSpaces");
    IE_TRY_ASSIGN(const Json* cs, cc.object(a.find("colorSpaces"), {"albedo", "normal", "depth", "orm", "emissive"},
                                            {"albedo", "normal", "depth", "orm"}));
    for (int k = 0; k < kMapKinds; ++k)
      if (const Json* x = cs->find(kMapNames[k])) IE_TRY(cc.at(kMapNames[k]).constant(x, kColorSpaces[k]));
    e.emissiveColorSpace = cs->find("emissive") != nullptr;
    IE_TRY(c.at("normalSpace").constant(a.find("normalSpace"), "asset-local"));
  }
  IE_TRY_ASSIGN(e.id, c.at("id").string(a.find("id"), 0, 64, isAssetId, "the id pattern"));
  IE_TRY_ASSIGN(e.name, c.at("name").string(a.find("name"), 1, 256));
  IE_TRY_ASSIGN(const size_t proj, c.at("projection").oneOf(a.find("projection"), {"hemisphere", "sphere"}));
  e.projection = proj == 0 ? Projection::Hemisphere : Projection::Sphere;
  IE_TRY_ASSIGN(e.gridSize, c.at("gridSize").integer(a.find("gridSize"), 4, 16));
  IE_TRY_ASSIGN(e.frameSize, c.at("frameSize").integer(a.find("frameSize"), 16, 512));
  IE_TRY_ASSIGN(e.gutter, c.at("gutter").integer(a.find("gutter"), 0, 32));
  IE_TRY_ASSIGN(e.tileSize, c.at("tileSize").integer(a.find("tileSize"), 16, 576));
  const Json* pivot = a.find("pivot");
  if (pivot->type != Json::Type::Array || pivot->array.size() != 3 ||
      std::any_of(pivot->array.begin(), pivot->array.end(), [](const Json& x) { return x.type != Json::Type::Number || x.number != 0; }))
    return c.at("pivot").fail("must be [0,0,0]");
  IE_TRY_ASSIGN(e.center, c.at("center").vec3(a.find("center")));
  const Check bc = c.at("bounds");
  IE_TRY_ASSIGN(const Json* b, bc.object(a.find("bounds"), {"min", "max", "sphereRadius", "halfExtent"},
                                         {"min", "max", "sphereRadius", "halfExtent"}));
  IE_TRY_ASSIGN(e.bounds.min, bc.at("min").vec3(b->find("min")));
  IE_TRY_ASSIGN(e.bounds.max, bc.at("max").vec3(b->find("max")));
  IE_TRY_ASSIGN(e.bounds.sphereRadius, bc.at("sphereRadius").positive(b->find("sphereRadius")));
  IE_TRY_ASSIGN(e.bounds.halfExtent, bc.at("halfExtent").positive(b->find("halfExtent")));
  IE_TRY(c.at("units").constant(a.find("units"), "source-unit"));
  IE_TRY_ASSIGN(e.alphaCutoff, c.at("alphaCutoff").number(a.find("alphaCutoff")));
  if (e.alphaCutoff < 0) return c.at("alphaCutoff").fail("must be >= 0");
  if (e.alphaCutoff > 1) return c.at("alphaCutoff").fail("must be <= 1");
  IE_TRY(c.at("depthConvention").constant(a.find("depthConvention"), "center-signed-16be"));
  IE_TRY(c.at("layout").constant(a.find("layout"), "row-major-top-left"));
  const Check pc = c.at("proxy");
  IE_TRY_ASSIGN(const Json* px, pc.object(a.find("proxy"), {"mode", "stripCount", "silhouette"}, {"mode", "stripCount"}));
  IE_TRY_ASSIGN(const size_t mode, pc.at("mode").oneOf(px->find("mode"), {"quad", "strips"}));
  e.stripsProxy = mode == 1;
  IE_TRY_ASSIGN(e.stripCount, pc.at("stripCount").integer(px->find("stripCount"), 1, 64));
  if (!e.stripsProxy && e.stripCount != 1) return pc.at("stripCount").fail("must be 1 for quad proxies");
  if (const Json* s = px->find("silhouette")) {
    IE_TRY_ASSIGN(e.silhouette, checkFile(pc.at("silhouette"), s));
  }
  IE_TRY_ASSIGN(e.frameCount, c.at("frameCount").integer(a.find("frameCount"), 1, 1'000'000));
  IE_TRY_ASSIGN(const auto* pages, c.at("pages").array(a.find("pages"), 1, 4096));
  for (size_t i = 0; i < pages->size(); ++i) {
    IE_TRY_ASSIGN(PageEntry p, checkPage(c.at("pages").at(i), &(*pages)[i]));
    e.pages.push_back(std::move(p));
  }
  IE_TRY_ASSIGN(const auto* clips, c.at("clips").array(a.find("clips"), 0, 256));
  for (size_t i = 0; i < clips->size(); ++i) {
    IE_TRY_ASSIGN(ClipEntry k, checkClip(c.at("clips").at(i), &(*clips)[i]));
    e.clips.push_back(std::move(k));
  }
  if (const Json* s = a.find("source")) {
    IE_TRY_ASSIGN(e.source, checkFile(c.at("source"), s));
  }
  if (const Json* h = a.find("sourceSettingsHash")) {
    IE_TRY_ASSIGN(e.sourceSettingsHash, c.at("sourceSettingsHash").string(h, 64, 64, isSha256Hex, "the SHA-256 pattern"));
  }
  // Migration 1.0.0 → 1.1.0: colorSpaces.emissive exactly when the pages carry emissive maps.
  if (!v11) e.emissiveColorSpace = e.pages[0].maps[size_t(MapKind::Emissive)].has_value();
  return e;
}

Result<ReadManifest> checkStructure(const Json& v) {
  const Check c("manifest");
  if (v.type != Json::Type::Object) return c.fail("must be an object");
  const Json* version = v.find("version");
  PackVersion ver;
  if (version && version->type == Json::Type::String && version->string == "1.0.0") ver = PackVersion::V1_0_0;
  else if (version && version->type == Json::Type::String && version->string == "1.1.0") ver = PackVersion::V1_1_0;
  else if (version && version->type == Json::Type::String && version->string == "1.2.0") ver = PackVersion::V1_2_0;
  else return c.at("version").fail("unsupported format version (this reader supports 1.0.0, 1.1.0, 1.2.0)");
  const bool v11 = ver != PackVersion::V1_0_0;
  Result<const Json*> obj = v11 ? c.object(&v, {"format", "version", "producer", "coordinateSystem", "assets"},
                                           {"format", "version", "producer", "coordinateSystem", "assets"})
                                : c.object(&v, {"format", "version", "producer", "assets"}, {"format", "version", "producer", "assets"});
  if (!obj) return obj.error();
  IE_TRY(c.at("format").constant(v.find("format"), kPackFormat));
  ReadManifest out{{}, ver};
  IE_TRY_ASSIGN(const Json* p, c.at("producer").object(v.find("producer"), {"name", "version"}, {"name", "version"}));
  IE_TRY_ASSIGN(out.manifest.producerName, c.at("producer.name").string(p->find("name"), 1, 256));
  IE_TRY_ASSIGN(out.manifest.producerVersion, c.at("producer.version").string(p->find("version"), 1, 256));
  if (v11) {
    IE_TRY_ASSIGN(const Json* cs, c.at("coordinateSystem").object(v.find("coordinateSystem"), {"handedness", "up"}, {"handedness", "up"}));
    IE_TRY(c.at("coordinateSystem.handedness").constant(cs->find("handedness"), "right"));
    IE_TRY(c.at("coordinateSystem.up").constant(cs->find("up"), "+y"));
  }
  IE_TRY_ASSIGN(const auto* assets, c.at("assets").array(v.find("assets"), 1, 4096));
  for (size_t i = 0; i < assets->size(); ++i) {
    IE_TRY_ASSIGN(AssetEntry a, checkAsset(c.at("assets").at(i), &(*assets)[i], ver));
    out.manifest.assets.push_back(std::move(a));
  }
  return out;
}

bool lowerStartsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

std::string lower(std::string_view s) {
  std::string k(s);
  std::transform(k.begin(), k.end(), k.begin(), [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch; });
  return k;
}

Json fileJson(const FileRef& f) {
  Json o = Json::makeObject();
  o.add("path", Json::makeString(f.path));
  o.add("sha256", Json::makeString(f.sha256));
  return o;
}

Json vec3Json(const Vec3& v) {
  Json a = Json::makeArray();
  for (double x : v) a.array.push_back(Json::makeNumber(x));
  return a;
}

}  // namespace

const char* versionString(PackVersion v) {
  switch (v) {
    case PackVersion::V1_0_0: return "1.0.0";
    case PackVersion::V1_1_0: return "1.1.0";
    default: return "1.2.0";
  }
}
const char* codecName(TextureCodec c) { return c == TextureCodec::Png ? "png" : "webp-lossless"; }
const char* codecExtension(TextureCodec c) { return c == TextureCodec::Png ? ".png" : ".webp"; }
const char* mapName(MapKind k) { return kMapNames[int(k)]; }

bool isAssetId(std::string_view s) {
  if (s.empty() || s.size() > 64) return false;
  const auto lowerDigit = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'); };
  if (!lowerDigit(s[0])) return false;
  return std::all_of(s.begin() + 1, s.end(), [&](char ch) { return lowerDigit(ch) || ch == '_' || ch == '-'; });
}

bool isPackFilePath(std::string_view s) {
  if (!lowerStartsWith(s, "assets/")) return false;
  s.remove_prefix(7);
  const size_t slash = s.find('/');
  if (slash == std::string_view::npos || !isAssetId(s.substr(0, slash))) return false;
  s.remove_prefix(slash + 1);
  if (s.empty() || s.front() == '/' || s.back() == '/' || s.find("//") != std::string_view::npos) return false;
  return std::all_of(s.begin(), s.end(), [](char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' ||
           ch == '-' || ch == '/';
  });
}

bool isSha256Hex(std::string_view s) {
  return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); });
}

Result<void> validateManifestSemantics(const Manifest& m) {
  std::set<std::string> ids, paths;
  for (size_t ai = 0; ai < m.assets.size(); ++ai) {
    const AssetEntry& a = m.assets[ai];
    const std::string at = "manifest.assets[" + std::to_string(ai) + "]";
    const auto usePath = [&](const std::string& path, const std::string& where) -> Result<void> {
      if (!paths.insert(lower(path)).second) return fail(where + ": file " + path + " is referenced more than once");
      if (!lowerStartsWith(path, "assets/" + a.id + "/")) return fail(where + ": file " + path + " is outside assets/" + a.id + "/");
      return {};
    };
    if (!ids.insert(a.id).second) return fail(at + ".id: duplicate asset id \"" + a.id + "\"");
    if (a.tileSize != a.frameSize + 2 * a.gutter)
      return fail(at + ".tileSize: tileSize " + std::to_string(a.tileSize) + " != frameSize + 2*gutter (" +
                  std::to_string(a.frameSize + 2 * a.gutter) + ")");
    const double h = a.bounds.halfExtent, r = a.bounds.sphereRadius;
    for (int k = 0; k < 3; ++k) {
      if (a.bounds.min[k] > a.bounds.max[k]) return fail(at + ".bounds: bounds.min > bounds.max");
      if (a.center[k] < a.bounds.min[k] - h || a.center[k] > a.bounds.max[k] + h) return fail(at + ".center: center is outside the bounds");
    }
    if (h < r) return fail(at + ".bounds.halfExtent: halfExtent " + num(h) + " < sphereRadius " + num(r));
    const int views = a.gridSize * a.gridSize;
    if (a.clips.empty()) {
      if (a.frameCount != views)
        return fail(at + ".frameCount: static asset frameCount " + std::to_string(a.frameCount) + " != gridSize² (" + std::to_string(views) + ")");
    } else {
      int64_t next = 0;
      std::set<std::string> clipIds;
      for (size_t ci = 0; ci < a.clips.size(); ++ci) {
        const ClipEntry& cl = a.clips[ci];
        const std::string cat = at + ".clips[" + std::to_string(ci) + "]";
        if (!clipIds.insert(cl.id).second) return fail(cat + ".id: duplicate clip id \"" + cl.id + "\"");
        if (cl.firstFrame != next)
          return fail(cat + ".firstFrame: clip firstFrame " + std::to_string(cl.firstFrame) + " != " + std::to_string(next) +
                      " (clips must be sorted and contiguous)");
        next += int64_t(cl.sampleCount) * views;
      }
      if (next != a.frameCount)
        return fail(at + ".frameCount: clips cover " + std::to_string(next) + " frames, frameCount is " + std::to_string(a.frameCount));
    }
    const bool emissive = a.pages[0].maps[size_t(MapKind::Emissive)].has_value();
    if (a.emissiveColorSpace != emissive)
      return fail(at + ".colorSpaces: " + (emissive ? std::string("colorSpaces.emissive is missing for the emissive maps")
                                                    : std::string("colorSpaces.emissive is declared but the pages have no emissive maps")));
    int64_t first = 0;
    for (size_t pi = 0; pi < a.pages.size(); ++pi) {
      const PageEntry& p = a.pages[pi];
      const std::string pat = at + ".pages[" + std::to_string(pi) + "]";
      if (p.firstFrame != first)
        return fail(pat + ".firstFrame: page firstFrame " + std::to_string(p.firstFrame) + " != " + std::to_string(first) +
                    " (pages must be sorted and contiguous)");
      if (p.frameCount > p.columns * p.rows) return fail(pat + ".frameCount: frameCount exceeds columns*rows");
      if (p.width != p.columns * a.tileSize || p.height != p.rows * a.tileSize) return fail(pat + ": width/height != columns/rows * tileSize");
      if (p.maps[size_t(MapKind::Emissive)].has_value() != emissive) return fail(pat + ".maps: emissive map presence must be uniform across pages");
      for (int k = 0; k < kMapKinds; ++k) {
        if (!p.maps[size_t(k)]) continue;
        const std::string& fp = p.maps[size_t(k)]->path;
        const std::string where = pat + ".maps." + kMapNames[k];
        IE_TRY(usePath(fp, where));
        const std::string lp = lower(fp);
        const bool isWebp = lp.size() >= 5 && lp.substr(lp.size() - 5) == ".webp";
        if (isWebp != (a.textureCodec == TextureCodec::WebpLossless))
          return fail(where + ": " + fp + " does not match textureCodec \"" + codecName(a.textureCodec) + "\" (expected a " +
                      codecExtension(a.textureCodec) + " file)");
      }
      first += p.frameCount;
    }
    if (first != a.frameCount)
      return fail(at + ".pages: pages cover " + std::to_string(first) + " frames, frameCount is " + std::to_string(a.frameCount));
    if (a.silhouette) IE_TRY(usePath(a.silhouette->path, at + ".proxy.silhouette"));
    if (a.source) IE_TRY(usePath(a.source->path, at + ".source"));
  }
  return {};
}

Result<ReadManifest> readManifest(const Json& json) {
  IE_TRY_ASSIGN(ReadManifest r, checkStructure(json));
  IE_TRY(validateManifestSemantics(r.manifest));
  return r;
}

Json serializeManifest(const Manifest& m) {
  const bool needs12 = std::any_of(m.assets.begin(), m.assets.end(), [](const AssetEntry& a) { return a.textureCodec != TextureCodec::Png; });
  Json root = Json::makeObject();
  root.add("format", Json::makeString(kPackFormat));
  root.add("version", Json::makeString(needs12 ? "1.2.0" : "1.1.0"));
  Json& producer = root.add("producer", Json::makeObject());
  producer.add("name", Json::makeString(m.producerName));
  producer.add("version", Json::makeString(m.producerVersion));
  Json& cs = root.add("coordinateSystem", Json::makeObject());
  cs.add("handedness", Json::makeString("right"));
  cs.add("up", Json::makeString("+y"));
  Json& assets = root.add("assets", Json::makeArray());
  for (const AssetEntry& a : m.assets) {
    Json o = Json::makeObject();
    o.add("id", Json::makeString(a.id));
    o.add("name", Json::makeString(a.name));
    o.add("projection", Json::makeString(a.projection == Projection::Sphere ? "sphere" : "hemisphere"));
    o.add("gridSize", Json::makeNumber(a.gridSize));
    o.add("frameSize", Json::makeNumber(a.frameSize));
    o.add("gutter", Json::makeNumber(a.gutter));
    o.add("tileSize", Json::makeNumber(a.tileSize));
    o.add("pivot", vec3Json({0, 0, 0}));
    o.add("center", vec3Json(a.center));
    Json& b = o.add("bounds", Json::makeObject());
    b.add("min", vec3Json(a.bounds.min));
    b.add("max", vec3Json(a.bounds.max));
    b.add("sphereRadius", Json::makeNumber(a.bounds.sphereRadius));
    b.add("halfExtent", Json::makeNumber(a.bounds.halfExtent));
    o.add("units", Json::makeString("source-unit"));
    o.add("alphaCutoff", Json::makeNumber(a.alphaCutoff));
    o.add("depthConvention", Json::makeString("center-signed-16be"));
    o.add("layout", Json::makeString("row-major-top-left"));
    Json& px = o.add("proxy", Json::makeObject());
    px.add("mode", Json::makeString(a.stripsProxy ? "strips" : "quad"));
    px.add("stripCount", Json::makeNumber(a.stripCount));
    if (a.silhouette) px.add("silhouette", fileJson(*a.silhouette));
    o.add("frameCount", Json::makeNumber(a.frameCount));
    Json& pages = o.add("pages", Json::makeArray());
    for (const PageEntry& p : a.pages) {
      Json pj = Json::makeObject();
      pj.add("firstFrame", Json::makeNumber(p.firstFrame));
      pj.add("frameCount", Json::makeNumber(p.frameCount));
      pj.add("columns", Json::makeNumber(p.columns));
      pj.add("rows", Json::makeNumber(p.rows));
      pj.add("width", Json::makeNumber(p.width));
      pj.add("height", Json::makeNumber(p.height));
      Json& maps = pj.add("maps", Json::makeObject());
      for (int k = 0; k < kMapKinds; ++k)
        if (p.maps[size_t(k)]) maps.add(kMapNames[k], fileJson(*p.maps[size_t(k)]));
      pages.array.push_back(std::move(pj));
    }
    Json& clips = o.add("clips", Json::makeArray());
    for (const ClipEntry& c : a.clips) {
      Json cj = Json::makeObject();
      cj.add("id", Json::makeString(c.id));
      cj.add("name", Json::makeString(c.name));
      cj.add("durationSeconds", Json::makeNumber(c.durationSeconds));
      cj.add("sampleCount", Json::makeNumber(c.sampleCount));
      cj.add("firstFrame", Json::makeNumber(c.firstFrame));
      cj.add("loop", Json::makeBool(true));
      clips.array.push_back(std::move(cj));
    }
    Json& spaces = o.add("colorSpaces", Json::makeObject());
    for (int k = 0; k < 4; ++k) spaces.add(kMapNames[k], Json::makeString(kColorSpaces[k]));
    if (a.emissiveColorSpace) spaces.add("emissive", Json::makeString("srgb"));
    o.add("normalSpace", Json::makeString("asset-local"));
    if (needs12) o.add("textureCodec", Json::makeString(codecName(a.textureCodec)));
    if (a.source) o.add("source", fileJson(*a.source));
    if (a.sourceSettingsHash) o.add("sourceSettingsHash", Json::makeString(*a.sourceSettingsHash));
    assets.array.push_back(std::move(o));
  }
  return root;
}

}  // namespace ie::format
