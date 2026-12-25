#include <zlib.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "ie/format/image.h"

namespace ie::format {
namespace {

using base::fail;

constexpr uint8_t kSignature[8] = {137, 80, 78, 71, 13, 10, 26, 10};

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void putBe32(std::vector<uint8_t>& o, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) o.push_back(uint8_t(v >> s));
}

void chunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t len) {
  putBe32(out, uint32_t(len));
  const size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data, data + len);
  putBe32(out, uint32_t(crc32(0L, out.data() + start, uInt(out.size() - start))));
}

int paeth(int a, int b, int c) {
  const int p = a + b - c;
  const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  return pb <= pc ? b : c;
}

}  // namespace

Result<PngHeader> readPngHeader(std::span<const uint8_t> png) {
  if (png.size() < 33) return fail("PNG truncated");
  if (std::memcmp(png.data(), kSignature, 8) != 0) return fail("not a PNG file");
  if (std::memcmp(png.data() + 12, "IHDR", 4) != 0 || be32(png.data() + 8) != 13) return fail("PNG does not start with IHDR");
  return PngHeader{be32(png.data() + 16), be32(png.data() + 20), png[24], png[25], png[28]};
}

Result<Image> decodePng(std::span<const uint8_t> png, uint64_t maxPixels) {
  if (png.size() < 33) return fail("PNG truncated");
  if (std::memcmp(png.data(), kSignature, 8) != 0) return fail("not a PNG file");
  uint32_t width = 0, height = 0;
  std::vector<std::span<const uint8_t>> idat;
  bool ended = false;
  size_t off = 8;
  while (off + 8 <= png.size()) {
    const uint64_t len = be32(png.data() + off);
    const std::string type(reinterpret_cast<const char*>(png.data() + off + 4), 4);
    if (off + 12 + len > png.size()) return fail("PNG chunk " + type + " truncated");
    const auto data = png.subspan(off + 8, size_t(len));
    const uint32_t crc = be32(png.data() + off + 8 + len);
    if (crc != uint32_t(crc32(0L, png.data() + off + 4, uInt(len + 4)))) return fail("PNG chunk " + type + " CRC mismatch");
    if (type == "IHDR") {
      if (len != 13) return fail("PNG IHDR has the wrong size");
      width = be32(data.data());
      height = be32(data.data() + 4);
      if (data[8] != 8 || data[9] != 6) return fail("only 8-bit RGBA PNGs are supported");
      if (data[12] != 0) return fail("interlaced PNGs are not supported");
      if (width == 0 || height == 0 || uint64_t(width) * height > maxPixels)
        return fail("PNG size " + std::to_string(width) + "x" + std::to_string(height) + " out of limits");
    } else if (type == "IDAT") {
      idat.push_back(data);
    } else if (type == "IEND") {
      ended = true;
      break;
    }
    off += 12 + size_t(len);
  }
  if (!ended || width == 0) return fail("PNG truncated (no IEND/IHDR)");
  const size_t stride = size_t(width) * 4;
  std::vector<uint8_t> raw((stride + 1) * height);
  z_stream s{};
  if (inflateInit(&s) != Z_OK) return fail("zlib initialization failed");
  s.next_out = raw.data();
  s.avail_out = uInt(raw.size());
  int rc = Z_OK;
  uint8_t probe = 0;  // once the image is full, any further output means the data is larger than the image
  bool probing = false;
  for (const auto& part : idat) {
    s.next_in = const_cast<Bytef*>(part.data());
    s.avail_in = uInt(part.size());
    while (s.avail_in > 0 && rc == Z_OK) {
      rc = inflate(&s, Z_NO_FLUSH);
      if (probing && s.avail_out == 0) rc = Z_DATA_ERROR;
      if (rc == Z_OK && !probing && s.avail_out == 0) {
        probing = true;
        s.next_out = &probe;
        s.avail_out = 1;
      }
    }
    if (rc != Z_OK) break;
  }
  const uint64_t produced = s.total_out;
  inflateEnd(&s);
  if (rc != Z_STREAM_END) return fail("PNG data corrupt or truncated");
  if (produced != raw.size()) return fail("PNG data size mismatch");
  Image img{width, height, std::vector<uint8_t>(stride * height)};
  uint8_t* out = img.rgba.data();
  for (size_t y = 0; y < height; ++y) {
    const uint8_t f = raw[y * (stride + 1)];
    const uint8_t* src = raw.data() + y * (stride + 1) + 1;
    uint8_t* dst = out + y * stride;
    const uint8_t* up = y > 0 ? dst - stride : nullptr;
    if (f > 4) return fail("invalid PNG filter " + std::to_string(f));
    for (size_t x = 0; x < stride; ++x) {
      const int a = x >= 4 ? dst[x - 4] : 0;
      const int b = up ? up[x] : 0;
      const int c = x >= 4 && up ? up[x - 4] : 0;
      int v = src[x];
      switch (f) {
        case 1: v += a; break;
        case 2: v += b; break;
        case 3: v += (a + b) >> 1; break;
        case 4: v += paeth(a, b, c); break;
        default: break;
      }
      dst[x] = uint8_t(v);
    }
  }
  return img;
}

Result<std::vector<uint8_t>> encodePng(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, int level) {
  const size_t stride = size_t(width) * 4;
  if (width == 0 || height == 0 || rgba.size() != stride * height) return fail("encodePng: buffer size mismatch");
  std::vector<uint8_t> raw((stride + 1) * height);
  for (size_t y = 0; y < height; ++y) {
    uint8_t* o = raw.data() + y * (stride + 1);
    o[0] = 2;  // Up filter
    const uint8_t* row = rgba.data() + y * stride;
    for (size_t x = 0; x < stride; ++x) o[1 + x] = y == 0 ? row[x] : uint8_t(row[x] - row[x - stride]);
  }
  uLongf packedLen = compressBound(uLong(raw.size()));
  std::vector<uint8_t> packed(packedLen);
  if (compress2(packed.data(), &packedLen, raw.data(), uLong(raw.size()), level) != Z_OK) return fail("PNG compression failed");
  std::vector<uint8_t> out(kSignature, kSignature + 8);
  uint8_t ihdr[13] = {};
  for (int k = 0; k < 4; ++k) {
    ihdr[k] = uint8_t(width >> (24 - 8 * k));
    ihdr[4 + k] = uint8_t(height >> (24 - 8 * k));
  }
  ihdr[8] = 8;  // bit depth
  ihdr[9] = 6;  // RGBA
  chunk(out, "IHDR", ihdr, 13);
  chunk(out, "IDAT", packed.data(), packedLen);
  chunk(out, "IEND", nullptr, 0);
  return out;
}

}  // namespace ie::format
