#include "ie/bake/imageops.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ie::bake {
namespace {

// JavaScript Math.round for the non-negative values used here.
int jsRound(double v) { return int(std::floor(v + 0.5)); }

const std::array<float, 256>& srgbTable() {
  static const std::array<float, 256> t = [] {
    std::array<float, 256> a{};
    for (int i = 0; i < 256; ++i) {
      const double c = i / 255.0;
      a[size_t(i)] = float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
    }
    return a;
  }();
  return t;
}

void writeEmpty(FrameCapture& f, size_t o, bool emissive) {
  const auto set = [&](MapKind k, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    uint8_t* p = f[k].data() + o;
    p[0] = r, p[1] = g, p[2] = b, p[3] = a;
  };
  set(MapKind::Albedo, 0, 0, 0, 0);
  set(MapKind::Normal, 128, 128, 255, 0);
  set(MapKind::Depth, 0, 0, 0, 255);  // q = 0 (z = −H); validity comes from albedo alpha
  set(MapKind::Orm, 255, 255, 0, 255);
  if (emissive) set(MapKind::Emissive, 0, 0, 0, 255);
}

double clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }

}  // namespace

float srgbToLinear(uint8_t byte) { return srgbTable()[byte]; }

uint8_t linearToSrgbByte(double v) {
  const double c = clamp01(v);
  const double s = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
  return uint8_t(jsRound(s * 255));
}

FrameCapture resolveFrame(const FrameCapture& c, int size, int ss) {
  const bool emissive = !c[MapKind::Emissive].empty();
  const size_t big = size_t(size) * ss;
  FrameCapture out;
  for (int k = 0; k < kMapKinds; ++k)
    if (k != int(MapKind::Emissive) || emissive) out.maps[size_t(k)].resize(size_t(size) * size * 4);
  const uint8_t* albedo = c[MapKind::Albedo].data();
  const uint8_t* normal = c[MapKind::Normal].data();
  const uint8_t* depth = c[MapKind::Depth].data();
  const uint8_t* orm = c[MapKind::Orm].data();
  const uint8_t* em = emissive ? c[MapKind::Emissive].data() : nullptr;
  const int n = ss * ss;
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      double cov = 0, r = 0, g = 0, b = 0, nx = 0, ny = 0, nz = 0, er = 0, eg = 0, eb = 0;
      int covered = 0, ao = 0, ro = 0, me = 0, bestQ = -1;
      for (int sy = 0; sy < ss; ++sy) {
        for (int sx = 0; sx < ss; ++sx) {
          const size_t i = ((size_t(y) * ss + sy) * big + (size_t(x) * ss + sx)) * 4;
          const uint8_t a = albedo[i + 3];
          if (a == 0) continue;
          const double w = a / 255.0;
          cov += w;
          ++covered;
          r += srgbToLinear(albedo[i]) * w;
          g += srgbToLinear(albedo[i + 1]) * w;
          b += srgbToLinear(albedo[i + 2]) * w;
          nx += (normal[i] / 255.0) * 2 - 1;
          ny += (normal[i + 1] / 255.0) * 2 - 1;
          nz += (normal[i + 2] / 255.0) * 2 - 1;
          ao += orm[i];
          ro += orm[i + 1];
          me += orm[i + 2];
          if (em) {
            er += srgbToLinear(em[i]) * w;
            eg += srgbToLinear(em[i + 1]) * w;
            eb += srgbToLinear(em[i + 2]) * w;
          }
          bestQ = std::max(bestQ, int(depth[i]) << 8 | depth[i + 1]);
        }
      }
      const size_t o = (size_t(y) * size + x) * 4;
      if (covered == 0) {
        writeEmpty(out, o, emissive);
        continue;
      }
      uint8_t* A = out[MapKind::Albedo].data() + o;
      A[0] = linearToSrgbByte(r / cov);
      A[1] = linearToSrgbByte(g / cov);
      A[2] = linearToSrgbByte(b / cov);
      A[3] = uint8_t(jsRound((cov / n) * 255));
      double l = std::hypot(nx, ny, nz);
      if (l == 0) l = 1;
      uint8_t* N = out[MapKind::Normal].data() + o;
      N[0] = uint8_t(jsRound(((nx / l) * 0.5 + 0.5) * 255));
      N[1] = uint8_t(jsRound(((ny / l) * 0.5 + 0.5) * 255));
      N[2] = uint8_t(jsRound(((nz / l) * 0.5 + 0.5) * 255));
      N[3] = A[3];  // coverage, so the PNG shows a transparent background
      uint8_t* O = out[MapKind::Orm].data() + o;
      O[0] = uint8_t(jsRound(double(ao) / covered));
      O[1] = uint8_t(jsRound(double(ro) / covered));
      O[2] = uint8_t(jsRound(double(me) / covered));
      O[3] = 255;
      uint8_t* D = out[MapKind::Depth].data() + o;
      D[0] = uint8_t(bestQ >> 8);
      D[1] = uint8_t(bestQ & 255);
      D[2] = 0;
      D[3] = 255;
      if (em) {
        uint8_t* E = out[MapKind::Emissive].data() + o;
        E[0] = linearToSrgbByte(er / cov);
        E[1] = linearToSrgbByte(eg / cov);
        E[2] = linearToSrgbByte(eb / cov);
        E[3] = 255;
      }
    }
  }
  return out;
}

