#pragma once
// Page-map image codecs with byte exactness (docs/03 §5): 8-bit RGBA PNG (non-interlaced) and simple
// lossless WebP (one VP8L chunk). Images are straight RGBA8, rows top-down. No gamma, ICC or
// premultiplication anywhere. Headers are checked before any pixel memory is allocated.
// Pure and thread-safe.

#include <cstdint>
#include <span>
#include <vector>

#include "ie/base/result.h"

namespace ie::format {

using base::Result;

/// Decoded RGBA8 image, rows top-down.
struct Image {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;
};

/// Signature and IHDR of a PNG, read without decoding.
struct PngHeader {
  uint32_t width, height;
  uint8_t bitDepth, colorType, interlace;
};
Result<PngHeader> readPngHeader(std::span<const uint8_t> png);
/// Decodes an 8-bit RGBA non-interlaced PNG of at most `maxPixels` pixels (all five filter types).
Result<Image> decodePng(std::span<const uint8_t> png, uint64_t maxPixels = 64ull << 20);
/// Encodes RGBA8 rows as PNG (filter "Up", zlib level 0..9).
Result<std::vector<uint8_t>> encodePng(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, int level = 6);

/// RIFF/VP8L header of a simple lossless WebP. Rejects lossy (VP8), extended (VP8X) and extra chunks.
struct WebpHeader {
  uint32_t width, height;
  bool alphaUsed;
};
Result<WebpHeader> readWebpHeader(std::span<const uint8_t> webp);
/// Decodes a simple lossless WebP of at most `maxPixels` pixels to straight RGBA8.
Result<Image> decodeWebp(std::span<const uint8_t> webp, uint64_t maxPixels = 64ull << 20);
/// Encodes RGBA8 as lossless WebP keeping the colour of transparent pixels (libwebp `exact`).
/// `effort` is libwebp's method, 0 (fastest) .. 6 (smallest).
Result<std::vector<uint8_t>> encodeWebpLossless(std::span<const uint8_t> rgba, uint32_t width, uint32_t height,
                                                int effort = 4);

}  // namespace ie::format
