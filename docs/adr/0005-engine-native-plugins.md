# ADR-0005 — Engine-native plugins sharing `ie::format`

**Context.** Each engine has its own plugin model: Flax uses plugin projects with C++ modules and
C#/C++ editor plugins; Godot uses GDExtension or GDScript addons; Three.js uses an npm package.

**Decision.** Write each plugin the way its engine expects. The native plugins (Flax, Godot, later
Unreal) compile the shared `ie::base` + `ie::format` from source, so there is one validator and one
codec path. Three.js keeps `packages/core` (the TypeScript reference).

**Alternatives.** A GDScript-only Godot addon (easier distribution, but a second validator and
slower imports); a shared C ABI DLL loaded by all engines (an ABI and packaging burden on every
platform, with little gain over source inclusion).

**Consequences.** The native plugins need per-platform binaries (GDExtension libraries, Flax module
builds). `ie::format` must stay dependency-light and portable.
