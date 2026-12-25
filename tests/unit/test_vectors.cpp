// conformance/vectors.json against ie::base (tolerance 1e-6 in double, integers exact).
#include <doctest/doctest.h>

#include <cmath>
#include <fstream>
#include <sstream>

#include "ie/base/math.h"
#include "ie/base/runtime.h"
#include "ie/format/json.h"
#include "test_support.h"

using namespace ie::base;
using ie::format::Json;

namespace {

constexpr double kTol = 1e-6;

const Json& vectors() {
  static const Json v = [] {
    const auto bytes = ie::test::readRepoFile("conformance/vectors.json");
    auto text = ie::format::decodeUtf8Strict(bytes);
    REQUIRE(text);
    auto json = ie::format::parseStrictJson(*text);
    REQUIRE_MESSAGE(json, (json ? "" : json.error().message));
    return std::move(json).value();
  }();
  return v;
}

const Json& at(const Json& o, const char* key) {
  const Json* v = o.find(key);
  REQUIRE_MESSAGE(v, key);
  return *v;
}
double num(const Json& o, const char* key) { return at(o, key).number; }
Vec3 vec3(const Json& a) { return {a.array[0].number, a.array[1].number, a.array[2].number}; }
Vec2 vec2(const Json& a) { return {a.array[0].number, a.array[1].number}; }
Projection projection(const Json& o) { return at(o, "projection").string == "sphere" ? Projection::Sphere : Projection::Hemisphere; }

bool near(double a, double b) { return std::abs(a - b) <= kTol; }

// Weighted view check: a direction on a triangle edge may select the other triangle, where the corner
// that differs has weight ~0 (conformance/README.md §1). Compare the weight of every view.
bool sameWeightedViews(const FrameSelection& s, const Json& views, const Json& weights) {
  for (int v = 0; v < 16 * 16; ++v) {
    double a = 0, b = 0;
    for (int k = 0; k < 3; ++k) {
      if (s.views[size_t(k)] == v) a += s.weights[size_t(k)];
      if (int(views.array[size_t(k)].number) == v) b += weights.array[size_t(k)].number;
    }
    if (!near(a, b)) return false;
  }
  return true;
}

}  // namespace

TEST_CASE("vectors: octahedral encode") {
  for (const Json& c : at(vectors(), "octahedral").array) {
    auto uv = octEncode(vec3(at(c, "direction")), projection(c));
    REQUIRE(uv);
    const Vec2 want = vec2(at(c, "uv"));
    CHECK(near((*uv)[0], want[0]));
    CHECK(near((*uv)[1], want[1]));
  }
}

TEST_CASE("vectors: octahedral decode") {
  for (const Json& c : at(vectors(), "octahedralDecode").array) {
    const Vec3 d = octDecode(vec2(at(c, "uv")), projection(c));
    const Vec3 want = vec3(at(c, "direction"));
    for (int k = 0; k < 3; ++k) CHECK(near(d[size_t(k)], want[size_t(k)]));
  }
}

TEST_CASE("vectors: frame selection and nearest view") {
  int count = 0;
  for (const Json& c : at(vectors(), "frameSelection").array) {
    const int n = int(num(c, "gridSize"));
    const Vec3 d = vec3(at(c, "direction"));
    auto s = selectFrames(d, n, projection(c));
    REQUIRE(s);
    CHECK(sameWeightedViews(*s, at(c, "views"), at(c, "weights")));
    auto nv = nearestView(d, n, projection(c));
    REQUIRE(nv);
    CHECK(*nv == int(num(c, "nearestView")));
    ++count;
  }
  CHECK(count == 168);
}

TEST_CASE("vectors: capture basis") {
  for (const Json& c : at(vectors(), "basis").array) {
    // vectors store directions rounded to 1e-9; renormalize like the generator's input was unit length
    auto d = normalize(vec3(at(c, "direction")));
    REQUIRE(d);
    const Basis b = captureBasis(*d);
    const Vec3 r = vec3(at(c, "right")), u = vec3(at(c, "up"));
    for (int k = 0; k < 3; ++k) {
      CHECK(near(b.right[size_t(k)], r[size_t(k)]));
      CHECK(near(b.up[size_t(k)], u[size_t(k)]));
    }
  }
}

