#include "app.h"

#include <imgui_impl_sdl3.h>
#include <imgui_impl_wgpu.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstdio>
#include <fstream>

#include "ie/format/json.h"

namespace ie::editor {
namespace fs = std::filesystem;

namespace {

constexpr double kAutosaveSeconds = 120;

bake::BakeSettings toSettings(const doc::Asset& a, const sceneio::Model* model) {
  bake::BakeSettings s;
  s.id = a.id;
  s.name = a.name;
  s.gridSize = a.bake.gridSize;
  s.frameSize = a.bake.frameSize;
  s.gutter = a.bake.gutter;
  s.supersample = a.bake.supersample;
  s.projection = a.bake.projection == "hemisphere" ? bake::ProjectionChoice::Hemisphere
                 : a.bake.projection == "sphere"   ? bake::ProjectionChoice::Sphere
                                                   : bake::ProjectionChoice::Auto;
  s.strips = a.bake.strips;
  s.stripCount = a.bake.stripCount;
  s.alphaCutoff = a.bake.alphaCutoff;
  s.emissive = a.bake.emissive == "on" ? bake::EmissiveChoice::On : a.bake.emissive == "off" ? bake::EmissiveChoice::Off : bake::EmissiveChoice::Auto;
  s.animationFps = a.bake.animationFps;
  s.maxSamplesPerClip = a.bake.maxSamplesPerClip;
  if (model)
    for (const std::string& c : a.bake.clips)
      for (size_t k = 0; k < model->animations.size(); ++k)
        if (model->animations[k].name == c) s.clips.push_back(int(k));
  return s;
}

std::string fileText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::vector<uint8_t> fileBytes(const fs::path& p, uint64_t limit) {
  std::error_code ec;
  if (fs::file_size(p, ec) > limit || ec) return {};
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

App::App(SDL_Window* window, rhi::Device device, wgpu::Surface surface, wgpu::TextureFormat format)
    : window_(window), device_(std::move(device)), surface_(std::move(surface)), format_(format) {
  viewport_ = std::make_unique<Viewport>(device_);
  registerActions();
  // Window layout lives in the user's settings folder, not the working directory.
  if (char* pref = SDL_GetPrefPath("ImposterEngine", "ImposterEngine")) {
    iniPath_ = std::string(pref) + "layout.ini";
    SDL_free(pref);
    layoutDone_ = fs::exists(iniPath_);
  }
  ImGui::GetIO().IniFilename = iniPath_.empty() ? nullptr : iniPath_.c_str();
  const auto& gi = device_.info();
  log("ImposterEngine 0.0.0 - view GPU: " + gi.device + " | " + gi.driver + " | " + gi.backend + (gi.software ? " (software)" : ""));
  lastFrame_ = lastAutosave_ = std::chrono::steady_clock::now();
}

App::~App() {
  for (auto& t : tasks_) t.wait();
}

void App::queueOpen(const fs::path& file) {
  std::lock_guard lock(dialogMutex_);
  dialogResults_.push_back([this, file] {
    if (file.extension() == ".ieproj") openProject(file);
    else importModel(file);
  });
}

void App::log(const std::string& line) {
  logLines_.push_back(line);
  if (logLines_.size() > 2000) logLines_.erase(logLines_.begin(), logLines_.begin() + 500);
  std::fprintf(stderr, "%s\n", line.c_str());
}

void App::async(std::function<Continuation()> work) { tasks_.push_back(std::async(std::launch::async, std::move(work))); }

void App::pollAsync() {
  for (size_t i = 0; i < tasks_.size();) {
    if (tasks_[i].wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      Continuation c = tasks_[i].get();
      tasks_.erase(tasks_.begin() + long(i));
      if (c) c();
    } else {
      ++i;
    }
  }
  std::vector<std::function<void()>> results;
  {
    std::lock_guard lock(dialogMutex_);
    results.swap(dialogResults_);
  }
  for (auto& r : results) r();
}

// ---------------------------------------------------------------------------------------- actions

void App::registerActions() {
  const auto always = [] { return true; };
  const auto hasSel = [this] { return project_.find(selected_) >= 0; };
  actions_ = {
      {"file.new", "New Project", "Ctrl+N", ImGuiMod_Ctrl | ImGuiKey_N, always, [this] {
         if (history_.dirty() && !project_.assets.empty()) { askSave_ = true; quitAfterSave_ = false; } else newProject();
       }},
      {"file.open", "Open Project...", "Ctrl+O", ImGuiMod_Ctrl | ImGuiKey_O, always, [this] {
         openFileDialog(false, "ImposterEngine project", "ieproj", [this](fs::path p) { openProject(p); });
       }},
      {"file.save", "Save Project", "Ctrl+S", ImGuiMod_Ctrl | ImGuiKey_S, always, [this] {
         if (projectFile_.empty()) runAction("file.saveas");
         else saveProjectTo(projectFile_);
       }},
      {"file.saveas", "Save Project As...", "Ctrl+Shift+S", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, always, [this] {
         openFileDialog(true, "ImposterEngine project", "ieproj", [this](fs::path p) {
           if (p.extension() != ".ieproj") p += ".ieproj";
           saveProjectTo(p);
         });
       }},
      {"file.import", "Import Model...", "Ctrl+I", ImGuiMod_Ctrl | ImGuiKey_I, always, [this] {
         openFileDialog(false, "glTF model", "glb;gltf", [this](fs::path p) { importModel(p); });
       }},
      {"file.export", "Export Pack...", "Ctrl+E", ImGuiMod_Ctrl | ImGuiKey_E,
       [this] { return std::any_of(runtime_.begin(), runtime_.end(), [](const auto& r) { return r.second.baked.has_value(); }); },
       [this] {
         openFileDialog(true, "Impostor pack", "zip", [this](fs::path p) {
           if (p.extension() != ".zip") p += ".zip";
           exportPack(p);
         });
       }},
      {"file.quit", "Exit", "Alt+F4", 0, always, [this] {
         if (history_.dirty() && !project_.assets.empty()) { askSave_ = true; quitAfterSave_ = true; } else running_ = false;
       }},
      {"edit.undo", "Undo", "Ctrl+Z", ImGuiMod_Ctrl | ImGuiKey_Z, [this] { return history_.canUndo(); }, [this] {
         history_.undo(project_);
         refreshViewport();
       }},
      {"edit.redo", "Redo", "Ctrl+Y", ImGuiMod_Ctrl | ImGuiKey_Y, [this] { return history_.canRedo(); }, [this] {
         history_.redo(project_);
         refreshViewport();
       }},
      {"edit.remove", "Remove Asset", "Delete", ImGuiKey_Delete, hasSel, [this] {
         worker_.cancel(selected_);
         execute(doc::removeAsset(project_, selected_));
         selected_.clear();
         refreshViewport();
       }},
      {"bake.selected", "Bake Selected", "F7", ImGuiKey_F7, hasSel, [this] { bakeAsset(selected_); }},
      {"bake.all", "Bake All", "Ctrl+F7", ImGuiMod_Ctrl | ImGuiKey_F7, [this] { return !project_.assets.empty(); }, [this] {
         for (const auto& a : project_.assets) bakeAsset(a.id);
       }},
      {"bake.cancel", "Cancel Bakes", "Esc", 0, [this] { return !worker_.idle(); }, [this] {
         worker_.cancel();
         log("bakes cancelled");
       }},
      {"view.mesh", "Mesh View", "1", 0, always, [this] { viewport_->mode = ViewMode::Mesh; }},
      {"view.impostor", "Impostor View", "2", 0, always, [this] { viewport_->mode = ViewMode::Impostor; }},
      {"view.compare", "Compare View", "3", 0, always, [this] { viewport_->mode = ViewMode::Split; }},
      {"view.layout", "Reset Layout", "", 0, always, [this] { layoutDone_ = false; }},
  };
}

Action* App::action(const std::string& id) {
  for (Action& a : actions_)
    if (a.id == id) return &a;
  return nullptr;
}

bool App::runAction(const std::string& id) {
  Action* a = action(id);
  if (!a || !a->enabled()) return false;
  a->run();
  return true;
}

// ---------------------------------------------------------------------------------- document ops

fs::path App::projectDir() const { return projectFile_.empty() ? fs::path() : projectFile_.parent_path(); }

fs::path App::resolveSource(const doc::Asset& a) const {
  const fs::path p = fs::path(std::u8string(a.source.begin(), a.source.end()));
  return p.is_absolute() || projectDir().empty() ? p : projectDir() / p;
}

void App::execute(std::unique_ptr<doc::Command> c) {
  if (c) history_.execute(project_, std::move(c));
}

void App::newProject() {
  worker_.cancel();
  project_ = doc::Project{};
  history_.clear();
  runtime_.clear();
  selected_.clear();
  projectFile_.clear();
  refreshViewport();
  log("new project");
}

void App::openProject(const fs::path& file) {
  // Read and parse off the UI thread; the document switches when the continuation runs.
  async([this, file]() -> Continuation {
    auto p = doc::loadProject(file);
    return [this, file, p = std::move(p)]() mutable {
      if (!p) {
        log("cannot open project: " + p.error().message);
        return;
      }
      applyOpenedProject(file, std::move(p).value());
    };
  });
}

void App::applyOpenedProject(const fs::path& file, doc::Project loaded) {
  worker_.cancel();
  project_ = std::move(loaded);
  history_.clear();
  runtime_.clear();
  projectFile_ = file;
  selected_ = project_.assets.empty() ? "" : project_.assets.front().id;
  log("opened " + file.string() + " (" + std::to_string(project_.assets.size()) + " assets)");
  for (const doc::Asset& a : project_.assets) {
    loadModel(a.id);
    // Cached packs from the last save (read and validated off the UI thread).
    const fs::path cache = projectDir() / "Cache" / (a.id + ".zip");
    if (!fs::exists(cache)) continue;
    const std::string id = a.id;
    const doc::BakeParams params = a.bake;
    async([this, cache, id, params]() -> Continuation {
      std::vector<uint8_t> bytes = fileBytes(cache, 256ull << 20);
      auto pack = format::readPack(bytes);
      std::shared_ptr<const render::PreparedImpostor> prepared;
      if (pack && !pack->assets.empty())
        if (auto p = render::prepareImpostor(pack->assets.front())) prepared = std::move(p).value();
      return [this, id, params, bytes = std::move(bytes), pack = std::move(pack), prepared]() mutable {
        if (!pack || pack->assets.empty()) {
          log(id + ": cached pack ignored (" + (pack ? std::string("empty") : pack.error().message) + ")");
          return;
        }
        if (project_.find(id) < 0) return;
        AssetRuntime& rt = runtime_[id];
        rt.baked = std::move(pack->assets.front());
        rt.prepared = prepared;
        rt.pack = std::move(bytes);
        rt.bakedWith = params;  // shortcut: the cache does not record its settings; assumed current until re-baked
        if (id == selected_) refreshViewport();
      };
    });
  }
  refreshViewport();
}

void App::saveProjectTo(const fs::path& file) {
  // Sources inside the project folder are stored relative to it.
  doc::Project copy = project_;
  const fs::path dir = file.parent_path();
  for (doc::Asset& a : copy.assets) {
    const fs::path abs = resolveSource(a);
    std::error_code ec;
    const fs::path rel = fs::relative(abs, dir, ec);
    const std::u8string s = (!ec && !rel.empty() && *rel.begin() != "..") ? rel.generic_u8string() : abs.generic_u8string();
    a.source.assign(s.begin(), s.end());
  }
  if (copy.name == "Untitled") copy.name = file.stem().string();
  project_.assets = copy.assets;  // keep in-memory paths consistent with the file
  project_.name = copy.name;
  projectFile_ = file;
  history_.markSaved();
  std::vector<std::pair<std::string, std::vector<uint8_t>>> packs;
  for (const auto& [id, rt] : runtime_)
    if (rt.baked && project_.find(id) >= 0) packs.emplace_back(id, rt.pack);
  async([this, copy, file, packs = std::move(packs)]() -> Continuation {
    auto r = doc::saveProject(copy, file);
    std::string cacheError;
    if (r) {
      std::error_code ec;
      fs::create_directories(file.parent_path() / "Cache", ec);
      for (const auto& [id, bytes] : packs)
        if (auto w = doc::writeFileAtomic(file.parent_path() / "Cache" / (id + ".zip"), bytes.data(), bytes.size()); !w) cacheError = w.error().message;
    }
    return [this, r, file, cacheError] {
      if (!r) log("save failed: " + r.error().message);
      else log("saved " + file.string() + (cacheError.empty() ? "" : " (cache: " + cacheError + ")"));
    };
  });
}

void App::importModel(const fs::path& file) {
  doc::Asset a;
  a.id = project_.uniqueId(bake::slugId(file.filename().string()));
  a.name = file.stem().string();
  const std::u8string s = fs::absolute(file).generic_u8string();
  a.source.assign(s.begin(), s.end());
  const std::string id = a.id;
  execute(doc::addAsset(std::move(a)));
  selected_ = id;
  loadModel(id);
  log("imported " + file.filename().string() + " as " + id);
}

void App::loadModel(const std::string& id) {
  const int i = project_.find(id);
  if (i < 0) return;
  AssetRuntime& rt = runtime_[id];
  rt.loading = true;
  rt.modelError.clear();
  const fs::path path = resolveSource(project_.assets[size_t(i)]);
  async([this, id, path]() -> Continuation {
    auto m = sceneio::importGltf(path);
    std::shared_ptr<const sceneio::Model> model;
    std::shared_ptr<const bake::PreparedTextures> textures;
    std::string err;
    if (m) {
      model = std::make_shared<const sceneio::Model>(std::move(m).value());
      textures = bake::prepareTextures(*model);
    } else {
      err = m.error().message;
    }
    return [this, id, model, textures, err] {
      auto it = runtime_.find(id);
      if (it == runtime_.end()) return;
      it->second.loading = false;
      it->second.model = model;
      it->second.textures = textures;
      it->second.modelError = err;
      if (!err.empty()) log(id + ": " + err);
      else for (const auto& w : model->warnings) log(id + ": " + w);
      if (id == selected_) refreshViewport();
    };
  });
}

void App::bakeAsset(const std::string& id) {
  const int i = project_.find(id);
  if (i < 0) return;
  const doc::Asset& a = project_.assets[size_t(i)];
  const AssetRuntime& rt = runtime_[id];
  BakeJob job{id, resolveSource(a), toSettings(a, rt.model.get()), {}};
  job.write.codec = a.bake.codec == "webp-lossless" ? format::TextureCodec::WebpLossless : format::TextureCodec::Png;
  runtime_[id].bakedWith = a.bake;
  worker_.enqueue(std::move(job));
  log("bake queued: " + id);
}

void App::pollBakes() {
  for (BakeOutcome& o : worker_.takeFinished()) {
    if (project_.find(o.assetId) < 0) continue;
    AssetRuntime& rt = runtime_[o.assetId];
    if (!o.ok) {
      rt.bakeError = o.error;
      log(o.assetId + (o.cancelled ? ": bake cancelled" : ": bake failed: " + o.error));
      continue;
    }
    rt.bakeError.clear();
    rt.baked = std::move(o.asset);
    rt.prepared = std::move(o.prepared);
    rt.pack = std::move(o.pack);
    rt.warnings = o.warnings;
    rt.bakeSeconds = o.bakeSeconds;
    char line[256];
    std::snprintf(line, sizeof line, "%s: baked %d frames in %.2f s + %.2f s encode, %zu bytes (%s)", o.assetId.c_str(),
                  rt.baked->frameCount, o.bakeSeconds, o.encodeSeconds, rt.pack.size(), o.gpu.c_str());
    log(line);
    for (const auto& w : o.warnings) log(o.assetId + ": " + w);
    if (o.assetId == selected_) refreshViewport();
  }
}

void App::exportPack(const fs::path& file) {
  std::vector<format::NeutralAsset> assets;
  format::WriteOptions w;
  for (const doc::Asset& a : project_.assets) {
    const auto it = runtime_.find(a.id);
    if (it == runtime_.end() || !it->second.baked) continue;
    assets.push_back(*it->second.baked);
    if (a.bake.codec == "webp-lossless") w.codec = format::TextureCodec::WebpLossless;  // one codec per pack: WebP if any asset asks
  }
  log("exporting " + std::to_string(assets.size()) + " asset(s) to " + file.string());
  async([this, assets = std::move(assets), w, file]() -> Continuation {
    auto pack = format::writePack(assets, w);
    std::string err;
    if (!pack) err = pack.error().message;
    else if (auto r = doc::writeFileAtomic(file, pack->bytes.data(), pack->bytes.size()); !r) err = r.error().message;
    const size_t size = pack ? pack->bytes.size() : 0;
    return [this, err, file, size] { log(err.empty() ? "exported " + file.string() + " (" + std::to_string(size) + " bytes)" : "export failed: " + err); };
  });
}

void App::refreshViewport() {
  const int i = project_.find(selected_);
  if (i < 0) {
    viewport_->setContent(nullptr, nullptr, nullptr, 0.5);
    return;
  }
  const AssetRuntime& rt = runtime_[selected_];
  viewport_->setContent(rt.model, rt.textures, rt.prepared, project_.assets[size_t(i)].bake.alphaCutoff);
}

void App::openFileDialog(bool save, const char* filterName, const char* pattern, std::function<void(fs::path)> then) {
  struct Ctx {
    App* app;
    std::function<void(fs::path)> then;
    SDL_DialogFileFilter filter;
  };
  auto* ctx = new Ctx{this, std::move(then), {filterName, pattern}};
  const SDL_DialogFileCallback cb = [](void* user, const char* const* files, int) {
    std::unique_ptr<Ctx> c(static_cast<Ctx*>(user));
    if (!files || !files[0]) return;  // cancelled or failed
    const std::string f = files[0];
    std::lock_guard lock(c->app->dialogMutex_);
    c->app->dialogResults_.push_back([then = c->then, f] { then(fs::path(std::u8string(f.begin(), f.end()))); });
  };
  const std::string dir = projectDir().string();
  if (save) SDL_ShowSaveFileDialog(cb, ctx, window_, &ctx->filter, 1, dir.empty() ? nullptr : dir.c_str());
  else SDL_ShowOpenFileDialog(cb, ctx, window_, &ctx->filter, 1, dir.empty() ? nullptr : dir.c_str(), false);
}

// ---------------------------------------------------------------------------------------------- UI

void App::setupLayout(ImGuiID dock) {
  ImGui::DockBuilderRemoveNode(dock);
  ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dock, ImGui::GetMainViewport()->WorkSize);
  ImGuiID left, rest, right, center, bottom;
  ImGui::DockBuilderSplitNode(dock, ImGuiDir_Left, 0.18f, &left, &rest);
  ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.26f, &right, &center);
  ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.26f, &bottom, &center);
  ImGuiID rightBottom;
  ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.3f, &rightBottom, &right);
  ImGui::DockBuilderDockWindow("Content", left);
  ImGui::DockBuilderDockWindow("Properties", right);
  ImGui::DockBuilderDockWindow("Statistics", rightBottom);
  ImGui::DockBuilderDockWindow("Viewport", center);
  ImGui::DockBuilderDockWindow("Output", bottom);
  ImGui::DockBuilderDockWindow("Bake Queue", bottom);
  ImGui::DockBuilderFinish(dock);
  layoutDone_ = true;
}

