#include <cgltf.h>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>

#include "ie/sceneio/scene.h"

namespace ie::sceneio {
namespace {

namespace fs = std::filesystem;
using base::fail;

// File access for cgltf: only paths inside the model's folder, and only up to the size budget.
struct Sandbox {
  fs::path root;  // canonical folder of the model file
  uint64_t maxBytes = 0;
  std::string error;
};

fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string toUtf8(const fs::path& p) {
  const std::u8string u = p.u8string();
  return std::string(u.begin(), u.end());
}

bool insideRoot(const fs::path& root, const fs::path& p) {
  std::error_code ec;
  const fs::path canon = fs::weakly_canonical(p, ec);
  if (ec) return false;
  const auto rel = canon.lexically_relative(root);
  return !rel.empty() && *rel.begin() != "..";
}

Result<std::vector<uint8_t>> readSandboxed(Sandbox& sb, const fs::path& p) {
  if (!insideRoot(sb.root, p)) return fail("external file " + p.filename().string() + " is outside the model's folder");
  std::error_code ec;
  const uint64_t size = fs::file_size(p, ec);
  if (ec) return fail("cannot read " + p.filename().string() + ": " + ec.message());
  if (size > sb.maxBytes) return fail(p.filename().string() + " is larger than the " + std::to_string(sb.maxBytes >> 20) + " MiB limit");
  std::ifstream in(p, std::ios::binary);
  std::vector<uint8_t> data(size);
  if (!in.read(reinterpret_cast<char*>(data.data()), std::streamsize(size))) return fail("cannot read " + p.filename().string());
  return data;
}

cgltf_result sandboxRead(const cgltf_memory_options*, const cgltf_file_options* fo, const char* path, cgltf_size* size, void** data) {
  auto* sb = static_cast<Sandbox*>(fo->user_data);
  auto bytes = readSandboxed(*sb, fromUtf8(path));  // cgltf gives UTF-8 paths
  if (!bytes) {
    sb->error = bytes.error().message;
    return cgltf_result_file_not_found;
  }
  if (*size != 0 && *size > bytes->size()) {
    sb->error = std::string("external file is shorter than its declared size");
    return cgltf_result_data_too_short;
  }
  void* out = std::malloc(bytes->empty() ? 1 : bytes->size());
  if (!out) return cgltf_result_out_of_memory;
  std::memcpy(out, bytes->data(), bytes->size());
  *size = bytes->size();
  *data = out;
  return cgltf_result_success;
}

void sandboxRelease(const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); }

struct DataGuard {
  cgltf_data* d = nullptr;
  ~DataGuard() { cgltf_free(d); }
};

std::string resultText(cgltf_result r) {
  switch (r) {
    case cgltf_result_data_too_short: return "data too short";
    case cgltf_result_unknown_format: return "not a glTF or GLB file";
    case cgltf_result_invalid_json: return "invalid JSON";
    case cgltf_result_invalid_gltf: return "invalid glTF";
    case cgltf_result_out_of_memory: return "out of memory";
    case cgltf_result_legacy_gltf: return "glTF 1.0 is not supported";
    default: return "cannot read the file";
  }
}

Wrap wrapOf(cgltf_wrap_mode m) {
  if (m == cgltf_wrap_mode_clamp_to_edge) return Wrap::Clamp;
  if (m == cgltf_wrap_mode_mirrored_repeat) return Wrap::Mirror;
  return Wrap::Repeat;
}

// three.js Matrix3.setUvTransform(offset, repeat, rotation, center = 0), as GLTFLoader applies
// KHR_texture_transform (scale before rotation).
std::array<float, 6> uvTransform(const cgltf_texture_transform& t) {
  const double c = std::cos(t.rotation), s = std::sin(t.rotation);
  const double sx = t.scale[0], sy = t.scale[1];
  return {float(sx * c), float(sx * s), float(t.offset[0]), float(-sy * s), float(sy * c), float(t.offset[1])};
}

std::vector<float> unpack(const cgltf_accessor* a) {
  if (!a) return {};
  std::vector<float> out(cgltf_accessor_unpack_floats(a, nullptr, 0));
  cgltf_accessor_unpack_floats(a, out.data(), out.size());
  return out;
}

class Importer {
 public:
  Importer(const cgltf_data* d, Sandbox& sb, const ImportLimits& limits) : d_(d), sb_(sb), limits_(limits) {}

