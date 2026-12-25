// ImposterEngine editor, phase 0: SDL3 window + Dear ImGui docking shell drawn with WebGPU (Dawn).
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_wgpu.h>
#include <webgpu/webgpu_cpp.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

std::string str(wgpu::StringView s) { return {s.data, s.length == WGPU_STRLEN ? std::strlen(s.data) : s.length}; }

const char* backendName(wgpu::BackendType b) {
  switch (b) {
    case wgpu::BackendType::D3D12: return "D3D12";
    case wgpu::BackendType::D3D11: return "D3D11";
    case wgpu::BackendType::Vulkan: return "Vulkan";
    case wgpu::BackendType::Metal: return "Metal";
    case wgpu::BackendType::OpenGL: return "OpenGL";
    case wgpu::BackendType::OpenGLES: return "OpenGLES";
    default: return "other";
  }
}

// Builds a WebGPU surface for the SDL window's native handle. Returns null if the platform is unsupported.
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

void configureSurface(const wgpu::Surface& surface, const wgpu::Device& device, wgpu::TextureFormat format,
                      SDL_Window* window) {
  int w = 0, h = 0;
  SDL_GetWindowSizeInPixels(window, &w, &h);
  wgpu::SurfaceConfiguration config{};
  config.device = device;
  config.format = format;
  config.width = static_cast<uint32_t>(w);
  config.height = static_cast<uint32_t>(h);
  config.presentMode = wgpu::PresentMode::Fifo;
  surface.Configure(&config);
}

int fail(const char* what) {
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ImposterEngine", what, nullptr);
  std::fprintf(stderr, "%s\n", what);
  return 1;
}

}  // namespace

int main(int, char**) {
  if (!SDL_Init(SDL_INIT_VIDEO)) return fail(SDL_GetError());
  SDL_Window* window = SDL_CreateWindow("ImposterEngine", 1600, 900, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!window) return fail(SDL_GetError());

  static constexpr auto kTimedWaitAny = wgpu::InstanceFeatureName::TimedWaitAny;
  wgpu::InstanceDescriptor instanceDesc{};
  instanceDesc.requiredFeatureCount = 1;
  instanceDesc.requiredFeatures = &kTimedWaitAny;
  wgpu::Instance instance = wgpu::CreateInstance(&instanceDesc);
  wgpu::Surface surface = createSurface(instance, window);
  if (!surface) return fail("Could not create a GPU surface for the window. Update your graphics driver.");

  wgpu::Adapter adapter;
  wgpu::RequestAdapterOptions adapterOpts{};
  adapterOpts.powerPreference = wgpu::PowerPreference::HighPerformance;
  adapterOpts.compatibleSurface = surface;
  instance.WaitAny(instance.RequestAdapter(&adapterOpts, wgpu::CallbackMode::WaitAnyOnly,
                                           [&](wgpu::RequestAdapterStatus, wgpu::Adapter a, wgpu::StringView) {
                                             adapter = std::move(a);
                                           }),
                   UINT64_MAX);
  if (!adapter) return fail("No WebGPU-capable GPU found (D3D12, Vulkan or Metal). Update your graphics driver.");
  wgpu::AdapterInfo info{};
  adapter.GetInfo(&info);
  const std::string gpuLine = str(info.device) + " | " + str(info.description) + " | " + backendName(info.backendType);

  bool deviceLost = false;
  wgpu::DeviceDescriptor deviceDesc{};
  deviceDesc.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType, wgpu::StringView msg) {
    std::fprintf(stderr, "GPU error: %s\n", str(msg).c_str());
  });
  deviceDesc.SetDeviceLostCallback(wgpu::CallbackMode::AllowSpontaneous,
                                   [&](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView msg) {
                                     if (reason == wgpu::DeviceLostReason::Destroyed) return;
                                     std::fprintf(stderr, "GPU device lost: %s\n", str(msg).c_str());
                                     deviceLost = true;
                                   });
  wgpu::Device device;
  instance.WaitAny(adapter.RequestDevice(&deviceDesc, wgpu::CallbackMode::WaitAnyOnly,
                                         [&](wgpu::RequestDeviceStatus, wgpu::Device d, wgpu::StringView) {
                                           device = std::move(d);
                                         }),
                   UINT64_MAX);
  if (!device) return fail("The GPU was found but a device could not be created. Update your graphics driver.");

  wgpu::SurfaceCapabilities caps{};
  surface.GetCapabilities(adapter, &caps);
  const wgpu::TextureFormat format = caps.formats[0];
  configureSurface(surface, device, format, window);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
  ImGui::StyleColorsDark();
  ImGui_ImplSDL3_InitForOther(window);
  ImGui_ImplWGPU_InitInfo initInfo{};
  initInfo.Device = device.Get();
  initInfo.NumFramesInFlight = 3;
  initInfo.RenderTargetFormat = static_cast<WGPUTextureFormat>(format);
  ImGui_ImplWGPU_Init(&initInfo);

  bool running = true;
  while (running && !deviceLost) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      ImGui_ImplSDL3_ProcessEvent(&e);
      if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
      if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) configureSurface(surface, device, format, window);
    }
    if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
      SDL_Delay(16);
      continue;
    }

    wgpu::SurfaceTexture frame;
    surface.GetCurrentTexture(&frame);
    if (frame.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal &&
        frame.status != wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal) {
      configureSurface(surface, device, format, window);
      continue;
    }

    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    ImGui::DockSpaceOverViewport();
    ImGui::Begin("Statistics");
    ImGui::Text("GPU: %s", gpuLine.c_str());
    ImGui::Text("Frame: %.2f ms (%.0f fps)", 1000.0f / ImGui::GetIO().Framerate, ImGui::GetIO().Framerate);
    ImGui::End();
    ImGui::Render();

    wgpu::RenderPassColorAttachment attachment{};
    attachment.view = frame.texture.CreateView();
    attachment.loadOp = wgpu::LoadOp::Clear;
    attachment.storeOp = wgpu::StoreOp::Store;
    attachment.clearValue = {0.1, 0.1, 0.11, 1.0};
    wgpu::RenderPassDescriptor passDesc{};
    passDesc.colorAttachmentCount = 1;
    passDesc.colorAttachments = &attachment;
    wgpu::CommandEncoder encoder = device.CreateCommandEncoder();
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&passDesc);
    ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), pass.Get());
    pass.End();
    wgpu::CommandBuffer commands = encoder.Finish();
    device.GetQueue().Submit(1, &commands);
    surface.Present();
    instance.ProcessEvents();
  }

  // shortcut: device loss exits with a message instead of recreating the device; the recovery path lands with ie::rhi (P2).
  const int exitCode =
      deviceLost ? fail("The GPU device was lost (driver reset or GPU removed). Restart ImposterEngine.") : 0;
  ImGui_ImplWGPU_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  surface.Unconfigure();
  SDL_DestroyWindow(window);
  SDL_Quit();
  return exitCode;
}
