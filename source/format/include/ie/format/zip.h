#pragma once
// Defensive ZIP reader and deterministic writer for impostors.zip (docs/03 §1), a port of
// packages/core/src/zip.ts. The reader parses the central directory itself and rejects, before
// inflating anything: ZIP64, multi-disk, encrypted archives, methods other than Store/Deflate,
// symlinks, directories and other non-regular entries, absolute or traversing paths, backslashes,
// non-ASCII names, duplicate names (case-insensitive), too many entries and oversized archives.
// Inflation enforces the actual output against the declared size and a cumulative budget.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ie/base/result.h"

namespace ie::format {

using base::Result;

/// Archive budgets, checked before allocation.
struct ZipLimits {
  uint64_t maxArchiveBytes = 256ull << 20;   ///< archive size
  uint64_t maxInflatedBytes = 512ull << 20;  ///< total inflated bytes over all entries read
  uint32_t maxEntries = 4096;
  double maxRatio = 1000;  ///< inflated/compressed per entry
};

/// One member of the central directory.
struct ZipEntry {
  std::string name;
  uint16_t method = 0;  ///< 0 Store, 8 Deflate
  uint32_t compressedSize = 0;
  uint32_t size = 0;
  uint32_t crc = 0;
  uint64_t dataOffset = 0;
};

/// A parsed archive over borrowed bytes. The bytes must outlive the archive. Not thread-safe
/// (read() updates the inflated-bytes counter); use one archive per thread.
class ZipArchive {
 public:
  /// Parses the central directory and applies all structural limits.
  static Result<ZipArchive> open(std::span<const uint8_t> bytes, const ZipLimits& limits = {});

  bool has(std::string_view name) const;
  const std::vector<ZipEntry>& entries() const { return entries_; }
  /// Total bytes inflated so far (actual decoder output).
  uint64_t inflatedBytes() const { return inflated_; }
  /// Inflates one entry, verifying its size, CRC and the cumulative budget.
  Result<std::vector<uint8_t>> read(std::string_view name);

 private:
  ZipArchive(std::span<const uint8_t> bytes, std::vector<ZipEntry> entries, const ZipLimits& limits)
      : bytes_(bytes), entries_(std::move(entries)), limits_(limits) {}
  std::span<const uint8_t> bytes_;
  std::vector<ZipEntry> entries_;
  ZipLimits limits_;
  uint64_t inflated_ = 0;
};

/// Validates one member name (relative, slash-separated, printable ASCII, no traversal).
Result<void> checkEntryName(std::string_view name);

/// One file to write.
struct ZipFile {
  std::string name;
  std::span<const uint8_t> data;
};

/// Builds a deterministic ZIP: fixed timestamps (2020-01-01), names in the given order, already
/// compressed files (.png, .webp, .glb) stored, everything else deflated. Fails on invalid or
/// duplicate names and on sizes that would need ZIP64.
Result<std::vector<uint8_t>> writeZip(std::span<const ZipFile> files);

}  // namespace ie::format