void App::drawMenu() {
  if (!ImGui::BeginMainMenuBar()) return;
  const auto item = [this](const char* id) {
    if (Action* a = action(id); a && ImGui::MenuItem(a->label.c_str(), a->shortcut.c_str(), false, a->enabled())) a->run();
  };
  if (ImGui::BeginMenu("File")) {
    for (const char* id : {"file.new", "file.open", "file.save", "file.saveas"}) item(id);
    ImGui::Separator();
    for (const char* id : {"file.import", "file.export"}) item(id);
    ImGui::Separator();
    item("file.quit");
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Edit")) {
    if (Action* u = action("edit.undo"))
      if (ImGui::MenuItem(history_.canUndo() ? ("Undo " + history_.undoLabel()).c_str() : "Undo", "Ctrl+Z", false, u->enabled())) u->run();
    if (Action* r = action("edit.redo"))
      if (ImGui::MenuItem(history_.canRedo() ? ("Redo " + history_.redoLabel()).c_str() : "Redo", "Ctrl+Y", false, r->enabled())) r->run();
    ImGui::Separator();
    item("edit.remove");
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Bake")) {
    for (const char* id : {"bake.selected", "bake.all", "bake.cancel"}) item(id);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("View")) {
    for (const char* id : {"view.mesh", "view.impostor", "view.compare", "view.layout"}) item(id);
    ImGui::EndMenu();
  }
  ImGui::EndMainMenuBar();
}