  Result<Model> run() {
    for (cgltf_size i = 0; i < d_->extensions_required_count; ++i) {
      const std::string ext = d_->extensions_required[i];
      static const std::set<std::string> supported = {"KHR_texture_transform", "KHR_materials_unlit", "KHR_materials_emissive_strength"};
      if (!supported.count(ext))
        return fail("the model requires the extension " + ext + ", which ImposterEngine cannot read (re-export it without " + ext + ")");
    }
    for (cgltf_size i = 0; i < d_->textures_count; ++i) {
      IE_TRY_ASSIGN(Texture t, texture(d_->textures[i]));
      m_.textures.push_back(std::move(t));
    }
    for (cgltf_size i = 0; i < d_->materials_count; ++i) m_.materials.push_back(material(d_->materials[i]));
    uint64_t triangles = 0;
    for (cgltf_size i = 0; i < d_->meshes_count; ++i) {
      IE_TRY_ASSIGN(Mesh mesh, this->mesh(d_->meshes[i]));
      for (const Primitive& p : mesh.primitives) triangles += p.indices.size() / 3;
      if (triangles > limits_.maxTriangles) return fail("the model has more than " + std::to_string(limits_.maxTriangles) + " triangles");
      m_.meshes.push_back(std::move(mesh));
    }
    for (cgltf_size i = 0; i < d_->nodes_count; ++i) m_.nodes.push_back(node(d_->nodes[i]));
    for (cgltf_size i = 0; i < d_->skins_count; ++i) m_.skins.push_back(skin(d_->skins[i]));
    for (cgltf_size i = 0; i < d_->animations_count; ++i) m_.animations.push_back(animation(d_->animations[i], i));
    if (const cgltf_scene* s = d_->scene ? d_->scene : (d_->scenes_count ? &d_->scenes[0] : nullptr)) {
      for (cgltf_size i = 0; i < s->nodes_count; ++i) m_.roots.push_back(int(s->nodes[i] - d_->nodes));
    } else {
      for (cgltf_size i = 0; i < d_->nodes_count; ++i)
        if (!d_->nodes[i].parent) m_.roots.push_back(int(i));
    }
    if (d_->cameras_count || d_->lights_count) warn("cameras and lights in the file are ignored");
    m_.warnings.assign(warnings_.begin(), warnings_.end());
    return std::move(m_);
  }

 private:
  void warn(const std::string& w) { warnings_.insert(w); }
  template <class T>
  int indexOf(const T* p, const T* base) const { return p ? int(p - base) : -1; }

  Result<std::vector<uint8_t>> imageBytes(const cgltf_image* img) {
    if (img->buffer_view) {
      const cgltf_buffer_view* bv = img->buffer_view;
      if (!bv->buffer->data || bv->offset + bv->size > bv->buffer->size) return fail("image data out of range");
      const auto* p = static_cast<const uint8_t*>(bv->buffer->data) + bv->offset;
      return std::vector<uint8_t>(p, p + bv->size);
    }
    if (!img->uri) return fail("image without data");
    const std::string uri = img->uri;
    if (uri.rfind("data:", 0) == 0) {
      const size_t comma = uri.find(',');
      if (comma == std::string::npos || uri.find(";base64") == std::string::npos) return fail("unsupported data URI for an image");
      const std::string b64 = uri.substr(comma + 1);
      size_t size = b64.size() / 4 * 3;
      if (!b64.empty() && b64.back() == '=') --size;
      if (b64.size() > 1 && b64[b64.size() - 2] == '=') --size;
      if (size > sb_.maxBytes) return fail("embedded image is larger than the file limit");
      cgltf_options o{};
      void* out = nullptr;
      if (cgltf_load_buffer_base64(&o, size, b64.c_str(), &out) != cgltf_result_success) return fail("invalid base64 image");
      std::vector<uint8_t> bytes(static_cast<uint8_t*>(out), static_cast<uint8_t*>(out) + size);
      std::free(out);
      return bytes;
    }
    std::string decoded = uri;
    decoded.resize(cgltf_decode_uri(decoded.data()));
    return readSandboxed(sb_, sb_.root / fromUtf8(decoded));
  }

