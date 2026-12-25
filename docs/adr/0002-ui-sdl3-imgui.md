# ADR-0002 — SDL3 + Dear ImGui (docking) for the editor UI

**Context.** An engine-style editor needs docking, tabs, floating panels, a fast 3D viewport and
many property editors. A small team must be able to build it.

**Decision.** SDL3 for windows, input and native file dialogs. Dear ImGui's docking branch with
multi-viewports for the UI, rendered through our WebGPU layer. ImGuizmo for the gizmo.

**Alternatives.**
- Qt 6: rich widgets and accessibility, but LGPL/commercial licensing, a large runtime, and the 3D
  viewport is harder to integrate with our own GPU layer.
- A custom retained-mode UI (as some engines build): full control, but months of work before the
  first panel.
- Web UI in a native shell (the TypeScript editor already exists): rejected, because the owner
  wants native C++.

**Consequences.** Fast to build and very fast at runtime. Weak points: screen-reader
accessibility and text input/IME. We plan keyboard navigation, scalable UI and a high-contrast
theme, and record the screen-reader gap honestly in the docs.