void App::drawContent() {
  ImGui::Begin("Content");
  if (ImGui::Button("Import...")) runAction("file.import");
  ImGui::SameLine();
  ImGui::BeginDisabled(project_.assets.empty());
  if (ImGui::Button("Bake All")) runAction("bake.all");
  ImGui::EndDisabled();
  ImGui::Separator();
  const auto st = worker_.status();
  for (const doc::Asset& a : project_.assets) {
    const AssetRuntime& rt = runtime_[a.id];
    std::string status;
    if (st.running == a.id) status = st.total ? std::to_string(st.done * 100 / st.total) + "%" : "baking";
    else if (std::find(st.queued.begin(), st.queued.end(), a.id) != st.queued.end()) status = "queued";
    else if (!rt.modelError.empty()) status = "model error";
    else if (!rt.bakeError.empty()) status = "bake failed";
    else if (rt.baked) status = rt.bakedWith == a.bake ? "baked" : "baked (settings changed)";
    else if (rt.loading) status = "loading";
    else status = "not baked";
    const std::string label = a.name + "##" + a.id;
    if (ImGui::Selectable(label.c_str(), selected_ == a.id)) {
      selected_ = a.id;
      refreshViewport();
    }
    if (ImGui::BeginPopupContextItem()) {
      selected_ = a.id;
      if (ImGui::MenuItem("Bake", "F7")) bakeAsset(a.id);
      if (ImGui::MenuItem("Remove", "Delete")) runAction("edit.remove");
      ImGui::EndPopup();
    }
    ImGui::SameLine(ImGui::GetContentRegionMax().x - 150);
    ImGui::TextDisabled("%s", status.c_str());
  }
  if (project_.assets.empty()) ImGui::TextDisabled("No assets. Import a .glb or .gltf model.");
  ImGui::End();
}

