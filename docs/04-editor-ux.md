# 04 — Editor UX

The look is our own, with conventions common to engine editors (docked panels, tabs, a
viewport in the middle). No icons, layouts, colours or text are taken from Flax or any other
editor.

## 1. Default layout

```
┌ File  Edit  Asset  Level  Bake  Deliver  View  Window  Help ─────────────── [project name •] ┐
├ [Save][Undo][Redo] │ [Move][Rotate][Scale][World/Local][Snap] │ [Bake ▶][Cancel] │ Target: Godot ▾ [Deliver] ┤
├──────────────┬─────────────────────────────────────────────┬──────────────────────┤
│ Outliner     │  Level  │  Asset Viewport                    │ Properties           │
│ (level tree) │  ─────────────────────────────────────────  │  Asset / Actor /     │
│              │   3D viewport (fly, gizmo, LOD tint,        │  Bake / Level / Target│
│              │   buffer view, stats overlay)               │                      │
│              │                                             │  ▸ Advanced (closed) │
├──────────────┴──────────────────────────────┬──────────────┴──────────────────────┤
│ Content  (folders · tiles with thumbnails · state badges)  │ Bake Queue │ Output │ Stats │
└ status: GPU name · backend · bake progress · memory estimate · selection ─────────────────────┘
```

- Every panel can be docked, tabbed, floated (as its own OS window, an ImGui multi-viewport
  feature) and closed. **Window → Reset layout** restores this layout. Layouts are saved per user,
  and named layouts can be added (for example "Baking" and "Level").
- UI scale follows the OS DPI, with a manual override from 100 to 200 %.

## 2. Panels

| Panel | Purpose | Key interactions |
|---|---|---|
| Start screen | Recent projects, New, Open, Open sample, short "how it works" | Drag a model or project onto it |
| Content | Models and baked assets in the project | Tiles with state (Not baked / Baking / Baked / Stale / Error); drag to Level; right-click Bake, Reveal, Rename, Remove from project |
| Asset Viewport | Inspect one asset | Modes Mesh · Impostor · Split (draggable divider) · Difference (heat map); buffer view; light direction; frame and LOD readouts |
| Level | Test the impostors in a scene | Fly camera (RMB + WASD), orbit (Alt + LMB), focus (F), gizmo, scatter brush (later), LOD tint, play animations |
| Outliner | Actors in the level | Search, multi-select, rename (F2), visibility, lock |
| Properties | Context editor for the selection | Asset: preset, memory estimate, preflight warnings, Advanced; Actor: transform, clip, LOD override; Level: sun, sky, LOD thresholds; Target: folder, codec, plugin status |
| Bake Queue | Running and pending bakes | Reorder, cancel, retry; errors with cause and fix |
| Output | Log | Filter by level, search, copy |
| Stats | Measured numbers only | GPU time, draw calls, instances per LOD level, VRAM by category, last bake time |
| Targets | Engine projects this project delivers to | Add (folder picker), probe result, plugin version, last delivery, revoke access |

## 3. Primary flow and the simple/advanced split

Default path: **Import → Bake → Compare → Deliver**. These four actions appear as the
first-run hints on the empty Asset Viewport and are always reachable from the tool bar.

Simple controls: preset (Lightweight / Balanced / High / Custom), projection (auto from
bounds), codec (from target), alpha cutoff.
Under **Advanced**: views per axis, frame size, gutter, proxy mode and strip count, depth filter,
near-mesh simplification ratios, animation sample counts, emissive.
Options the current GPU or target cannot use stay visible but disabled, with the reason as a
tooltip ("Emissive: the source model has no emissive textures").

## 4. Feedback rules

- Every long operation shows progress in the status bar and can be cancelled. The window stays
  responsive.
- Errors say what happened, why and what to do: "Texture `bark.png` not found next to the model.
  glTF external files must be in the model's folder."
- Memory estimates are computed with the same formula as the format (raw RGBA bytes per page),
  shown before baking.
- The title shows `•` when there are unsaved changes; closing asks to save.

## 5. Shortcuts (defaults; rebindable)

| Action | Key |
|---|---|
| Save / Save as | Ctrl+S / Ctrl+Shift+S |
| Undo / Redo | Ctrl+Z / Ctrl+Y (Ctrl+Shift+Z) |
| Import | Ctrl+I |
| Bake selected / Bake all stale | Ctrl+B / Ctrl+Shift+B |
| Deliver to current target | Ctrl+D |
| Move / Rotate / Scale | W / E / R |
| Focus selection | F |
| Duplicate / Delete | Ctrl+Shift+D / Delete |
| Command palette | Ctrl+P |
| Play / stop animations in Level | Space |

On macOS, Cmd replaces Ctrl.

## 6. Visual system

- Dark theme by default, plus light and high-contrast themes. Neutral greys with one accent
  colour; status colours (green, amber, red) are used only for state.
- One UI font at 13 px, with tabular figures for numbers; monospace for the log.
- A 16 px original icon set drawn for this project (SVG source rasterized into the font atlas).
- Spacing on a 4 px grid; panel headers 24 px; tool bar 32 px.
