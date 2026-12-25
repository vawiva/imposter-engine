# ADR-0006 — No network in v1; least-privilege file access

**Context.** Users' models are often unreleased game assets. The project rules say: local-first,
never send models or archives to external services, no arbitrary filesystem access.

**Decision.** v1 links no networking code: no telemetry, update checks or online help. Files are
reached through OS dialogs, the project folder and per-target folders the user grants. Every write
is checked against these roots, and delivery overwrites only files recorded in the ledger.

**Alternatives.** An opt-in update check (possible later, behind a setting, with a design review);
a live-link socket to engines (later, localhost-only with a token, separate review).

**Consequences.** Updates are manual in v1. Help ships as local HTML in the installer.
