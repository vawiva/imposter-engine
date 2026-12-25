#include "ie/bake/capture.h"

#include <array>
#include <cmath>
#include <cstring>
#include <map>

namespace ie::bake {
namespace {

using base::fail;
using sceneio::AlphaMode;
using sceneio::Material;
using sceneio::TextureRef;

// Port of the TSL capture material (packages/baker/src/webgpu/index.ts). three.js maps TSL dFdy to
// `-dpdy` in WGSL, so the derivative tangent frame below negates dpdy the same way.
constexpr char kShader[] = R"(
struct Frame { viewProj : mat4x4f, center : vec4f, dir : vec4f };
struct Mat {
  baseColor : vec4f, emissive : vec4f,
  params : vec4f,       // alphaTest, metallic, roughness, aoStrength
  normalScale : vec4f,  // xy
  flags : vec4u,        // textures present (bits), doubleSided, vertexColors, uv1 per texture (bits)
  uvT : array<vec4f, 10>,
};
@group(0) @binding(0) var<uniform> frame : Frame;
@group(1) @binding(0) var<uniform> mat : Mat;
@group(1) @binding(1) var tBase : texture_2d<f32>;
@group(1) @binding(2) var sBase : sampler;
@group(1) @binding(3) var tMR : texture_2d<f32>;
@group(1) @binding(4) var sMR : sampler;
@group(1) @binding(5) var tNormal : texture_2d<f32>;
@group(1) @binding(6) var sNormal : sampler;
@group(1) @binding(7) var tAO : texture_2d<f32>;
@group(1) @binding(8) var sAO : sampler;
@group(1) @binding(9) var tEmissive : texture_2d<f32>;
@group(1) @binding(10) var sEmissive : sampler;

struct VIn { @location(0) pos : vec3f, @location(1) nrm : vec3f, @location(2) uv0 : vec2f, @location(3) uv1 : vec2f, @location(4) color : vec4f };
struct VOut { @builtin(position) clip : vec4f, @location(0) world : vec3f, @location(1) nrm : vec3f,
              @location(2) uv0 : vec2f, @location(3) uv1 : vec2f, @location(4) color : vec4f };

@vertex fn vs(v : VIn) -> VOut {
  var o : VOut;
  o.clip = frame.viewProj * vec4f(v.pos, 1.0);
  o.world = v.pos; o.nrm = v.nrm; o.uv0 = v.uv0; o.uv1 = v.uv1; o.color = v.color;
  return o;
}

fn uvOf(i : u32, uv0 : vec2f, uv1 : vec2f) -> vec2f {
  let uv = select(uv0, uv1, ((mat.flags.w >> i) & 1u) == 1u);
  let p = vec3f(uv, 1.0);
  return vec2f(dot(mat.uvT[i * 2u].xyz, p), dot(mat.uvT[i * 2u + 1u].xyz, p));
}
fn has(i : u32) -> bool { return ((mat.flags.x >> i) & 1u) == 1u; }
fn toSRGB(c : vec3f) -> vec3f {
  let x = clamp(c, vec3f(0.0), vec3f(1.0));
  return mix(x * 12.92, pow(x, vec3f(1.0 / 2.4)) * 1.055 - 0.055, step(vec3f(0.0031308), x));
}

struct FOut { @location(0) albedo : vec4f, @location(1) normal : vec4f, @location(2) depth : vec4f,
              @location(3) orm : vec4f, @location(4) emissive : vec4f };

@fragment fn fs(in : VOut, @builtin(front_facing) front : bool) -> FOut {
  // Sample everything up front: textureSample must stay in uniform control flow.
  let sBaseC = textureSample(tBase, sBase, uvOf(0u, in.uv0, in.uv1));
  let sMRC = textureSample(tMR, sMR, uvOf(1u, in.uv0, in.uv1));
  let nuv = uvOf(2u, in.uv0, in.uv1);
  let sNormalC = textureSample(tNormal, sNormal, nuv);
  let sAOC = textureSample(tAO, sAO, uvOf(3u, in.uv0, in.uv1));
  let sEmC = textureSample(tEmissive, sEmissive, uvOf(4u, in.uv0, in.uv1));
  let p = in.world;
  let dp1 = dpdx(p);
  let dp2 = -dpdy(p);
  let duv1 = dpdx(nuv);
  let duv2 = -dpdy(nuv);

  var base = mat.baseColor;
  if (has(0u)) { base *= sBaseC; }
  if (mat.flags.z == 1u) { base *= in.color; }
  if (base.a < mat.params.x) { discard; }
  let doubleSided = mat.flags.y == 1u;
  var n = normalize(in.nrm);
  if (doubleSided) { n = select(-n, n, front); }
  if (has(2u)) {
    var mapN = sNormalC.xyz * 2.0 - 1.0;
    mapN = vec3f(mapN.xy * mat.normalScale.xy, mapN.z);
    let dp2perp = cross(dp2, n);
    let dp1perp = cross(n, dp1);
    let t = dp2perp * duv1.x + dp1perp * duv2.x;
    let b = dp2perp * duv1.y + dp1perp * duv2.y;
    let d = max(dot(t, t), dot(b, b));
    let inv = select(0.0, inverseSqrt(d), d > 0.0);
    let sgn = select(1.0, select(-1.0, 1.0, front), doubleSided);
    let pn = t * inv * sgn * mapN.x + b * inv * sgn * mapN.y + n * mapN.z;
    n = select(n, normalize(pn), dot(pn, pn) > 1e-12);
  }
  let z = dot(p - frame.center.xyz, frame.dir.xyz);
  let q = floor(clamp((z / frame.center.w + 1.0) * 0.5, 0.0, 1.0) * 65535.0 + 0.5);
  let hi = floor(q / 256.0);
  var rough = mat.params.z;
  if (has(1u)) { rough *= sMRC.g; }
  var metal = mat.params.y;
  if (has(1u)) { metal *= sMRC.b; }
  var ao = 1.0;
  if (has(3u)) { ao = (sAOC.r - 1.0) * mat.params.w + 1.0; }
  var e = mat.emissive.rgb;
  if (has(4u)) { e *= sEmC.rgb; }
  var o : FOut;
  o.albedo = vec4f(toSRGB(base.rgb), 1.0);
  o.normal = vec4f(n * 0.5 + 0.5, 1.0);
  o.depth = vec4f(hi / 255.0, (q - hi * 256.0) / 255.0, 0.0, 1.0);
  o.orm = vec4f(clamp(ao, 0.0, 1.0), clamp(rough, 0.0, 1.0), clamp(metal, 0.0, 1.0), 1.0);
  o.emissive = vec4f(toSRGB(e), 1.0);
  return o;
}
)";

constexpr int kFloatsPerVertex = 14;  // pos3 nrm3 uv0 2 uv1 2 color4
constexpr int kTextureSlots = 5;      // base, metallicRoughness, normal, occlusion, emissive

struct MatUniform {
  float baseColor[4];
  float emissive[4];
  float params[4];
  float normalScale[4];
  uint32_t flags[4];
  float uvT[10][4];
};
static_assert(sizeof(MatUniform) == 16 * 5 + 160);

struct FrameUniform {
  float viewProj[16];
  float center[4];
  float dir[4];
};

// Mip chain of RGBA8 (2×2 box filter; sRGB maps are averaged in linear light like GPU mip generation).
std::vector<std::vector<uint8_t>> mipChain(const sceneio::Texture& t, bool srgb, bool mipmaps) {
  std::vector<std::vector<uint8_t>> levels{t.rgba};
  if (!mipmaps) return levels;
  uint32_t w = t.width, h = t.height;
  while (w > 1 || h > 1) {
    const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    const auto& src = levels.back();
    std::vector<uint8_t> dst(size_t(nw) * nh * 4);
    for (uint32_t y = 0; y < nh; ++y)
      for (uint32_t x = 0; x < nw; ++x)
        for (int c = 0; c < 4; ++c) {
          double acc = 0;
          for (uint32_t dy = 0; dy < 2; ++dy)
            for (uint32_t dx = 0; dx < 2; ++dx) {
              const uint32_t sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
              const uint8_t v = src[(size_t(sy) * w + sx) * 4 + size_t(c)];
              acc += srgb && c < 3 ? srgbToLinear(v) : v / 255.0;
            }
          acc /= 4;
          dst[(size_t(y) * nw + x) * 4 + size_t(c)] = srgb && c < 3 ? linearToSrgbByte(acc) : uint8_t(std::floor(acc * 255 + 0.5));
        }
    levels.push_back(std::move(dst));
    w = nw;
    h = nh;
  }
  return levels;
}

wgpu::AddressMode addressOf(sceneio::Wrap w) {
  return w == sceneio::Wrap::Clamp ? wgpu::AddressMode::ClampToEdge
         : w == sceneio::Wrap::Mirror ? wgpu::AddressMode::MirrorRepeat
                                      : wgpu::AddressMode::Repeat;
}

}  // namespace

