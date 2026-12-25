# Third-party notices

All versions are pinned by the vcpkg `builtin-baseline` in `vcpkg.json`
(`93b43bed9b476f9a4d0b49137cb3f419073f2dfe`).

| Component | Version | License | Upstream |
|---|---|---|---|
| Dawn (WebGPU) | 20261203.214319 | BSD-3-Clause AND Apache-2.0 AND (MIT OR NCSA) | https://dawn.googlesource.com/dawn |
| Abseil (Dawn dependency) | from baseline | Apache-2.0 | https://github.com/abseil/abseil-cpp |
| DirectX Shader Compiler (Dawn D3D12, Windows) | from baseline | NCSA / MIT | https://github.com/microsoft/DirectXShaderCompiler |
| SDL3 | 3.5.2 | zlib | https://libsdl.org |
| Dear ImGui (docking) | 1.93.1 | MIT | https://github.com/ocornut/imgui |
| zlib | 1.4 | Zlib | https://zlib.net |
| libwebp | 1.6.0 | BSD-3-Clause | https://chromium.googlesource.com/webm/libwebp |
| cgltf | 1.15 | MIT | https://github.com/jkuhlmann/cgltf |
| stb_image (stb) | 2026-08-02 | MIT or public domain | https://github.com/nothings/stb |
| doctest (tests only) | 2.5.3 | MIT | https://github.com/doctest/doctest |

The full license texts ship with each package under `vcpkg_installed/<triplet>/share/<port>/copyright`.
Release packaging (phase 6) copies them next to the binaries.
