# 03 — Engine integrations

Every engine gets a plugin written in that engine's own way. All of them follow one **adapter
contract** and prove it with the same conformance suite.

## 1. Adapter contract (all engines, now and later)

An integration is complete when it does all of the following:

| # | Capability | Specification |
|---|---|---|
| A1 | **Read** `impostors.zip` 1.0–1.2 with the full validation sequence; reject anything else with a clear error | format §1–§9 |
| A2 | **Create textures** without changing bytes: albedo and emissive sRGB, normal/depth/ORM linear; no lossy or VRAM compression; mips only within `mipLimit`; repack into one array layer per pose | shading §2 |
| A3 | **Render** the impostor: frame selection (single and three frames), proxy quad/strips, depth trace, depth output, lighting through the engine's own lighting | shading §4–§6 |
| A4 | **Shadows**: cast and receive with the engine's shadow system | shading §7 |
| A5 | **LOD**: full mesh → simplified mesh → advanced impostor → lightweight impostor → culled, with hysteresis and dithered transitions | shading §8 |
| A6 | **Animation**: clip playback, phase, rate, cross-fade | shading §9 |
| A7 | **Batching**: thousands of instances of one asset in few draw calls | engine-specific |
| A8 | **Debug views**: albedo, normal, position, ORM, unlit | shading §10 |
| A9 | **Scene import**: `scene.json` (impostor-studio-scene 1.0.0) → engine objects | apps/editor/README.md |
| A10 | **Conformance**: vectors within tolerance; render cases within the suite's image tolerances | conformance/README.md |
| A11 | **Stable identity**: re-importing a pack with the same asset IDs updates assets in place, so existing scene references survive | format §7 |
| A12 | **Coordinates**: convert pack space ↔ engine space only at the boundary | shading §1 table |

