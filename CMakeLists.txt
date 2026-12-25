cmake_minimum_required(VERSION 3.28)
project(ImposterEngine VERSION 0.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Impostor Studio repository root: format spec, conformance suite, schemas, fixtures, packages/core
# (AGENTS.md §2). Defaults to the parent folder; override with the IE_REPO_ROOT environment variable.
if(DEFINED ENV{IE_REPO_ROOT})
  set(ieRepoRootDefault "$ENV{IE_REPO_ROOT}")
else()
  set(ieRepoRootDefault "${CMAKE_SOURCE_DIR}/..")
endif()
set(IE_REPO_ROOT "${ieRepoRootDefault}" CACHE PATH "Impostor Studio repository root")
if(NOT EXISTS "${IE_REPO_ROOT}/docs/03-Asset-Format.md" OR NOT EXISTS "${IE_REPO_ROOT}/conformance/vectors.json")
  message(WARNING "IE_REPO_ROOT='${IE_REPO_ROOT}' does not contain docs/03-Asset-Format.md and conformance/. "
                  "Format and conformance tests need it: set the IE_REPO_ROOT environment variable.")
endif()

find_package(Dawn CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)

# Warnings as errors for our own targets only (AGENTS.md §5).
function(ie_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
  endif()
endfunction()

# Dawn's D3D12 backend loads DXC at runtime (not an import), so vcpkg's app-local copy misses it.
if(WIN32)
  file(COPY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/dxcompiler.dll"
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/dxil.dll"
       DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
endif()

if(NOT MSVC)
  # Float32 dither and double math must match the reference op by op (no fused multiply-add).
  add_compile_options(-ffp-contract=off)
endif()

option(IE_FUZZ "Build only the libFuzzer targets (ASan + coverage on all our code)" OFF)
if(IE_FUZZ)
  if(MSVC)
    add_compile_options(/fsanitize=address /fsanitize=fuzzer /Zi)
  else()
    add_compile_options(-fsanitize=address,fuzzer-no-link -g)
    add_link_options(-fsanitize=address,fuzzer)
  endif()
  add_subdirectory(source/base)
  add_subdirectory(source/format)
  add_subdirectory(tests/fuzz)
  return()
endif()

enable_testing()
add_subdirectory(source/base)
add_subdirectory(source/format)
add_subdirectory(source/sceneio)
add_subdirectory(source/rhi)
add_subdirectory(source/render)
add_subdirectory(source/bake)
add_subdirectory(source/doc)
add_subdirectory(source/cli)
add_subdirectory(source/editor)
add_subdirectory(tests)
