add_executable(ImposterEngine WIN32 main.cpp)
target_link_libraries(ImposterEngine PRIVATE imgui::imgui SDL3::SDL3 dawn::webgpu_dawn)
ie_warnings(ImposterEngine)
if(WIN32)
  # SDL3 provides main(); WIN32 subsystem still needs the console-less entry point.
  set_target_properties(ImposterEngine PROPERTIES LINK_FLAGS "/ENTRY:mainCRTStartup")
endif()
