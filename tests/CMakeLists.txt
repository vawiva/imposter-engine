find_package(doctest CONFIG REQUIRED)

add_executable(ie_hello_triangle gpu/hello_triangle.cpp)
target_link_libraries(ie_hello_triangle PRIVATE dawn::webgpu_dawn)
ie_warnings(ie_hello_triangle)
add_test(NAME gpu.hello_triangle COMMAND ie_hello_triangle)
# 77 = no GPU adapter: reported as skipped, which the test report records as "blocked".
set_tests_properties(gpu.hello_triangle PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

# Unit tests: ie::base against conformance/vectors.json, ie::format against packs and fixtures.
add_executable(ie_bake_parity unit/test_bake_parity.cpp)
target_link_libraries(ie_bake_parity PRIVATE ie::bake)
ie_warnings(ie_bake_parity)

add_executable(ie_unit_tests unit/main.cpp unit/test_vectors.cpp unit/test_format.cpp unit/test_sceneio.cpp unit/test_doc.cpp)
target_link_libraries(ie_unit_tests PRIVATE ie::format ie::sceneio ie::doc doctest::doctest)
target_compile_definitions(ie_unit_tests PRIVATE IE_REPO_ROOT="${IE_REPO_ROOT}")
ie_warnings(ie_unit_tests)
# CLI behaviour on a hostile input: rejected with exit code 1, never a crash.
add_test(NAME cli.rejects_non_pack COMMAND imposter validate ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt)
set_tests_properties(cli.rejects_non_pack PROPERTIES WILL_FAIL TRUE)

# Tests that read the Impostor Studio repository (vectors, packs, fixtures, packages/core) run only
# when IE_REPO_ROOT has it; otherwise they are reported as skipped ("blocked") with the reason.
if(NOT EXISTS ${IE_REPO_ROOT}/conformance/vectors.json OR NOT EXISTS ${IE_REPO_ROOT}/packages/core/src/index.ts)
  add_test(NAME unit COMMAND ie_unit_tests "--test-case-exclude=vectors:*,repo:*")
  add_test(NAME repo.blocked COMMAND ${CMAKE_COMMAND} -E echo "BLOCKED: IE_REPO_ROOT (${IE_REPO_ROOT}) has no conformance/ or packages/core")
  set_tests_properties(repo.blocked PROPERTIES SKIP_REGULAR_EXPRESSION "BLOCKED")
  return()
endif()
add_test(NAME unit COMMAND ie_unit_tests)

# Cross-producer: the C++ writer's packs must read in packages/core (Node) with identical maps.
set(crossDir ${CMAKE_BINARY_DIR}/cross)
set(crossPairs)
foreach(pack alpha-cutout animated hemi-strips sphere-quad)
  foreach(codec png webp-lossless)
    set(out ${crossDir}/${pack}.${codec}.zip)
    add_test(NAME cross.convert.${pack}.${codec}
             COMMAND imposter convert ${IE_REPO_ROOT}/conformance/packs/${pack}.zip ${out} --codec ${codec} --effort 0)
    set_tests_properties(cross.convert.${pack}.${codec} PROPERTIES FIXTURES_SETUP cross_packs)
    list(APPEND crossPairs ${IE_REPO_ROOT}/conformance/packs/${pack}.zip ${out})
  endforeach()
endforeach()
add_test(NAME cross.mkdir COMMAND ${CMAKE_COMMAND} -E make_directory ${crossDir})
set_tests_properties(cross.mkdir PROPERTIES FIXTURES_SETUP cross_dir)
foreach(pack alpha-cutout animated hemi-strips sphere-quad)
  set_tests_properties(cross.convert.${pack}.png cross.convert.${pack}.webp-lossless PROPERTIES FIXTURES_REQUIRED cross_dir)
endforeach()

find_program(IE_NODE node)
if(IE_NODE)
  add_test(NAME cross.core_reads
           COMMAND ${IE_NODE} --experimental-transform-types --no-warnings ${CMAKE_CURRENT_SOURCE_DIR}/cross/core_reads.mjs
                   ${IE_REPO_ROOT} ${crossPairs})
else()
  add_test(NAME cross.core_reads COMMAND ${CMAKE_COMMAND} -E echo "BLOCKED: Node.js not found; install Node 22+")
  set_tests_properties(cross.core_reads PROPERTIES SKIP_REGULAR_EXPRESSION "BLOCKED")
endif()
set_tests_properties(cross.core_reads PROPERTIES FIXTURES_REQUIRED cross_packs)

# Bake CPU post-processing: byte parity with packages/core on random captures.
if(IE_NODE)
  add_test(NAME bake.imageops_reference
           COMMAND ${IE_NODE} --experimental-transform-types --no-warnings ${CMAKE_CURRENT_SOURCE_DIR}/cross/imageops_ref.mjs
                   ${IE_REPO_ROOT} ${CMAKE_BINARY_DIR}/imageops)
  set_tests_properties(bake.imageops_reference PROPERTIES FIXTURES_SETUP imageops_ref)
  add_test(NAME bake.imageops_parity COMMAND ie_bake_parity ${CMAKE_BINARY_DIR}/imageops)
  set_tests_properties(bake.imageops_parity PROPERTIES FIXTURES_REQUIRED imageops_ref)
endif()

add_test(NAME cli.validate_fixture COMMAND imposter validate ${IE_REPO_ROOT}/fixtures/synthetic-impostors.zip)

# Bake (GPU): export the procedural test assets to .glb, bake the four conformance sources with the
# reference settings and compare map by map with conformance/packs (TypeScript bakes), then have
# packages/core read every C++ bake. Exit code 3 from `imposter bake` = no GPU, reported as skipped (blocked).
if(IE_NODE)
  set(fixtures ${CMAKE_BINARY_DIR}/fixtures)
  set(bakes ${CMAKE_BINARY_DIR}/bakes)
  add_test(NAME bake.export_fixtures
           COMMAND ${IE_NODE} --experimental-transform-types --no-warnings ${CMAKE_CURRENT_SOURCE_DIR}/cross/export_fixtures.mjs
                   ${IE_REPO_ROOT} ${fixtures})
  set_tests_properties(bake.export_fixtures PROPERTIES FIXTURES_SETUP glb_fixtures)
  add_test(NAME bake.mkdir COMMAND ${CMAKE_COMMAND} -E make_directory ${bakes})
  set_tests_properties(bake.mkdir PROPERTIES FIXTURES_SETUP bake_dir)
  set(refBakes
      "hemi-strips|l-shape|--grid 8 --frame 64 --gutter 4 --projection hemisphere --proxy strips --strips 8"
      "sphere-quad|material-sampler|--grid 8 --frame 64 --gutter 4 --projection sphere --proxy quad"
      "alpha-cutout|leaf-cross|--grid 6 --frame 64 --gutter 4 --projection hemisphere --proxy strips --strips 8"
      "animated|walker|--grid 4 --frame 64 --gutter 4 --projection hemisphere --proxy quad --clip all --fps 10 --max-samples 6")
  set(bakedPairs)
  foreach(spec IN LISTS refBakes)
    string(REPLACE "|" ";" parts "${spec}")
    list(GET parts 0 pack)
    list(GET parts 1 fixture)
    list(GET parts 2 opts)
    separate_arguments(opts)
    add_test(NAME bake.ref.${pack} COMMAND imposter bake ${fixtures}/${fixture}.glb ${bakes}/${pack}.zip ${opts}
                                           --report ${bakes}/${pack}.json)
    set_tests_properties(bake.ref.${pack} PROPERTIES FIXTURES_REQUIRED "glb_fixtures;bake_dir" FIXTURES_SETUP baked_${pack}
                                                     SKIP_RETURN_CODE 3 LABELS gpu)
    add_test(NAME bake.compare.${pack}
             COMMAND ${IE_NODE} --experimental-transform-types --no-warnings ${CMAKE_CURRENT_SOURCE_DIR}/cross/compare_packs.mjs
                     ${IE_REPO_ROOT} ${IE_REPO_ROOT}/conformance/packs/${pack}.zip ${bakes}/${pack}.zip)
    set_tests_properties(bake.compare.${pack} PROPERTIES FIXTURES_REQUIRED baked_${pack} LABELS gpu)
    list(APPEND bakedPairs ${bakes}/${pack}.zip ${bakes}/${pack}.zip)
  endforeach()
  # Every demo asset bakes, and packages/core reads the result (cross-producer, PNG and WebP).
  set(demoBakes)
  foreach(demo "Test mesh (asymmetric)" "Broadleaf tree" "Palm tree" "Rock" "Beach house" "Street lamp + bench")
    string(MAKE_C_IDENTIFIER "${demo}" id)
    string(TOLOWER "${id}" id)
    foreach(codec png webp-lossless)
      add_test(NAME bake.demo.${id}.${codec}
               COMMAND imposter bake "${fixtures}/demo-${demo}.glb" ${bakes}/demo-${id}.${codec}.zip --codec ${codec} --effort 0)
      set_tests_properties(bake.demo.${id}.${codec} PROPERTIES FIXTURES_REQUIRED "glb_fixtures;bake_dir" FIXTURES_SETUP baked_demos
                                                             SKIP_RETURN_CODE 3 LABELS gpu)
      list(APPEND demoBakes ${bakes}/demo-${id}.${codec}.zip ${bakes}/demo-${id}.${codec}.zip)
    endforeach()
  endforeach()
  add_test(NAME bake.core_reads
           COMMAND ${IE_NODE} --experimental-transform-types --no-warnings ${CMAKE_CURRENT_SOURCE_DIR}/cross/core_reads.mjs
                   ${IE_REPO_ROOT} ${bakedPairs} ${demoBakes})
  set_tests_properties(bake.core_reads PROPERTIES
                       FIXTURES_REQUIRED "baked_demos;baked_hemi-strips;baked_sphere-quad;baked_alpha-cutout;baked_animated" LABELS gpu)
endif()

# Render conformance (GPU): ie::render draws every conformance case from the reference packs, and
# again from the C++ bakes of the same sources (phase 2 gate), compared with the reference images.
add_executable(ie_render_conformance gpu/render_conformance.cpp)
target_link_libraries(ie_render_conformance PRIVATE ie::render)
target_compile_definitions(ie_render_conformance PRIVATE _USE_MATH_DEFINES)
ie_warnings(ie_render_conformance)
add_test(NAME render.conformance COMMAND ie_render_conformance ${IE_REPO_ROOT} ${CMAKE_SOURCE_DIR}/tests/artifacts/render)
set_tests_properties(render.conformance PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)
if(IE_NODE)
  add_test(NAME render.conformance_cpp_bakes
           COMMAND ie_render_conformance ${IE_REPO_ROOT} ${CMAKE_SOURCE_DIR}/tests/artifacts/render-cpp-bakes ${CMAKE_BINARY_DIR}/bakes)
  set_tests_properties(render.conformance_cpp_bakes PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu
                       FIXTURES_REQUIRED "baked_hemi-strips;baked_sphere-quad;baked_alpha-cutout;baked_animated")
endif()

# Editor gate (roadmap P3): scripted import -> bake -> compare -> save -> reopen identical, and no
# frame over 50 ms during the bake. Opens a real window; 77 = no display or GPU (skipped/blocked).
foreach(spec "helmet|${IE_REPO_ROOT}/apps/lab/public/models/DamagedHelmet/DamagedHelmet.glb"
             "fox|${IE_REPO_ROOT}/apps/lab/public/models/Fox/Fox.glb")
  string(REPLACE "|" ";" parts "${spec}")
  list(GET parts 0 name)
  list(GET parts 1 model)
  add_test(NAME editor.autotest.${name} COMMAND ImposterEngine --autotest ${model} ${CMAKE_BINARY_DIR}/autotest-${name})
  set_tests_properties(editor.autotest.${name} PROPERTIES SKIP_RETURN_CODE 77 LABELS "gpu;editor" RUN_SERIAL TRUE)
endforeach()
