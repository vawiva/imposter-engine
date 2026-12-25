#include "ie/doc/project.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>

#include "ie/format/json.h"
#include "ie/format/manifest.h"

namespace ie::doc {
namespace {

using base::fail;
using format::Json;

Json str(const std::string& s) { return Json::makeString(s); }
Json num(double v) { return Json::makeNumber(v); }

class Reader {
 public:
  explicit Reader(std::string path) : path_(std::move(path)) {}
  base::Error err(const std::string& m) const { return base::Error{"project " + path_ + ": " + m}; }

  Result<const Json*> object(const Json* v, std::initializer_list<const char*> allowed) const {
    if (!v || v->type != Json::Type::Object) return err("must be an object");
    for (const auto& [k, x] : v->object)
      if (std::none_of(allowed.begin(), allowed.end(), [&](const char* a) { return k == a; })) return err("unknown field \"" + k + "\"");
    return v;
  }
  Result<std::string> string(const Json& o, const char* key, std::initializer_list<const char*> choices = {}) const {
    const Json* v = o.find(key);
    if (!v || v->type != Json::Type::String) return err(std::string(key) + " must be a string");
    if (choices.size() && std::none_of(choices.begin(), choices.end(), [&](const char* c) { return v->string == c; }))
      return err(std::string(key) + " has an unknown value \"" + v->string + "\"");
    return v->string;
  }
  Result<double> number(const Json& o, const char* key, double lo, double hi) const {
    const Json* v = o.find(key);
    if (!v || v->type != Json::Type::Number || v->number < lo || v->number > hi)
      return err(std::string(key) + " must be a number in " + format::toJsonText(num(lo)) + ".." + format::toJsonText(num(hi)));
    return v->number;
  }
  Result<int> integer(const Json& o, const char* key, int lo, int hi) const {
    IE_TRY_ASSIGN(const double d, number(o, key, lo, hi));
    if (d != double(int(d))) return err(std::string(key) + " must be an integer");
    return int(d);
  }
  Result<bool> boolean(const Json& o, const char* key) const {
    const Json* v = o.find(key);
    if (!v || v->type != Json::Type::Bool) return err(std::string(key) + " must be true or false");
    return v->boolean;
  }

