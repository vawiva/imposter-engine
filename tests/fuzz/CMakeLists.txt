# Fuzz targets (preset win-msvc-fuzz / IE_FUZZ=ON). Run, for example:
#   build\win-msvc-fuzz\bin\fuzz_pack.exe tests\fuzz\corpus\pack %IE_REPO_ROOT%\conformance\packs -max_total_time=3600
set(targets pack json png webp)
set(index 1)
foreach(t IN LISTS targets)
  add_executable(fuzz_${t} fuzz_targets.cpp)
  target_compile_definitions(fuzz_${t} PRIVATE IE_FUZZ_TARGET=${index})
  target_link_libraries(fuzz_${t} PRIVATE ie::format)
  ie_warnings(fuzz_${t})
  math(EXPR index "${index} + 1")
endforeach()
