# 02 — Architecture

## 1. System context

```
                     ┌──────────────────────────── ImposterEngine (desktop, C++20) ───────────────────────────┐
  .glb / .gltf ───►  │  editor (SDL3 + Dear ImGui)        cli (imposter)                                        │
  impostors.zip ──►  │        │                               │                                                 │
                     │        └──────────────┬────────────────┘                                                 │
                     │   doc · targets · render · bake · sceneio · format · rhi · base   (static libraries)   │
                     └──────────────────────────────┬──────────────────────────────────────────────────────────┘
                                                    │ writes impostors.zip (+ scene.json) into granted folders
              ┌─────────────────────────────────────┼─────────────────────────────────────┐
              ▼                                     ▼                                     ▼
   Three.js project                         Flax project                          Godot project
   @impostor-studio/runtime                 ImposterEngine Flax plugin            ImposterEngine Godot addon
   (TypeScript, exists)                     (C++ module + editor plugin)          (GDExtension + .gdshader)
              └──────────── all verified against  conformance/  (vectors, packs, reference images) ────────┘
```

The pack is the only interface between the editor and the engines. Engine plugins never call the
editor, and they can be built and tested with packs from the existing TypeScript Studio before
the C++ baker exists. That lets the plugin work start early (roadmap).

## 2. Layers and modules

Each module is a static library with a public header folder (`include/ie/<module>/`) and a
private `src/`. Dependencies point **down only**; CI checks this with a CMake target-graph test.

| Layer | Module | Responsibility | May depend on |
|---|---|---|---|
| 0 | `ie::base` | Fixed-width types, `Result<T, Error>`, logging, assertions, double-precision math matching `packages/core/src/math.ts`, job system, memory budgets, path sandbox, UTF-8 paths, hashing (SHA-256) | std only |
| 1 | `ie::format` | ZIP read/write, strict JSON, manifest model, schema + semantic validation, migrations 1.0→1.1→1.2, PNG and lossless-WebP codecs with byte exactness, pack writer. **No GPU, no editor types.** Also compiled into the Flax and Godot plugins | base |
| 1 | `ie::sceneio` | glTF 2.0 import into an engine-neutral `SourceScene` (meshes, materials, textures, skins, morphs, clips); resolves external URIs only inside the model's folder | base |
| 2 | `ie::rhi` | Thin wrapper over WebGPU (`webgpu.h`, Dawn): device/queue, buffers, textures, pipelines, readback, device-loss handling, headless mode | base |
| 2 | `ie::bake` | Capture planning (view lattice and basis from format §3), G-buffer passes, readback, dilation, depth encoding, page packing, silhouette strips, near-mesh simplification (meshoptimizer), animation sampling, bake jobs with progress and cancel | format, sceneio, rhi, base |
| 2 | `ie::render` | Editor renderers: PBR mesh renderer for sources; **reference impostor renderer** that implements IMPOSTOR-SHADING.md in WGSL (all LOD levels, dither, animation, debug views); grid, gizmos, selection outline; instancing for the test level | format, sceneio, rhi, base |
| 3 | `ie::doc` | Project model (assets, bake settings, level, targets), command system and undo, selection, serialization, autosave and recovery | format, sceneio, base |
| 3 | `ie::targets` | Delivery targets behind one interface: Three.js, Flax, Godot; `scene.json` writer; the delivery ledger (which files it owns) | format, doc, base |
| 4 | `editor` | Executable: window, input, ImGui docking shell, panels, viewport cameras, menus, shortcuts, settings, theme | all below |
| 4 | `cli` | Executable `imposter`: the same pipeline headless, JSON reports, exit codes | all except editor UI |

Rule: `ie::format` is the most reused code in the project (editor, CLI, two engine plugins), so
it stays small, dependency-light, exception-free and fuzzed.

## 3. Key data types

```cpp
namespace ie::format {
  struct Manifest;          // root: version, producer, coordinateSystem, assets[]
  struct AssetDef;          // id, projection, gridSize, frameSize, gutter, bounds, pages, clips, codec...
  struct PackLimits;        // archive/entry/inflated/pixel budgets (format §1 defaults)
  struct DecodedPage;       // RGBA8 maps for one page, top-left row order, exact bytes
  Result<PackReader> openPack(ByteSource, const PackLimits&);   // validates §8 steps 1–3
  Result<void>       writePack(const PackModel&, ByteSink, WriteOptions);  // lowest version that fits
}
namespace ie::bake {
  struct BakeSettings;      // preset + advanced fields; hashed for caching
  struct BakeJob;           // input SourceScene, settings → AssetDef + pages; progress, cancel token
}
namespace ie::doc {
  struct Project;           // assets, level, targets, presets — plain data, serializable
  class  Command;           // apply(Project&) / revert(Project&) / merge(const Command&)
  class  History;           // undo stack, gesture grouping, dirty tracking
}
```

