#include "ie/format/pack.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ie/base/sha256.h"
#include "ie/format/image.h"

namespace ie::format {
namespace {

using base::fail;
using base::sha256Hex;

struct PageLayout {
  int firstFrame, frameCount, columns, rows, width, height;
};

// Writer layout: gridSize columns, as many rows per page as fit maxPageSize (packages/core layout.ts).
Result<std::vector<PageLayout>> planPages(int frameCount, int gridSize, int tileSize, int maxPageSize) {
  const int columns = gridSize;
  if (columns * tileSize > maxPageSize)
    return fail("a page row (" + std::to_string(columns) + "x" + std::to_string(tileSize) + " px) exceeds " + std::to_string(maxPageSize) + " px");
  const int maxRows = std::max(1, maxPageSize / tileSize);
  std::vector<PageLayout> pages;
  for (int first = 0; first < frameCount;) {
    const int remaining = frameCount - first;
    const int rows = std::min(maxRows, (remaining + columns - 1) / columns);
    const int count = std::min(remaining, rows * columns);
    pages.push_back({first, count, columns, rows, columns * tileSize, rows * tileSize});
    first += count;
  }
  return pages;
}

void copyTile(const uint8_t* src, size_t srcStride, uint8_t* dst, size_t dstStride, int tileSize) {
  for (int y = 0; y < tileSize; ++y) std::memcpy(dst + size_t(y) * dstStride, src + size_t(y) * srcStride, size_t(tileSize) * 4);
}

std::string assetError(const std::string& id, const std::string& msg) { return id + ": " + msg; }

Json silhouetteJson(const std::vector<std::vector<Band>>& frames, int stripCount) {
  Json root = Json::makeObject();
  root.add("version", Json::makeString("1.0.0"));
  root.add("stripCount", Json::makeNumber(stripCount));
  Json& fr = root.add("frames", Json::makeArray());
  for (size_t f = 0; f < frames.size(); ++f) {
    Json o = Json::makeObject();
    o.add("frame", Json::makeNumber(double(f)));
    Json& bands = o.add("bands", Json::makeArray());
    for (const Band& b : frames[f]) {
      Json bj = Json::makeObject();
      bj.add("minU", Json::makeNumber(b.minU));
      bj.add("maxU", Json::makeNumber(b.maxU));
      bj.add("occupied", Json::makeBool(b.occupied));
      bands.array.push_back(std::move(bj));
    }
    fr.array.push_back(std::move(o));
  }
  return root;
}

std::vector<uint8_t> textBytes(const std::string& s) { return {s.begin(), s.end()}; }

}  // namespace

Result<std::vector<std::vector<Band>>> validateSilhouette(const Json& s, int frameCount, int stripCount) {
  const auto bad = [](const std::string& m) { return fail("silhouette: " + m); };
  if (s.type != Json::Type::Object) return bad("must be an object");
  for (const auto& [k, v] : s.object)
    if (k != "version" && k != "stripCount" && k != "frames") return bad("unknown property \"" + k + "\"");
  const Json* version = s.find("version");
  if (!version || version->type != Json::Type::String || version->string != "1.0.0") return bad("version must be \"1.0.0\"");
  const Json* sc = s.find("stripCount");
  if (!sc || sc->type != Json::Type::Number || sc->number != stripCount)
    return bad("stripCount must equal proxy.stripCount " + std::to_string(stripCount));
  const Json* frames = s.find("frames");
  if (!frames || frames->type != Json::Type::Array || frames->array.size() != size_t(frameCount))
    return bad("must list exactly " + std::to_string(frameCount) + " frames");
  std::vector<std::vector<Band>> out(static_cast<size_t>(frameCount));
  for (size_t i = 0; i < frames->array.size(); ++i) {
    const Json& f = frames->array[i];
    const std::string at = "frames[" + std::to_string(i) + "]";
    const Json* frame = f.find("frame");
    if (!frame || frame->type != Json::Type::Number || frame->number != double(i)) return bad(at + ".frame must be " + std::to_string(i) + " (sorted, each frame once)");
    for (const auto& [k, v] : f.object)
      if (k != "frame" && k != "bands") return bad(at + ": unknown property \"" + k + "\"");
    const Json* bands = f.find("bands");
    if (!bands || bands->type != Json::Type::Array || bands->array.size() != size_t(stripCount))
      return bad(at + " must have " + std::to_string(stripCount) + " bands");
    for (size_t j = 0; j < bands->array.size(); ++j) {
      const Json& b = bands->array[j];
      const std::string bt = at + ".bands[" + std::to_string(j) + "]";
      if (b.type != Json::Type::Object) return bad(bt + " must be an object");
      for (const auto& [k, v] : b.object)
        if (k != "minU" && k != "maxU" && k != "occupied") return bad(bt + ": unknown property \"" + k + "\"");
      const Json* occ = b.find("occupied");
      const Json* lo = b.find("minU");
      const Json* hi = b.find("maxU");
      if (!occ || occ->type != Json::Type::Bool) return bad(bt + ".occupied must be boolean");
      if (!lo || !hi || lo->type != Json::Type::Number || hi->type != Json::Type::Number || lo->number < 0 || hi->number > 1 ||
          lo->number > hi->number)
        return bad(bt + ": need 0 <= minU <= maxU <= 1");
      if (!occ->boolean && (lo->number != 0 || hi->number != 0)) return bad(bt + ": empty band must have minU = maxU = 0");
      out[i].push_back({lo->number, hi->number, occ->boolean});
    }
  }
  return out;
}

Result<PackContents> readPack(std::span<const uint8_t> bytes, const ReadOptions& opts) {
  IE_TRY_ASSIGN(ZipArchive zip, ZipArchive::open(bytes, opts.zip));
  if (!zip.has("manifest.json")) return fail("pack has no manifest.json");
  for (const ZipEntry& e : zip.entries())
    if (e.name == "manifest.json" && e.size > (8u << 20)) return fail("manifest.json is larger than 8 MiB");
  IE_TRY_ASSIGN(const std::vector<uint8_t> manifestBytes, zip.read("manifest.json"));
  IE_TRY_ASSIGN(const std::string_view manifestText, decodeUtf8Strict(manifestBytes));
  IE_TRY_ASSIGN(const Json manifestJson, parseStrictJson(manifestText));
  IE_TRY_ASSIGN(ReadManifest rm, readManifest(manifestJson));
  PackContents out{std::move(rm.manifest), rm.sourceVersion, {}};
  const Manifest& m = out.manifest;
  for (const AssetEntry& a : m.assets) {
    std::vector<const FileRef*> refs;
    for (const PageEntry& p : a.pages)
      for (const auto& f : p.maps)
        if (f) refs.push_back(&*f);
    if (a.silhouette) refs.push_back(&*a.silhouette);
    if (a.source) refs.push_back(&*a.source);
    for (const FileRef* r : refs)
      if (!zip.has(r->path)) return fail(assetError(a.id, "missing file " + r->path));
  }
  for (const std::string& id : opts.assetIds)
    if (std::none_of(m.assets.begin(), m.assets.end(), [&](const AssetEntry& a) { return a.id == id; }))
      return fail("unknown asset id \"" + id + "\"");
  std::vector<const AssetEntry*> selected;
  for (const AssetEntry& a : m.assets)
    if (opts.assetIds.empty() || std::find(opts.assetIds.begin(), opts.assetIds.end(), a.id) != opts.assetIds.end())
      selected.push_back(&a);
  // Budget before allocation: decoded pages + tile copies.
  uint64_t decoded = 0;
  for (const AssetEntry* a : selected)
    for (const PageEntry& p : a->pages) {
      const uint64_t maps = uint64_t(std::count_if(p.maps.begin(), p.maps.end(), [](const auto& f) { return f.has_value(); }));
      decoded += uint64_t(p.width) * uint64_t(p.height) * 4 * maps * 2;
    }
  if (decoded > opts.maxDecodedBytes)
    return fail("decoding needs " + std::to_string(decoded) + " bytes; limit " + std::to_string(opts.maxDecodedBytes));

  for (const AssetEntry* ap : selected) {
    const AssetEntry& a = *ap;
    const int T = a.tileSize;
    const size_t tileBytes = size_t(T) * T * 4;
    NeutralAsset n;
    for (int k = 0; k < kMapKinds; ++k)
      if (a.pages[0].maps[size_t(k)]) n.maps[size_t(k)].resize(size_t(a.frameCount) * tileBytes);
    for (const PageEntry& p : a.pages) {
      for (int k = 0; k < kMapKinds; ++k) {
        if (!p.maps[size_t(k)]) continue;
        const FileRef& f = *p.maps[size_t(k)];
        IE_TRY_ASSIGN(const std::vector<uint8_t> data, zip.read(f.path));
        if (sha256Hex(data) != f.sha256) return fail(assetError(a.id, "SHA-256 mismatch for " + f.path + " (archive corrupt or edited)"));
        Image img;
        const auto sizeError = [&](uint32_t w, uint32_t h) {
          return fail(assetError(a.id, f.path + " is " + std::to_string(w) + "x" + std::to_string(h) + ", manifest says " +
                                           std::to_string(p.width) + "x" + std::to_string(p.height)));
        };
        if (a.textureCodec == TextureCodec::WebpLossless) {
          auto hdr = readWebpHeader(data);
          if (!hdr) return fail(assetError(a.id, f.path + ": " + hdr.error().message));
          if (hdr->width != uint32_t(p.width) || hdr->height != uint32_t(p.height)) return sizeError(hdr->width, hdr->height);
          auto dec = decodeWebp(data, opts.maxPagePixels);
          if (!dec) return fail(assetError(a.id, f.path + ": " + dec.error().message));
          img = std::move(dec).value();
        } else {
          auto hdr = readPngHeader(data);
          if (!hdr) return fail(assetError(a.id, f.path + ": " + hdr.error().message));
          if (hdr->width != uint32_t(p.width) || hdr->height != uint32_t(p.height)) return sizeError(hdr->width, hdr->height);
          if (hdr->bitDepth != 8 || hdr->colorType != 6 || hdr->interlace != 0)
            return fail(assetError(a.id, f.path + " must be 8-bit RGBA non-interlaced PNG"));
          auto dec = decodePng(data, opts.maxPagePixels);
          if (!dec) return fail(assetError(a.id, f.path + ": " + dec.error().message));
          img = std::move(dec).value();
        }
        if (img.width != uint32_t(p.width) || img.height != uint32_t(p.height)) return sizeError(img.width, img.height);
        uint8_t* dst = n.maps[size_t(k)].data();
        for (int fr = p.firstFrame; fr < p.firstFrame + p.frameCount; ++fr) {
          const int i = fr - p.firstFrame;
          const size_t x0 = size_t(i % p.columns) * T, y0 = size_t(i / p.columns) * T;
          copyTile(img.rgba.data() + (y0 * size_t(p.width) + x0) * 4, size_t(p.width) * 4, dst + size_t(fr) * tileBytes, size_t(T) * 4, T);
        }
      }
    }
    if (a.stripsProxy && a.silhouette) {
      IE_TRY_ASSIGN(const std::vector<uint8_t> data, zip.read(a.silhouette->path));
      if (sha256Hex(data) != a.silhouette->sha256) return fail(assetError(a.id, "SHA-256 mismatch for " + a.silhouette->path));
      IE_TRY_ASSIGN(const std::string_view text, decodeUtf8Strict(data));
      IE_TRY_ASSIGN(const Json json, parseStrictJson(text));
      auto sil = validateSilhouette(json, a.frameCount, a.stripCount);
      if (!sil) return fail(assetError(a.id, sil.error().message));
      n.silhouette = std::move(sil).value();
    }
    if (a.source) {
      IE_TRY_ASSIGN(std::vector<uint8_t> src, zip.read(a.source->path));
      if (sha256Hex(src) != a.source->sha256) return fail(assetError(a.id, "SHA-256 mismatch for " + a.source->path));
      n.source = std::move(src);
    }
    n.id = a.id;
    n.name = a.name;
    n.projection = a.projection;
    n.gridSize = a.gridSize;
    n.frameSize = a.frameSize;
    n.gutter = a.gutter;
    n.center = a.center;
    n.bounds = a.bounds;
    n.alphaCutoff = a.alphaCutoff;
    // strips without a valid profile file fall back to the full quad (docs/03 §2)
    n.stripsProxy = n.silhouette.has_value();
    n.stripCount = n.stripsProxy ? a.stripCount : 1;
    for (const ClipEntry& c : a.clips) n.clips.push_back({c.id, c.name, c.durationSeconds, c.sampleCount});
    n.frameCount = a.frameCount;
    n.sourceSettingsHash = a.sourceSettingsHash;
    out.assets.push_back(std::move(n));
  }
  return out;
}

Result<WrittenPack> writePack(std::span<const NeutralAsset> assets, const WriteOptions& opts) {
  if (assets.empty()) return fail("a pack needs at least one asset");
  Manifest manifest{opts.producerName, opts.producerVersion, {}};
  std::vector<std::pair<std::string, std::vector<uint8_t>>> images, extras;  // name → bytes, in write order
  for (const NeutralAsset& a : assets) {
    const int T = a.tileSize();
    const size_t tileBytes = size_t(T) * T * 4;
    if (!isAssetId(a.id)) return fail("asset id \"" + a.id + "\" must match [a-z0-9][a-z0-9_-]{0,63}");
    for (int k = 0; k < kMapKinds; ++k) {
      const auto& m = a.maps[size_t(k)];
      const bool required = k != int(MapKind::Emissive);
      if ((required || !m.empty()) && m.size() != size_t(a.frameCount) * tileBytes)
        return fail(assetError(a.id, std::string("map ") + mapName(MapKind(k)) + " has " + std::to_string(m.size()) + " bytes, expected " +
                                         std::to_string(size_t(a.frameCount) * tileBytes)));
    }
    IE_TRY_ASSIGN(const std::vector<PageLayout> pages, planPages(a.frameCount, a.gridSize, T, opts.maxPageSize));
    AssetEntry e;
    for (size_t pi = 0; pi < pages.size(); ++pi) {
      const PageLayout& p = pages[pi];
      PageEntry pe{p.firstFrame, p.frameCount, p.columns, p.rows, p.width, p.height, {}};
      char prefix[16];
      std::snprintf(prefix, sizeof prefix, "%03zu", pi);
      for (int k = 0; k < kMapKinds; ++k) {
        const auto& frames = a.maps[size_t(k)];
        if (frames.empty()) continue;
        std::vector<uint8_t> page(size_t(p.width) * size_t(p.height) * 4);  // unused tiles stay transparent
        for (int fr = p.firstFrame; fr < p.firstFrame + p.frameCount; ++fr) {
          const int i = fr - p.firstFrame;
          const size_t x0 = size_t(i % p.columns) * T, y0 = size_t(i / p.columns) * T;
          copyTile(frames.data() + size_t(fr) * tileBytes, size_t(T) * 4, page.data() + (y0 * size_t(p.width) + x0) * 4, size_t(p.width) * 4, T);
        }
        Result<std::vector<uint8_t>> encoded = opts.codec == TextureCodec::Png
                                                   ? encodePng(page, uint32_t(p.width), uint32_t(p.height))
                                                   : encodeWebpLossless(page, uint32_t(p.width), uint32_t(p.height), opts.webpEffort);
        if (!encoded) return fail(assetError(a.id, encoded.error().message));
        const std::string path = "assets/" + a.id + "/pages/" + prefix + "-" + mapName(MapKind(k)) + codecExtension(opts.codec);
        pe.maps[size_t(k)] = FileRef{path, sha256Hex(*encoded)};
        images.emplace_back(path, std::move(encoded).value());
      }
      e.pages.push_back(std::move(pe));
    }
    int firstFrame = 0;
    for (const NeutralAsset::Clip& c : a.clips) {
      e.clips.push_back({c.id, c.name, c.durationSeconds, c.sampleCount, firstFrame});
      firstFrame += c.sampleCount * a.gridSize * a.gridSize;
    }
    e.stripsProxy = a.stripsProxy;
    e.stripCount = a.stripsProxy ? a.stripCount : 1;
    if (a.stripsProxy && a.silhouette) {
      const std::string path = "assets/" + a.id + "/silhouette.json";
      std::string text = toJsonText(silhouetteJson(*a.silhouette, a.stripCount));
      std::vector<uint8_t> data = textBytes(text);
      e.silhouette = FileRef{path, sha256Hex(data)};
      extras.emplace_back(path, std::move(data));
    }
    e.id = a.id;
    e.name = a.name;
    e.projection = a.projection;
    e.gridSize = a.gridSize;
    e.frameSize = a.frameSize;
    e.gutter = a.gutter;
    e.tileSize = T;
    e.center = a.center;
    e.bounds = a.bounds;
    e.alphaCutoff = a.alphaCutoff;
    e.frameCount = a.frameCount;
    e.emissiveColorSpace = a.hasEmissive();
    e.textureCodec = opts.codec;
    if (a.source) {
      const std::string path = "assets/" + a.id + "/source.glb";
      e.source = FileRef{path, sha256Hex(*a.source)};
      extras.emplace_back(path, *a.source);
    }
    e.sourceSettingsHash = a.sourceSettingsHash;
    manifest.assets.push_back(std::move(e));
  }
  // Written as the lowest version that expresses the pack, then validated exactly as a reader would.
  const std::string text = toJsonText(serializeManifest(manifest)) + "\n";
  IE_TRY_ASSIGN(const Json reparsed, parseStrictJson(text));
  auto check = readManifest(reparsed);
  if (!check) return fail("writer produced an invalid manifest: " + check.error().message);
  const PackVersion expected = opts.codec == TextureCodec::Png ? PackVersion::V1_1_0 : PackVersion::V1_2_0;
  if (check->sourceVersion != expected) return fail("writer produced an unexpected format version");
  const std::vector<uint8_t> json = textBytes(text);
  std::vector<ZipFile> files{{"manifest.json", json}};
  for (const auto& [name, data] : images) files.push_back({name, data});
  for (const auto& [name, data] : extras) files.push_back({name, data});
  IE_TRY_ASSIGN(std::vector<uint8_t> zip, writeZip(files));
  return WrittenPack{std::move(zip), std::move(check->manifest)};
}

}  // namespace ie::format
