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
| Spikes S-F1…S-F4 (Flax), S-G1…S-G3 (Godot) | **Blocked**: Godot and Flax are not installed yet. Update (same day): the Impostor Studio repository with `conformance/` is found at `IE_REPO_ROOT=C:\Users\Admin\old-ti`. |
| clang-format / clang-tidy | **Not run**: no LLVM tools installed; configs are in place. |

**Observed warnings (not failures):** Dawn logs `DynamicLib.Open: d3dcompiler_47.dll Windows
Error: 87` (D3D11 backend) and `vulkan-1.dll Windows Error: 87` (Vulkan backend) on start. D3D12,
the Windows target backend, works. Vulkan on Windows is not needed for v1 but is worth
investigating for RenderDoc comparisons.

## 2026-12-25 — Phase 1 (`ie::base`, `ie::format`, `imposter` CLI)

**Machine:** as above. Build: `win-msvc-debug`. `IE_REPO_ROOT=C:\Users\Admin\old-ti`, Node 24.20.

| Check | Result |
|---|---|
| `unit`: `conformance/vectors.json`, all 13 categories (1e-6 double; integers and float32 dither values exact) | **Pass** (doctest: 21 cases, 4163 assertions) |
| `unit`: the 4 reference packs read (1.1.0); the 1.0.0 fixture reads and migrates in memory | **Pass** |
| `unit`: C++ write → C++ read round trip, PNG (1.1.0) and lossless WebP (1.2.0), every map byte-identical | **Pass** |
| `unit`: rejections: wrong version, unknown property, 1.2 field in 1.1, tileSize arithmetic, digest mismatch, flipped byte, truncated archive, archive and decode budgets, unsafe entry names, strict JSON, WebP lossy/extra chunk, PNG pixel limit | **Pass** |
| `cross.core_reads`: 8 packs written by `imposter convert` (4 reference packs × PNG/WebP) read by `packages/core` `readPack` with every map and silhouette identical to the reference pack | **Pass** (8/8) |
| `cli.validate_fixture`, `cli.rejects_non_pack` (exit code 1, no crash) | **Pass** |
| Fuzzing, 1 h per parser target | **Not run yet** |
| CI on Linux/macOS | **Fail/blocked**: first run (`c3346bb`) failed at Linux configure; the macOS job was cancelled before starting. Investigating. |
