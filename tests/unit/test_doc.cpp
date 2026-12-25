// ie::doc: commands, undo/redo, gestures, dirty tracking and .ieproj round trips.
#include <doctest/doctest.h>

#include <filesystem>

#include "ie/doc/history.h"

using namespace ie::doc;

namespace {
Asset asset(const std::string& id) { return Asset{id, "Asset " + id, "models/" + id + ".glb", {}}; }
}  // namespace

TEST_CASE("history: undo, redo and labels") {
  Project p;
  History h;
  h.execute(p, addAsset(asset("a")));
  h.execute(p, addAsset(asset("b")));
  CHECK(p.assets.size() == 2);
  CHECK(h.undoLabel() == "Import Asset b");
  CHECK(h.undo(p));
  CHECK(p.assets.size() == 1);
  CHECK(h.redo(p));
  CHECK(p.assets.size() == 2);
  h.execute(p, removeAsset(p, "a"));
  CHECK(p.find("a") < 0);
  CHECK(h.undo(p));
  CHECK(p.find("a") == 0);  // restored at its index
  CHECK_FALSE(removeAsset(p, "missing"));
}

TEST_CASE("history: a gesture merges into one undo step") {
  Project p;
  History h;
  h.execute(p, addAsset(asset("a")));
  h.beginGesture();
  for (int g = 5; g <= 12; ++g) {
    BakeParams b = p.assets[0].bake;
    b.gridSize = g;
    h.execute(p, setBakeParams(p, "a", b));
  }
  h.endGesture();
  CHECK(p.assets[0].bake.gridSize == 12);
  CHECK(h.undo(p));
  CHECK(p.assets[0].bake.gridSize == 8);  // one step back to the value before the drag
  CHECK(h.undoLabel() == "Import Asset a");
  // Outside a gesture, each change is its own step.
  for (int g : {5, 6}) {
    BakeParams b = p.assets[0].bake;
    b.gridSize = g;
    h.execute(p, setBakeParams(p, "a", b));
  }
  CHECK(h.undo(p));
  CHECK(p.assets[0].bake.gridSize == 5);
  CHECK_FALSE(setBakeParams(p, "a", p.assets[0].bake));  // no-op change is not recorded
}

TEST_CASE("history: dirty tracking") {
  Project p;
  History h;
  CHECK_FALSE(h.dirty());
  h.execute(p, addAsset(asset("a")));
  CHECK(h.dirty());
  h.markSaved();
  CHECK_FALSE(h.dirty());
  h.undo(p);
  CHECK(h.dirty());
  h.redo(p);
  CHECK_FALSE(h.dirty());
  h.undo(p);
  h.execute(p, addAsset(asset("b")));  // the saved state was in the discarded redo branch
  CHECK(h.dirty());
  h.undo(p);
  CHECK(h.dirty());
}

TEST_CASE("project: save and load round trip, atomic file write") {
  Project p;
  p.name = "Forest \"one\"";
  Asset a = asset("palm-01");
  a.bake.clips = {"walk", "run"};
  a.bake.codec = "webp-lossless";
  a.bake.alphaCutoff = 0.35;
  p.assets = {a, asset("rock")};
  const std::string text = saveProjectText(p);
  auto back = loadProjectText(text);
  REQUIRE_MESSAGE(back, (back ? "" : back.error().message));
  CHECK(*back == p);
  CHECK(saveProjectText(*back) == text);  // deterministic
  const auto file = std::filesystem::temp_directory_path() / "ie_doc_roundtrip.ieproj";
  REQUIRE(saveProject(p, file));
  auto loaded = loadProject(file);
  REQUIRE(loaded);
  CHECK(*loaded == p);
  CHECK_FALSE(std::filesystem::exists(file.string() + ".tmp-imposter"));
  CHECK(p.uniqueId("rock") == "rock-2");
  CHECK(p.uniqueId("tree") == "tree");
}

TEST_CASE("project: invalid files are rejected with a reason") {
  CHECK_FALSE(loadProjectText("{}"));
  CHECK_FALSE(loadProjectText(R"({"format":"other","version":1,"name":"x","assets":[]})"));
  auto newer = loadProjectText(R"({"format":"imposter-engine-project","version":2,"name":"x","assets":[]})");
  REQUIRE_FALSE(newer);
  CHECK(newer.error().message.find("update ImposterEngine") != std::string::npos);
  CHECK_FALSE(loadProjectText(R"({"format":"imposter-engine-project","version":1,"name":"x","assets":[],"extra":1})"));
  Project p;
  p.assets = {asset("a"), asset("a")};
  CHECK_FALSE(loadProjectText(saveProjectText(p)));  // duplicate id
  p.assets = {asset("a")};
  p.assets[0].bake.gridSize = 99;
  CHECK_FALSE(loadProjectText(saveProjectText(p)));  // out of range
}
