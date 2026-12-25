#pragma once
// impostors.zip reader and writer (docs/03), a port of packages/core/src/pack.ts. The reader follows
// the validation sequence of docs/03 §8: archive limits and names → strict JSON → schema →
// semantics → per-file presence, SHA-256 and image header checks → bounded decode → silhouette
// validation. Nothing is extracted to a filesystem and nothing in a pack is executed. The writer runs
// the same manifest validation on its own output. Pure and thread-safe (no shared state).

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ie/base/result.h"
#include "ie/format/manifest.h"
#include "ie/format/zip.h"

namespace ie::format {

/// One silhouette band of a frame (docs/03 §6): normalized core-u range, top-down band order.
struct Band {
  double minU = 0, maxU = 0;
  bool occupied = false;
};

/// Validates a parsed silhouette file against its asset; returns the bands per frame.
Result<std::vector<std::vector<Band>>> validateSilhouette(const Json& json, int frameCount, int stripCount);

/// An asset in memory, renderer-neutral: per map, all frame tiles (tileSize² RGBA8, rows top-down,
/// frame-major), so map k has frameCount·tileSize²·4 bytes. maps[Emissive] is empty when absent.
struct NeutralAsset {
  std::string id, name;
  Projection projection = Projection::Hemisphere;
  int gridSize = 0, frameSize = 0, gutter = 0;
  Vec3 center{};
  Bounds bounds;
  double alphaCutoff = 0.5;
  bool stripsProxy = false;
  int stripCount = 1;
  struct Clip {
    std::string id, name;
    double durationSeconds = 0;
    int sampleCount = 0;
  };
  std::vector<Clip> clips;  ///< in frame order; empty for static assets
  int frameCount = 0;
  std::array<std::vector<uint8_t>, kMapKinds> maps;
  std::optional<std::vector<std::vector<Band>>> silhouette;  ///< per frame (strips mode)
  std::optional<std::vector<uint8_t>> source;                ///< user-approved source GLB
  std::optional<std::string> sourceSettingsHash;

  int tileSize() const { return frameSize + 2 * gutter; }
  bool hasEmissive() const { return !maps[size_t(MapKind::Emissive)].empty(); }
};

/// Reader budgets and selection.
struct ReadOptions {
  ZipLimits zip;
  std::vector<std::string> assetIds;      ///< decode only these (empty = all); limits still apply to the archive
  uint64_t maxDecodedBytes = 512ull << 20;  ///< decoded RGBA over all requested assets
  uint64_t maxPagePixels = 64ull << 20;     ///< pixels of one page image
};

struct PackContents {
  Manifest manifest;          ///< migrated to 1.2.0
  PackVersion sourceVersion;  ///< version the archive was written in
  std::vector<NeutralAsset> assets;  ///< decoded, in manifest order (only the requested ones)
};

/// Parses, validates and decodes an impostors.zip held in memory.
Result<PackContents> readPack(std::span<const uint8_t> bytes, const ReadOptions& options = {});

/// Writer options.
struct WriteOptions {
  std::string producerName = "ImposterEngine";
  std::string producerVersion = "0.0.0";
  int maxPageSize = 4096;  ///< page width/height limit in pixels
  TextureCodec codec = TextureCodec::Png;
  int webpEffort = 4;  ///< 0..6, lossless WebP only
};

struct WrittenPack {
  std::vector<uint8_t> bytes;
  Manifest manifest;
};

/// Builds impostors.zip (PNG → format 1.1.0, lossless WebP → 1.2.0) and validates the manifest it wrote.
Result<WrittenPack> writePack(std::span<const NeutralAsset> assets, const WriteOptions& options = {});

}  // namespace ie::format
