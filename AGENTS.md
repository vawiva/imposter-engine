# AGENTS.md — ImposterEngine

Instructions for coding agents (and humans) working in `imposter-engine/`. Read this file first,
every session. If it conflicts with a document in `docs/`, this file wins for *how to work* and
`docs/` wins for *what to build*. Report any conflict you find.

## 1. What this is

ImposterEngine is a native **C++20 desktop editor** for authoring octahedral impostors and
delivering them to **Three.js, Flax Engine and Godot 4** (Unity and Unreal later). It is a
dedicated impostor editor, **not a general game engine**: no scripting, physics, audio or game
builds.

Current status: **phase 3** (format, glTF import, GPU bake, conformance-checked impostor renderer,
`imposter` CLI and the editor shell work; CI and the phase 0 engine spikes are open; see
`docs/TEST-REPORT.md`). The documents in `docs/` describe the target. Code is created
phase by phase following `docs/05-roadmap.md`. Never describe a planned feature as existing.

Read in this order before writing code:
1. `docs/05-roadmap.md` — which phase is active and what its exit gate is
2. `docs/02-architecture.md` — modules, layer rules, threading, security, testing
3. `docs/03-engine-integrations.md` — the adapter contract (A1–A12) and per-engine plans
4. `docs/01-product-design.md`, `docs/04-editor-ux.md`, `docs/adr/*`

## 2. This folder depends on the rest of the repository

ImposterEngine is not self-contained. It is tested against files outside this folder:

| Path (from the repository root) | Why it is needed |
|---|---|
| `docs/03-Asset-Format.md` | The `impostors.zip` 1.2 specification: the contract |
| `docs/IMPOSTOR-SHADING.md` | The engine-neutral rendering algorithm every renderer ports |
| `conformance/` | Vectors, reference packs, render cases, reference images |
| `contracts/*.schema.json` | JSON Schemas for manifests 1.0, 1.1, 1.2 |
| `fixtures/` | Format fixtures, including the 1.0.0 migration pack |
| `packages/core` | The TypeScript reference reader/writer used by cross-producer tests (needs Node) |
| `packages/test-assets` | Procedural test models for bake goldens |

ImposterEngine now lives in its own repository (`github.com/vawiva/imposter-engine`). The files
above stay in the Impostor Studio repository; clone it anywhere and point CMake at it with the
`IE_REPO_ROOT` environment variable (default: `${CMAKE_SOURCE_DIR}/..`). On the primary machine
it is `C:\Users\Admin\old-ti`. Refer to these files only through `IE_REPO_ROOT`. Never copy them
into this repository: a copy would drift from the contract.

## 3. Hard rules (never break these)

1. **Original work only.** Flax Engine and other editors show the *kind* of tool this is. Never copy their
   source code, icons, UI layouts, shaders, text or assets. No Rockstar or other proprietary internals.
2. **The format is the contract.** Read and write exactly `docs/03-Asset-Format.md`. Never change the
   schema without a new version, a migration, fixtures and compatibility tests, and then only
   after the owner approves it. Preserve raw texture bytes: no gamma, premultiplication or lossy steps on data maps.
3. **Local-first.** No networking code in the editor, the CLI or the plugins: no telemetry, update
   checks or uploads. Models and packs never leave the machine.
4. **Least privilege.** Files only through OS pickers, the project folder and folders the user
   granted. Canonicalize and check every write path. Never delete files ImposterEngine did not
   write.
5. **Untrusted input.** glTF, packs, PNG and WebP are hostile until validated. Check budgets
   *before* allocating CPU or GPU memory. Parsers get fuzz targets.
6. **Honest results.** Never fabricate a metric, screenshot or pass. A test that cannot run is
   **blocked**, with the reason. Every rendering or performance result names the GPU, driver,
   OS and backend (D3D12, Vulkan, Metal, or software).
7. **Repository safety.** Work only inside this repository. Never push, publish, sign, upload or
   release without the owner's explicit approval. Never delete user assets. Make small local
   commits, each with one logical change.
8. **Scope changes** (new engines, a format extension, networking, a scripting or extension API)
   need the owner's approval first.

## 4. Architecture rules

- Layering (architecture §2): `base` → `format`, `sceneio` → `rhi`, `bake`, `render` → `doc`,
  `targets` → `editor`, `cli`. Dependencies point down only. Never include an editor header from a
  library.
- `ie::format` and `ie::base` also compile inside the Flax and Godot plugins. Keep them free of
  exceptions, RTTI, global state, GPU code and heavy dependencies.
- GPU: WebGPU through Dawn (`webgpu.h`), shaders in WGSL. Bake and view use **separate devices**.
  Every GPU object has one RAII owner. Handle device loss.
- UI: SDL3 + Dear ImGui (docking). Panels show `ie::doc` state. Every change goes through a
  `Command`, every user action is a registered `Action`, and gestures merge into one undo step.
- All file writes are atomic (temp file + rename) and run off the UI thread. The UI thread never
  waits on a bake or on disk I/O.