void App::drawProperties() {
  ImGui::Begin("Properties");
  const int i = project_.find(selected_);
  if (i < 0) {
    ImGui::TextDisabled("Select an asset in Content.");
    ImGui::End();
    return;
  }
  const doc::Asset& a = project_.assets[size_t(i)];
  doc::BakeParams b = a.bake;
  char name[256];
  std::snprintf(name, sizeof name, "%s", a.name.c_str());
  if (ImGui::InputText("Name", name, sizeof name)) execute(doc::renameAsset(project_, a.id, name));
  ImGui::TextDisabled("id: %s", a.id.c_str());
  ImGui::TextDisabled("source: %s", a.source.c_str());
  ImGui::SeparatorText("Views");
  const char* presets[] = {"lightweight", "balanced", "high"};
  const char* current = b.gridSize == 4 && b.frameSize == 128 ? "lightweight" : b.gridSize == 8 && b.frameSize == 128 ? "balanced"
                        : b.gridSize == 8 && b.frameSize == 256 ? "high" : "custom";
  if (ImGui::BeginCombo("Preset", current)) {
    for (const char* p : presets)
      if (ImGui::Selectable(p, std::string(p) == current)) {
        bake::BakeSettings s;
        bake::applyPreset(s, p);
        b.gridSize = s.gridSize, b.frameSize = s.frameSize, b.gutter = s.gutter;
      }
    ImGui::EndCombo();
  }
  ImGui::SliderInt("Views per axis", &b.gridSize, 4, 16);
  const int sizes[] = {64, 128, 256, 512};
  if (ImGui::BeginCombo("Frame size", (std::to_string(b.frameSize) + " px").c_str())) {
    for (int s : sizes)
      if (ImGui::Selectable((std::to_string(s) + " px").c_str(), s == b.frameSize)) b.frameSize = s;
    ImGui::EndCombo();
  }
  ImGui::SliderInt("Gutter", &b.gutter, 0, 32);
  ImGui::SliderInt("Supersample", &b.supersample, 1, 4);
  const char* projections[] = {"auto", "hemisphere", "sphere"};
  if (ImGui::BeginCombo("Projection", b.projection.c_str())) {
    for (const char* p : projections)
      if (ImGui::Selectable(p, b.projection == p)) b.projection = p;
    ImGui::EndCombo();
  }
  ImGui::SeparatorText("Shape");
  ImGui::Checkbox("Strip proxy", &b.strips);
  ImGui::BeginDisabled(!b.strips);
  ImGui::SliderInt("Strips", &b.stripCount, 1, 64);
  ImGui::EndDisabled();
  float cutoff = float(b.alphaCutoff);
  if (ImGui::SliderFloat("Alpha cutoff", &cutoff, 0, 1, "%.2f")) b.alphaCutoff = std::round(cutoff * 100) / 100;
  const char* emissive[] = {"auto", "on", "off"};
  if (ImGui::BeginCombo("Emissive", b.emissive.c_str())) {
    for (const char* e : emissive)
      if (ImGui::Selectable(e, b.emissive == e)) b.emissive = e;
    ImGui::EndCombo();
  }
  const char* codecs[] = {"png", "webp-lossless"};
  if (ImGui::BeginCombo("Texture codec", b.codec.c_str())) {
    for (const char* c : codecs)
      if (ImGui::Selectable(c, b.codec == c)) b.codec = c;
    ImGui::EndCombo();
  }
  const AssetRuntime& rt = runtime_[a.id];
  if (rt.model && !rt.model->animations.empty()) {
    ImGui::SeparatorText("Animation");
    for (const auto& anim : rt.model->animations) {
      bool on = std::find(b.clips.begin(), b.clips.end(), anim.name) != b.clips.end();
      char label[300];
      std::snprintf(label, sizeof label, "%s (%.2f s)", anim.name.c_str(), anim.duration);
      if (ImGui::Checkbox(label, &on)) {
        if (on) b.clips.push_back(anim.name);
        else b.clips.erase(std::remove(b.clips.begin(), b.clips.end(), anim.name), b.clips.end());
      }
    }
    float fps = float(b.animationFps);
    if (ImGui::SliderFloat("Samples per second", &fps, 1, 60, "%.0f")) b.animationFps = std::round(fps);
    ImGui::SliderInt("Max samples per clip", &b.maxSamplesPerClip, 1, 64);
  }
  if (!(b == a.bake)) execute(doc::setBakeParams(project_, a.id, b));
  ImGui::Separator();
  if (ImGui::Button("Bake (F7)", ImVec2(-1, 0))) bakeAsset(a.id);
  if (rt.model) {
    uint64_t tris = 0;
    for (const auto& m : rt.model->meshes)
      for (const auto& p : m.primitives) tris += p.indices.size() / 3;
    ImGui::TextDisabled("%llu triangles, %zu textures, %zu clips", static_cast<unsigned long long>(tris), rt.model->textures.size(),
                        rt.model->animations.size());
  }
  if (!rt.modelError.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", rt.modelError.c_str());
  if (!rt.bakeError.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", rt.bakeError.c_str());
  for (const auto& w : rt.warnings) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "%s", w.c_str());
  ImGui::End();
}

void App::drawBakeQueue() {
  ImGui::Begin("Bake Queue");
  const auto st = worker_.status();
  if (st.running.empty() && st.queued.empty()) ImGui::TextDisabled("Idle.");
  if (!st.running.empty()) {
    ImGui::Text("%s", st.running.c_str());
    ImGui::SameLine(160);
    const float f = st.total ? float(st.done) / float(st.total) : 0.0f;
    char overlay[64];
    std::snprintf(overlay, sizeof overlay, "%d / %d frames", st.done, st.total);
    ImGui::ProgressBar(f, ImVec2(-90, 0), overlay);
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) worker_.cancel(st.running);
  }
  for (const std::string& q : st.queued) {
    ImGui::Text("%s", q.c_str());
    ImGui::SameLine(160);
    ImGui::TextDisabled("queued");
  }
  ImGui::End();
}

