# ADR-0001 — C++20, CMake presets, vcpkg

**Context.** The owner wants a native C++ editor. The code must build on Windows, Linux and
macOS, and parts of it (`ie::format`) must compile inside the Flax and Godot plugin builds.

**Decision.** C++20 (no modules yet; compiler support is uneven). CMake ≥ 3.28 with presets.
Dependencies through a pinned vcpkg manifest baseline. `Result<T, Error>` instead of exceptions
across module boundaries.

**Alternatives.** Rust (good safety, but the owner asked for C++, and Flax/Godot plugins are
C++); Premake or Meson (smaller ecosystems; CMake is what godot-cpp and most dependencies support);
Conan (fine, but vcpkg has the ports we need with less setup).

**Consequences.** `ie::format` avoids exceptions and RTTI so it fits engine builds (Flax's build
tool and SCons for godot-cpp compile it from source).