struct CaptureRenderer::Impl {
  rhi::Device* dev = nullptr;
  const sceneio::Model* model = nullptr;
  std::shared_ptr<const PreparedTextures> prepared;
  wgpu::ShaderModule module;
  wgpu::BindGroupLayout frameLayout, matLayout;
  wgpu::PipelineLayout pipelineLayout;
  std::map<int, wgpu::RenderPipeline> pipelines;  // key: 0 none, 1 back+ccw, 2 back+cw
  wgpu::Buffer frameBuffer;
  wgpu::BindGroup frameGroup;
  std::map<std::pair<int, bool>, wgpu::Texture> textures;  // (texture index, srgb)
  std::map<int, wgpu::Sampler> samplers;
  wgpu::Texture white;
  wgpu::Sampler defaultSampler;
  // Bind group per material variant: key = material·4 + hasTangents·2 + hasColors (three.js clones a
  // material per primitive kind); the glTF default material is index materials.size().
  std::map<int, wgpu::BindGroup> matGroups;
  struct Draw {
    wgpu::Buffer vertices, indices;
    uint32_t indexCount;
    int group;  // material variant key
    int pipeline;
  };
  std::vector<Draw> draws;
  CaptureContext ctx;
  std::array<wgpu::Texture, kMapKinds> targets;
  wgpu::Texture depth;
  std::array<wgpu::Texture, kMapKinds> previewScratch;  // depth/orm/emissive targets of the viewport pass

