# 01 — Product design

## 1. Vision

ImposterEngine is a fast native application for turning 3D models into impostors and shipping
them to the engine a team already uses. It aims to feel like a game-engine editor (docked
panels, a viewport you fly through, a content browser, undo for everything), but does one job
well: **authoring, checking and delivering impostors**.

It is **not a general game engine**. It has no gameplay scripting, no physics, no audio and no
game build pipeline. It carries the word "Engine" because it owns its renderer, its asset
pipeline and an engine-style editor, and because it acts as the impostor engine behind your game
engine.

## 2. Problems it solves

| Problem today | What ImposterEngine does |
|---|---|
| Each engine has its own impostor plugin, with its own capture conventions and quality | One baker and one format, plus a plugin per engine that renders the same way, proven by a shared conformance suite |
| Impostor quality is judged by eye, in game, after export | A compare viewport (mesh, impostor, split, difference) and a test level with LOD tinting, before export |
| Baking hundreds of props by hand | Bake queue, presets, a headless CLI for CI, and per-asset errors that do not stop the batch |
| Getting the pack into an engine project needs manual copying and settings | "Deliver" writes it into a folder the user granted; the engine plugin re-imports it |
| Browser limits for large models and long bakes | Native GPU access, multithreaded encoding, no tab memory ceiling |

## 3. Users

| ID | Persona | Main goal | Success looks like |
|---|---|---|---|
| U1 | Solo developer (Godot or Three.js) | A distant-tree impostor in the game today | Import → bake (default preset) → deliver → it renders in the engine. No shader work |
| U2 | Environment artist | Trust the impostor before shipping | Compare at matched camera and light; visible differences flagged |
| U3 | Technical artist | Tune views, resolution, LOD distances and memory | Advanced panel with live memory estimate; rebake one asset quickly |
| U4 | Flax developer | Forests and crowds in a Flax game | Flax plugin: content import, an impostor actor, foliage-scale batching, LOD hand-off |
| U5 | Pipeline engineer | Bake a library in CI | `imposter bake` on a GPU runner gives deterministic packs and machine-readable reports |
| U6 | Three.js developer | Use packs in an existing web game | Delivered pack loads with `@impostor-studio/runtime` (already shipping) |

## 4. Scope

### v1 (the first release)

- Windows 10/11 x64, Linux x64 (X11 and Wayland) and macOS 13+ (Apple silicon), native GPU through
  D3D12, Vulkan and Metal.
- Import: glTF 2.0 / GLB with PBR metallic-roughness, alpha mask, multiple materials, skinned and
  morph animation.
- Bake to `impostors.zip` format **1.2** (PNG or lossless WebP), with all the features the
  TypeScript baker has: hemisphere or sphere, 4–16 views per axis, 64–512 px frames, gutters,
  depth, normal, ORM, emissive, silhouette strips, simplified near meshes, animation clips.
- Compare viewport and a test level: place, scatter, LOD tint, buffer views, stats.
- Project files, a bake queue, undo/redo, presets.
- Delivery targets: Three.js folder, Flax project, Godot project.
- Engine plugins: **Godot 4** addon and **Flax Engine** plugin, both new; **Three.js** uses the
  existing runtime SDK.
- A headless CLI: `bake`, `validate`, `convert` (PNG ↔ WebP), `deliver`, `info`.
- Offline. No account, no telemetry, no network access at all in v1.

### Not in v1

- A general game engine: no scripting, physics, audio or game export.
- HDR emissive, KTX2/GPU-compressed packs (these need a format extension), HLOD scene merging.
- Unity and Unreal plugins (later; section 9).
- Live link to running engines (later; it needs a localhost protocol and a security review).
- A third-party extension API for the editor.

## 5. Core user journeys

### J1 — First impostor (U1, target: under 3 minutes for a 50k-triangle tree on a mid-range GPU)

1. Start screen → **New project**, or drag a `.glb` onto the window.
2. The model appears in the Asset Viewport with an import report: triangles, materials,
   animations, warnings.
3. **Bake** with the default preset (Balanced, 8×8 views at 128 px). Progress shows in the status
   bar and can be cancelled.
4. The viewport switches to **Compare: split**. The user drags the camera around; the readouts
   show memory and the frame in use.
5. **Deliver → Godot project…** A folder picker opens once; the pack is written to
   `res://impostors/`. A message tells the user what to do in Godot (enable the addon once).

### J2 — Library bake (U3, U5)

Select 40 models in the content browser → **Bake selected**. The queue runs them in order. Each
failure is listed with its cause, and the other bakes continue. The finished assets export as a
single pack. The CLI equivalent is `imposter bake models/*.glb --preset balanced -o forest.zip --report report.json`.

### J3 — Check at scale (U2, U4)

