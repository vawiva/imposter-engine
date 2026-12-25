#pragma once
// ImposterEngine editor application: window, view device, docking shell, actions, panels, project
// state with undo, background tasks and the bake worker. UI thread owns everything here except the
// bake worker's thread and the background task closures (which return continuations that run on the
// UI thread).

#include <SDL3/SDL.h>
#include <imgui.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "bake_worker.h"
#include "ie/doc/history.h"
#include "ie/rhi/device.h"
#include "viewport.h"

namespace ie::editor {

/// A user command: the single source for menus, shortcuts and scripted tests.
struct Action {
  std::string id, label, shortcut;
  ImGuiKeyChord chord = 0;
  std::function<bool()> enabled;
  std::function<void()> run;
};

/// Editor-side state of one asset that is not part of the document.
struct AssetRuntime {
  std::shared_ptr<const sceneio::Model> model;
  std::shared_ptr<const bake::PreparedTextures> textures;  ///< mip chains for the mesh preview
  std::shared_ptr<const render::PreparedImpostor> prepared;  ///< impostor upload data
  bool loading = false;
  std::string modelError;
  std::optional<format::NeutralAsset> baked;
  std::vector<uint8_t> pack;
  doc::BakeParams bakedWith;
  std::string bakeError;
  std::vector<std::string> warnings;
  double bakeSeconds = 0;
};

/// Scripted gate test (roadmap P3): import → bake → compare → save → reopen identical.
struct AutotestConfig {
  std::filesystem::path model, workDir;
};

class App {
 public:
  App(SDL_Window* window, rhi::Device device, wgpu::Surface surface, wgpu::TextureFormat format);
  ~App();
  /// Runs the main loop; returns the process exit code.
  int run(std::optional<AutotestConfig> autotest);
  /// Opens a project (.ieproj) or imports a model on the first frame (command-line argument).
  void queueOpen(const std::filesystem::path& file);

 private:
  using Continuation = std::function<void()>;
  void registerActions();
  Action* action(const std::string& id);
  bool runAction(const std::string& id);
  void log(const std::string& line);
  void async(std::function<Continuation()> work);
  void pollAsync();

  // document operations
  void newProject();
  void openProject(const std::filesystem::path& file);
  void applyOpenedProject(const std::filesystem::path& file, doc::Project loaded);
  void saveProjectTo(const std::filesystem::path& file);
  void importModel(const std::filesystem::path& file);
  void loadModel(const std::string& id);
  void bakeAsset(const std::string& id);
  void exportPack(const std::filesystem::path& file);
  void execute(std::unique_ptr<doc::Command> c);
  std::filesystem::path resolveSource(const doc::Asset& a) const;
  std::filesystem::path projectDir() const;
  void refreshViewport();
  void pollBakes();

  // UI
  void drawFrame();
  void drawMenu();
  void drawContent();
  void drawProperties();
  void drawBakeQueue();
  void drawOutput();
  void drawStats();
  void drawUnsavedPopup();
  void setupLayout(ImGuiID dockspace);
  void openFileDialog(bool save, const char* filterName, const char* pattern, std::function<void(std::filesystem::path)> then);
  void configureSurface();
  void autotestStep();

  SDL_Window* window_;
  rhi::Device device_;
  wgpu::Surface surface_;
  wgpu::TextureFormat format_;
  std::unique_ptr<Viewport> viewport_;
  BakeWorker worker_;
  doc::Project project_;
  doc::History history_;
  std::filesystem::path projectFile_;
  std::string selected_;
  std::map<std::string, AssetRuntime> runtime_;
  std::vector<Action> actions_;
  std::vector<std::future<Continuation>> tasks_;
  std::mutex dialogMutex_;
  std::vector<std::function<void()>> dialogResults_;  // filled by SDL dialog callbacks (any thread)
  std::vector<std::string> logLines_;
  bool layoutDone_ = false, running_ = true, askSave_ = false, quitAfterSave_ = false, gestureOpen_ = false;
  std::string iniPath_, lastSteps_;
  double frameMs_ = 0, maxFrameMsDuringBake_ = 0;
  int surfaceW_ = 0, surfaceH_ = 0;
  std::chrono::steady_clock::time_point lastFrame_, lastAutosave_;
  // autotest
  std::optional<AutotestConfig> autotest_;
  int autotestStage_ = 0, autotestWait_ = 0, exitCode_ = 0;
  std::string autotestNote_;
  doc::Project savedProject_;
};

}  // namespace ie::editor
