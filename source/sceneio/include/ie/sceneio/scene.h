#pragma once
// glTF 2.0 import into an engine-neutral model, and pose evaluation into asset-local triangles for
// baking (architecture §2, ie::sceneio). Material and skinning semantics follow three.js GLTFLoader
// r187 as used by the TypeScript baker (packages/baker), so both bakers see the same inputs:
// alpha MASK/BLEND handling, derivative-tangent normal maps (normalScale.y flipped when the
// primitive has no tangents), scale-then-rotate UV transforms, identity bind matrices and
// normalized skin weights, smooth normals generated when missing and after skinning. Morph targets
// are not applied (the reference baker does not apply them either); a warning says so.
//
// Untrusted input: the file and its external URIs (only inside the model's folder) are read with
// size budgets checked before allocation; images are size-checked before decoding.
// Import is pure apart from reading files; models are immutable values, safe to share across threads.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "ie/base/math.h"
#include "ie/base/result.h"

namespace ie::sceneio {

using base::Mat4;
using base::Quat;
using base::Result;
using base::Vec3;

enum class Wrap { Repeat, Clamp, Mirror };

/// A decoded texture (RGBA8, rows top-down as stored in the image) with its sampler.
struct Texture {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> rgba;
  Wrap wrapS = Wrap::Repeat, wrapT = Wrap::Repeat;
  bool magLinear = true;
  bool minLinear = true;
  bool mipmaps = true;  ///< minification uses mipmaps (three generates them unless min filter is NEAREST/LINEAR)
};

/// Texture use in a material: which texture, UV set (0 or 1), and the 2×3 UV transform (rows).
struct TextureRef {
  int texture = -1;
  int texCoord = 0;
  std::array<float, 6> uv{1, 0, 0, 0, 1, 0};
  bool valid() const { return texture >= 0; }
};

enum class AlphaMode { Opaque, Mask, Blend };

struct Material {
  std::string name;
  std::array<float, 4> baseColor{1, 1, 1, 1};  ///< linear RGB + opacity
  TextureRef baseColorTexture;                 ///< sRGB
  AlphaMode alphaMode = AlphaMode::Opaque;
  float alphaCutoff = 0.5f;
  bool doubleSided = false;
  bool unlit = false;  ///< KHR_materials_unlit: roughness 1, metalness 0, no normal/AO/emissive
  float metallic = 1, roughness = 1;
  TextureRef metallicRoughnessTexture;  ///< G = roughness, B = metalness
  TextureRef normalTexture;
  float normalScale = 1;
  TextureRef occlusionTexture;  ///< R
  float occlusionStrength = 1;
  std::array<float, 3> emissive{0, 0, 0};  ///< linear
  float emissiveStrength = 1;
  TextureRef emissiveTexture;  ///< sRGB
};

/// Triangle list (strips and fans are converted on import).
struct Primitive {
  std::vector<float> positions;  ///< xyz
  std::vector<float> normals;    ///< xyz, empty when the file has none (generated at pose time)
  std::vector<float> uv0, uv1;   ///< uv, empty when absent
  std::vector<float> colors;     ///< rgba linear, empty when absent
  std::vector<uint16_t> joints;  ///< 4 per vertex, empty unless skinned
  std::vector<float> weights;    ///< 4 per vertex
  std::vector<uint32_t> indices;
  int material = -1;  ///< -1 = glTF default material
  bool hasTangents = false;
  bool hasMorphTargets = false;
  size_t vertexCount() const { return positions.size() / 3; }
};

struct Mesh {
  std::string name;
  std::vector<Primitive> primitives;
};

struct Node {
  std::string name;
  Vec3 translation{0, 0, 0};
  Quat rotation{0, 0, 0, 1};
  Vec3 scale{1, 1, 1};
  std::optional<Mat4> matrix;  ///< when the file gives a matrix instead of TRS
  std::vector<int> children;
  int mesh = -1, skin = -1;
};

struct Skin {
  std::vector<int> joints;
  std::vector<Mat4> inverseBind;
};

enum class Interpolation { Linear, Step, CubicSpline };
enum class AnimPath { Translation, Rotation, Scale, Weights };

struct Channel {
  int node = -1;
  AnimPath path = AnimPath::Translation;
  Interpolation interpolation = Interpolation::Linear;
  std::vector<float> times;
  std::vector<float> values;  ///< components per key (×3 for cubic splines: in-tangent, value, out-tangent)
};

struct Animation {
  std::string name;  ///< the file's name or "animation_<index>" (three.js convention)
  std::vector<Channel> channels;
  double duration = 0;  ///< last key time over all channels
};

struct Model {
  std::vector<Node> nodes;
  std::vector<int> roots;  ///< nodes of the default scene
  std::vector<Mesh> meshes;
  std::vector<Material> materials;
  std::vector<Texture> textures;
  std::vector<Skin> skins;
  std::vector<Animation> animations;
  std::vector<std::string> warnings;  ///< features approximated or ignored, for the bake report
};

/// Import budgets, checked before allocation.
struct ImportLimits {
  uint64_t maxFileBytes = 512ull << 20;     ///< .glb/.gltf and each external file
  uint64_t maxTriangles = 10'000'000;
  uint32_t maxTextureSize = 8192;           ///< per side
  uint64_t maxTexturePixels = 256ull << 20;  ///< over all textures
};

/// Imports a .glb or .gltf file. External URIs must stay inside the file's folder.
Result<Model> importGltf(const std::filesystem::path& file, const ImportLimits& limits = {});

/// One primitive placed in asset space: positions and normals transformed by its node (skinned and
/// re-normaled when skinned). Normals are not renormalized (the shader normalizes).
struct PosedPrimitive {
  const Primitive* source = nullptr;
  std::vector<float> positions, normals;
  bool mirrored = false;  ///< negative determinant: front faces are clockwise
};

struct PosedScene {
  std::vector<PosedPrimitive> primitives;
  Vec3 min{}, max{};
  uint64_t triangles = 0;
};

/// Evaluates animation `clip` at `time` seconds (clip < 0: the rest pose) and flattens the model
/// into asset space. Fails when nothing visible remains or a vertex is not finite.
Result<PosedScene> poseModel(const Model& model, int clip, double time, const ImportLimits& limits = {});

/// Largest vertex distance from `center` (conservative bounding sphere), at least 1e-6.
double sphereRadius(const PosedScene& scene, const Vec3& center);

/// True when any material emits light (emissive texture or factor·strength > 1e-3).
bool hasEmissive(const Model& model);

}  // namespace ie::sceneio
