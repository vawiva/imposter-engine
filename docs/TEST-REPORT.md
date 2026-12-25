# Test report

## 2026-12-25 — Phase 0, first local run

**Machine:** Windows 11 IoT Enterprise LTSC 2024 (10.0.26100), NVIDIA GeForce RTX 4060 Ti,
driver 32.0.16.1088, MSVC 19.44 (VS 2022 Build Tools 17.14), CMake 4.4.4, Ninja 1.13.2,
vcpkg baseline `93b43bed`. Build: `win-msvc-debug`. Backend: **D3D12** (hardware).

| Check | Result |
|---|---|
| `cmake --preset win-msvc-debug` + build, `/W4 /WX` | **Pass** |
| `gpu.hello_triangle`: headless Dawn triangle, 64×64 RGBA8 readback | **Pass**: centre `255,0,0,255`, corner `0,0,255,255` |
| Editor smoke test: `ImposterEngine.exe` opens SDL3 window with ImGui docking shell, closes cleanly | **Pass** (manual, screenshot `tests/artifacts/editor_p0.png`, 16.96 ms/frame = vsync at 59 Hz) |
| CI on Windows / Linux / macOS (`.github/workflows/ci.yml`) | **Blocked**: no remote; pushing needs the owner's approval. Linux and macOS presets have never run. |
| Spikes S-F1…S-F4 (Flax), S-G1…S-G3 (Godot) | **Blocked**: they compare against `conformance/` render cases, and the repository root (`conformance/`, `docs/03-Asset-Format.md`, `packages/core`) is not on this machine; `imposter-engine/` currently sits alone in the user's home folder. Godot and Flax are not installed yet. |
| clang-format / clang-tidy | **Not run**: no LLVM tools installed; configs are in place. |

**Observed warnings (not failures):** Dawn logs `DynamicLib.Open: d3dcompiler_47.dll Windows
Error: 87` (D3D11 backend) and `vulkan-1.dll Windows Error: 87` (Vulkan backend) on start. D3D12,
the Windows target backend, works. Vulkan on Windows is not needed for v1 but is worth
investigating for RenderDoc comparisons.