void App::drawOutput() {
  ImGui::Begin("Output");
  if (ImGui::Button("Clear")) logLines_.clear();
  ImGui::Separator();
  ImGui::BeginChild("log");
  for (const std::string& l : logLines_) ImGui::TextUnformatted(l.c_str());
  if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
  ImGui::EndChild();
  ImGui::End();
}

void App::drawStats() {
  ImGui::Begin("Statistics");
  const auto& gi = device_.info();
  ImGui::Text("View GPU: %s", gi.device.c_str());
  ImGui::TextDisabled("%s | %s", gi.backend.c_str(), gi.driver.c_str());
  ImGui::Text("Frame: %.2f ms", frameMs_);
  ImGui::Text("Worst frame during bakes: %.1f ms", maxFrameMsDuringBake_);
  if (const int i = project_.find(selected_); i >= 0) {
    const AssetRuntime& rt = runtime_[selected_];
    if (rt.baked) {
      const auto& b = *rt.baked;
      ImGui::Separator();
      ImGui::Text("%d frames, %dx%d views, %d px + %d gutter", b.frameCount, b.gridSize, b.gridSize, b.frameSize, b.gutter);
      ImGui::Text("Pack: %.2f MiB", double(rt.pack.size()) / 1048576.0);
      ImGui::Text("Bake: %.2f s", rt.bakeSeconds);
    }
  }
  ImGui::End();
}