 private:
  std::string path_;
};

Result<BakeParams> readBake(const Json* v, const std::string& where) {
  const Reader r(where + ".bake");
  IE_TRY_ASSIGN(const Json* o, r.object(v, {"gridSize", "frameSize", "gutter", "supersample", "projection", "strips", "stripCount",
                                            "alphaCutoff", "emissive", "clips", "animationFps", "maxSamplesPerClip", "codec"}));
  BakeParams b;
  IE_TRY_ASSIGN(b.gridSize, r.integer(*o, "gridSize", 4, 16));
  IE_TRY_ASSIGN(b.frameSize, r.integer(*o, "frameSize", 16, 512));
  IE_TRY_ASSIGN(b.gutter, r.integer(*o, "gutter", 0, 32));
  IE_TRY_ASSIGN(b.supersample, r.integer(*o, "supersample", 1, 4));
  IE_TRY_ASSIGN(b.projection, r.string(*o, "projection", {"auto", "hemisphere", "sphere"}));
  IE_TRY_ASSIGN(b.strips, r.boolean(*o, "strips"));
  IE_TRY_ASSIGN(b.stripCount, r.integer(*o, "stripCount", 1, 64));
  IE_TRY_ASSIGN(b.alphaCutoff, r.number(*o, "alphaCutoff", 0, 1));
  IE_TRY_ASSIGN(b.emissive, r.string(*o, "emissive", {"auto", "on", "off"}));
  const Json* clips = o->find("clips");
  if (!clips || clips->type != Json::Type::Array || clips->array.size() > 256) return r.err("clips must be an array of names");
  for (const Json& c : clips->array) {
    if (c.type != Json::Type::String) return r.err("clips must be an array of names");
    b.clips.push_back(c.string);
  }
  IE_TRY_ASSIGN(b.animationFps, r.number(*o, "animationFps", 0.1, 240));
  IE_TRY_ASSIGN(b.maxSamplesPerClip, r.integer(*o, "maxSamplesPerClip", 1, 1024));
  IE_TRY_ASSIGN(b.codec, r.string(*o, "codec", {"png", "webp-lossless"}));
  return b;
}

}  // namespace

int Project::find(const std::string& id) const {
  for (size_t i = 0; i < assets.size(); ++i)
    if (assets[i].id == id) return int(i);
  return -1;
}

std::string Project::uniqueId(const std::string& base) const {
  if (find(base) < 0) return base;
  for (int n = 2;; ++n) {
    const std::string suffix = "-" + std::to_string(n);
    const std::string id = base.substr(0, 64 - suffix.size()) + suffix;
    if (find(id) < 0) return id;
  }
}

std::string saveProjectText(const Project& p) {
  Json root = Json::makeObject();
  root.add("format", str(kProjectFormat));
  root.add("version", num(kProjectVersion));
  root.add("name", str(p.name));
  Json& assets = root.add("assets", Json::makeArray());
  for (const Asset& a : p.assets) {
    Json o = Json::makeObject();
    o.add("id", str(a.id));
    o.add("name", str(a.name));
    o.add("source", str(a.source));
    Json& b = o.add("bake", Json::makeObject());
    b.add("gridSize", num(a.bake.gridSize));
    b.add("frameSize", num(a.bake.frameSize));
    b.add("gutter", num(a.bake.gutter));
    b.add("supersample", num(a.bake.supersample));
    b.add("projection", str(a.bake.projection));
    b.add("strips", Json::makeBool(a.bake.strips));
    b.add("stripCount", num(a.bake.stripCount));
    b.add("alphaCutoff", num(a.bake.alphaCutoff));
    b.add("emissive", str(a.bake.emissive));
    Json& clips = b.add("clips", Json::makeArray());
    for (const std::string& c : a.bake.clips) clips.array.push_back(str(c));
    b.add("animationFps", num(a.bake.animationFps));
    b.add("maxSamplesPerClip", num(a.bake.maxSamplesPerClip));
    b.add("codec", str(a.bake.codec));
    assets.array.push_back(std::move(o));
  }
  return format::toJsonText(root) + "\n";
}

Result<Project> loadProjectText(std::string_view text) {
  IE_TRY_ASSIGN(const Json json, format::parseStrictJson(text));
  const Reader r("");
  IE_TRY_ASSIGN(const Json* o, r.object(&json, {"format", "version", "name", "assets"}));
  IE_TRY_ASSIGN(const std::string fmt, r.string(*o, "format"));
  if (fmt != kProjectFormat) return fail("not an ImposterEngine project (format \"" + fmt + "\")");
  IE_TRY_ASSIGN(const int version, r.integer(*o, "version", 0, 1'000'000));
  if (version != kProjectVersion)
    return fail("project version " + std::to_string(version) + " is not supported by this ImposterEngine (it reads version " +
                std::to_string(kProjectVersion) + "); update ImposterEngine");
  Project p;
  IE_TRY_ASSIGN(p.name, r.string(*o, "name"));
  const Json* assets = o->find("assets");
  if (!assets || assets->type != Json::Type::Array || assets->array.size() > 4096) return r.err("assets must be an array");
  for (size_t i = 0; i < assets->array.size(); ++i) {
    const std::string where = "assets[" + std::to_string(i) + "]";
    const Reader ar(where);
    IE_TRY_ASSIGN(const Json* a, ar.object(&assets->array[i], {"id", "name", "source", "bake"}));
    Asset asset;
    IE_TRY_ASSIGN(asset.id, ar.string(*a, "id"));
    if (!format::isAssetId(asset.id)) return ar.err("id \"" + asset.id + "\" must match [a-z0-9][a-z0-9_-]{0,63}");
    if (p.find(asset.id) >= 0) return ar.err("duplicate id \"" + asset.id + "\"");
    IE_TRY_ASSIGN(asset.name, ar.string(*a, "name"));
    IE_TRY_ASSIGN(asset.source, ar.string(*a, "source"));
    IE_TRY_ASSIGN(asset.bake, readBake(a->find("bake"), where));
    p.assets.push_back(std::move(asset));
  }
  return p;
}

Result<void> writeFileAtomic(const std::filesystem::path& file, const void* data, size_t size) {
  std::filesystem::path tmp = file;
  tmp += ".tmp-imposter";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.write(static_cast<const char*>(data), std::streamsize(size)) || !out.flush()) return fail("cannot write " + tmp.string());
  }
  std::error_code ec;
  std::filesystem::rename(tmp, file, ec);
  if (ec) {
    std::filesystem::remove(tmp, ec);
    return fail("cannot replace " + file.string() + ": " + ec.message());
  }
  return {};
}

Result<void> saveProject(const Project& p, const std::filesystem::path& file) {
  const std::string text = saveProjectText(p);
  return writeFileAtomic(file, text.data(), text.size());
}

Result<Project> loadProject(const std::filesystem::path& file) {
  std::error_code ec;
  const uint64_t size = std::filesystem::file_size(file, ec);
  if (ec) return fail("cannot open " + file.string() + ": " + ec.message());
  if (size > (16u << 20)) return fail(file.string() + " is larger than 16 MiB; it is not a project file");
  std::ifstream in(file, std::ios::binary);
  std::string text(size, '\0');
  if (!in.read(text.data(), std::streamsize(size))) return fail("cannot read " + file.string());
  auto utf8 = format::decodeUtf8Strict(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
  if (!utf8) return fail(file.filename().string() + ": " + utf8.error().message);
  auto p = loadProjectText(text);
  if (!p) return fail(file.filename().string() + ": " + p.error().message);
  return p;
}

}  // namespace ie::doc