- The editor's impostor renderer must match `docs/IMPOSTOR-SHADING.md` and pass `conformance/`.
  When the doc and the TypeScript runtime disagree, the runtime (checked by conformance) wins.
  Report the doc bug.

## 5. Code conventions

- C++20, `namespace ie::<module>`, headers in `include/ie/<module>/`, sources in `src/`.
- `Result<T, Error>` across module boundaries; no exceptions out of libraries. Every `Error` has a
  user-readable message that says what happened and what to do.
- Names: `PascalCase` types, `camelCase` functions and variables, `kPascalCase` constants,
  `snake_case` file names.
- Warnings as errors (`/W4 /WX`, `-Wall -Wextra -Werror`). clang-format and clang-tidy configs in
  this folder are authoritative.
- Document every public function and type in its header: what it does, ownership, thread safety,
  errors. No TODO-only or stub functions in shipped code: a function either works and is tested,
  or it does not exist yet.
- Dependencies pinned in `vcpkg.json` (baseline) (Dawn too, see ADR-0003 amendment). Only permissive
  licenses (MIT, BSD, zlib, Apache-2.0, OFL for fonts). Record every new dependency in
  `third_party/NOTICES.md` and in architecture §10.

## 6. Build machine setup (Windows 11 + NVIDIA RTX, the primary development machine)

Install:
- Visual Studio 2022 (17.10+) or newer, with the **Desktop development with C++** workload
  (MSVC, Windows SDK, CMake, Ninja), or Build Tools with the same workload
- Git, CMake ≥ 3.28, Ninja
- vcpkg (clone it, run `bootstrap-vcpkg.bat`, set `VCPKG_ROOT`)
- Node.js 22 LTS or newer (for the cross-producer tests that run `packages/core`)
- Current NVIDIA Studio or Game Ready driver
- Debugging: RenderDoc (D3D12 and Vulkan captures); NVIDIA Nsight Graphics (optional)
- Engines for integration work: Godot 4.6 stable (standard build), and Flax Engine through the
  Flax Launcher (version pinned in phase 0)

After moving the repository: delete any copied `node_modules` folders, then run `npm ci` at the
repository root. Never commit build outputs (`imposter-engine/build/`, `out/`, `.vs/`).

Commands (keep in sync with `CMakePresets.json`):

```
cd imposter-engine
cmake --preset win-msvc-debug
cmake --build --preset win-msvc-debug
ctest --preset win-msvc-debug              # GPU smoke test, unit (vectors, packs, fixtures), cross-producer
build\win-msvc-debug\bin\imposter.exe validate %IE_REPO_ROOT%\conformance\packs\<pack>.zip
build\win-msvc-debug\bin\imposter.exe info <pack.zip>
build\win-msvc-debug\bin\imposter.exe convert <in.zip> <out.zip> --codec webp-lossless
build\win-msvc-debug\bin\imposter.exe bake <model.glb> <out.zip> --preset balanced --report report.json
build\win-msvc-debug\bin\ImposterEngine.exe
```

Run the editor and tests from a **Developer PowerShell for VS** (or after `vcvars64.bat`), so the
MSVC environment is set.

macOS (Apple silicon) and Linux presets come in phase 0 as well. On macOS the backend is Metal
(Xcode command-line tools); on Linux it is Vulkan. Each platform must pass CI before a phase
closes.

## 7. Testing rules

- Every change compiles and passes `ctest` locally before it is committed.
- Format code: tests against `conformance/vectors.json` (1e-6 double, 1e-4 float32, integers
  exact), all packs in `conformance/packs/` and `fixtures/`, and cross-producer checks with
  `packages/core`.
- Rendering code: render `conformance/cases.json` and compare with `conformance/references/`
  using the suite's tolerances. Save the output images under `tests/artifacts/` (git-ignored)
  and the comparison numbers in the test report.
- New parser code adds or updates a fuzz target.
- Engine plugins: the conformance project of that engine (integrations §6) on the pinned engine
  version.
- Performance numbers only from real runs, with hardware, driver, build type and scene stated.
- Results go into `imposter-engine/docs/TEST-REPORT.md` (create it at the first test run): date,
  machine, what passed, what failed (with the output), what was blocked and why.

## 8. Working loop for an agent

1. Find the active phase and its exit gate in `docs/05-roadmap.md`. Work only on that phase
   unless the owner says otherwise.
2. Plan the smallest change that moves the gate forward. Read the code and docs it touches.
3. Implement it with tests, build, and run the tests.
4. Update the docs that describe the changed behaviour (architecture, integrations, README,
   TEST-REPORT, an ADR for any new decision). The docs must match the code.
5. Commit locally (one logical change; the message says what and why). Do not push.
6. Report to the owner: what works, what failed, decisions made, tests and artifacts, and the next
   gate. Ask before any scope change, release or publish step.

## 9. Definition of done (for any feature)

- Works in the editor and/or the CLI on Windows, with the phase's other platforms in CI
- Unit tests, plus conformance or golden tests where rendering or format is involved
- Errors are handled and shown to the user; no crash on bad input
- Documented in the header and in the user-facing docs
- No new warnings; clang-tidy clean
- The test report is updated, with honest results
