#pragma once
// impostors.zip manifest (format "impostor-studio-pack"; reads 1.0.0, 1.1.0, 1.2.0; docs/03 §2, §8,
// §9). Port of packages/core/src/format.ts: structural validation equivalent to each version's
// JSON Schema (contracts/), in-memory migration to the 1.2.0 shape, the semantic cross-field checks,
// and serialization in the lowest version that expresses a manifest. Pure and thread-safe.
// Errors read "<field path>: <problem>", e.g. "manifest.assets[0].gridSize: must be in 4..16".

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "ie/base/math.h"
#include "ie/base/result.h"
#include "ie/format/json.h"

namespace ie::format {

using base::Projection;
using base::Vec3;

inline constexpr const char* kPackFormat = "impostor-studio-pack";

enum class PackVersion { V1_0_0, V1_1_0, V1_2_0 };
const char* versionString(PackVersion v);

/// Image codec of an asset's page maps (1.2.0).
enum class TextureCodec { Png, WebpLossless };
const char* codecName(TextureCodec c);      ///< "png" / "webp-lossless"
const char* codecExtension(TextureCodec c);  ///< ".png" / ".webp"

/// Page map kinds in manifest order; the first four are required, emissive is optional.
enum class MapKind { Albedo, Normal, Depth, Orm, Emissive };
inline constexpr int kMapKinds = 5;
const char* mapName(MapKind k);

struct FileRef {
  std::string path;
  std::string sha256;
};

struct PageEntry {
  int firstFrame = 0, frameCount = 0, columns = 0, rows = 0, width = 0, height = 0;
  std::array<std::optional<FileRef>, kMapKinds> maps;  ///< indexed by MapKind
};

struct ClipEntry {
  std::string id, name;
  double durationSeconds = 0;
  int sampleCount = 0;
  int firstFrame = 0;
};

struct Bounds {
  Vec3 min{}, max{};
  double sphereRadius = 0, halfExtent = 0;
};

struct AssetEntry {
  std::string id, name;
  Projection projection = Projection::Hemisphere;
  int gridSize = 0, frameSize = 0, gutter = 0, tileSize = 0;
  Vec3 center{};
  Bounds bounds;
  double alphaCutoff = 0.5;
  bool stripsProxy = false;
  int stripCount = 1;
  std::optional<FileRef> silhouette;
  int frameCount = 0;
  std::vector<PageEntry> pages;
  std::vector<ClipEntry> clips;
  std::optional<FileRef> source;
  std::optional<std::string> sourceSettingsHash;
  bool emissiveColorSpace = false;  ///< colorSpaces.emissive is declared
  TextureCodec textureCodec = TextureCodec::Png;
  // Constants of the format (pivot [0,0,0], units, depthConvention, layout, normalSpace, the other
  // colour spaces) are validated on read and written back; they are not stored.
};

/// A manifest in the current (1.2.0) shape.
struct Manifest {
  std::string producerName, producerVersion;
  std::vector<AssetEntry> assets;
};

/// Result of reading a manifest: migrated to 1.2.0, plus the version it was written in.
struct ReadManifest {
  Manifest manifest;
  PackVersion sourceVersion;
};

/// Structural validation, migration to 1.2.0, then semantic validation.
Result<ReadManifest> readManifest(const Json& json);
/// Semantic cross-field validation (docs/03 §8 step 2).
Result<void> validateManifestSemantics(const Manifest& m);
/// The manifest as written to disk: 1.1.0 when every asset uses PNG, else 1.2.0.
Json serializeManifest(const Manifest& m);

/// Pattern checks of the format (ASCII only).
bool isAssetId(std::string_view s);    ///< [a-z0-9][a-z0-9_-]{0,63}
bool isPackFilePath(std::string_view s);  ///< assets/<id>/<segment>(/<segment>)*, segments [A-Za-z0-9_.-]+
bool isSha256Hex(std::string_view s);  ///< 64 lowercase hex digits

}  // namespace ie::format
