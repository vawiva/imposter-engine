# Architecture decision records

One decision per file: context, decision, alternatives, consequences. Status is *Proposed* until
the owner accepts the design, and *Accepted* after phase 0 confirms it.

| ADR | Decision | Status |
|---|---|---|
| [0001](0001-cpp20-cmake.md) | C++20, CMake presets, vcpkg | Proposed |
| [0002](0002-ui-sdl3-imgui.md) | SDL3 + Dear ImGui (docking) for the editor UI | Proposed |
| [0003](0003-gpu-webgpu-dawn.md) | WebGPU native (Dawn) as the GPU layer, WGSL shaders | Proposed |
| [0004](0004-format-is-the-contract.md) | `impostors.zip` is the only interface between editor and engines | Proposed |
| [0005](0005-engine-native-plugins.md) | Engine-native plugins sharing `ie::format` | Proposed |
| [0006](0006-no-network-least-privilege.md) | No network in v1; file access only through pickers and granted folders | Proposed |
| [0007](0007-command-undo.md) | Command objects with gesture merging for undo | Proposed |