void dilateFrame(FrameCapture& f, int size) {
  const size_t n = size_t(size) * size;
  std::vector<int32_t> src(n, -1), queue(n);
  size_t head = 0, tail = 0;
  uint8_t* albedo = f[MapKind::Albedo].data();
  for (size_t i = 0; i < n; ++i)
    if (albedo[i * 4 + 3] > 0) {
      src[i] = int32_t(i);
      queue[tail++] = int32_t(i);
    }
  if (tail == 0) return;
  while (head < tail) {
    const int32_t i = queue[head++];
    const int x = i % size, y = i / size;
    for (int dy = -1; dy <= 1; ++dy) {
      const int yy = y + dy;
      if (yy < 0 || yy >= size) continue;
      for (int dx = -1; dx <= 1; ++dx) {
        const int xx = x + dx;
        if ((dx == 0 && dy == 0) || xx < 0 || xx >= size) continue;
        const size_t j = size_t(yy) * size + xx;
        if (src[j] >= 0) continue;
        src[j] = src[size_t(i)];
        queue[tail++] = int32_t(j);
      }
    }
  }
  for (size_t i = 0; i < n; ++i) {
    if (albedo[i * 4 + 3] > 0) continue;
    const size_t s = size_t(src[i]) * 4, o = i * 4;
    for (int k = 0; k < kMapKinds; ++k) {
      auto& m = f.maps[size_t(k)];
      if (m.empty()) continue;
      m[o] = m[s], m[o + 1] = m[s + 1], m[o + 2] = m[s + 2];
    }
  }
}

std::vector<Band> analyzeBands(const uint8_t* albedoTile, int tileSize, int gutter, int frameSize, int stripCount,
                               double marginTexels) {
  std::vector<Band> bands;
  bands.reserve(size_t(stripCount));
  for (int b = 0; b < stripCount; ++b) {
    const int y0 = int(std::floor(double(b * frameSize) / stripCount));
    const int y1 = int(std::ceil(double((b + 1) * frameSize) / stripCount));
    const int ya = std::max(0, y0 - 1), yb = std::min(frameSize, y1 + 1);
    int lo = std::numeric_limits<int>::max(), hi = std::numeric_limits<int>::min();
    for (int y = ya; y < yb; ++y) {
      const size_t row = size_t(y + gutter) * tileSize;
      for (int x = 0; x < frameSize; ++x)
        if (albedoTile[(row + x + gutter) * 4 + 3] > 0) {
          lo = std::min(lo, x);
          hi = std::max(hi, x);
        }
    }
    if (lo > hi) bands.push_back({0, 0, false});
    else bands.push_back({clamp01((lo - marginTexels) / frameSize), clamp01((hi + 1 + marginTexels) / frameSize), true});
  }
  return bands;
}

}  // namespace ie::bake