  Result<wgpu::RenderPipeline> pipeline(int key) {
    if (auto it = pipelines.find(key); it != pipelines.end()) return it->second;
    wgpu::VertexAttribute attrs[5] = {};
    const uint32_t offsets[5] = {0, 12, 24, 32, 40};
    const wgpu::VertexFormat formats[5] = {wgpu::VertexFormat::Float32x3, wgpu::VertexFormat::Float32x3, wgpu::VertexFormat::Float32x2,
                                           wgpu::VertexFormat::Float32x2, wgpu::VertexFormat::Float32x4};
    for (uint32_t i = 0; i < 5; ++i) attrs[i] = {nullptr, formats[i], offsets[i], i};
    wgpu::VertexBufferLayout vbl{};
    vbl.arrayStride = kFloatsPerVertex * 4;
    vbl.attributeCount = 5;
    vbl.attributes = attrs;
    std::array<wgpu::ColorTargetState, kMapKinds> colors{};
    for (auto& c : colors) c.format = wgpu::TextureFormat::RGBA8Unorm;
    wgpu::FragmentState fs{};
    fs.module = module;
    fs.targetCount = kMapKinds;
    fs.targets = colors.data();
    wgpu::DepthStencilState ds{};
    ds.format = wgpu::TextureFormat::Depth32Float;
    ds.depthWriteEnabled = true;
    ds.depthCompare = wgpu::CompareFunction::Less;
    wgpu::RenderPipelineDescriptor pd{};
    pd.layout = pipelineLayout;
    pd.vertex.module = module;
    pd.vertex.bufferCount = 1;
    pd.vertex.buffers = &vbl;
    pd.fragment = &fs;
    pd.depthStencil = &ds;
    pd.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
    pd.primitive.cullMode = key == 0 ? wgpu::CullMode::None : wgpu::CullMode::Back;
    pd.primitive.frontFace = key == 2 ? wgpu::FrontFace::CW : wgpu::FrontFace::CCW;
    wgpu::RenderPipeline p = dev->get().CreateRenderPipeline(&pd);
    if (const std::string e = dev->takeError(); !e.empty()) return fail("capture pipeline: " + e);
    pipelines[key] = p;
    return p;
  }

