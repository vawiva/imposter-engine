#include <webp/decode.h>
#include <webp/encode.h>

#include <cstring>
#include <string>

#include "ie/format/image.h"

namespace ie::format {
namespace {

using base::fail;

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

int writeToVector(const uint8_t* data, size_t size, const WebPPicture* pic) {
  auto* out = static_cast<std::vector<uint8_t>*>(pic->custom_ptr);
  out->insert(out->end(), data, data + size);
  return 1;
}

}  // namespace

Result<WebpHeader> readWebpHeader(std::span<const uint8_t> b) {
  if (b.size() < 25) return fail("not a WebP file (too short)");
  if (std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WEBP", 4) != 0) return fail("not a WebP file");
  const uint64_t riff = le32(b.data() + 4);
  if (riff + 8 != b.size())
    return fail("RIFF size " + std::to_string(riff + 8) + " does not match the file size " + std::to_string(b.size()));
  if (std::memcmp(b.data() + 12, "VP8 ", 4) == 0)
    return fail("lossy WebP is not allowed (only lossless VP8L preserves the data exactly)");
  if (std::memcmp(b.data() + 12, "VP8L", 4) != 0) return fail("unsupported WebP chunk (only simple lossless VP8L files are allowed)");
  const uint64_t size = le32(b.data() + 16);
  if (20 + size + (size & 1) != riff + 8) return fail("VP8L chunk size does not match the file (extra chunks are not allowed)");
  if (b[20] != 0x2f) return fail("bad VP8L signature");
  const uint32_t bits = le32(b.data() + 21);
  if (bits >> 29 != 0) return fail("unsupported VP8L version");
  return WebpHeader{(bits & 0x3fff) + 1, ((bits >> 14) & 0x3fff) + 1, ((bits >> 28) & 1) == 1};
}

Result<Image> decodeWebp(std::span<const uint8_t> b, uint64_t maxPixels) {
  IE_TRY_ASSIGN(const WebpHeader h, readWebpHeader(b));
  if (uint64_t(h.width) * h.height > maxPixels) return fail("WebP image exceeds the pixel limit");
  Image img{h.width, h.height, std::vector<uint8_t>(size_t(h.width) * h.height * 4)};
  // RGBA output of a VP8L image is straight (not premultiplied) and keeps the colour under alpha 0.
  if (!WebPDecodeRGBAInto(b.data(), b.size(), img.rgba.data(), img.rgba.size(), int(h.width) * 4))
    return fail("WebP data corrupt");
  return img;
}

Result<std::vector<uint8_t>> encodeWebpLossless(std::span<const uint8_t> rgba, uint32_t width, uint32_t height,
                                                int effort) {
  if (effort < 0 || effort > 6) return fail("WebP effort must be 0..6");
  if (width == 0 || height == 0 || width > 16383 || height > 16383) return fail("WebP images are limited to 16383 px per side");
  if (rgba.size() != size_t(width) * height * 4) return fail("encodeWebpLossless: buffer size mismatch");
  WebPConfig config;
  if (!WebPConfigInit(&config)) return fail("libwebp version mismatch");
  config.lossless = 1;
  config.exact = 1;  // keep RGB under alpha 0: gutters and data maps rely on it
  config.quality = 100;
  config.method = effort;
  WebPPicture pic;
  if (!WebPPictureInit(&pic)) return fail("libwebp version mismatch");
  pic.use_argb = 1;
  pic.width = int(width);
  pic.height = int(height);
  if (!WebPPictureImportRGBA(&pic, rgba.data(), int(width) * 4)) { WebPPictureFree(&pic); return fail("out of memory encoding WebP"); }
  std::vector<uint8_t> out;
  pic.writer = writeToVector;
  pic.custom_ptr = &out;
  const bool ok = WebPEncode(&config, &pic) != 0;
  WebPPictureFree(&pic);
  if (!ok) return fail("WebP encoding failed");
  IE_TRY_ASSIGN(const WebpHeader h, readWebpHeader(out));  // must be a simple VP8L file of the right size
  if (h.width != width || h.height != height) return fail("WebP encoder returned the wrong size");
  return out;
}

}  // namespace ie::format