Open the test level → drag the asset in → **Scatter** 5,000 copies → fly through with LOD tint on.
The stats panel shows instances per LOD level, draw calls and GPU time. The user adjusts the LOD
pixel thresholds, which are saved with the level and exported in `scene.json`.

### J4 — Engine round trip (U4)

Deliver to Flax: the pack and `scene.json` are written into the project's `Content/Impostors/`.
The Flax plugin imports the pack as Flax assets. **Import Scene** in Flax creates impostor actors
at the exported positions. Rebaking and delivering again updates the same assets: IDs are stable,
so references in Flax scenes survive.

## 6. Functional requirements (summary; detail lives in the architecture and integration docs)

| Area | Requirement | Priority |
|---|---|---|
| Import | glTF/GLB, external files only from the model's own folder; budgets checked before allocation; clear errors | Must |
| Bake | Matches format 1.2 and the capture convention exactly; packs open in the TypeScript core reader and in all runtimes | Must |
| Bake | Cancel at any time, leaving no partial files; per-asset errors | Must |
| Compare | Mesh / impostor / split / difference; buffer views (albedo, normal, depth, ORM, position) | Must |
| Level | Place, transform gizmo, scatter, LOD tint, stats, play animations | Must |
| Project | Save/open, autosave, crash recovery of unsaved changes | Must |
| Undo | Every document edit undoable; gestures (drags) form one step | Must |
| Delivery | Three.js, Flax, Godot targets; write only inside granted folders; overwrite only files ImposterEngine wrote (tracked by a manifest) | Must |
| CLI | Same core as the editor; deterministic output for the same input and settings on the same GPU/driver | Must |
| Engines | Each plugin passes the conformance suite (vectors + render cases) on its engine | Must |
| UX | Default flow simple; expert controls under Advanced; unsupported options disabled with a reason | Must |
| Accessibility | Keyboard navigation of panels and menus, scalable UI (100–200 %), high-contrast theme | Should |
| Import (later) | FBX/OBJ via a converter, open the TypeScript editor's project files | Could |

## 7. Quality bar and success measures (targets to verify, not claims)

| Measure | Target |
|---|---|
| Cold start to the start screen | < 1.5 s on an SSD |
| Balanced bake, 50k-triangle static model, RTX 3060-class GPU | < 5 s |
| Editor viewport with 10,000 scattered impostors, same GPU | ≥ 60 fps at 1080p |
| Crash-free sessions in beta | ≥ 99.5 % |
| Conformance | 100 % of vectors; render cases within the suite's tolerances on every engine target |
| Pack interchange | Every pack the C++ baker writes is accepted by `packages/core` `readPack`, and the reverse |

## 8. Principles

1. **The format is the contract.** The editor, the CLI and every plugin read and write the same
   specification; versions change only with migrations and fixtures.
2. **Show the truth.** Real memory figures, real errors, real status. No feature label without a
   test behind it.
3. **Local-first and least privilege.** No network access. Files are reached through OS pickers
   and folders the user granted.
4. **Engine-native plugins.** Each engine gets a plugin written the way that engine expects,
   rather than a lowest-common-denominator layer.
5. **Original work.** Flax Engine is a reference for what kind of tool this is: a docked,
   engine-style editor. Its code, icons, layout assets and text are not used.

## 9. Future engines (design constraints taken now)

- **Unity** (URP/HDRP, C# package with HLSL): the coordinate conversion `(x, y, −z)` and the
  mirrored winding are already specified in the shading reference §1.
- **Unreal Engine** (C++ plugin, material with Pixel Depth Offset, instanced static meshes):
  `100·(x, z, y)`, centimetres.
- What we require now so these stay possible: no engine-specific data in the pack; the adapter
  contract (integrations doc §1) stays engine-neutral; delivery targets are plugins inside
  `ie::targets`, not special cases.

## 10. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Flax per-instance data and depth output may not suit impostor shading | Flax quality or performance below the other engines | Spike F0 before committing to an approach (integrations doc §4.6) |
| Godot texture import may alter numeric data (VRAM compression, sRGB detection, mips) | Wrong depth or normals | The addon builds textures itself from decoded bytes; never through Godot's image importer |
| C++ and TypeScript bakers drift apart | Packs differ by producer | Cross-producer tests in CI; the conformance suite is the referee |
| Dawn build size and complexity | Slow CI, large binaries | Dawn pinned via vcpkg with binary caching; wgpu-native as a drop-in fallback (same `webgpu.h`) |
| No GPU on this development machine | Rendering tests cannot run locally | GPU CI runners or the owner's machine; blocked tests are reported as blocked |
| Engine version churn (Godot 4.x minors, Flax releases) | Plugins break | Pin a minimum version per release; test matrix of two versions per engine |
