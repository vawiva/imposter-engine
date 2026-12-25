#pragma once
// ie::doc: the editor's document — a project of source models with their bake settings — plus
// serialization to the versioned .ieproj JSON (architecture §8). Plain data; panels never own it and
// every change goes through a Command (history.h). Pure and thread-safe as values.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "ie/base/result.h"

namespace ie::doc {

using base::Result;

inline constexpr const char* kProjectFormat = "imposter-engine-project";
inline constexpr int kProjectVersion = 1;

/// Bake settings of one asset (mirrors ie::bake::BakeSettings; doc does not depend on bake).
struct BakeParams {
  int gridSize = 8, frameSize = 128, gutter = 8;
  int supersample = 2;
  std::string projection = "auto";  ///< auto | hemisphere | sphere
  bool strips = true;
  int stripCount = 8;
  double alphaCutoff = 0.5;
  std::string emissive = "auto";  ///< auto | on | off
  std::vector<std::string> clips;  ///< animation clip names to bake; empty = static
  double animationFps = 12;
  int maxSamplesPerClip = 24;
  std::string codec = "png";  ///< png | webp-lossless
  bool operator==(const BakeParams&) const = default;
};

/// A source model in the project.
struct Asset {
  std::string id;      ///< pack asset id, unique in the project
  std::string name;    ///< display name
  std::string source;  ///< model path: relative to the project folder, or absolute (external reference)
  BakeParams bake;
  bool operator==(const Asset&) const = default;
};

struct Project {
  std::string name = "Untitled";
  std::vector<Asset> assets;
  bool operator==(const Project&) const = default;

  /// Index of the asset with `id`, or -1.
  int find(const std::string& id) const;
  /// An id derived from `base` that no asset uses yet.
  std::string uniqueId(const std::string& base) const;
};

/// Serializes to .ieproj JSON text (deterministic, ends with a newline).
std::string saveProjectText(const Project& p);
/// Parses .ieproj text: strict JSON, known fields only, version checked, values range-checked.
Result<Project> loadProjectText(std::string_view text);

/// Writes `p` to `file` atomically (temp file + rename). Call off the UI thread.
Result<void> saveProject(const Project& p, const std::filesystem::path& file);
/// Reads a project file (at most 16 MiB).
Result<Project> loadProject(const std::filesystem::path& file);

/// Writes bytes atomically (temp file next to the target, then rename).
Result<void> writeFileAtomic(const std::filesystem::path& file, const void* data, size_t size);

}  // namespace ie::doc
