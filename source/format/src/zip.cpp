#include "ie/format/zip.h"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

namespace ie::format {
namespace {

using base::fail;

uint16_t u16(std::span<const uint8_t> b, uint64_t o) { return uint16_t(b[o] | b[o + 1] << 8); }
uint32_t u32(std::span<const uint8_t> b, uint64_t o) {
  return uint32_t(b[o]) | uint32_t(b[o + 1]) << 8 | uint32_t(b[o + 2]) << 16 | uint32_t(b[o + 3]) << 24;
}
void put16(std::vector<uint8_t>& o, uint32_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }
void put32(std::vector<uint8_t>& o, uint32_t v) { put16(o, v & 0xffff); put16(o, v >> 16); }

std::string foldKey(std::string_view name) {
  std::string k(name);
  std::transform(k.begin(), k.end(), k.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
  return k;
}

uint32_t crcOf(std::span<const uint8_t> d) {
  uLong c = crc32(0L, Z_NULL, 0);
  size_t off = 0;
  while (off < d.size()) {  // zlib takes uInt lengths
    const uInt n = uInt(std::min<size_t>(d.size() - off, 1u << 30));
    c = crc32(c, d.data() + off, n);
    off += n;
  }
  return uint32_t(c);
}

bool endsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

}  // namespace

Result<void> checkEntryName(std::string_view name) {
  if (name.empty() || name.size() > 512) return fail("invalid entry name length");
  for (char c : name) {
    if (c == '\\') return fail("entry name contains a backslash: " + std::string(name));
    // shortcut: non-ASCII names are rejected instead of NFC-normalized; pack paths are ASCII by spec (§1).
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7f)
      return fail("control or non-ASCII character in entry name");
  }
  if (name.front() == '/' || (name.size() >= 2 && name[1] == ':' && std::isalpha(static_cast<unsigned char>(name[0]))))
    return fail("absolute entry path: " + std::string(name));
  size_t start = 0;
  for (;;) {
    const size_t end = name.find('/', start);
    const std::string_view seg = name.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if (seg.empty() || seg == "." || seg == "..") return fail("unsafe entry path: " + std::string(name));
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  return {};
}

Result<ZipArchive> ZipArchive::open(std::span<const uint8_t> b, const ZipLimits& L) {
  if (b.size() > L.maxArchiveBytes)
    return fail("archive is " + std::to_string(b.size()) + " bytes; limit " + std::to_string(L.maxArchiveBytes));
  if (b.size() < 22) return fail("not a ZIP archive (too small)");
  int64_t eocd = -1;
  const int64_t lowest = std::max<int64_t>(0, int64_t(b.size()) - 22 - 65535);
  for (int64_t i = int64_t(b.size()) - 22; i >= lowest; --i) {
    if (u32(b, uint64_t(i)) == 0x06054b50) { eocd = i; break; }
  }
  if (eocd < 0) return fail("not a ZIP archive (no end of central directory)");
  const uint64_t e = uint64_t(eocd);
  if (u16(b, e + 4) != 0 || u16(b, e + 6) != 0) return fail("multi-disk archives are not supported");
  const uint32_t count = u16(b, e + 10);
  const uint64_t cdSize = u32(b, e + 12);
  const uint64_t cdOffset = u32(b, e + 16);
  if (count == 0xffff || cdOffset == 0xffffffff) return fail("ZIP64 archives are not supported");
  if (count > L.maxEntries) return fail("archive has " + std::to_string(count) + " entries; limit " + std::to_string(L.maxEntries));
  if (cdOffset + cdSize > e) return fail("central directory out of range");
  std::vector<ZipEntry> entries;
  entries.reserve(count);
  std::set<std::string> folded;
  uint64_t p = cdOffset;
  for (uint32_t k = 0; k < count; ++k) {
    if (p + 46 > e || u32(b, p) != 0x02014b50) return fail("corrupt central directory");
    const uint32_t madeBy = u16(b, p + 4) >> 8;
    const uint32_t flags = u16(b, p + 8);
    const uint16_t method = u16(b, p + 10);
    const uint32_t crc = u32(b, p + 16);
    const uint32_t csize = u32(b, p + 20);
    const uint32_t usize = u32(b, p + 24);
    const uint32_t nlen = u16(b, p + 28);
    const uint32_t elen = u16(b, p + 30);
    const uint32_t clen = u16(b, p + 32);
    const uint32_t eattr = u32(b, p + 38);
    const uint64_t lho = u32(b, p + 42);
    if (p + 46 + nlen > e) return fail("corrupt central directory");
    std::string name(reinterpret_cast<const char*>(b.data() + p + 46), nlen);
    p += 46ull + nlen + elen + clen;
    if (flags & 0x1) return fail("encrypted entry: " + name);
    if (method != 0 && method != 8) return fail("unsupported compression method " + std::to_string(method) + " in " + name);
    if (csize == 0xffffffff || usize == 0xffffffff || lho == 0xffffffff) return fail("ZIP64 entries are not supported");
    if (!name.empty() && name.back() == '/') return fail("directory entries are not allowed: " + name);
    IE_TRY(checkEntryName(name));
    const uint32_t unixMode = madeBy == 3 ? eattr >> 16 : 0;
    const uint32_t type = unixMode & 0xf000;
    if (type != 0 && type != 0x8000) return fail("not a regular file (symlink or special): " + name);
    if (eattr & 0x10) return fail("directory attribute on entry: " + name);
    if (!folded.insert(foldKey(name)).second) return fail("duplicate entry name (case collision): " + name);
    if (csize > 0 && double(usize) / double(csize) > L.maxRatio) return fail("compression ratio of " + name + " exceeds the limit");
    if (lho + 30 > b.size() || u32(b, lho) != 0x04034b50) return fail("corrupt local header for " + name);
    const uint32_t lnlen = u16(b, lho + 26);
    const uint32_t lelen = u16(b, lho + 28);
    if (lnlen != nlen || lho + 30 + lnlen > b.size() || std::memcmp(b.data() + lho + 30, name.data(), nlen) != 0)
      return fail("local header name mismatch for " + name);
    const uint64_t dataOffset = lho + 30 + lnlen + lelen;
    if (dataOffset + csize > cdOffset) return fail("entry data out of range: " + name);
    entries.push_back({std::move(name), method, csize, usize, crc, dataOffset});
  }
  return ZipArchive(b, std::move(entries), L);
}

bool ZipArchive::has(std::string_view name) const {
  return std::any_of(entries_.begin(), entries_.end(), [&](const ZipEntry& z) { return z.name == name; });
}

Result<std::vector<uint8_t>> ZipArchive::read(std::string_view name) {
  const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const ZipEntry& z) { return z.name == name; });
  if (it == entries_.end()) return fail("missing file " + std::string(name));
  const ZipEntry& z = *it;
  if (z.size > limits_.maxInflatedBytes - inflated_) return fail("inflated size budget exceeded reading " + z.name);
  const auto src = bytes_.subspan(z.dataOffset, z.compressedSize);
  std::vector<uint8_t> out;
  if (z.method == 0) {
    if (z.compressedSize != z.size) return fail("stored entry " + z.name + " has inconsistent sizes");
    out.assign(src.begin(), src.end());
  } else {
    out.resize(z.size);
    z_stream s{};
    if (inflateInit2(&s, -MAX_WBITS) != Z_OK) return fail("zlib initialization failed");
    s.next_in = const_cast<Bytef*>(src.data());
    s.avail_in = uInt(src.size());
    s.next_out = out.data();
    s.avail_out = uInt(out.size());
    int rc = inflate(&s, Z_FINISH);
    if (rc == Z_BUF_ERROR && s.avail_out == 0) {
      // Output is full: probe for more data, which would mean the entry lies about its size.
      uint8_t probe = 0;
      s.next_out = &probe;
      s.avail_out = 1;
      rc = inflate(&s, Z_FINISH);
      if (s.avail_out == 0) { inflateEnd(&s); return fail("entry " + z.name + " inflates beyond its declared size"); }
    }
    const uint64_t written = s.total_out;
    inflateEnd(&s);
    if (rc != Z_STREAM_END) return fail("entry " + z.name + " is not valid Deflate data");
    if (written != z.size) return fail("entry " + z.name + " inflated to " + std::to_string(written) + " bytes, declared " + std::to_string(z.size));
  }
  inflated_ += out.size();
  if (crcOf(out) != z.crc) return fail("CRC mismatch in " + z.name);
  return out;
}

