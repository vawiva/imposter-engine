/* stb_image and cgltf implementations (third-party, compiled without our warning flags).
   Only PNG and JPEG decoding is enabled; no stdio, no HDR, no other formats. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 16384
#include <stb_image.h>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
