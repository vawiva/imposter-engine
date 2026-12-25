find_package(ZLIB REQUIRED)
find_package(WebP CONFIG REQUIRED)

add_library(ie_format STATIC src/json.cpp src/zip.cpp src/png.cpp src/webp.cpp src/manifest.cpp src/pack.cpp)
add_library(ie::format ALIAS ie_format)
target_include_directories(ie_format PUBLIC include)
target_link_libraries(ie_format PUBLIC ie::base PRIVATE ZLIB::ZLIB WebP::webp WebP::webpdecoder)
ie_warnings(ie_format)
