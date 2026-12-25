# ImposterEngine

A native desktop editor, written in C++, for authoring octahedral impostors and delivering them
to game engines. Its workspace is engine-style: docked panels, a content browser, a test level,
a properties panel and a bake queue. Supported engines in v1: **Three.js**, **Flax Engine** and
**Godot 4**. Unity and Unreal Engine are later options, and nothing in this design blocks them.

> **Status: phase 3.** Working today, built and tested on Windows (D3D12): the editor
> (`ImposterEngine.exe`: docked Content, Properties, Viewport with mesh/impostor/compare views, Bake
> Queue, Output and Statistics panels; undo, project save/open, autosave, background bakes), the
> `imposter` CLI (`validate`, `info`, `convert`, `bake`), glTF import with skinning and animation,
> GPU baking that matches the TypeScript baker, an impostor renderer that passes the conformance
> suite, and `impostors.zip` read/write (PNG and lossless WebP). Not built yet: the test level,
> delivery to engines, the Flax and Godot plugins, installers. Results: [docs/TEST-REPORT.md](docs/TEST-REPORT.md).

ImposterEngine is a separate product line inside this repository. It shares exactly one thing
with the TypeScript Impostor Studio: the **`impostors.zip` format** (v1.2,
[docs/03-Asset-Format.md](../docs/03-Asset-Format.md)) together with the **shading reference and
conformance suite** ([docs/IMPOSTOR-SHADING.md](../docs/IMPOSTOR-SHADING.md),
[conformance/](../conformance/README.md)). It shares no code with the TypeScript apps, and
building it does not change them.

## Documents

Agents and contributors: start with [AGENTS.md](AGENTS.md) (rules, build machine setup, working loop).

| # | Document | What it answers |
|---|---|---|
| 1 | [Product design](docs/01-product-design.md) | Who it is for, what it does, the scope of v1, user journeys, requirements, success measures |
| 2 | [Architecture](docs/02-architecture.md) | Modules and layers, data flow, threading, GPU, project files, security, build, testing |
| 3 | [Engine integrations](docs/03-engine-integrations.md) | The adapter contract, and how the Three.js, Flax and Godot plugins work; notes for Unity and Unreal |
| 4 | [Editor UX](docs/04-editor-ux.md) | Window layout, panels, workflows, shortcuts, visual rules |
| 5 | [Roadmap](docs/05-roadmap.md) | Phases, exit gates, risks, open questions |
| — | [Decision records](docs/adr/) | One file per architecture decision, each with the alternatives considered |

## One-paragraph summary

You open ImposterEngine and import a glTF model. The editor bakes it on the GPU into an impostor
pack, then lets you compare the impostor against the real mesh in the same viewport and tune it.
To check it at scale, you place it in a test level. Finally you deliver it to a target: a
Three.js folder, a Flax project or a Godot project. In each engine, a plugin (the existing
`@impostor-studio/runtime` for Three.js; new Flax and Godot plugins) imports the pack and renders
it with the same algorithm, and the shared conformance suite proves that all of them agree.

## Planned tree (created phase by phase; see the roadmap)

```
imposter-engine/
  docs/                       this design
  CMakeLists.txt, CMakePresets.json, vcpkg.json
  source/
    base/                     ie::base     types, math, errors, logging, jobs, budgets, path sandbox
    format/                   ie::format   impostors.zip read/validate/migrate/write (no GPU)
    sceneio/                  ie::sceneio  glTF import
    rhi/                      ie::rhi      thin WebGPU (Dawn) layer
    bake/                     ie::bake     capture, encode, pack, LOD meshes, animation
    render/                   ie::render   reference impostor renderer, mesh renderer, debug views
    doc/                      ie::doc      project, level, commands/undo, serialization
    targets/                  ie::targets  delivery to Three.js / Flax / Godot folders
    editor/                   ImposterEngine executable (SDL3 + Dear ImGui docking)
    cli/                      imposter     headless command line (bake, validate, convert, deliver)
  integrations/
    threejs/                  pointer to packages/runtime + delivery template
    flax/                     Flax plugin project (C++ runtime module + editor plugin)
    godot/                    Godot 4 addon (GDExtension + shaders)
  tests/                      unit, cross-producer, render conformance, fuzz
  third_party/NOTICES.md
```
