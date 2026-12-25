# 05 — Roadmap

Phases end at **exit gates**: measurable checks that must pass, with results recorded in a test
report that names the GPU, driver and backend. The sizes are relative effort, not dates.

Engine plugins depend only on packs, so they can run in parallel with the editor work. Packs from
the existing TypeScript Studio and from `conformance/packs/` are enough to build them.

```
P0 Foundations & spikes ──► P1 ie::format ──► P2 Bake + CLI ──► P3 Editor shell ──► P5 Level + delivery ──► P6 Release
                                   │
                                   ├──► G  Godot addon   (needs P1)
                                   └──► F  Flax plugin   (needs P1)
```

| Phase | Size | Content | Exit gate |
|---|---|---|---|
| **P0** Foundations & spikes | M | Repo skeleton, CMake presets, vcpkg baseline, CI on Windows/Linux/macOS, Dawn hello-triangle headless, SDL3 + ImGui docking window; spikes S-F1…S-F4 and S-G1…S-G3 | CI green on 3 OSes; spike reports written with a decision for each question |
| **P1** `ie::format` | M | ZIP, strict JSON, manifest model, validation (§8), migrations, PNG/WebP exact codecs, writer, `imposter validate/info/convert` | All `conformance/vectors.json` checks; reads every pack in `conformance/packs` and `fixtures/`; its packs pass `packages/core` readPack; fuzzing 1 h per target without a crash |
| **G** Godot addon | L | GDExtension, importer, shader, instance, scatter, scene import, conformance project | Conformance vectors + all render cases on Forward+ and Mobile (GPU runner); 10k-instance scatter measured |
| **F** Flax plugin | L | Runtime module, editor plugin, chosen rendering option, scene import, conformance project | Same gate as G on the pinned Flax version |
| **P2** Bake + CLI | L | sceneio, rhi, bake pipeline, near meshes, animation, `imposter bake` with reports | Packs of all procedural test assets pass cross-producer checks; render cases drawn from C++-baked packs match references; bake times recorded |
| **P3** Editor shell | L | Docking shell, actions, content, asset viewport + compare, properties, bake queue, output, stats, project save/open, undo, autosave | Scripted UI test: import → bake → compare → save → reopen identical; no frame over 50 ms during a bake on the reference GPU |
| **P5** Level + delivery | M | Level viewport, gizmo, outliner, scatter, LOD tint, `ie::render` impostor renderer, targets (Three.js, Flax, Godot), ledger, scene.json | Delivered pack + scene renders in all three engines with matching debug views; ledger never overwrites user-changed files (test) |
| **P6** Release | M | Installers, signing (owner's certificates), crash handling, docs, samples | Clean-machine install tests on 3 OSes; offline check; release notes. **Publishing only with the owner's approval** |
| Later | — | Unity, Unreal, live link, FBX via converter, extension API, KTX2 format extension | Each with its own design review |

## Open questions for the owner

1. **Name:** the product name is *ImposterEngine*, while the format and the existing apps use
   *Impostor* (`impostors.zip`, Impostor Studio). Keep both spellings, or align them?
2. **Scope:** confirm that ImposterEngine is a dedicated impostor editor and not a general game
   engine (product design §1).
3. **Order:** with Godot and Flax developed in parallel after P1, which engine ships first if only
   one can?
4. **Minimum engine versions:** proposed Godot 4.6, and the Flax stable release current at P0.
5. **License** for the C++ editor and the plugins: same as the repository (MIT)?
6. **CI hardware:** GPU runners are needed for rendering gates. This development machine has no GPU
   access, so those gates are blocked here.
