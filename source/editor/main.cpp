// ImposterEngine editor entry point: SDL3 window, view device (Dawn), Dear ImGui, then App::run().
//   ImposterEngine.exe [project.ieproj]
//   ImposterEngine.exe --autotest <model.glb> <work-dir>   scripted P3 gate test, exit code 0 = pass
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_wgpu.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "app.h"

namespace {

wgpu::Surface createSurface(const wgpu::Instance& instance, SDL_Window* window) {
  const SDL_PropertiesID props = SDL_GetWindowProperties(window);
  wgpu::SurfaceDescriptor desc{};
#if defined(_WIN32)
  wgpu::SurfaceSourceWindowsHWND src{};
  src.hinstance = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
  src.hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
  desc.nextInChain = &src;
  return instance.CreateSurface(&desc);
#elif defined(__APPLE__)
  SDL_MetalView view = SDL_Metal_CreateView(window);
  wgpu::SurfaceSourceMetalLayer src{};
  src.layer = SDL_Metal_GetLayer(view);
  desc.nextInChain = &src;
  return instance.CreateSurface(&desc);
#else
  if (std::strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
    wgpu::SurfaceSourceWaylandSurface src{};
    src.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    src.surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    desc.nextInChain = &src;
    return instance.CreateSurface(&desc);
  }
  wgpu::SurfaceSourceXlibWindow src{};
  src.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
  src.window = static_cast<uint64_t>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
  desc.nextInChain = &src;
  return instance.CreateSurface(&desc);
#endif
}

int fail(const char* what) {
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ImposterEngine", what, nullptr);
  std::fprintf(stderr, "%s\n", what);
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  std::optional<ie::editor::AutotestConfig> autotest;
  std::string projectArg;
  if (argc == 4 && std::strcmp(argv[1], "--autotest") == 0) autotest = ie::editor::AutotestConfig{argv[2], argv[3]};
  else if (argc == 2) projectArg = argv[1];

  // In --autotest mode a missing display or GPU is "blocked" (exit 77, skipped by ctest), not a failure.
  const auto cannotStart = [&](const char* why) {
    if (!autotest) return fail(why);
    std::fprintf(stderr, "BLOCKED: %s\n", why);
    return 77;
  };
  if (!SDL_Init(SDL_INIT_VIDEO)) return cannotStart(SDL_GetError());
  SDL_Window* window = SDL_CreateWindow("ImposterEngine", 1600, 900, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!window) return cannotStart(SDL_GetError());
  auto device = ie::rhi::Device::createHeadless();
  if (!device) return cannotStart(device.error().message.c_str());
  // shortcut: the view adapter is chosen without a compatible-surface hint; fine on single-GPU and
  // Windows hybrid systems, revisit if a platform cannot present from the high-performance adapter.
  wgpu::Surface surface = createSurface(device->instance(), window);
  if (!surface) return fail("Could not create a GPU surface for the window. Update your graphics driver.");
  wgpu::SurfaceCapabilities caps{};
  wgpu::Adapter adapter = device->get().GetAdapter();
  surface.GetCapabilities(adapter, &caps);
  if (caps.formatCount == 0) return fail("The GPU cannot present to this window. Update your graphics driver.");
  wgpu::TextureFormat format = caps.formats[0];
  for (size_t i = 0; i < caps.formatCount; ++i)  // a non-sRGB swapchain: the UI and viewport images are already encoded
    if (caps.formats[i] == wgpu::TextureFormat::BGRA8Unorm || caps.formats[i] == wgpu::TextureFormat::RGBA8Unorm) format = caps.formats[i];

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
  ImGui::StyleColorsDark();
  ImGui_ImplSDL3_InitForOther(window);
  ImGui_ImplWGPU_InitInfo initInfo{};
  initInfo.Device = device->get().Get();
  initInfo.NumFramesInFlight = 3;
  initInfo.RenderTargetFormat = static_cast<WGPUTextureFormat>(format);
  ImGui_ImplWGPU_Init(&initInfo);
  int code = 0;
  {
    ie::editor::App app(window, std::move(device).value(), surface, format);
    if (!projectArg.empty()) app.queueOpen(std::filesystem::path(std::u8string(projectArg.begin(), projectArg.end())));
    code = app.run(autotest);
  }
  ImGui_ImplWGPU_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  surface.Unconfigure();
  SDL_DestroyWindow(window);
  SDL_Quit();
  return code;
}