TEST_CASE("vectors: frame projection") {
  for (const Json& c : at(vectors(), "frameProjection").array) {
    auto d = normalize(vec3(at(c, "direction")));
    REQUIRE(d);
    const FramePoint p = projectToFrame(vec3(at(c, "point")), vec3(at(c, "center")), num(c, "halfExtent"), captureBasis(*d));
    CHECK(near(p.u, num(c, "u")));
    CHECK(near(p.v, num(c, "v")));
    CHECK(near(p.z, num(c, "z")));
  }
}

TEST_CASE("vectors: depth codec (exact integers)") {
  for (const Json& c : at(vectors(), "depth").array) {
    const double h = num(c, "halfExtent");
    const uint16_t q = encodeDepth(num(c, "z"), h);
    CHECK(q == int(num(c, "q")));
    CHECK((q >> 8) == int(at(c, "bytes").array[0].number));
    CHECK((q & 255) == int(at(c, "bytes").array[1].number));
    CHECK(near(decodeDepth(q, h), num(c, "decoded")));
  }
}

TEST_CASE("vectors: pose layer uv") {
  for (const Json& c : at(vectors(), "poseLayer").array) {
    const PoseLayerLayout l{int(num(c, "gridSize")), int(num(c, "frameSize")), int(num(c, "gutter"))};
    const Vec2 uv = poseLayerUV(int(num(c, "view")), vec2(at(c, "uv")), l);
    const Vec2 want = vec2(at(c, "layerUV"));
    CHECK(near(uv[0], want[0]));
    CHECK(near(uv[1], want[1]));
  }
}

TEST_CASE("vectors: animation layer (exact)") {
  for (const Json& c : at(vectors(), "animation").array) {
    const Json& p = at(c, "params");
    const AnimationParams a{num(p, "phase0"), num(p, "cyclesPerSecond"), int(num(p, "firstSample")), int(num(p, "sampleCount"))};
    CHECK(animationLayer(a, num(c, "time")) == int(num(c, "layer")));
  }
}

TEST_CASE("vectors: cross-fade weight") {
  for (const Json& c : at(vectors(), "crossFade").array)
    CHECK(near(crossFadeWeight(num(c, "time"), num(c, "fadeStart"), num(c, "invDuration")), num(c, "weight")));
}

TEST_CASE("vectors: LOD sequence with hysteresis (exact levels)") {
  const Json& lod = at(vectors(), "lod");
  const Json& cfg = at(lod, "config");
  REQUIRE(at(cfg, "mode").string == "screenSize");
  auto policy = lodPolicy(LodScreenConfig{num(cfg, "meshPixels"), num(cfg, "simplifiedPixels"), num(cfg, "advancedPixels"),
                                          num(cfg, "cullPixels"), num(cfg, "hysteresis"), num(cfg, "transitionSeconds")});
  REQUIRE(policy);
  int level = -1;
  for (const Json& s : at(lod, "sequence").array) {
    const double v = num(s, "projectedPixels");
    level = level < 0 ? initialLevel(v, *policy) : decideLevel(v, level, *policy);
    CHECK(level == int(num(s, "level")));
  }
}

TEST_CASE("vectors: projected diameter") {
  for (const Json& c : at(vectors(), "projectedDiameter").array)
    CHECK(near(projectedDiameter(num(c, "radius"), num(c, "viewDepth"), num(c, "pixelScale"), at(c, "orthographic").boolean),
               num(c, "diameter")));
}

TEST_CASE("vectors: dither thresholds in float32 (informative, compared exactly)") {
  for (const Json& c : at(at(vectors(), "dither"), "values").array) {
    CHECK(double(lodDither(num(c, "x"), num(c, "y"))) == num(c, "lod"));
    CHECK(double(clipDither(num(c, "x"), num(c, "y"))) == num(c, "clip"));
  }
}

TEST_CASE("vectors: readable format versions") {
  const Json& f = at(vectors(), "format");
  CHECK(at(f, "name").string == "impostor-studio-pack");
  REQUIRE(at(f, "readableVersions").array.size() == 3);
  CHECK(at(f, "readableVersions").array[2].string == "1.2.0");
}
