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

## 2026-12-25 — Phase 2 (sceneio, rhi, bake, `imposter bake`), first results

**Machine:** as above. Build: `win-msvc-debug`. **GPU: NVIDIA GeForce RTX 4060 Ti, D3D12, driver
32.0.16.1088 (hardware).** All bake numbers below come from this debug build.

| Check | Result |
|---|---|
| `unit`: glTF import of DamagedHelmet (15 452 triangles), a multi-file glTF, the Fox walk cycle (skinned), all 24 lab models; URI escaping the model folder, junk file, unsupported required extension, empty scene rejected | **Pass** (27 cases, 9435 assertions) |
| `bake.imageops_parity`: C++ resolve/dilate/bands vs `packages/core` on random captures | **Pass**: 0 bytes differ in 4 cases |
| `bake.compare.*`: C++ bakes of the 4 conformance sources (exported from `packages/test-assets`) vs the TypeScript-baked `conformance/packs` (WebGL2), same settings | **Pass**: coverage mismatch 0.21 % (hemi-strips), 0.38 % (sphere-quad), 0.21 % (alpha-cutout), 0.73 % (animated, 288 frames); mean albedo Δ ≤ 0.06/255, mean normal Δ ≤ 0.80/255, depth mean Δ ≤ 0.09/256 of the 16-bit range |
| `bake.demo.*` + `bake.core_reads`: all 6 demo assets baked to PNG and WebP packs; these and the 4 reference bakes read by `packages/core` `readPack` | **Pass** (16 packs) |
| Bake times (debug build, balanced preset unless noted) | DamagedHelmet 64 frames 2.29 s + 1.27 s PNG encode; walker 288 frames 1.49 s; l-shape 64 frames 0.77 s |
| Render cases drawn from C++-baked packs vs references | **Not run**: needs the impostor renderer (P5) or a headless TypeScript runtime |

## 2026-12-25 — Phase 1 fuzzing (gate item: 1 h per target without a crash)

libFuzzer + AddressSanitizer (MSVC 19.44, preset `win-msvc-fuzz`, RelWithDebInfo), seeds from
`conformance/packs`, `fixtures/` and C++-written packs, all four targets in parallel for 3601 s:

| Target | Executions | New coverage units | Result |
|---|---|---|---|
| `fuzz_pack` (whole reader) | 1 134 218 | 742 | **Pass**: no crash, no ASan report |
| `fuzz_json` (strict JSON + manifest + silhouette) | 8 208 142 | 13 345 | **Pass** |
| `fuzz_png` | 264 610 528 | 273 | **Pass** |
| `fuzz_webp` (header checks + libwebp) | 139 487 533 | 50 | **Pass** |

The PNG and WebP corpora are committed under `tests/fuzz/corpus/`. The pack (11 MB after
`-merge=1`) and JSON (4 MB) corpora are not: they grow from the 100–300 KB reference packs and
are regenerated from the seeds. This deviates from "corpus kept in the repo" (architecture §12).

## 2026-12-25 — Render conformance (`ie::render`)

`ie_render_conformance`, all 80 cases of `conformance/cases.json`, tolerances from the file
(IoU ≥ 0.95, mean |Δ| ≤ 6, bad pixels ≤ 4 %). RTX 4060 Ti, D3D12, driver 32.0.16.1088.

| Packs | Result |
|---|---|
| Reference packs (`conformance/packs`) | **Pass** 80/80: worst IoU 0.9949, mean 2.30, bad 3.59 % |
| C++ bakes of the same sources (phase 2 gate) | **Pass** 80/80: worst IoU 0.9887, mean 2.40, bad 3.85 % |

The worst case (`hemi-strips-az215-el75-albedo`) sits close to the 4 % bad-pixel limit. Not yet
implemented in `ie::render`: strip proxies, LOD dither windows, clip cross-fades, emissive output.

## 2026-12-25 — Phase 3 (editor shell)

**Machine:** as above; `win-msvc-debug` build (debug Dawn), view and bake devices both on the
RTX 4060 Ti, D3D12, driver 32.0.16.1088, vsync on.

| Check | Result |
|---|---|
| `editor.autotest.helmet`: scripted import → bake → compare (both renders drawn) → save → reopen; reopened project equal, cached pack byte-identical | **Pass**; worst frame during the bake 37.8–39.8 ms (limit 50 ms) |
| `editor.autotest.fox`: same with a skinned, animated model | **Pass**; worst frame 40.9–41.3 ms |
| Manual: editor opened on the saved projects, maximized on a 2560×1340 desktop, compare view of mesh and impostor | **Pass** (screenshots `tests/artifacts/editor_p3.png`, `editor_p3_fox.png`) |
| `unit` (now incl. ie::doc: undo, gestures, dirty state, project files) | **Pass** (32 cases, 9475 assertions) |

Found and fixed on the way: pipeline compilation (~470 ms) and texture mip building on the UI
thread when a model was first shown; the swapchain not following a maximize (validation error).
Frame steps over 40 ms are logged ("slow frame step"); opening a project still frees the previous
project's buffers on the UI thread (~180 ms in the debug build; outside bakes).
Not tested yet: release build frame times, macOS/Linux, keyboard-only use, high-contrast theme.