void App::drawUnsavedPopup() {
  if (askSave_) {
    ImGui::OpenPopup("Unsaved changes");
    askSave_ = false;
  }
  if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("The project has unsaved changes.");
    const auto after = [this] {
      if (quitAfterSave_) running_ = false;
      else newProject();
    };
    if (ImGui::Button("Save")) {
      runAction("file.save");
      if (!projectFile_.empty()) after();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Discard")) {
      after();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
}

void App::drawFrame() {
  const ImGuiID dock = ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
  if (!layoutDone_) setupLayout(dock);
  drawMenu();
  drawContent();
  drawProperties();
  drawBakeQueue();
  drawOutput();
  drawStats();
  ImGui::Begin("Viewport");
  viewport_->draw(SDL_GetTicks() / 1000.0);
  ImGui::End();
  drawUnsavedPopup();
  // Shortcuts route globally unless a text field has focus.
  if (!ImGui::GetIO().WantTextInput) {
    for (Action& a : actions_)
      if (a.chord && ImGui::Shortcut(a.chord, ImGuiInputFlags_RouteGlobal) && a.enabled()) a.run();
    if (ImGui::IsKeyPressed(ImGuiKey_1, false) && !ImGui::GetIO().KeyCtrl) runAction("view.mesh");
    if (ImGui::IsKeyPressed(ImGuiKey_2, false) && !ImGui::GetIO().KeyCtrl) runAction("view.impostor");
    if (ImGui::IsKeyPressed(ImGuiKey_3, false) && !ImGui::GetIO().KeyCtrl) runAction("view.compare");
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) runAction("bake.cancel");
  }
  // A drag or scrub (any active item) is one undo step.
  const bool active = ImGui::IsAnyItemActive();
  if (active && !gestureOpen_) history_.beginGesture();
  if (!active && gestureOpen_) history_.endGesture();
  gestureOpen_ = active;
  // Title shows the project and the dirty state.
  const std::string title = "ImposterEngine - " + project_.name + (history_.dirty() && !project_.assets.empty() ? " *" : "");
  SDL_SetWindowTitle(window_, title.c_str());
}

