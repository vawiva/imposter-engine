#include "ie/rhi/device.h"

#include <cstring>

namespace ie::rhi {
namespace {

using base::fail;

std::string str(wgpu::StringView s) {
  if (!s.data) return {};
  return {s.data, s.length == WGPU_STRLEN ? std::strlen(s.data) : s.length};
}

}  // namespace

// Error and loss flags live on the heap so Dawn's callbacks keep a stable address across moves.
struct Device::State {
  wgpu::Instance instance;
  wgpu::Adapter adapter;
  wgpu::Device device;
  AdapterInfo info;
  bool lost = false;
  std::string error;
};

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

Device::Device(std::unique_ptr<State> s) : s_(std::move(s)) {}
Device::Device(Device&&) noexcept = default;
Device& Device::operator=(Device&&) noexcept = default;
Device::~Device() {
  if (s_ && s_->device) s_->device.Destroy();
}

const wgpu::Device& Device::get() const { return s_->device; }
const wgpu::Instance& Device::instance() const { return s_->instance; }
const AdapterInfo& Device::info() const { return s_->info; }
bool Device::lost() const { return s_->lost; }

std::string Device::takeError() {
  std::string e;
  std::swap(e, s_->error);
  return e;
}

Result<Device> Device::createHeadless() {
  auto s = std::make_unique<State>();
  static constexpr auto kTimedWaitAny = wgpu::InstanceFeatureName::TimedWaitAny;
  wgpu::InstanceDescriptor instanceDesc{};
  instanceDesc.requiredFeatureCount = 1;
  instanceDesc.requiredFeatures = &kTimedWaitAny;
  s->instance = wgpu::CreateInstance(&instanceDesc);
  if (!s->instance) return fail("WebGPU could not be initialized");
  wgpu::RequestAdapterOptions opts{};
  opts.powerPreference = wgpu::PowerPreference::HighPerformance;
  s->instance.WaitAny(s->instance.RequestAdapter(&opts, wgpu::CallbackMode::WaitAnyOnly,
                                                 [&](wgpu::RequestAdapterStatus, wgpu::Adapter a, wgpu::StringView) { s->adapter = std::move(a); }),
                      UINT64_MAX);
  if (!s->adapter) return fail("no GPU with D3D12, Vulkan or Metal support was found; update the graphics driver");
  wgpu::AdapterInfo ai{};
  s->adapter.GetInfo(&ai);
  s->info.device = str(ai.device);
  s->info.driver = str(ai.description);
  s->info.backend = backendName(ai.backendType);
  s->info.software = ai.adapterType == wgpu::AdapterType::CPU;
  wgpu::Limits limits{};
  s->adapter.GetLimits(&limits);
  s->info.maxTextureDimension2D = limits.maxTextureDimension2D;

  State* raw = s.get();
  wgpu::DeviceDescriptor dd{};
  wgpu::Limits required{};  // defaults, plus the color attachments the capture needs
  required.maxColorAttachments = std::min<uint32_t>(limits.maxColorAttachments, 8);
  // The capture writes five RGBA8 targets in one pass: 5 × 8 bytes per sample in WebGPU's accounting.
  // shortcut: adapters below 40 bytes fail with a clear error; a two-pass capture fallback comes if one is ever needed.
  required.maxColorAttachmentBytesPerSample = limits.maxColorAttachmentBytesPerSample;
  if (limits.maxColorAttachmentBytesPerSample < 40 || limits.maxColorAttachments < 5)
    return fail("this GPU cannot render five color targets at once (maxColorAttachmentBytesPerSample " +
                std::to_string(limits.maxColorAttachmentBytesPerSample) + " < 40), which the baker needs");
  dd.requiredLimits = &required;
  dd.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType, wgpu::StringView msg, State* st) {
    if (st->error.empty()) st->error = str(msg);
  }, raw);
  dd.SetDeviceLostCallback(wgpu::CallbackMode::AllowSpontaneous,
                           [](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView msg, State* st) {
                             if (reason == wgpu::DeviceLostReason::Destroyed) return;
                             st->lost = true;
                             if (st->error.empty()) st->error = "GPU device lost: " + str(msg);
                           }, raw);
  std::string deviceError;
  s->instance.WaitAny(s->adapter.RequestDevice(&dd, wgpu::CallbackMode::WaitAnyOnly,
                                               [&](wgpu::RequestDeviceStatus, wgpu::Device d, wgpu::StringView msg) {
                                                 s->device = std::move(d);
                                                 deviceError = str(msg);
                                               }),
                      UINT64_MAX);
  if (!s->device) return fail("the GPU was found but a device could not be created (" + deviceError + "); update the graphics driver");
  return Device(std::move(s));
}

Result<void> Device::wait(const wgpu::Future& future, uint64_t timeoutNs) {
  const wgpu::WaitStatus st = s_->instance.WaitAny(future, timeoutNs);
  if (st != wgpu::WaitStatus::Success) return fail("timed out waiting for the GPU");
  if (s_->lost) return fail(s_->error.empty() ? std::string("GPU device lost") : s_->error);
  return {};
}

Result<std::vector<uint8_t>> Device::readRgba8(const wgpu::Texture& texture, uint32_t width, uint32_t height) {
  const uint32_t rowBytes = width * 4;
  const uint32_t stride = (rowBytes + 255) / 256 * 256;  // bytesPerRow must be a multiple of 256
  wgpu::BufferDescriptor bd{};
  bd.size = uint64_t(stride) * height;
  bd.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
  wgpu::Buffer buf = s_->device.CreateBuffer(&bd);
  wgpu::CommandEncoder enc = s_->device.CreateCommandEncoder();
  wgpu::TexelCopyTextureInfo src{};
  src.texture = texture;
  wgpu::TexelCopyBufferInfo dst{};
  dst.buffer = buf;
  dst.layout.bytesPerRow = stride;
  dst.layout.rowsPerImage = height;
  const wgpu::Extent3D size{width, height, 1};
  enc.CopyTextureToBuffer(&src, &dst, &size);
  wgpu::CommandBuffer cmd = enc.Finish();
  s_->device.GetQueue().Submit(1, &cmd);
  bool ok = false;
  IE_TRY(wait(buf.MapAsync(wgpu::MapMode::Read, 0, bd.size, wgpu::CallbackMode::WaitAnyOnly,
                           [&](wgpu::MapAsyncStatus st, wgpu::StringView) { ok = st == wgpu::MapAsyncStatus::Success; })));
  if (!ok) return fail("GPU readback failed" + (s_->error.empty() ? std::string() : ": " + s_->error));
  const auto* p = static_cast<const uint8_t*>(buf.GetConstMappedRange());
  std::vector<uint8_t> out(size_t(rowBytes) * height);
  for (uint32_t y = 0; y < height; ++y) std::memcpy(out.data() + size_t(y) * rowBytes, p + size_t(y) * stride, rowBytes);
  buf.Unmap();
  if (!s_->error.empty()) return fail("GPU error: " + takeError());
  return out;
}

}  // namespace ie::rhi