  wgpu::Texture uploadTexture(int index, bool srgb) {
    if (auto it = textures.find({index, srgb}); it != textures.end()) return it->second;
    const sceneio::Texture& t = model->textures[size_t(index)];
    std::vector<std::vector<uint8_t>> local;
    const std::vector<std::vector<uint8_t>>* found = nullptr;
    if (prepared)
      if (auto it = prepared->mips.find({index, srgb}); it != prepared->mips.end()) found = &it->second;
    if (!found) {
      local = mipChain(t, srgb, t.mipmaps);
      found = &local;
    }
    const auto& levels = *found;
    wgpu::TextureDescriptor td{};
    td.size = {t.width, t.height, 1};
    td.format = srgb ? wgpu::TextureFormat::RGBA8UnormSrgb : wgpu::TextureFormat::RGBA8Unorm;
    td.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    td.mipLevelCount = uint32_t(levels.size());
    wgpu::Texture tex = dev->get().CreateTexture(&td);
    uint32_t w = t.width, h = t.height;
    for (uint32_t l = 0; l < levels.size(); ++l) {
      wgpu::TexelCopyTextureInfo dst{};
      dst.texture = tex;
      dst.mipLevel = l;
      wgpu::TexelCopyBufferLayout layout{};
      layout.bytesPerRow = w * 4;
      layout.rowsPerImage = h;
      const wgpu::Extent3D size{w, h, 1};
      dev->get().GetQueue().WriteTexture(&dst, levels[l].data(), levels[l].size(), &layout, &size);
      w = std::max(1u, w / 2);
      h = std::max(1u, h / 2);
    }
    textures[{index, srgb}] = tex;
    return tex;
  }

  wgpu::Sampler samplerFor(int index) {
    if (auto it = samplers.find(index); it != samplers.end()) return it->second;
    const sceneio::Texture& t = model->textures[size_t(index)];
    wgpu::SamplerDescriptor sd{};
    sd.addressModeU = addressOf(t.wrapS);
    sd.addressModeV = addressOf(t.wrapT);
    sd.magFilter = t.magLinear ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest;
    sd.minFilter = t.minLinear ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest;
    sd.mipmapFilter = wgpu::MipmapFilterMode::Linear;
    if (!t.mipmaps) sd.lodMaxClamp = 0;
    wgpu::Sampler s = dev->get().CreateSampler(&sd);
    samplers[index] = s;
    return s;
  }

  // Alpha test of the reference: the material's own cutoff (MASK), the asset cutoff for BLEND with an
  // alpha input, otherwise none (−1).
  static float alphaTest(const Material& m, double cutoff) {
    if (m.alphaMode == AlphaMode::Mask) return m.alphaCutoff > 0 ? m.alphaCutoff : 0.5f;
    const bool alphaInput = m.baseColorTexture.valid() || m.baseColor[3] < 1;
    return m.alphaMode == AlphaMode::Blend && alphaInput ? float(cutoff) : -1.0f;
  }

  const Material& material(int mi) const {
    static const Material kDefault{};
    return mi >= 0 && size_t(mi) < model->materials.size() ? model->materials[size_t(mi)] : kDefault;
  }

  wgpu::BindGroup group(int key) {
    if (auto it = matGroups.find(key); it != matGroups.end()) return it->second;
    const int mi = key / 4;
    const bool tangents = (key & 2) != 0, colors = (key & 1) != 0;
    const Material& m = material(mi);
    MatUniform u{};
    std::memcpy(u.baseColor, m.baseColor.data(), 16);
    for (int c = 0; c < 3; ++c) u.emissive[c] = m.emissive[size_t(c)] * m.emissiveStrength;
    // Unlit (MeshBasicMaterial in the reference): roughness 1, metalness 0.
    u.params[0] = alphaTest(m, ctx.alphaCutoff);
    u.params[1] = m.unlit ? 0.0f : m.metallic;
    u.params[2] = m.unlit ? 1.0f : m.roughness;
    u.params[3] = m.occlusionStrength;
    // GLTFLoader flips normalScale.y for primitives without TANGENT (derivative tangents); the
    // capture material always derives tangents but keeps that per-primitive flip.
    u.normalScale[0] = m.normalScale;
    u.normalScale[1] = tangents ? m.normalScale : -m.normalScale;
    u.flags[1] = m.doubleSided ? 1u : 0u;
    u.flags[2] = colors ? 1u : 0u;
    const TextureRef* refs[kTextureSlots] = {&m.baseColorTexture, &m.metallicRoughnessTexture, &m.normalTexture, &m.occlusionTexture,
                                             &m.emissiveTexture};
    const bool srgb[kTextureSlots] = {true, false, false, false, true};
    std::array<wgpu::BindGroupEntry, 1 + 2 * kTextureSlots> entries{};
    for (int i = 0; i < kTextureSlots; ++i) {
      const TextureRef& r = *refs[i];
      const bool use = r.valid() && size_t(r.texture) < model->textures.size() && !(m.unlit && i >= 2);
      if (use) u.flags[0] |= 1u << i;
      if (r.texCoord == 1) u.flags[3] |= 1u << i;
      for (int k = 0; k < 3; ++k) {
        u.uvT[i * 2][k] = r.uv[size_t(k)];
        u.uvT[i * 2 + 1][k] = r.uv[size_t(3 + k)];
      }
      entries[size_t(1 + 2 * i)].binding = uint32_t(1 + 2 * i);
      entries[size_t(1 + 2 * i)].textureView = (use ? uploadTexture(r.texture, srgb[i]) : white).CreateView();
      entries[size_t(2 + 2 * i)].binding = uint32_t(2 + 2 * i);
      entries[size_t(2 + 2 * i)].sampler = use ? samplerFor(r.texture) : defaultSampler;
    }
    wgpu::BufferDescriptor bd{};
    bd.size = sizeof(MatUniform);
    bd.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
    wgpu::Buffer ub = dev->get().CreateBuffer(&bd);
    dev->get().GetQueue().WriteBuffer(ub, 0, &u, sizeof u);
    entries[0].binding = 0;
    entries[0].buffer = ub;
    entries[0].size = sizeof(MatUniform);
    wgpu::BindGroupDescriptor gd{};
    gd.layout = matLayout;
    gd.entryCount = entries.size();
    gd.entries = entries.data();
    wgpu::BindGroup g = dev->get().CreateBindGroup(&gd);
    matGroups[key] = g;
    return g;
  }
};