  Result<Texture> texture(const cgltf_texture& t) {
    Texture out;
    if (const cgltf_sampler* s = t.sampler) {
      out.wrapS = wrapOf(s->wrap_s);
      out.wrapT = wrapOf(s->wrap_t);
      out.magLinear = s->mag_filter != cgltf_filter_type_nearest;
      const auto mf = s->min_filter;
      out.mipmaps = !(mf == cgltf_filter_type_nearest || mf == cgltf_filter_type_linear);
      out.minLinear = !(mf == cgltf_filter_type_nearest || mf == cgltf_filter_type_nearest_mipmap_nearest ||
                        mf == cgltf_filter_type_nearest_mipmap_linear);
    }
    const cgltf_image* img = t.image;
    if (!img) {
      warn(std::string("texture ") + (t.name ? t.name : "") + " has no PNG/JPEG image (KTX2/WebP textures are not supported); a white texture is used");
      out.width = out.height = 1;
      out.rgba = {255, 255, 255, 255};
      return out;
    }
    IE_TRY_ASSIGN(const std::vector<uint8_t> bytes, imageBytes(img));
    int w = 0, h = 0, comp = 0;
    if (bytes.size() > size_t(INT32_MAX) || !stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &comp))
      return fail("a texture is not a readable PNG or JPEG image");
    if (w <= 0 || h <= 0 || uint32_t(w) > limits_.maxTextureSize || uint32_t(h) > limits_.maxTextureSize)
      return fail("a texture is " + std::to_string(w) + "x" + std::to_string(h) + ", larger than the " + std::to_string(limits_.maxTextureSize) + " px limit");
    texturePixels_ += uint64_t(w) * uint64_t(h);
    if (texturePixels_ > limits_.maxTexturePixels) return fail("the textures exceed the total pixel budget");
    stbi_uc* px = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &comp, 4);
    if (!px) return fail(std::string("a texture could not be decoded: ") + stbi_failure_reason());
    out.width = uint32_t(w);
    out.height = uint32_t(h);
    out.rgba.assign(px, px + size_t(w) * size_t(h) * 4);
    stbi_image_free(px);
    return out;
  }

  TextureRef ref(const cgltf_texture_view& v) {
    TextureRef r;
    r.texture = indexOf(v.texture, d_->textures);
    r.texCoord = v.texcoord;
    if (v.has_transform) {
      r.uv = uvTransform(v.transform);
      if (v.transform.has_texcoord) r.texCoord = v.transform.texcoord;
    }
    if (r.texCoord > 1) {
      warn("a texture uses UV channel " + std::to_string(r.texCoord) + "; channels above 1 are not supported (uv0 used)");
      r.texCoord = 0;
    }
    return r;
  }

  Material material(const cgltf_material& s) {
    Material m;
    m.name = s.name ? s.name : "";
    const std::string label = m.name.empty() ? "material" : m.name;
    m.unlit = s.unlit;
    if (s.has_pbr_metallic_roughness) {
      const auto& p = s.pbr_metallic_roughness;
      std::copy(p.base_color_factor, p.base_color_factor + 4, m.baseColor.begin());
      m.baseColorTexture = ref(p.base_color_texture);
      m.metallic = p.metallic_factor;
      m.roughness = p.roughness_factor;
      m.metallicRoughnessTexture = ref(p.metallic_roughness_texture);
    }
    m.alphaMode = s.alpha_mode == cgltf_alpha_mode_mask ? AlphaMode::Mask : s.alpha_mode == cgltf_alpha_mode_blend ? AlphaMode::Blend : AlphaMode::Opaque;
    m.alphaCutoff = s.alpha_cutoff;
    m.doubleSided = s.double_sided;
    if (!m.unlit) {
      m.normalTexture = ref(s.normal_texture);
      m.normalScale = s.normal_texture.texture ? s.normal_texture.scale : 1.0f;
      m.occlusionTexture = ref(s.occlusion_texture);
      m.occlusionStrength = s.occlusion_texture.texture ? s.occlusion_texture.scale : 1.0f;
      std::copy(s.emissive_factor, s.emissive_factor + 3, m.emissive.begin());
      m.emissiveTexture = ref(s.emissive_texture);
      if (s.has_emissive_strength) m.emissiveStrength = s.emissive_strength.emissive_strength;
    }
    const bool alphaInput = m.baseColorTexture.valid() || m.baseColor[3] < 1;
    if (m.alphaMode == AlphaMode::Blend && !alphaInput) warn(label + ": BLEND material without an alpha input is baked as opaque");
    else if (m.alphaMode == AlphaMode::Blend) warn(label + ": alpha BLEND is approximated as an alpha MASK (cutoff)");
    if (m.emissiveStrength > 1) warn(label + ": emissive intensity " + std::to_string(m.emissiveStrength) + " is clamped to the LDR emissive map");
    if (s.has_clearcoat || s.has_transmission || s.has_sheen || s.has_iridescence || s.has_anisotropy || s.has_volume || s.has_specular)
      warn(label + ": advanced PBR extensions are not baked (approximated as standard PBR)");
    return m;
  }

  Result<Mesh> mesh(const cgltf_mesh& s) {
    Mesh out;
    out.name = s.name ? s.name : "";
    for (cgltf_size pi = 0; pi < s.primitives_count; ++pi) {
      const cgltf_primitive& p = s.primitives[pi];
      if (p.has_draco_mesh_compression) return fail("Draco-compressed meshes are not supported; re-export the model without compression");
      if (p.type != cgltf_primitive_type_triangles && p.type != cgltf_primitive_type_triangle_strip && p.type != cgltf_primitive_type_triangle_fan) {
        warn("points and lines are not baked");
        continue;
      }
      Primitive prim;
      prim.material = indexOf(p.material, d_->materials);
      prim.hasMorphTargets = p.targets_count > 0;
      const cgltf_accessor* weightsAccessor = nullptr;
      for (cgltf_size ai = 0; ai < p.attributes_count; ++ai) {
        const cgltf_attribute& a = p.attributes[ai];
        switch (a.type) {
          case cgltf_attribute_type_position: prim.positions = unpack(a.data); break;
          case cgltf_attribute_type_normal: prim.normals = unpack(a.data); break;
          case cgltf_attribute_type_tangent: prim.hasTangents = true; break;
          case cgltf_attribute_type_texcoord:
            if (a.index == 0) prim.uv0 = unpack(a.data);
            if (a.index == 1) prim.uv1 = unpack(a.data);
            break;
          case cgltf_attribute_type_color:
            if (a.index == 0) {
              const std::vector<float> c = unpack(a.data);
              if (a.data->type == cgltf_type_vec3) {
                prim.colors.reserve(c.size() / 3 * 4);
                for (size_t i = 0; i + 2 < c.size(); i += 3) prim.colors.insert(prim.colors.end(), {c[i], c[i + 1], c[i + 2], 1.0f});
              } else {
                prim.colors = c;
              }
            }
            break;
          case cgltf_attribute_type_joints:
            if (a.index == 0) {
              prim.joints.resize(a.data->count * 4);
              cgltf_uint j[4];
              for (cgltf_size v = 0; v < a.data->count; ++v) {
                if (!cgltf_accessor_read_uint(a.data, v, j, 4)) return fail("invalid JOINTS_0 accessor");
                for (int k = 0; k < 4; ++k) prim.joints[v * 4 + size_t(k)] = uint16_t(j[k]);
              }
            }
            break;
          case cgltf_attribute_type_weights:
            if (a.index == 0) weightsAccessor = a.data;
            break;
          default: break;
        }
      }
      if (weightsAccessor) prim.weights = unpack(weightsAccessor);
      const size_t n = prim.vertexCount();
      if (n == 0 || prim.positions.size() % 3) continue;
      const auto sized = [&](const std::vector<float>& v, size_t per) { return v.empty() || v.size() == n * per; };
      if (!sized(prim.normals, 3) || !sized(prim.uv0, 2) || !sized(prim.uv1, 2) || !sized(prim.colors, 4) ||
          (!prim.joints.empty() && prim.joints.size() != n * 4) || !sized(prim.weights, 4))
        return fail("a mesh has attributes of different lengths");
      std::vector<uint32_t> idx;
      if (p.indices) {
        idx.resize(p.indices->count);
        for (cgltf_size i = 0; i < p.indices->count; ++i) {
          const cgltf_size v = cgltf_accessor_read_index(p.indices, i);
          if (v >= n) return fail("a mesh index is out of range");
          idx[i] = uint32_t(v);
        }
      } else {
        idx.resize(n);
        for (size_t i = 0; i < n; ++i) idx[i] = uint32_t(i);
      }
      // Strips and fans become triangle lists (three.js toTrianglesDrawMode).
      if (p.type == cgltf_primitive_type_triangle_strip) {
        for (size_t i = 0; i + 2 < idx.size(); ++i) {
          if (i % 2 == 0) prim.indices.insert(prim.indices.end(), {idx[i], idx[i + 1], idx[i + 2]});
          else prim.indices.insert(prim.indices.end(), {idx[i + 2], idx[i + 1], idx[i]});
        }
      } else if (p.type == cgltf_primitive_type_triangle_fan) {
        for (size_t i = 1; i + 1 < idx.size(); ++i) prim.indices.insert(prim.indices.end(), {idx[0], idx[i], idx[i + 1]});
      } else {
        idx.resize(idx.size() / 3 * 3);
        prim.indices = std::move(idx);
      }
      if (prim.hasMorphTargets) warn((out.name.empty() ? std::string("mesh") : out.name) + ": morph targets are not baked (base shape used)");
      out.primitives.push_back(std::move(prim));
    }
    return out;
  }

  Node node(const cgltf_node& s) {
    Node n;
    n.name = s.name ? s.name : "";
    if (s.has_matrix) {
      Mat4 m;
      std::copy(s.matrix, s.matrix + 16, m.m.begin());
      n.matrix = m;
    }
    if (s.has_translation) n.translation = {s.translation[0], s.translation[1], s.translation[2]};
    if (s.has_rotation) n.rotation = {s.rotation[0], s.rotation[1], s.rotation[2], s.rotation[3]};
    if (s.has_scale) n.scale = {s.scale[0], s.scale[1], s.scale[2]};
    for (cgltf_size i = 0; i < s.children_count; ++i) n.children.push_back(indexOf(s.children[i], d_->nodes));
    n.mesh = indexOf(s.mesh, d_->meshes);
    n.skin = indexOf(s.skin, d_->skins);
    if (s.has_mesh_gpu_instancing) warn("EXT_mesh_gpu_instancing is not supported; one instance is baked");
    return n;
  }

  Skin skin(const cgltf_skin& s) {
    Skin k;
    for (cgltf_size i = 0; i < s.joints_count; ++i) k.joints.push_back(indexOf(s.joints[i], d_->nodes));
    const std::vector<float> ibm = unpack(s.inverse_bind_matrices);
    for (size_t j = 0; j < k.joints.size(); ++j) {
      Mat4 m;
      if (ibm.size() >= (j + 1) * 16) std::copy(ibm.begin() + long(j * 16), ibm.begin() + long(j * 16 + 16), m.m.begin());
      k.inverseBind.push_back(m);
    }
    return k;
  }

  Animation animation(const cgltf_animation& s, size_t index) {
    Animation a;
    a.name = s.name && *s.name ? s.name : "animation_" + std::to_string(index);
    for (cgltf_size i = 0; i < s.channels_count; ++i) {
      const cgltf_animation_channel& c = s.channels[i];
      if (!c.target_node || !c.sampler) continue;
      Channel ch;
      ch.node = indexOf(c.target_node, d_->nodes);
      switch (c.target_path) {
        case cgltf_animation_path_type_translation: ch.path = AnimPath::Translation; break;
        case cgltf_animation_path_type_rotation: ch.path = AnimPath::Rotation; break;
        case cgltf_animation_path_type_scale: ch.path = AnimPath::Scale; break;
        case cgltf_animation_path_type_weights: ch.path = AnimPath::Weights; break;
        default: continue;
      }
      ch.interpolation = c.sampler->interpolation == cgltf_interpolation_type_step           ? Interpolation::Step
                         : c.sampler->interpolation == cgltf_interpolation_type_cubic_spline ? Interpolation::CubicSpline
                                                                                              : Interpolation::Linear;
      ch.times = unpack(c.sampler->input);
      ch.values = unpack(c.sampler->output);
      if (ch.times.empty()) continue;
      if (!std::is_sorted(ch.times.begin(), ch.times.end())) continue;
      a.duration = std::max(a.duration, double(ch.times.back()));
      a.channels.push_back(std::move(ch));
    }
    return a;
  }

  const cgltf_data* d_;
  Sandbox& sb_;
  const ImportLimits& limits_;
  Model m_;
  std::set<std::string> warnings_;
  uint64_t texturePixels_ = 0;
};

}  // namespace

