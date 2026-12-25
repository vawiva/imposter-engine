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

add_executable(ie_unit_tests unit/main.cpp unit/test_vectors.cpp unit/test_format.cpp unit/test_sceneio.cpp)
target_link_libraries(ie_unit_tests PRIVATE ie::format ie::sceneio doctest::doctest)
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
