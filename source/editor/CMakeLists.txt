add_executable(ImposterEngine WIN32 main.cpp app.cpp viewport.cpp bake_worker.cpp)
target_link_libraries(ImposterEngine PRIVATE imgui::imgui SDL3::SDL3 ie::bake ie::render ie::doc)
target_compile_definitions(ImposterEngine PRIVATE _USE_MATH_DEFINES)
ie_warnings(ImposterEngine)
if(WIN32)
  # SDL3 provides main(); the WIN32 subsystem still needs the console-less entry point.
  set_target_properties(ImposterEngine PROPERTIES LINK_FLAGS "/ENTRY:mainCRTStartup")
endif()
