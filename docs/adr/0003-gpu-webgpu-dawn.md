# ADR-0003 — WebGPU native (Dawn) as the GPU layer

**Context.** The baker and the editor need D3D12, Vulkan and Metal. The runtime already has a
WebGPU (TSL → WGSL) path, and the shading reference must be ported to every renderer.

**Decision.** Use `webgpu.h` implemented by Dawn (BSD-3), shipped as a pinned prebuilt archive
checked by SHA-256. Shaders are WGSL. Bake and view use separate devices (architecture §5).

**Alternatives.**
- Vulkan directly (+ MoltenVK): most control, much more code, and Metal only through a translation layer.
- bgfx or Diligent: mature, but they add their own shader toolchains.
- wgpu-native: same `webgpu.h` with smaller binaries. Kept as the **fallback**, switchable at build
  time, because the header is the same.

**Consequences.** WGSL is close to what the Three.js WebGPU path generates, which helps keep the
editor preview identical to the runtime. Dawn is large to build from source, hence the prebuilt.
Software fallback through SwiftShader/WARP gives CI coverage without GPUs (labelled as software).

**Amendment (phase 0, 2026-12-25, approved by the owner).** Dawn comes from the **vcpkg `dawn`
port**, pinned by the same `builtin-baseline` as every other dependency, instead of a prebuilt
archive checked by SHA-256. Reason: one pinning mechanism, no custom download glue. Cost: the first
build compiles Dawn from source, and vcpkg binary caching (locally and in CI) covers later builds.