void App::configureSurface() {
  int w = 0, h = 0;
  SDL_GetWindowSizeInPixels(window_, &w, &h);
  surfaceW_ = w;
  surfaceH_ = h;
  wgpu::SurfaceConfiguration config{};
  config.device = device_.get();
  config.format = format_;
  config.width = uint32_t(std::max(w, 1));
  config.height = uint32_t(std::max(h, 1));
  config.presentMode = wgpu::PresentMode::Fifo;
  surface_.Configure(&config);
}

// ------------------------------------------------------------------------------------- autotest

void App::autotestStep() {
  // Stages advance one per frame (or when the awaited condition holds); the whole script runs inside
  // the real main loop, so frame times during the bake are the editor's real frame times.
  const auto fail = [this](const std::string& why) {
    log("AUTOTEST FAIL: " + why);
    exitCode_ = 1;
    running_ = false;
  };
  const fs::path file = autotest_->workDir / "autotest.ieproj";
  switch (autotestStage_) {
    case 0:
      fs::create_directories(autotest_->workDir);
      newProject();
      importModel(autotest_->model);
      ++autotestStage_;
      break;
    case 1:  // wait for the model, then bake
      if (runtime_[selected_].loading) break;
      if (!runtime_[selected_].model) return fail("model did not load: " + runtime_[selected_].modelError);
      if (!runAction("bake.selected")) return fail("bake action disabled");
      maxFrameMsDuringBake_ = 0;
      ++autotestStage_;
      break;
    case 2:  // wait for the bake
      if (!worker_.idle()) break;
      if (!runtime_[selected_].baked) return fail("bake failed: " + runtime_[selected_].bakeError);
      autotestNote_ = "worst frame during bake " + std::to_string(maxFrameMsDuringBake_) + " ms";
      runAction("view.compare");
      autotestWait_ = 30;
      ++autotestStage_;
      break;
    case 3:  // compare view renders both images for a while
      if (viewport_->lastFrameDraws != 2) return fail("compare view did not render mesh and impostor (" + viewport_->lastError + ")");
      if (--autotestWait_ > 0) break;
      saveProjectTo(file);
      ++autotestStage_;
      break;
    case 4:  // wait for the save, then reopen
      if (!tasks_.empty()) break;
      savedProject_ = project_;
      project_ = doc::Project{};  // so a reopen that silently fails cannot pass the comparison
      openProject(file);
      ++autotestStage_;
      break;
    case 5:  // wait for the reopen, compare the document
      if (!tasks_.empty() && project_.assets.empty()) break;
      if (!(project_ == savedProject_)) return fail("reopened project differs from the saved one");
      autotestNote_ += "; reopened project identical";
      ++autotestStage_;
      break;
    case 6: {  // wait for the cached pack to load and compare its bytes
      if (!tasks_.empty()) break;
      const AssetRuntime& rt = runtime_[selected_];
      if (!rt.baked) return fail("cached pack did not load after reopening");
      const auto cached = fileBytes(projectDir() / "Cache" / (selected_ + ".zip"), 256ull << 20);
      if (cached != rt.pack) return fail("cached pack bytes differ");
      const bool frameOk = maxFrameMsDuringBake_ <= 50.0;
      log(std::string(frameOk ? "AUTOTEST PASS: " : "AUTOTEST FAIL: ") + autotestNote_ + "; cached pack identical (" +
          std::to_string(rt.pack.size()) + " bytes)");
      exitCode_ = frameOk ? 0 : 1;
      running_ = false;
      break;
    }
    default: break;
  }
}

