# ADR-0004 — `impostors.zip` is the only interface between editor and engines

**Context.** Three engines now and two later. Coupling the editor to engine APIs would multiply
the work and make every engine release a risk for the editor.

**Decision.** The editor produces format 1.2 packs (plus `scene.json`). Engines consume them through
their plugins. No engine API is called from the editor, and no editor code runs in an engine.
Format changes follow the existing rules: new version, schema, migration, fixtures.

**Alternatives.** Engine-specific exports (for example writing `.tres` or `.flax` assets directly
from the editor): convenient, but they break whenever the engine's asset formats change, and they
duplicate work per engine.

**Consequences.** Plugins can be built before the C++ editor exists, using TypeScript-baked packs.
The conformance suite is the referee between all producers and consumers.
