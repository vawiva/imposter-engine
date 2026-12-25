// Phase 0 spike: Dawn renders one triangle headless (no window) and reads it back.
// Exit codes: 0 = pass, 1 = fail, 77 = blocked (no GPU adapter; ctest reports it as skipped).
#include <webgpu/webgpu_cpp.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

constexpr uint32_t kSize = 64;  // 64 px * 4 B = 256 B rows, already aligned for buffer copies.
constexpr int kBlocked = 77;

constexpr char kShader[] = R"(
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
  var p = array(vec2f(0.0, 0.8), vec2f(-0.8, -0.8), vec2f(0.8, -0.8));
  return vec4f(p[i], 0.0, 1.0);
}
@fragment fn fs() -> @location(0) vec4f { return vec4f(1.0, 0.0, 0.0, 1.0); }
)";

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

}  // namespace

int main() {
  static constexpr auto kTimedWaitAny = wgpu::InstanceFeatureName::TimedWaitAny;
  wgpu::InstanceDescriptor instanceDesc{};
  instanceDesc.requiredFeatureCount = 1;
  instanceDesc.requiredFeatures = &kTimedWaitAny;
  wgpu::Instance instance = wgpu::CreateInstance(&instanceDesc);
  if (!instance) { std::puts("FAIL: wgpu::CreateInstance returned null"); return 1; }

  wgpu::Adapter adapter;
  wgpu::RequestAdapterOptions adapterOpts{};
  adapterOpts.powerPreference = wgpu::PowerPreference::HighPerformance;
  instance.WaitAny(instance.RequestAdapter(&adapterOpts, wgpu::CallbackMode::WaitAnyOnly,
                                           [&](wgpu::RequestAdapterStatus, wgpu::Adapter a, wgpu::StringView) {
                                             adapter = std::move(a);
                                           }),
                   UINT64_MAX);
  if (!adapter) { std::puts("BLOCKED: no WebGPU adapter on this machine"); return kBlocked; }

  wgpu::AdapterInfo info{};
  adapter.GetInfo(&info);
  // The test report needs GPU, driver and backend for every rendering result (AGENTS.md §3.6).
  std::printf("adapter: %s | driver: %s | backend: %s\n", str(info.device).c_str(), str(info.description).c_str(),
              backendName(info.backendType));

  static bool deviceError = false;  // static: Dawn's repeatable callbacks cannot capture
  wgpu::DeviceDescriptor deviceDesc{};
  deviceDesc.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType, wgpu::StringView msg) {
    std::printf("device error: %s\n", str(msg).c_str());
    deviceError = true;
  });
  deviceDesc.SetDeviceLostCallback(wgpu::CallbackMode::AllowSpontaneous,
                                   [](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView msg) {
                                     if (reason == wgpu::DeviceLostReason::Destroyed) return;
                                     std::printf("device lost: %s\n", str(msg).c_str());
                                     deviceError = true;
                                   });
  wgpu::Device device;
  instance.WaitAny(adapter.RequestDevice(&deviceDesc, wgpu::CallbackMode::WaitAnyOnly,
                                         [&](wgpu::RequestDeviceStatus, wgpu::Device d, wgpu::StringView msg) {
                                           if (!d) std::printf("RequestDevice: %s\n", str(msg).c_str());
                                           device = std::move(d);
                                         }),
                   UINT64_MAX);
  if (!device) { std::puts("FAIL: adapter found but device creation failed"); return 1; }

  wgpu::TextureDescriptor texDesc{};
  texDesc.size = {kSize, kSize, 1};
  texDesc.format = wgpu::TextureFormat::RGBA8Unorm;
  texDesc.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
  wgpu::Texture target = device.CreateTexture(&texDesc);

  wgpu::ShaderSourceWGSL wgsl{};
  wgsl.code = kShader;
  wgpu::ShaderModuleDescriptor smDesc{};
  smDesc.nextInChain = &wgsl;
  wgpu::ShaderModule module = device.CreateShaderModule(&smDesc);

  wgpu::ColorTargetState colorTarget{};
  colorTarget.format = texDesc.format;
  wgpu::FragmentState fragment{};
  fragment.module = module;
  fragment.targetCount = 1;
  fragment.targets = &colorTarget;
  wgpu::RenderPipelineDescriptor pipeDesc{};
  pipeDesc.vertex.module = module;
  pipeDesc.fragment = &fragment;
  wgpu::RenderPipeline pipeline = device.CreateRenderPipeline(&pipeDesc);

  wgpu::BufferDescriptor bufDesc{};
  bufDesc.size = kSize * kSize * 4;
  bufDesc.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
  wgpu::Buffer readback = device.CreateBuffer(&bufDesc);

  wgpu::RenderPassColorAttachment attachment{};
  attachment.view = target.CreateView();
  attachment.loadOp = wgpu::LoadOp::Clear;
  attachment.storeOp = wgpu::StoreOp::Store;
  attachment.clearValue = {0.0, 0.0, 1.0, 1.0};
  wgpu::RenderPassDescriptor passDesc{};
  passDesc.colorAttachmentCount = 1;
  passDesc.colorAttachments = &attachment;

  wgpu::CommandEncoder encoder = device.CreateCommandEncoder();
  wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&passDesc);
  pass.SetPipeline(pipeline);
  pass.Draw(3);
  pass.End();
  wgpu::TexelCopyTextureInfo src{};
  src.texture = target;
  wgpu::TexelCopyBufferInfo dst{};
  dst.buffer = readback;
  dst.layout.bytesPerRow = kSize * 4;
  dst.layout.rowsPerImage = kSize;
  encoder.CopyTextureToBuffer(&src, &dst, &texDesc.size);
  wgpu::CommandBuffer commands = encoder.Finish();
  device.GetQueue().Submit(1, &commands);

  bool mapped = false;
  instance.WaitAny(readback.MapAsync(wgpu::MapMode::Read, 0, bufDesc.size, wgpu::CallbackMode::WaitAnyOnly,
                                     [&](wgpu::MapAsyncStatus s, wgpu::StringView) {
                                       mapped = s == wgpu::MapAsyncStatus::Success;
                                     }),
                   UINT64_MAX);
  if (!mapped || deviceError) { std::puts("FAIL: readback map failed"); return 1; }

  const auto* px = static_cast<const uint8_t*>(readback.GetConstMappedRange());
  auto at = [&](uint32_t x, uint32_t y) { return px + (y * kSize + x) * 4; };
  const uint8_t* centre = at(kSize / 2, kSize / 2);  // inside the triangle -> red
  const uint8_t* corner = at(0, 0);                  // outside -> clear colour (blue)
  const bool ok = centre[0] == 255 && centre[1] == 0 && centre[2] == 0 && centre[3] == 255 &&  //
                  corner[0] == 0 && corner[1] == 0 && corner[2] == 255 && corner[3] == 255;
  std::printf("centre rgba=%u,%u,%u,%u corner rgba=%u,%u,%u,%u\n", centre[0], centre[1], centre[2], centre[3],
              corner[0], corner[1], corner[2], corner[3]);
  std::puts(ok ? "PASS" : "FAIL: unexpected pixel values");
  return ok ? 0 : 1;
}