CaptureRenderer::CaptureRenderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
CaptureRenderer::CaptureRenderer(CaptureRenderer&&) noexcept = default;
CaptureRenderer& CaptureRenderer::operator=(CaptureRenderer&&) noexcept = default;
CaptureRenderer::~CaptureRenderer() = default;

std::shared_ptr<const PreparedTextures> prepareTextures(const sceneio::Model& model) {
  auto out = std::make_shared<PreparedTextures>();
  for (const sceneio::Material& m : model.materials) {
    const std::pair<const TextureRef*, bool> uses[] = {{&m.baseColorTexture, true}, {&m.metallicRoughnessTexture, false}, {&m.normalTexture, false},
                                                       {&m.occlusionTexture, false}, {&m.emissiveTexture, true}};
    for (const auto& [r, srgb] : uses) {
      if (!r->valid() || size_t(r->texture) >= model.textures.size() || out->mips.count({r->texture, srgb})) continue;
      const sceneio::Texture& t = model.textures[size_t(r->texture)];
      out->mips[{r->texture, srgb}] = mipChain(t, srgb, t.mipmaps);
    }
  }
  return out;
}

Result<CaptureRenderer> CaptureRenderer::create(rhi::Device& device, const sceneio::Model& model,
                                                std::shared_ptr<const PreparedTextures> prepared) {
  auto im = std::make_unique<Impl>();
  im->dev = &device;
  im->model = &model;
  im->prepared = std::move(prepared);
  const wgpu::Device& d = device.get();
  wgpu::ShaderSourceWGSL wgsl{};
  wgsl.code = kShader;
  wgpu::ShaderModuleDescriptor smd{};
  smd.nextInChain = &wgsl;
  im->module = d.CreateShaderModule(&smd);
  wgpu::BindGroupLayoutEntry fe{};
  fe.binding = 0;
  fe.visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
  fe.buffer.type = wgpu::BufferBindingType::Uniform;
  wgpu::BindGroupLayoutDescriptor fld{};
  fld.entryCount = 1;
  fld.entries = &fe;
  im->frameLayout = d.CreateBindGroupLayout(&fld);
  std::array<wgpu::BindGroupLayoutEntry, 1 + 2 * kTextureSlots> me{};
  me[0].binding = 0;
  me[0].visibility = wgpu::ShaderStage::Fragment;
  me[0].buffer.type = wgpu::BufferBindingType::Uniform;
  for (int i = 0; i < kTextureSlots; ++i) {
    auto& t = me[size_t(1 + 2 * i)];
    t.binding = uint32_t(1 + 2 * i);
    t.visibility = wgpu::ShaderStage::Fragment;
    t.texture.sampleType = wgpu::TextureSampleType::Float;
    t.texture.viewDimension = wgpu::TextureViewDimension::e2D;
    auto& s = me[size_t(2 + 2 * i)];
    s.binding = uint32_t(2 + 2 * i);
    s.visibility = wgpu::ShaderStage::Fragment;
    s.sampler.type = wgpu::SamplerBindingType::Filtering;
  }
  wgpu::BindGroupLayoutDescriptor mld{};
  mld.entryCount = me.size();
  mld.entries = me.data();
  im->matLayout = d.CreateBindGroupLayout(&mld);
  const wgpu::BindGroupLayout layouts[2] = {im->frameLayout, im->matLayout};
  wgpu::PipelineLayoutDescriptor pld{};
  pld.bindGroupLayoutCount = 2;
  pld.bindGroupLayouts = layouts;
  im->pipelineLayout = d.CreatePipelineLayout(&pld);
  wgpu::BufferDescriptor fb{};
  fb.size = sizeof(FrameUniform);
  fb.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
  im->frameBuffer = d.CreateBuffer(&fb);
  wgpu::BindGroupEntry fge{};
  fge.binding = 0;
  fge.buffer = im->frameBuffer;
  fge.size = sizeof(FrameUniform);
  wgpu::BindGroupDescriptor fgd{};
  fgd.layout = im->frameLayout;
  fgd.entryCount = 1;
  fgd.entries = &fge;
  im->frameGroup = d.CreateBindGroup(&fgd);
  wgpu::TextureDescriptor wd{};
  wd.size = {1, 1, 1};
  wd.format = wgpu::TextureFormat::RGBA8Unorm;
  wd.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
  im->white = d.CreateTexture(&wd);
  const uint8_t whitePx[4] = {255, 255, 255, 255};
  wgpu::TexelCopyTextureInfo dst{};
  dst.texture = im->white;
  wgpu::TexelCopyBufferLayout lay{};
  lay.bytesPerRow = 4;
  const wgpu::Extent3D one{1, 1, 1};
  d.GetQueue().WriteTexture(&dst, whitePx, 4, &lay, &one);
  wgpu::SamplerDescriptor sd{};
  sd.magFilter = sd.minFilter = wgpu::FilterMode::Linear;
  im->defaultSampler = d.CreateSampler(&sd);
  if (const std::string e = device.takeError(); !e.empty()) return fail("capture setup: " + e);
  for (int key = 0; key < 3; ++key) IE_TRY(im->pipeline(key));
  return CaptureRenderer(std::move(im));
}

