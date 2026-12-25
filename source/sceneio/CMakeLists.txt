find_path(IE_CGLTF_INCLUDE cgltf.h REQUIRED)
find_path(IE_STB_INCLUDE stb_image.h REQUIRED)

add_library(ie_sceneio STATIC src/gltf_import.cpp src/pose.cpp src/stb_image_impl.c)
add_library(ie::sceneio ALIAS ie_sceneio)
target_include_directories(ie_sceneio PUBLIC include PRIVATE ${IE_CGLTF_INCLUDE} ${IE_STB_INCLUDE})
target_link_libraries(ie_sceneio PUBLIC ie::base)
target_compile_features(ie_sceneio PUBLIC cxx_std_20)
# Warnings as errors for our sources only; the third-party implementation unit is compiled as is.
if(MSVC)
  target_compile_options(ie_sceneio PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /WX /permissive- /utf-8>)
else()
  target_compile_options(ie_sceneio PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Werror>)
endif()