// ------------------------------------------------------------------------------------- main loop

int App::run(std::optional<AutotestConfig> autotest) {
  autotest_ = std::move(autotest);
  configureSurface();
  while (running_) {
    // Slow-step report: any part of a frame over 40 ms is logged (UI responsiveness, roadmap P3).
    std::string steps;
    const auto timed = [this, &steps](const char* what, auto&& fn) {
      const auto t0 = std::chrono::steady_clock::now();
      fn();
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      steps += std::string(" ") + what + "=" + std::to_string(int(ms));
      if (ms > 40) log(std::string("slow frame step: ") + what + " " + std::to_string(int(ms)) + " ms");
    };
    const auto tEvents = std::chrono::steady_clock::now();
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      ImGui_ImplSDL3_ProcessEvent(&e);
      if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) runAction("file.quit");
      if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) configureSurface();
      if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) {
        const fs::path p = fs::path(std::u8string(e.drop.data, e.drop.data + std::strlen(e.drop.data)));
        if (p.extension() == ".ieproj") openProject(p);
        else importModel(p);
      }
    }
    if (device_.lost()) {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ImposterEngine",
                               "The GPU device was lost (driver reset or GPU removed). Save your work after restarting ImposterEngine.", window_);
      return 1;
    }
    const auto now = std::chrono::steady_clock::now();
    frameMs_ = std::chrono::duration<double, std::milli>(now - lastFrame_).count();
    lastFrame_ = now;
    if (frameMs_ > 100) log("slow frame " + std::to_string(int(frameMs_)) + " ms; previous frame steps:" + lastSteps_);
    if (!worker_.idle()) maxFrameMsDuringBake_ = std::max(maxFrameMsDuringBake_, frameMs_);
    if (const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tEvents).count(); ms > 40)
      log("slow frame step: events " + std::to_string(int(ms)) + " ms");
    timed("tasks", [&] { pollAsync(); });
    timed("bake results", [&] { pollBakes(); });
    if (autotest_) timed("autotest", [&] { autotestStep(); });
    // Autosave into the project folder (never over the project file itself).
    if (!projectFile_.empty() && history_.dirty() && std::chrono::duration<double>(now - lastAutosave_).count() > kAutosaveSeconds) {
      lastAutosave_ = now;
      const doc::Project copy = project_;
      const fs::path dir = projectDir() / ".imposter";
      async([copy, dir]() -> Continuation {
        std::error_code ec;
        fs::create_directories(dir, ec);
        auto r = doc::saveProject(copy, dir / "autosave.ieproj");
        return {};
      });
    }
    if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) {
      SDL_Delay(16);
      continue;
    }
    // Keep the swapchain the size of the window, whatever event order the platform used (maximize,
    // DPI change): ImGui draws at the window size and a smaller target is a validation error.
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window_, &pw, &ph);
    if (pw != surfaceW_ || ph != surfaceH_) configureSurface();
    wgpu::SurfaceTexture frame;
    timed("acquire", [&] { surface_.GetCurrentTexture(&frame); });
    if (frame.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal &&
        frame.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal) {
      configureSurface();
      continue;
    }
    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    timed("ui", [&] { drawFrame(); });
    ImGui::Render();
    wgpu::RenderPassColorAttachment attachment{};
    attachment.view = frame.texture.CreateView();
    attachment.loadOp = wgpu::LoadOp::Clear;
    attachment.storeOp = wgpu::StoreOp::Store;
    attachment.clearValue = {0.1, 0.1, 0.11, 1.0};
    wgpu::RenderPassDescriptor pass{};
    pass.colorAttachmentCount = 1;
    pass.colorAttachments = &attachment;
    timed("submit", [&] {
      wgpu::CommandEncoder enc = device_.get().CreateCommandEncoder();
      wgpu::RenderPassEncoder rp = enc.BeginRenderPass(&pass);
      ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), rp.Get());
      rp.End();
      wgpu::CommandBuffer cmd = enc.Finish();
      device_.get().GetQueue().Submit(1, &cmd);
    });
    timed("present", [&] { surface_.Present(); });
    timed("gpu events", [&] { device_.instance().ProcessEvents(); });
    lastSteps_ = steps;
  }
  return exitCode_;
}

}  // namespace ie::editor