void CaptureRenderer::setModel(const sceneio::Model& model, std::shared_ptr<const PreparedTextures> prepared) {
  Impl& im = *impl_;
  im.model = &model;
  im.prepared = std::move(prepared);
  im.textures.clear();
  im.samplers.clear();
  im.matGroups.clear();
  im.draws.clear();
}

bool CaptureRenderer::uploadNextTexture() {
  Impl& im = *impl_;
  for (const sceneio::Material& m : im.model->materials) {
    const std::pair<const TextureRef*, bool> uses[] = {{&m.baseColorTexture, true}, {&m.metallicRoughnessTexture, false}, {&m.normalTexture, false},
                                                       {&m.occlusionTexture, false}, {&m.emissiveTexture, true}};
    for (const auto& [r, srgb] : uses) {
      if (!r->valid() || size_t(r->texture) >= im.model->textures.size() || im.textures.count({r->texture, srgb})) continue;
      im.uploadTexture(r->texture, srgb);
      return true;
    }
  }
  return false;
}

Result<void> CaptureRenderer::beginPose(const sceneio::PosedScene& pose, const CaptureContext& ctx) {
  Impl& im = *impl_;
  const wgpu::Device& d = im.dev->get();
  if (im.ctx.alphaCutoff != ctx.alphaCutoff) im.matGroups.clear();  // alpha test depends on the asset cutoff
  im.ctx = ctx;
  im.draws.clear();
  for (const sceneio::PosedPrimitive& p : pose.primitives) {
    const sceneio::Primitive& src = *p.source;
    const size_t n = src.vertexCount();
    std::vector<float> v(n * kFloatsPerVertex);
    for (size_t i = 0; i < n; ++i) {
      float* o = v.data() + i * kFloatsPerVertex;
      std::memcpy(o, &p.positions[i * 3], 12);
      std::memcpy(o + 3, &p.normals[i * 3], 12);
      if (!src.uv0.empty()) std::memcpy(o + 6, &src.uv0[i * 2], 8);
      if (!src.uv1.empty()) std::memcpy(o + 8, &src.uv1[i * 2], 8);
      if (!src.colors.empty()) std::memcpy(o + 10, &src.colors[i * 4], 16);
      else o[10] = o[11] = o[12] = o[13] = 1.0f;
    }
    Impl::Draw draw{};
    wgpu::BufferDescriptor vb{};
    vb.size = v.size() * 4;
    vb.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
    draw.vertices = d.CreateBuffer(&vb);
    d.GetQueue().WriteBuffer(draw.vertices, 0, v.data(), vb.size);
    wgpu::BufferDescriptor ib{};
    ib.size = (src.indices.size() * 4 + 3) / 4 * 4;
    ib.usage = wgpu::BufferUsage::Index | wgpu::BufferUsage::CopyDst;
    draw.indices = d.CreateBuffer(&ib);
    d.GetQueue().WriteBuffer(draw.indices, 0, src.indices.data(), src.indices.size() * 4);
    draw.indexCount = uint32_t(src.indices.size());
    const int mi = src.material >= 0 && size_t(src.material) < im.model->materials.size() ? src.material : int(im.model->materials.size());
    draw.group = mi * 4 + (src.hasTangents ? 2 : 0) + (src.colors.empty() ? 0 : 1);
    im.group(draw.group);
    draw.pipeline = im.material(mi).doubleSided ? 0 : (p.mirrored ? 2 : 1);
    im.draws.push_back(std::move(draw));
  }
  if (!im.depth || im.depth.GetWidth() != uint32_t(ctx.size)) {
    wgpu::TextureDescriptor td{};
    td.size = {uint32_t(ctx.size), uint32_t(ctx.size), 1};
    td.format = wgpu::TextureFormat::RGBA8Unorm;
    td.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
    for (auto& t : im.targets) t = d.CreateTexture(&td);
    td.format = wgpu::TextureFormat::Depth32Float;
    td.usage = wgpu::TextureUsage::RenderAttachment;
    im.depth = d.CreateTexture(&td);
  }
  if (const std::string e = im.dev->takeError(); !e.empty()) return fail("uploading the model to the GPU failed: " + e);
  return {};
}

