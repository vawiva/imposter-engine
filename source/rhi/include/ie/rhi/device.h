#pragma once
// ie::rhi: thin layer over WebGPU (Dawn, webgpu_cpp.h). A headless device with adapter information
// for reports, uncaptured-error and device-loss tracking, blocking waits, and RGBA8 readback.
// Each Device owns its instance, adapter and device (RAII). Bake and view use separate Devices
// (architecture §5). A Device is used from one thread at a time; it is movable, not copyable.

#include <webgpu/webgpu_cpp.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ie/base/result.h"

namespace ie::rhi {

using base::Result;

/// What the test report and bake report must state for every GPU result (AGENTS.md §3.6).
struct AdapterInfo {
  std::string device;   ///< GPU name
  std::string driver;   ///< driver description
  std::string backend;  ///< D3D12, Vulkan, Metal, ...
  bool software = false;  ///< CPU adapter (WARP, SwiftShader)
  uint32_t maxTextureDimension2D = 0;
};

class Device {
 public:
  /// Creates a headless high-performance device. Fails with a user-readable reason when no adapter exists.
  static Result<Device> createHeadless();

  Device(Device&&) noexcept;
  Device& operator=(Device&&) noexcept;
  ~Device();

  const wgpu::Device& get() const;
  const wgpu::Instance& instance() const;
  const AdapterInfo& info() const;
  /// True once the device is lost (driver reset, GPU removed); it must then be recreated.
  bool lost() const;
  /// First uncaptured GPU error since the last call, or empty.
  std::string takeError();
  /// Blocks until `future` completes (or fails after `timeoutNs`).
  Result<void> wait(const wgpu::Future& future, uint64_t timeoutNs = 30'000'000'000ull);
  /// Reads an RGBA8 texture (CopySrc usage) into tightly packed rows, top-down.
  Result<std::vector<uint8_t>> readRgba8(const wgpu::Texture& texture, uint32_t width, uint32_t height);

 private:
  struct State;
  explicit Device(std::unique_ptr<State> s);
  std::unique_ptr<State> s_;
};

/// Name of a backend type ("D3D12", "Vulkan", ...).
const char* backendName(wgpu::BackendType type);

}  // namespace ie::rhi
