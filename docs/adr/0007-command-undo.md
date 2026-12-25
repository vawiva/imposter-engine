# ADR-0007 — Command objects with gesture merging for undo

**Context.** The TypeScript editor uses whole-level snapshots, which is simple but costs memory
when levels and projects are large. In C++ we can afford precise commands.

**Decision.** Every document change is a `Command` with `apply`, `revert` and `merge`. A gesture
(a gizmo drag or field scrub) opens a merge window that closes when the gesture ends, giving one
undo step. Commands that change nothing are dropped. Bake results are not undoable: they are
derived data, cached by hash.

**Alternatives.** Snapshots (simple, memory-heavy); persistent/immutable data structures (elegant,
but they shape all code around them).

**Consequences.** Each command needs a test that `revert(apply(x)) == x`, enforced by a generic
property test over all registered command types.