Result<std::vector<uint8_t>> writeZip(std::span<const ZipFile> files) {
  constexpr uint32_t kDosTime = 0;
  constexpr uint32_t kDosDate = ((2020 - 1980) << 9) | (1 << 5) | 1;  // 2020-01-01
  if (files.size() >= 0xffff) return fail("too many files for a ZIP without ZIP64");
  std::vector<uint8_t> out, cd;
  std::set<std::string> seen;
  for (const ZipFile& f : files) {
    IE_TRY(checkEntryName(f.name));
    if (!seen.insert(foldKey(f.name)).second) return fail("duplicate entry " + f.name);
    if (f.data.size() >= 0xffffffffull) return fail(f.name + " is too large for a ZIP without ZIP64");
    const bool store = endsWith(f.name, ".png") || endsWith(f.name, ".webp") || endsWith(f.name, ".glb");
    std::vector<uint8_t> packed;
    if (!store) {
      z_stream s{};
      if (deflateInit2(&s, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return fail("zlib initialization failed");
      packed.resize(deflateBound(&s, uLong(f.data.size())));
      s.next_in = const_cast<Bytef*>(f.data.data());
      s.avail_in = uInt(f.data.size());
      s.next_out = packed.data();
      s.avail_out = uInt(packed.size());
      const int rc = deflate(&s, Z_FINISH);
      packed.resize(s.total_out);
      deflateEnd(&s);
      if (rc != Z_STREAM_END) return fail("deflate failed for " + f.name);
    }
    const std::span<const uint8_t> body = store ? f.data : std::span<const uint8_t>(packed);
    const uint32_t crc = crcOf(f.data);
    const uint64_t offset = out.size();
    if (offset + 30 + f.name.size() + body.size() >= 0xffffffffull) return fail("pack is too large for a ZIP without ZIP64");
    const auto header = [&](std::vector<uint8_t>& o, bool central) {
      put32(o, central ? 0x02014b50 : 0x04034b50);
      if (central) put16(o, 20);  // made by: MS-DOS, spec 2.0
      put16(o, 20);               // version needed
      put16(o, 0);                // flags
      put16(o, store ? 0 : 8);
      put16(o, kDosTime);
      put16(o, kDosDate);
      put32(o, crc);
      put32(o, uint32_t(body.size()));
      put32(o, uint32_t(f.data.size()));
      put16(o, uint32_t(f.name.size()));
      put16(o, 0);  // extra length
      if (central) {
        put16(o, 0);  // comment length
        put16(o, 0);  // disk
        put16(o, 0);  // internal attributes
        put32(o, 0);  // external attributes
        put32(o, uint32_t(offset));
      }
      o.insert(o.end(), f.name.begin(), f.name.end());
    };
    header(out, false);
    out.insert(out.end(), body.begin(), body.end());
    header(cd, true);
  }
  const uint64_t cdOffset = out.size();
  if (cdOffset + cd.size() >= 0xffffffffull) return fail("pack is too large for a ZIP without ZIP64");
  out.insert(out.end(), cd.begin(), cd.end());
  put32(out, 0x06054b50);
  put16(out, 0);
  put16(out, 0);
  put16(out, uint32_t(files.size()));
  put16(out, uint32_t(files.size()));
  put32(out, uint32_t(cd.size()));
  put32(out, uint32_t(cdOffset));
  put16(out, 0);
  return out;
}

}  // namespace ie::format