Result<FrameCapture> CaptureRenderer::capture(const base::Vec3& dir, const base::Basis& b) {
  Impl& im = *impl_;
  const CaptureContext& c = im.ctx;
  const wgpu::Device& d = im.dev->get();
  // View: camera at C + 2H·d with axes (right, up, d); it looks along −d. Orthographic window ±half,
  // WebGPU depth range [0, 1].
  const double H = c.halfExtent;
  const base::Vec3 eye{c.center[0] + dir[0] * 2 * H, c.center[1] + dir[1] * 2 * H, c.center[2] + dir[2] * 2 * H};
  const double half = H * c.tileSize / c.frameSize, nearZ = H * 0.98, farZ = H * 3.02;
  base::Mat4 view;
  const base::Vec3* axes[3] = {&b.right, &b.up, &b.forward};
  for (int r = 0; r < 3; ++r) {
    for (int k = 0; k < 3; ++k) view.m[size_t(k * 4 + r)] = (*axes[r])[size_t(k)];
    view.m[size_t(12 + r)] = -base::dot(*axes[r], eye);
  }
  base::Mat4 proj;
  proj.m = {1 / half, 0, 0, 0, 0, 1 / half, 0, 0, 0, 0, -1 / (farZ - nearZ), 0, 0, 0, -nearZ / (farZ - nearZ), 1};
  const base::Mat4 vp = proj * view;
  FrameUniform fu{};
  for (int i = 0; i < 16; ++i) fu.viewProj[i] = float(vp.m[size_t(i)]);
  fu.center[0] = float(c.center[0]), fu.center[1] = float(c.center[1]), fu.center[2] = float(c.center[2]), fu.center[3] = float(H);
  fu.dir[0] = float(dir[0]), fu.dir[1] = float(dir[1]), fu.dir[2] = float(dir[2]);
  d.GetQueue().WriteBuffer(im.frameBuffer, 0, &fu, sizeof fu);

  std::array<wgpu::RenderPassColorAttachment, kMapKinds> ca{};
  for (int k = 0; k < kMapKinds; ++k) {
    ca[size_t(k)].view = im.targets[size_t(k)].CreateView();
    ca[size_t(k)].loadOp = wgpu::LoadOp::Clear;
    ca[size_t(k)].storeOp = wgpu::StoreOp::Store;
    ca[size_t(k)].clearValue = {0, 0, 0, 0};
  }
  wgpu::RenderPassDepthStencilAttachment da{};
  da.view = im.depth.CreateView();
  da.depthLoadOp = wgpu::LoadOp::Clear;
  da.depthStoreOp = wgpu::StoreOp::Discard;
  da.depthClearValue = 1.0f;
  wgpu::RenderPassDescriptor rp{};
  rp.colorAttachmentCount = kMapKinds;
  rp.colorAttachments = ca.data();
  rp.depthStencilAttachment = &da;
  wgpu::CommandEncoder enc = d.CreateCommandEncoder();
  wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
  pass.SetBindGroup(0, im.frameGroup);
  for (const Impl::Draw& draw : im.draws) {
    pass.SetPipeline(im.pipelines[draw.pipeline]);
    pass.SetBindGroup(1, im.matGroups[draw.group]);
    pass.SetVertexBuffer(0, draw.vertices);
    pass.SetIndexBuffer(draw.indices, wgpu::IndexFormat::Uint32);
    pass.DrawIndexed(draw.indexCount);
  }
  pass.End();
  wgpu::CommandBuffer cmd = enc.Finish();
  d.GetQueue().Submit(1, &cmd);
  FrameCapture out;
  for (int k = 0; k < kMapKinds; ++k) {
    if (k == int(MapKind::Emissive) && !c.emissive) continue;
    IE_TRY_ASSIGN(out.maps[size_t(k)], im.dev->readRgba8(im.targets[size_t(k)], uint32_t(c.size), uint32_t(c.size)));
  }
  return out;
}

