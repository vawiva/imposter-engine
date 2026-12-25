add_executable(imposter main.cpp)
target_link_libraries(imposter PRIVATE ie::format)
ie_warnings(imposter)