Result<Model> importGltf(const fs::path& file, const ImportLimits& limits) {
  std::error_code ec;
  const fs::path canon = fs::weakly_canonical(file, ec);
  if (ec || !fs::is_regular_file(canon, ec)) return fail("cannot open " + file.string());
  Sandbox sb{canon.parent_path(), limits.maxFileBytes, {}};
  cgltf_options opts{};
  opts.file.read = sandboxRead;
  opts.file.release = sandboxRelease;
  opts.file.user_data = &sb;
  DataGuard g;
  const std::string path = toUtf8(canon);  // cgltf takes UTF-8 paths
  cgltf_result r = cgltf_parse_file(&opts, path.c_str(), &g.d);
  if (r != cgltf_result_success) return fail(file.filename().string() + ": " + (sb.error.empty() ? resultText(r) : sb.error));
  r = cgltf_load_buffers(&opts, g.d, path.c_str());
  if (r != cgltf_result_success) return fail(file.filename().string() + ": " + (sb.error.empty() ? "cannot load buffers (" + resultText(r) + ")" : sb.error));
  r = cgltf_validate(g.d);
  if (r != cgltf_result_success) return fail(file.filename().string() + ": the file is not valid glTF (" + resultText(r) + ")");
  return Importer(g.d, sb, limits).run();
}

}  // namespace ie::sceneio