Result<void> CaptureRenderer::renderView(const base::Mat4& viewProj, const base::Vec3& eye, const wgpu::Texture& albedo,
                                         const wgpu::Texture& normal, const wgpu::Texture& depth, uint32_t width, uint32_t height) {
  Impl& im = *impl_;
  const wgpu::Device& d = im.dev->get();
  FrameUniform fu{};
  for (int i = 0; i < 16; ++i) fu.viewProj[i] = float(viewProj.m[size_t(i)]);
  const CaptureContext& c = im.ctx;
  fu.center[0] = float(c.center[0]), fu.center[1] = float(c.center[1]), fu.center[2] = float(c.center[2]), fu.center[3] = float(c.halfExtent);
  const base::Vec3 toEye{eye[0] - c.center[0], eye[1] - c.center[1], eye[2] - c.center[2]};
  const base::Vec3 dir = base::normalize(toEye) ? *base::normalize(toEye) : base::Vec3{0, 0, 1};
  fu.dir[0] = float(dir[0]), fu.dir[1] = float(dir[1]), fu.dir[2] = float(dir[2]);
  d.GetQueue().WriteBuffer(im.frameBuffer, 0, &fu, sizeof fu);
  for (int k = 2; k < kMapKinds; ++k) {
    auto& t = im.previewScratch[size_t(k)];
    if (!t || t.GetWidth() != width || t.GetHeight() != height) {
      wgpu::TextureDescriptor td{};
      td.size = {width, height, 1};
      td.format = wgpu::TextureFormat::RGBA8Unorm;
      td.usage = wgpu::TextureUsage::RenderAttachment;
      t = d.CreateTexture(&td);
    }
  }
  std::array<wgpu::RenderPassColorAttachment, kMapKinds> ca{};
  for (int k = 0; k < kMapKinds; ++k) {
    const wgpu::Texture& t = k == 0 ? albedo : k == 1 ? normal : im.previewScratch[size_t(k)];
    ca[size_t(k)].view = t.CreateView();
    ca[size_t(k)].loadOp = wgpu::LoadOp::Clear;
    ca[size_t(k)].storeOp = k < 2 ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard;
    ca[size_t(k)].clearValue = {0, 0, 0, 0};
  }
  wgpu::RenderPassDepthStencilAttachment da{};
  da.view = depth.CreateView();
  da.depthLoadOp = wgpu::LoadOp::Clear;
  da.depthStoreOp = wgpu::StoreOp::Store;
  da.depthClearValue = 1.0f;
  wgpu::RenderPassDescriptor rp{};
  rp.colorAttachmentCount = kMapKinds;
  rp.colorAttachments = ca.data();
  rp.depthStencilAttachment = &da;
  wgpu::CommandEncoder enc = d.CreateCommandEncoder();
  wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
  pass.SetBindGroup(0, im.frameGroup);
  for (const Impl::Draw& draw : im.draws) {
    pass.SetPipeline(im.pipelines[draw.pipeline]);
    pass.SetBindGroup(1, im.matGroups[draw.group]);
    pass.SetVertexBuffer(0, draw.vertices);
    pass.SetIndexBuffer(draw.indices, wgpu::IndexFormat::Uint32);
    pass.DrawIndexed(draw.indexCount);
  }
  pass.End();
  wgpu::CommandBuffer cmd = enc.Finish();
  d.GetQueue().Submit(1, &cmd);
  if (const std::string e = im.dev->takeError(); !e.empty()) return fail("mesh preview: " + e);
  return {};
}

}  // namespace ie::bake