Plain data structs plus free functions in the lower layers; classes with behaviour only where
there is state to protect (History, GPU resources, jobs).

## 4. Data flow of a bake

```
SourceScene (sceneio)
   │  normalize: pivot, bounds, sphere radius, halfExtent H  (CPU, double)
   ▼
Capture plan: N×N lattice → directions → basis (format §3)     [unit-tested against conformance/vectors.json]
   ▼
GPU (bake device): for each frame (pose × view)
   render G-buffer → albedo+coverage, normal (asset-local), signed depth, ORM, emissive
   readback in batches (ring of staging buffers, ≤ budget MiB in flight)
   ▼
CPU worker pool:
   depth → 16-bit big-endian, dilation into gutters (mask never grown), normal alpha = coverage,
   silhouette bands, page packing, PNG / lossless-WebP encode (libwebp exact)
   ▼
ie::format::writePack → validate own output (same validator as the reader) → atomic rename into place
```

- Caching: bake output is keyed by `hash(source bytes, BakeSettings, baker version)` in
  `Cache/`. Unchanged assets are not rebaked.
- Determinism: the same input, settings, GPU and driver give byte-identical packs. Across GPUs we
  promise conformance tolerances, not identical bytes (rasterization differs between vendors).
- Cancellation is checked between frames and between encode tasks. A cancelled bake leaves no
  files, because output is written to a temp file and renamed only after validation.

## 5. Threading and GPU model

| Thread | Owns | Notes |
|---|---|---|
| Main (UI) | SDL window, ImGui, the **view device** (viewports, compare, level) | Never blocks on bakes or I/O; budget 16.6 ms |
| Bake GPU thread | A separate **bake device** | Losing the bake device never kills the UI, and the reverse |
| Worker pool (N−2 cores) | Encode, decode, hashing, glTF parsing, simplification | Job system in `ie::base`, with cancel tokens |
| I/O thread | File reads and writes, autosave | All writes atomic (temp + rename) |

Two devices mirror what the TypeScript editor already does (scene GPU and preview/bake GPU).
Resources cross devices only as CPU bytes (packs), which keeps ownership explicit. Every GPU
resource has one owner object (RAII). Device loss is handled by recreating the device and
re-uploading from CPU copies; a bake in flight fails with a clear error and can be retried.

## 6. Rendering backend

- WebGPU native via **Dawn** (`webgpu.h` / `webgpu_cpp.h`), giving D3D12 on Windows, Vulkan on
  Linux and Metal on macOS (ADR-0003).
- Shaders in **WGSL**. The impostor shader is a port of the runtime's TSL/GLSL and is checked
  against the same conformance cases, so the editor preview shows what the engines will show.
- Software fallback for CI and machines without a GPU: Dawn on SwiftShader (Vulkan) or WARP
  (D3D12). Rendering tests on these are labelled "software" in reports.

## 7. Editor application structure

```
editor/
  app/        main loop, frame pacing, settings, crash handler, single-instance lock
  shell/      dock space, menu bar, tool bar, status bar, command palette, layouts (save/restore)
  panels/     content, outliner, properties, viewport (level), asset viewport (compare), bake queue,
              output log, statistics, targets, start screen
  viewport/   cameras (fly/orbit/pan), picking (GPU id buffer), gizmo (ImGuizmo), drag-and-drop placement
  actions/    every menu/shortcut action as a named, searchable Action bound to commands in ie::doc
  theme/      dark, light, high-contrast; font atlas; DPI scale
```

- **UI toolkit:** Dear ImGui (docking branch) on SDL3 (ADR-0002). Panels are immediate-mode views
  of `ie::doc` state. They never own document data, and every change goes through a `Command`.
- **Actions** are the single source for menus, tool bar, shortcuts and the command palette. Each
  action has an id, a label, a shortcut, an `enabled(reason)` and an `execute()`.
- **Undo:** command objects (not whole snapshots, unlike the TypeScript editor), with `merge()`
  for gestures: a gizmo drag or field scrub merges into one entry until the gesture ends.

## 8. Files on disk

```
MyForest/
  MyForest.ieproj            JSON: format "imposter-engine-project", version, assets, level, targets, presets
  Sources/                   model files copied into the project (default) or external references (opt-in)
  Cache/                     derived bake outputs and thumbnails; safe to delete; git-ignored
  Exports/                   packs written by "Export"
  .imposter/                 autosave, recovery, delivery ledger
```

- `.ieproj` is versioned with migrations like the pack. Unknown fields are rejected unless the
  file is opened read-only.
