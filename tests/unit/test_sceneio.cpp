// ie::sceneio: real models from the repository (GLB and multi-file glTF with textures), skinning and
// animation, and hostile inputs.
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

#include "ie/sceneio/scene.h"
#include "test_support.h"

using namespace ie::sceneio;
namespace fs = std::filesystem;

namespace {
fs::path model(const std::string& name, const std::string& file) { return ie::test::repoRoot() / "apps/lab/public/models" / name / file; }

fs::path tempDir(const std::string& name) {
  const fs::path d = fs::temp_directory_path() / ("ie_sceneio_" + name);
  fs::remove_all(d);
  fs::create_directories(d);
  return d;
}

void writeText(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
}  // namespace

TEST_CASE("repo: import and pose a static textured GLB") {
  auto m = importGltf(model("DamagedHelmet", "DamagedHelmet.glb"));
  REQUIRE_MESSAGE(m, (m ? "" : m.error().message));
  CHECK(m->textures.size() >= 4);
  REQUIRE(m->materials.size() == 1);
  CHECK(m->materials[0].normalTexture.valid());
  CHECK(m->materials[0].emissiveTexture.valid());
  CHECK(hasEmissive(*m));
  auto pose = poseModel(*m, -1, 0);
  REQUIRE_MESSAGE(pose, (pose ? "" : pose.error().message));
  CHECK(pose->triangles == 15452);  // 46356 indices in the file
  // The helmet is about 2 units across, centred near the origin.
  for (int k = 0; k < 3; ++k) {
    CHECK(pose->min[size_t(k)] > -1.5);
    CHECK(pose->max[size_t(k)] < 1.5);
    CHECK(pose->max[size_t(k)] - pose->min[size_t(k)] > 1.0);
  }
}

TEST_CASE("repo: import a multi-file glTF with external buffers and textures") {
  auto m = importGltf(model("garden_gnome", "garden_gnome.gltf"));
  REQUIRE_MESSAGE(m, (m ? "" : m.error().message));
  CHECK_FALSE(m->textures.empty());
  for (const Texture& t : m->textures) CHECK(t.rgba.size() == size_t(t.width) * t.height * 4);
  auto pose = poseModel(*m, -1, 0);
  REQUIRE(pose);
  CHECK(pose->triangles > 0);
}

TEST_CASE("repo: skinned animation changes the pose and keeps the rest pose stable") {
  auto m = importGltf(model("Fox", "Fox.glb"));
  REQUIRE_MESSAGE(m, (m ? "" : m.error().message));
  REQUIRE(m->skins.size() == 1);
  REQUIRE(m->animations.size() == 3);  // Survey, Walk, Run
  CHECK(m->animations[1].duration > 0);
  auto rest = poseModel(*m, -1, 0);
  auto walk0 = poseModel(*m, 1, 0.0);
  auto walk1 = poseModel(*m, 1, m->animations[1].duration * 0.37);
  REQUIRE(rest);
  REQUIRE(walk0);
  REQUIRE(walk1);
  double moved = 0;
  const auto& a = walk0->primitives[0].positions;
  const auto& b = walk1->primitives[0].positions;
  REQUIRE(a.size() == b.size());
  for (size_t i = 0; i < a.size(); ++i) moved = std::max(moved, double(std::abs(a[i] - b[i])));
  CHECK(moved > 1.0);  // the fox is ~100 units tall; legs swing several units
  // Skinned normals are regenerated and finite.
  for (float n : walk1->primitives[0].normals) CHECK(std::isfinite(n));
}

TEST_CASE("repo: every lab model imports and poses") {
  int count = 0;
  for (const auto& dir : fs::directory_iterator(ie::test::repoRoot() / "apps/lab/public/models")) {
    for (const auto& f : fs::directory_iterator(dir.path())) {
      const auto ext = f.path().extension();
      if (ext != ".glb" && ext != ".gltf") continue;
      CAPTURE(f.path().string());
      auto m = importGltf(f.path());
      REQUIRE_MESSAGE(m, (m ? "" : m.error().message));
      auto p = poseModel(*m, -1, 0);
      REQUIRE_MESSAGE(p, (p ? "" : p.error().message));
      ++count;
    }
  }
  CHECK(count >= 20);
}

TEST_CASE("glTF: external files outside the model folder are rejected") {
  const fs::path d = tempDir("escape");
  fs::create_directories(d / "model");
  writeText(d / "secret.bin", std::string(12, '\0'));
  writeText(d / "model" / "m.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../secret.bin","byteLength":12}]})");
  auto m = importGltf(d / "model" / "m.gltf");
  REQUIRE_FALSE(m);
  CHECK(m.error().message.find("outside the model's folder") != std::string::npos);
}

TEST_CASE("glTF: malformed and unsupported files are rejected with a reason") {
  const fs::path d = tempDir("bad");
  writeText(d / "junk.glb", "not a gltf at all");
  CHECK_FALSE(importGltf(d / "junk.glb"));
  writeText(d / "draco.gltf", R"({"asset":{"version":"2.0"},"extensionsRequired":["KHR_draco_mesh_compression"],"extensionsUsed":["KHR_draco_mesh_compression"]})");
  auto r = importGltf(d / "draco.gltf");
  REQUIRE_FALSE(r);
  CHECK(r.error().message.find("KHR_draco_mesh_compression") != std::string::npos);
  writeText(d / "empty.gltf", R"({"asset":{"version":"2.0"}})");
  auto e = importGltf(d / "empty.gltf");
  REQUIRE(e);
  CHECK_FALSE(poseModel(*e, -1, 0));  // nothing visible
  CHECK_FALSE(importGltf(d / "missing.gltf"));
}