Shared C++ code: the Flax and Godot plugins compile `ie::base` and `ie::format` from source (a
git subtree or a copied, version-stamped snapshot in the plugin's distribution). That gives one
validator, one set of codecs and one migration path for every native engine. Three.js keeps its
TypeScript implementation (`packages/core`), which is the reference the C++ code is tested
against.

## 2. Delivery targets inside the editor (`ie::targets`)

```cpp
class DeliveryTarget {
public:
  virtual TargetKind kind() const = 0;                       // ThreeJs, Flax, Godot, (Unity, Unreal later)
  virtual Result<TargetProbe> probe(const Path& root) = 0;   // recognises a project; reads engine version
  virtual DeliveryPlan plan(const Project&, const Selection&) = 0;  // files to write, conflicts
  virtual Result<DeliveryReport> deliver(const DeliveryPlan&, Ledger&) = 0;
};
```

| Target | Recognised by | Writes to (default; user can change) | Codec default |
|---|---|---|---|
| Three.js | `package.json` with `three` dependency | `public/impostors/<pack>.zip` + `scene.json` + `README-impostors.md` | lossless WebP |
| Flax | `*.flaxproj` | `Content/Impostors/<pack>/` (the zip and scene.json, imported by the plugin) | lossless WebP |
| Godot | `project.godot` | `res://impostors/<pack>/` (`<pack>.impostors.zip`, `scene.json`) | lossless WebP |

`probe` also checks whether the engine plugin is installed and at which version. If it is
missing or too old, the Targets panel says so and offers to open the plugin's install
instructions. The editor never installs into an engine project unasked.

## 3. Three.js

**Status: the runtime exists.** `@impostor-studio/runtime` with `/webgl` and `/webgpu` entry points
(packages/runtime) already implements A1–A12, and the TypeScript conformance tests pass on
software rendering (docs/TEST-REPORT.md).

ImposterEngine work:
- The Three.js delivery target (writes the pack, `scene.json`, and a README with loader code
  matching the runtime's API in `contracts/runtime-api.ts`).
- An `examples/` template (Vite, both renderers) that loads a delivered folder.
- Nothing in the runtime changes for ImposterEngine. A C++-baked pack must already load; the
  cross-producer tests (architecture §12) prove it.

## 4. Flax Engine

### 4.1 Packaging

A **Flax plugin project** (`integrations/flax/ImposterEngine/`, with its own `.flaxproj`) that game
projects reference, as Flax's plugin manual describes. Two parts:

| Part | Language | Loaded | Contents |
|---|---|---|---|
| Runtime module `ImposterEngine` | C++ (`.Build.cs` module, `API_CLASS` scripting types) | Game and editor | Pack data asset, `ImpostorActor`, `ImpostorScatter`, LOD manager, animation clock, material/shader |
| Editor module `ImposterEngine.Editor` | C# (EditorPlugin; can call C++ through Flax's scripting bindings) | Editor only | Importer for `.impostors.zip`, content proxy and thumbnail, actor inspector, *Import Scene* menu for `scene.json` |

The game plugin (a `GamePlugin` subclass) registers runtime services. The editor plugin's
`GamePluginType` points at it, as Flax requires when a plugin has both parts.

### 4.2 Import

The pack is validated with `ie::format`, then converted into Flax assets:
- one texture asset per map, created through the engine API from decoded RGBA8 (format
  `R8G8B8A8_UNorm_sRGB` for albedo/emissive, `R8G8B8A8_UNorm` for the rest), uncompressed, with
  mips off or limited to `mipLimit`, and **array layers per pose** (spike S-F2 confirms texture
  arrays as an importable asset type; fallback: one 2D texture per pose with an atlas index);
- an `ImpostorPack` JSON asset holding the manifest fields the runtime needs and references to
  the textures;
- optional simplified near meshes as Flax `Model` assets with an LOD chain.

Assets get deterministic IDs derived from `(pack identity, asset id, map)` (Flax uses GUIDs), so a
re-import updates them in place (A11).

### 4.3 Rendering approach (decided in spike S-F1)

| Option | How | For | Against |
|---|---|---|---|
| **A. Material graph + custom code** | A Flax Surface material (masked) with Custom Code nodes holding HLSL from the shading reference; billboard via world-position offset | Flax lighting, shadows and GI for free; designers can tweak | Per-instance data and depth output are limited by what the material system exposes |
| **B. Custom C++ draw** | The runtime module issues its own instanced draws into Flax's GBuffer and shadow passes with an HLSL `.shader` | Full control: per-instance buffers, depth output, 28-float instance data | Deeper coupling to Flax render internals; more code to keep up with Flax releases |

The current plan is **A for single actors and B for scatter**, if S-F1 shows A can do depth
offset and three-frame blending. Otherwise B for both. This is the largest technical risk in
the project (product design §10).

### 4.4 Runtime objects

- `ImpostorActor`: one instance; properties pack/asset, clip, speed, phase, tint, LOD overrides,
  near model; draws through option A or B.
- `ImpostorScatter`: many instances of one asset in a GPU buffer, culled per chunk on the CPU,
  LOD per instance in the shader. Option: a converter from Flax `Foliage` instances.
- `ImpostorSettings` (project settings asset): LOD pixel thresholds, hysteresis, transition time,
  below-horizon policy.

### 4.5 Coordinates

Flax is left-handed, Y-up, and uses centimetres by default. The conversion is specified once in
the importer (`(x, y, −z)`, ×100 for metres → cm, quaternion `(−qx, −qy, qz, qw)`, swapped
winding), and is applied to cameras and instances in the shader exactly as in the Unity row of
shading §1. Spike S-F3 verifies it against render case 1.

### 4.6 Flax spikes (phase 0)

| Spike | Question | Exit |
|---|---|---|
| S-F1 | Can a Flax material output per-pixel depth and blend three frames with our data? | One render case matches its reference within tolerance with option A, or option B is chosen |
| S-F2 | Texture arrays as importable assets from C#/C++ with exact bytes | Round-trip read-back equals the source bytes |
| S-F3 | Coordinate and unit conversion | Debug `position` view matches the reference |
| S-F4 | Headless/automated rendering for CI | A documented way to render cases in CI, or "blocked; manual on GPU machine" |

Flax version: pinned to the current stable at phase 0 (to be checked on flaxengine.com; not yet
looked up). Licensing: plugins built against Flax follow the Flax EULA; our plugin code stays
under the project license and contains no Flax source.

## 5. Godot 4

### 5.1 Packaging

An addon at `integrations/godot/addons/imposter_engine/`:

| Part | Tech | Contents |
|---|---|---|
| GDExtension `imposter_engine` | C++ via godot-cpp (pinned to the minimum supported Godot), compiled per platform | `ImpostorPack` (Resource), `ImpostorImporter` (EditorImportPlugin), `ImpostorInstance3D`, `ImpostorScatter3D`, LOD/animation server; links `ie::format` |
| Shaders | `.gdshader` (Godot shading language) | `impostor.gdshader` (all levels), `impostor_shadow.gdshader` variant, debug views |
| Editor glue | `plugin.cfg` + a small GDScript EditorPlugin | Registers the importer, *Import ImposterEngine scene* menu, inspector previews |

Target: Godot **4.6** stable (4.7 is in development at the time of writing). Renderers: Forward+
and Mobile must pass conformance. Compatibility (OpenGL ES 3) is best effort, tested and labelled.

### 5.2 Import

- `ImpostorImporter` recognises `*.impostors.zip`, validates it with `ie::format` and writes an
  `ImpostorPack` resource to `.godot/imported/`, as EditorImportPlugin is meant to.
- Textures are built in code: decoded RGBA8 → `Image` (FORMAT_RGBA8) → `Texture2DArray` per map.
  This **never** goes through Godot's PNG/WebP texture importer, which could VRAM-compress the
  data, detect it as sRGB or generate mips that bleed. sRGB is applied in the shader with
  `source_color` on albedo/emissive only. Depth uses `filter_nearest` and `texelFetch`.
- Re-import keeps the resource UID, so scenes that use it keep working (A11).

### 5.3 Rendering

- `impostor.gdshader` is a `spatial` shader: the vertex stage builds the camera-facing proxy (quad
  or strips) in pack space and converts it with `MODEL_MATRIX`; the fragment stage does the
  surface lookup, the depth trace and writes `ALBEDO`, `NORMAL`, `ROUGHNESS`, `METALLIC`, `AO`,
  `EMISSION`, `ALPHA` + `ALPHA_SCISSOR_THRESHOLD` and `DEPTH`, so Godot's own lights, shadows, fog
  and GI apply.
- Godot is right-handed and +Y up, like the pack: identity conversion (shading §1).
- Writing `DEPTH` disables early-Z for these pixels. The lightweight level skips the depth write
  for speed, as in the reference runtime.

### 5.4 Runtime objects and batching

- `ImpostorInstance3D` (a GeometryInstance3D): one instance. LOD hand-off to a near
  `MeshInstance3D` uses Godot's **visibility ranges** with dithered fade mode where that is
  enough, and the shared LOD code otherwise.
- `ImpostorScatter3D`: a `MultiMesh` of proxies. MultiMesh offers one `vec4` of custom data per
  instance (`INSTANCE_CUSTOM`), which is not enough for the animation fields, so per-instance
  animation and fade data go into a small data texture indexed by `INSTANCE_ID`. Chunks of
  instances keep culling efficient.
- Animation time comes from a global shader uniform set once per frame (GPU-time animation, as in
  the reference runtime).

### 5.5 Alternative considered: GDScript-only addon

GDScript + `ZIPReader` + `Image.load_webp_from_buffer` + `HashingContext` would need no native
binaries, which makes distribution through the Asset Library easier. It was rejected for v1
because it means a second validator implementation, slower imports of large packs and harder
budget enforcement (ADR-0005). It can be revisited if per-platform binaries become a burden.

### 5.6 Godot spikes (phase 0)

| Spike | Question | Exit |
|---|---|---|
| S-G1 | Advanced level in `.gdshader`, `DEPTH` write, `texelFetch` on `sampler2DArray` | Render case 1 within tolerance on Forward+ |
| S-G2 | Data texture for per-instance animation in MultiMesh | 10k animated instances with correct phases |
| S-G3 | Automated rendering for CI (`--headless` cannot render; use a display server under Xvfb on a GPU runner) | Script renders all cases to PNG |

## 6. Conformance harness per engine

Each integration ships a test project (`integrations/<engine>/conformance/`) that:
1. reads `conformance/cases.json`,
2. renders every case's debug view at the given camera into an RGBA8 target,
3. writes PNGs and a JSON result,
4. which `tests/compare_conformance` (shared, in C++) scores against `references/` with the
   suite's tolerances.

Vectors: each plugin's shader functions are evaluated by a probe shader writing to a float
texture, as `tests/e2e/conformance.spec.ts` does for three.js.

## 7. Later: Unity and Unreal (no work now)

| Engine | Shape | Key risks noted now |
|---|---|---|
| Unity 6 | UPM package: C# importer (ScriptedImporter for `.impostors.zip`), HLSL + Shader Graph custom function, URP first then HDRP, `Graphics.RenderMeshInstanced` / GPU instancing | Mirrored coordinates (shading §1); SRP differences |
| Unreal 5 | C++ plugin: UFactory importer, material with custom HLSL node + Pixel Depth Offset, Instanced Static Mesh / HISM scatter | Centimetres + Z-up; material domain limits; interplay with Nanite and virtual shadow maps |

Both reuse the adapter contract unchanged; Unreal can link `ie::format` directly.