- The **delivery ledger** records, for each target, every file ImposterEngine wrote and its
  SHA-256. Delivery overwrites a file only if it is in the ledger and unchanged since it was
  written; otherwise it asks the user. It never deletes files it did not write.
- `scene.json` uses the existing `impostor-studio-scene` 1.0.0 shape (apps/editor/README.md), so
  Three.js users get the same file from both editors.

## 9. Security and privacy

- **No network.** v1 does not link an HTTP client. CI checks that the binary has no socket
  imports outside the OS file-dialog libraries (best effort, documented).
- **File access** goes only through OS file dialogs, the project folder and folders granted per
  target (stored in the project and shown in the Targets panel, with a revoke button). Paths are
  canonicalized and checked against the sandbox root before every write.
- **Untrusted input:** glTF and packs are untrusted. Limits apply before allocation (format §1
  budgets; glTF: file size, accessor counts, texture pixels). Parsers are fuzzed (libFuzzer:
  `fuzz_pack`, `fuzz_gltf`, `fuzz_png`, `fuzz_webp`) in CI.
- No code execution from content: no scripts in projects, no plugin loading in v1.
- Crash reports stay local (a minidump in the user's folder); the user decides whether to share it.

## 10. Third-party components (planned; versions pinned at phase 0)

| Component | Use | License |
|---|---|---|
| SDL3 | Window, input, file dialogs | zlib |
| Dear ImGui (docking branch) | Editor UI | MIT |
| ImGuizmo | Transform gizmo | MIT |
| Dawn | WebGPU implementation | BSD-3-Clause |
| cgltf | glTF parsing (phase 2: replaces fastgltf, whose simdjson dependency includes BSL-1.0) | MIT |
| stb_image | PNG/JPEG textures inside glTF models (size-checked before decoding) | MIT or public domain |
| meshoptimizer | Simplification, vertex cache | MIT |
| zlib | Deflate for ZIP and PNG (the ZIP reader/writer and the RGBA8 PNG codec are small ports of `packages/core`, decided in phase 1 instead of miniz + libspng) | zlib |
| libwebp | Lossless WebP (`exact`) | BSD-3-Clause |
| doctest | Unit tests | MIT |
| Tracy (optional build) | Profiling | BSD-3-Clause |
| A bundled UI font | Text | SIL OFL 1.1 |

Only permissive licenses. Every binary ships `third_party/NOTICES.md`. Strict JSON
(duplicate-key rejection, finite numbers, strict known fields) is implemented on top of a small
tokenizer in `ie::format`, because the pack contract needs checks that general JSON libraries do
not do by default.

## 11. Build and toolchain

- C++20, CMake ≥ 3.28 with presets (`win-msvc`, `linux-clang`, `linux-gcc`, `mac-clang`; each in
  debug, release and asan builds).
- Dependencies through a pinned **vcpkg** manifest baseline. Dawn comes from the vcpkg port
  under the same baseline (ADR-0003 amendment).
- Warnings as errors; clang-tidy and clang-format in CI; no exceptions across module boundaries
  (`Result<T, Error>`); RTTI is allowed in the editor only.
- Packaging (phase 6): MSIX or NSIS on Windows, AppImage and .deb on Linux, notarized .dmg on
  macOS. Signing needs the owner's certificates and approval, and nothing is published
  automatically.

## 12. Testing strategy

| Level | What | Where |
|---|---|---|
| Unit | base math vs `conformance/vectors.json` (1e-6), format parsing/validation/migrations against `fixtures/` and `contracts/` schemas, depth codec, packing arithmetic | every commit, all OSes |
| Cross-producer | C++ bakes `packages/test-assets` models → Node script runs `packages/core` `readPack` on them; C++ reads every TypeScript-written pack and fixture | every commit (Node is in CI) |
| Render conformance | `ie::render` draws `conformance/cases.json` and compares with `references/*.png` using the suite's tolerances | GPU runner, plus software runner (labelled) |
| Bake golden | Bake the procedural test assets and compare maps with stored goldens (tolerance per map; exact for coverage) | GPU runner |
| Fuzz | Parsers, 10 min per target per night; corpus kept in the repo | nightly |
| Editor | Scripted UI tests through an internal automation hook (ImGui Test Engine or own action driver): open, import, bake, undo, save, reopen | nightly |
| Engines | Each plugin runs the conformance suite inside its engine (integrations doc §5) | GPU runner per engine version |
| Performance | Bake time, viewport fps with 10k instances, memory — recorded with GPU name and driver; never quoted without the run | on demand / release |

Reports state the backend and the actual GPU for every rendering result. A test that cannot run
(for example, no GPU) is reported as **blocked**, never as passed.
