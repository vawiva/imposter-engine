add_executable(ie_hello_triangle gpu/hello_triangle.cpp)
target_link_libraries(ie_hello_triangle PRIVATE dawn::webgpu_dawn)
ie_warnings(ie_hello_triangle)

add_test(NAME gpu.hello_triangle COMMAND ie_hello_triangle)
# 77 = no GPU adapter: reported as skipped, which the test report records as "blocked".
set_tests_properties(gpu.hello_triangle PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)
