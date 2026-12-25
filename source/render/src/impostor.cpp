#include "ie/render/impostor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "ie/base/runtime.h"

namespace ie::render {
namespace {

using base::fail;
using base::Vec3;

constexpr char kImpostorShader[] = R"(
// The blend samples colour maps at a derivative-based LOD after per-pixel branches, like the reference
// GLSL (impLod); derivatives there are taken on values that are defined for every pixel of the quad.
diagnostic(off, derivative_uniformity);
struct U {
  viewProj : mat4x4f,
  camPos : vec4f,
  center : vec4f,   // Cw, w = scale s
  quat : vec4f,
  params : vec4f,   // H, R, alphaCutoff, layerSize (N·T)
  grid : vec4f,     // N, T, F, G
  sel : vec4f,      // view0, view1, view2, layer
  weights : vec4f,  // w0, w1, w2, parallax steps
  proxyR : vec4f,   // rP (asset-local), k
  proxyU : vec4f,   // uP (asset-local), Rw
  frameD : array<vec4f, 3>,
  frameR : array<vec4f, 3>,
  frameU : array<vec4f, 3>,
  mode : vec4u,     // debug view, depth filter
  extra : vec4f,    // mipLimit
};
@group(0) @binding(0) var<uniform> u : U;
@group(0) @binding(1) var tAlbedo : texture_2d_array<f32>;
@group(0) @binding(2) var tNormal : texture_2d_array<f32>;
@group(0) @binding(3) var tDepth : texture_2d_array<f32>;
@group(0) @binding(4) var tOrm : texture_2d_array<f32>;
@group(0) @binding(5) var samp : sampler;

fn rot(q : vec4f, v : vec3f) -> vec3f {
  let t = 2.0 * cross(q.xyz, v);
  return v + q.w * t + cross(q.xyz, t);
}
fn rotInv(q : vec4f, v : vec3f) -> vec3f { return rot(vec4f(-q.xyz, q.w), v); }

struct VOut { @builtin(position) clip : vec4f, @location(0) world : vec3f };

@vertex fn vs(@builtin(vertex_index) i : u32) -> VOut {
  var c = array(vec2f(-1.0, -1.0), vec2f(1.0, -1.0), vec2f(-1.0, 1.0), vec2f(-1.0, 1.0), vec2f(1.0, -1.0), vec2f(1.0, 1.0));
  let k = u.proxyR.w;
  let local = (u.proxyR.xyz * c[i].x + u.proxyU.xyz * c[i].y) * k * u.proxyU.w;
  var o : VOut;
  o.world = u.center.xyz + rot(u.quat, local);
  o.clip = u.viewProj * vec4f(o.world, 1.0);
  return o;
}

struct Surf { covered : bool, cov : f32, z : f32 };

// Depth filter 'auto' (§6): set per fragment when one atlas texel is larger than a screen pixel.
var<private> gFilterDepth : bool;

fn texelDepth(t : vec2i, layer : i32) -> f32 {
  let d = textureLoad(tDepth, t, layer, 0);
  let q = 256.0 * round(255.0 * d.r) + round(255.0 * d.g);
  return u.params.x * (2.0 * q / 65535.0 - 1.0);
}

fn layerUV(view : u32, uv : vec2f) -> vec2f {
  let N = u32(u.grid.x);
  let T = u.grid.y; let F = u.grid.z; let G = u.grid.w;
  let ij = vec2f(f32(view % N), f32(view / N));
  return (ij * T + G + uv * F) / u.params.w;
}

fn surface(view : u32, uv : vec2f) -> Surf {
  var s : Surf;
  s.covered = false; s.cov = 0.0; s.z = 0.0;
  if (any(uv < vec2f(0.0)) || any(uv > vec2f(1.0))) { return s; }
  let luv = layerUV(view, uv);
  let layer = i32(u.sel.w);
  s.cov = textureSampleLevel(tAlbedo, samp, luv, layer, 0.0).a;
  if (s.cov < 0.5) { return s; }
  let size = i32(u.params.w);
  let texel = clamp(vec2i(floor(luv * u.params.w)), vec2i(0), vec2i(size - 1));
  s.z = texelDepth(texel, layer);
  s.covered = true;
  if (gFilterDepth) {
    // Bilinear mean of the decoded depths of the four surrounding covered texels within 0.08·H of the
    // centre texel's depth; the packed bytes are never interpolated.
    let g = luv * u.params.w - 0.5;
    let b = vec2i(floor(g));
    let f = g - floor(g);
    var sum = 0.0;
    var wsum = 0.0;
    for (var k = 0; k < 4; k++) {
      let o = vec2i(k & 1, k >> 1);
      let tk = clamp(b + o, vec2i(0), vec2i(size - 1));
      if (textureLoad(tAlbedo, tk, layer, 0).a <= 0.0) { continue; }
      let zk = texelDepth(tk, layer);
      if (abs(zk - s.z) > 0.08 * u.params.x) { continue; }
      let w = select(1.0 - f.x, f.x, o.x == 1) * select(1.0 - f.y, f.y, o.y == 1);
      sum += w * zk;
      wsum += w;
    }
    if (wsum > 0.0) { s.z = sum / wsum; }
  }
  return s;
}

fn frameUV(f : u32, P : vec3f) -> vec2f {
  let H = u.params.x;
  return vec2f(0.5 + dot(P, u.frameR[f].xyz) / (2.0 * H), 0.5 - dot(P, u.frameU[f].xyz) / (2.0 * H));
}

struct Hit { ok : bool, t : f32, conf : f32 };

fn trace(f : u32, view : u32, o : vec3f, dir : vec3f) -> Hit {
  var h : Hit;
  h.ok = false; h.t = 0.0; h.conf = 1.0;
  let dF = u.frameD[f].xyz;
  let dd = dot(dir, dF);
  if (dd > -0.02) { return h; }
  let H = u.params.x;
  let od = dot(o, dF);
  let steps = max(u.weights.w, 4.0);
  let thick = 2.0 * H / steps + 0.02 * H;
  let tEnter = max((H - od) / dd, 0.0);
  let tExit = (-H - od) / dd;
  var tPrev = tEnter;
  var prevCovered = false;
  var diffPrev = 1e-4;
  for (var i = 1.0; i <= steps; i += 1.0) {
    let t = mix(tEnter, tExit, i / steps);
    let P = o + t * dir;
    let s = surface(view, frameUV(f, P));
    if (s.covered) {
      let diff = dot(P, dF) - s.z;
      if (diff <= 0.0) {
        if (prevCovered) {
          let tr = tPrev + (t - tPrev) * diffPrev / max(diffPrev - diff, 1e-6);
          let Pr = o + tr * dir;
          let sr = surface(view, frameUV(f, Pr));
          h.ok = true;
          if (sr.covered) {
            h.t = tr;
            h.conf = select(0.25, 1.0, abs(dot(Pr, dF) - sr.z) <= thick);
          } else {
            h.t = t;
            h.conf = select(0.25, 1.0, diff >= -thick);
          }
        } else {
          var lo = tPrev;
          var hi = t;
          for (var b = 0; b < 4; b++) {
            let mid = 0.5 * (lo + hi);
            if (surface(view, frameUV(f, o + mid * dir)).covered) { hi = mid; } else { lo = mid; }
          }
          let Ph = o + hi * dir;
          let sh = surface(view, frameUV(f, Ph));
          h.ok = true;
          h.t = hi;
          h.conf = select(0.25, 1.0, dot(Ph, dF) - sh.z >= -thick);
        }
        return h;
      }
      diffPrev = diff;
    }
    prevCovered = s.covered;
    tPrev = t;
  }
  return h;
}

fn toSRGB(c : vec3f) -> vec3f {
  let x = clamp(c, vec3f(0.0), vec3f(1.0));
  return mix(x * 12.92, pow(x, vec3f(1.0 / 2.4)) * 1.055 - 0.055, step(vec3f(0.0031308), x));
}

fn lodOf(luv : vec2f) -> f32 {
  let px = luv * u.params.w;
  let m = max(dot(dpdx(px), dpdx(px)), dot(dpdy(px), dpdy(px)));
  return clamp(0.5 * log2(max(m, 1e-8)), 0.0, u.extra.x);
}

struct FOut { @location(0) albedo : vec4f, @location(1) normal : vec4f, @builtin(frag_depth) depth : f32 };

@fragment fn fs(in : VOut) -> FOut {
  let q = u.quat;
  let s = u.center.w;
  // Derivatives before any discard: filter depth when an atlas texel (2H·s/F) exceeds a screen pixel.
  let px = max(length(dpdx(in.world)), length(dpdy(in.world)));
  gFilterDepth = u.mode.y == 1u && u.weights.w > 0.0 && 2.0 * u.params.x * s / u.grid.z > px;
  let dir = rotInv(q, normalize(in.world - u.camPos.xyz));
  let o = rotInv(q, u.camPos.xyz - u.center.xyz) / s;
  let R = u.params.y;
  var ts : array<f32, 3>;
  var covs : array<f32, 3>;
  var confs : array<f32, 3>;
  var hits : array<bool, 3>;
  var alpha = 0.0;
  for (var f = 0u; f < 3u; f++) {
    hits[f] = false; covs[f] = 0.0; confs[f] = 0.0; ts[f] = 0.0;
    if (u.weights[f] <= 1e-5) { continue; }
    let view = u32(u.sel[f]);
    let h = trace(f, view, o, dir);
    if (!h.ok) { continue; }
    let sc = surface(view, frameUV(f, o + h.t * dir));
    hits[f] = true; ts[f] = h.t; confs[f] = h.conf; covs[f] = sc.cov;
    alpha += u.weights[f] * sc.cov * h.conf;
  }
  if (alpha < u.params.z) { discard; }
  var best = -1;
  var bestScore = -1e30;
  for (var k = 0; k < 3; k++) {
    if (!hits[k] || covs[k] < 0.5) { continue; }
    var score = -1e-3 * ts[k] / R;
    for (var m = 0; m < 3; m++) {
      if (hits[m] && covs[m] >= 0.5 && abs(ts[m] - ts[k]) <= 0.12 * R) { score += u.weights[m] * confs[m]; }
    }
    if (score > bestScore) { bestScore = score; best = k; }
  }
  if (best < 0) { discard; }
  let tRef = ts[best];
  var wsum = 0.0;
  var albedo = vec3f(0.0);
  var nsum = vec3f(0.0);
  var orm = vec3f(0.0);
  var t = 0.0;
  for (var f = 0u; f < 3u; f++) {
    if (!hits[f] || covs[f] < 0.5 || abs(ts[f] - tRef) > 0.12 * R) { continue; }
    let w = u.weights[f] * covs[f] * confs[f];
    let view = u32(u.sel[f]);
    let luv = layerUV(view, frameUV(f, o + ts[f] * dir));
    let layer = i32(u.sel.w);
    let lod = lodOf(luv);
    albedo += w * textureSampleLevel(tAlbedo, samp, luv, layer, lod).rgb;
    nsum += w * (textureSampleLevel(tNormal, samp, luv, layer, lod).rgb * 2.0 - 1.0);
    orm += w * textureSampleLevel(tOrm, samp, luv, layer, lod).rgb;
    t += w * ts[f];
    wsum += w;
  }
  if (wsum <= 0.0) { discard; }
  albedo /= wsum; orm /= wsum; t /= wsum;
  var n = -dir;
  if (dot(nsum, nsum) > 0.0) { n = normalize(nsum); }
  let L = o + t * dir;
  let world = u.center.xyz + rot(q, s * L);
  let nw = normalize(rot(q, n));
  let clip = u.viewProj * vec4f(world, 1.0);
  var out : FOut;
  out.depth = clamp(clip.z / clip.w, 0.0, 1.0);
  out.albedo = vec4f(toSRGB(albedo), 1.0);
  out.normal = vec4f(nw * 0.5 + 0.5, 1.0);
  switch (u.mode.x) {
    case 2u: { out.albedo = vec4f(nw * 0.5 + 0.5, 1.0); }
    case 3u: { out.albedo = vec4f(clamp(L / (2.0 * u.params.x) + 0.5, vec3f(0.0), vec3f(1.0)), 1.0); }
    case 4u: { out.albedo = vec4f(orm, 1.0); }
    default: {}
  }
  return out;
}
)";

constexpr char kLightingShader[] = R"(
@group(0) @binding(0) var tAlbedo : texture_2d<f32>;
@group(0) @binding(1) var tNormal : texture_2d<f32>;
struct VOut { @builtin(position) pos : vec4f };
@vertex fn vs(@builtin(vertex_index) i : u32) -> VOut {
  var p = array(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));
  var o : VOut;
  o.pos = vec4f(p[i], 0.0, 1.0);
  return o;
}
fn toLinear(c : vec3f) -> vec3f { return select(pow((c + 0.055) / 1.055, vec3f(2.4)), c / 12.92, c <= vec3f(0.04045)); }
fn toSRGB(c : vec3f) -> vec3f {
  let x = clamp(c, vec3f(0.0), vec3f(1.0));
  return mix(x * 12.92, pow(x, vec3f(1.0 / 2.4)) * 1.055 - 0.055, step(vec3f(0.0031308), x));
}
@fragment fn fs(in : VOut) -> @location(0) vec4f {
  let p = vec2i(in.pos.xy);
  let a = textureLoad(tAlbedo, p, 0);
  if (a.a == 0.0) {
    let g = 0.13 + 0.05 * (1.0 - in.pos.y / 2000.0);
    return vec4f(vec3f(g, g, g * 1.08), 1.0);
  }
  let n = normalize(textureLoad(tNormal, p, 0).xyz * 2.0 - 1.0);
  let key = normalize(vec3f(0.5, 0.8, 0.35));
  let fill = normalize(vec3f(-0.6, 0.3, -0.5));
  let light = 0.28 + 0.85 * max(dot(n, key), 0.0) + 0.2 * max(dot(n, fill), 0.0);
  return vec4f(toSRGB(toLinear(a.rgb) * light), 1.0);
}
)";

wgpu::ShaderModule shaderModule(const wgpu::Device& d, const char* code) {
  wgpu::ShaderSourceWGSL wgsl{};
  wgsl.code = code;
  wgpu::ShaderModuleDescriptor smd{};
  smd.nextInChain = &wgsl;
  return d.CreateShaderModule(&smd);
}

struct Uniforms {
  float viewProj[16];
  float camPos[4], center[4], quat[4], params[4], grid[4], sel[4], weights[4], proxyR[4], proxyU[4];
  float frameD[3][4], frameR[3][4], frameU[3][4];
  uint32_t mode[4];
  float extra[4];
};

void put3(float* dst, const Vec3& v, float w = 0) {
  dst[0] = float(v[0]), dst[1] = float(v[1]), dst[2] = float(v[2]), dst[3] = w;
}

Vec3 rotate(const base::Quat& q, const Vec3& v) {
  const Vec3 qv{q[0], q[1], q[2]};
  const Vec3 t = base::cross(qv, v);
  const Vec3 t2{2 * t[0], 2 * t[1], 2 * t[2]};
  const Vec3 c = base::cross(qv, t2);
  return {v[0] + q[3] * t2[0] + c[0], v[1] + q[3] * t2[1] + c[1], v[2] + q[3] * t2[2] + c[2]};
}

}  // namespace

void GBuffer::ensure(const wgpu::Device& device, uint32_t w, uint32_t h) {
  if (albedo && width == w && height == h) return;
  width = w;
  height = h;
  wgpu::TextureDescriptor td{};
  td.size = {w, h, 1};
  td.format = wgpu::TextureFormat::RGBA8Unorm;
  td.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopySrc;
  albedo = device.CreateTexture(&td);
  normal = device.CreateTexture(&td);
  td.format = wgpu::TextureFormat::Depth32Float;
  td.usage = wgpu::TextureUsage::RenderAttachment;
  depth = device.CreateTexture(&td);
}

base::Mat4 perspective(double fovY, double aspect, double n, double f) {
  const double t = 1 / std::tan(fovY / 2);
  base::Mat4 m;
  m.m = {t / aspect, 0, 0, 0, 0, t, 0, 0, 0, 0, f / (n - f), -1, 0, 0, n * f / (n - f), 0};
  return m;
}

base::Mat4 lookAt(const Vec3& eye, const Vec3& target, const Vec3& up) {
  const Vec3 z0{eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]};
  const Vec3 z = base::normalize(z0) ? *base::normalize(z0) : Vec3{0, 0, 1};
  const Vec3 x0 = base::cross(up, z);
  const Vec3 x = base::normalize(x0) ? *base::normalize(x0) : Vec3{1, 0, 0};
  const Vec3 y = base::cross(z, x);
  base::Mat4 m;
  m.m = {x[0], y[0], z[0], 0, x[1], y[1], z[1], 0, x[2], y[2], z[2], 0, -base::dot(x, eye), -base::dot(y, eye), -base::dot(z, eye), 1};
  return m;
}

struct ImpostorRenderer::Impl {
  rhi::Device* dev = nullptr;
  wgpu::RenderPipeline pipeline;
  wgpu::Buffer uniforms;
  wgpu::Sampler sampler;
  wgpu::BindGroup group;
  format::NeutralAsset meta;  // asset parameters (maps cleared after upload)
  bool ready = false;
};

ImpostorRenderer::ImpostorRenderer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ImpostorRenderer::ImpostorRenderer(ImpostorRenderer&&) noexcept = default;
ImpostorRenderer& ImpostorRenderer::operator=(ImpostorRenderer&&) noexcept = default;
ImpostorRenderer::~ImpostorRenderer() = default;
bool ImpostorRenderer::hasAsset() const { return impl_->ready; }

Result<ImpostorRenderer> ImpostorRenderer::create(rhi::Device& device) {
  auto im = std::make_unique<Impl>();
  im->dev = &device;
  const wgpu::Device& d = device.get();
  const wgpu::ShaderModule module = shaderModule(d, kImpostorShader);
  wgpu::ColorTargetState colors[2] = {};
  colors[0].format = colors[1].format = wgpu::TextureFormat::RGBA8Unorm;
  wgpu::FragmentState fs{};
  fs.module = module;
  fs.targetCount = 2;
  fs.targets = colors;
  wgpu::DepthStencilState ds{};
  ds.format = wgpu::TextureFormat::Depth32Float;
  ds.depthWriteEnabled = true;
  ds.depthCompare = wgpu::CompareFunction::Less;
  wgpu::RenderPipelineDescriptor pd{};
  pd.vertex.module = module;
  pd.fragment = &fs;
  pd.depthStencil = &ds;
  pd.primitive.cullMode = wgpu::CullMode::None;
  im->pipeline = d.CreateRenderPipeline(&pd);
  wgpu::BufferDescriptor bd{};
  bd.size = sizeof(Uniforms);
  bd.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
  im->uniforms = d.CreateBuffer(&bd);
  wgpu::SamplerDescriptor sd{};
  sd.magFilter = sd.minFilter = wgpu::FilterMode::Linear;
  sd.mipmapFilter = wgpu::MipmapFilterMode::Linear;
  sd.addressModeU = sd.addressModeV = wgpu::AddressMode::ClampToEdge;
  im->sampler = d.CreateSampler(&sd);
  if (const std::string e = device.takeError(); !e.empty()) return fail("impostor renderer: " + e);
  return ImpostorRenderer(std::move(im));
}

Result<std::shared_ptr<const PreparedImpostor>> prepareImpostor(const format::NeutralAsset& a, uint32_t maxTextureSize) {
  const int N = a.gridSize, T = a.tileSize();
  const int views = N * N;
  if (views <= 0 || a.frameCount % views != 0) return fail("frame count is not a multiple of the view count");
  auto out = std::make_shared<PreparedImpostor>();
  out->layers = uint32_t(a.frameCount / views);
  out->size = uint32_t(N * T);
  const uint32_t size = out->size, layers = out->layers;
  if (size > maxTextureSize) return fail("the asset's pose layer is larger than the GPU texture limit");
  const size_t tileBytes = size_t(T) * T * 4, layerBytes = size_t(size) * size * 4;
  using format::MapKind;
  const MapKind kinds[4] = {MapKind::Albedo, MapKind::Normal, MapKind::Depth, MapKind::Orm};
  for (int mi = 0; mi < 4; ++mi) {
    const auto& frames = a.maps[size_t(kinds[mi])];
    if (frames.size() != size_t(a.frameCount) * tileBytes) return fail("map data has the wrong size");
    const bool srgb = mi == 0, mips = mi != 2;
    // One layer per pose, view v as tile (v mod N, v div N) (§2).
    std::vector<uint8_t> level(layerBytes * layers);
    for (uint32_t l = 0; l < layers; ++l)
      for (int v = 0; v < views; ++v) {
        const uint8_t* src = frames.data() + (size_t(l) * views + size_t(v)) * tileBytes;
        const size_t x0 = size_t(v % N) * T, y0 = size_t(v / N) * T;
        for (int y = 0; y < T; ++y)
          std::memcpy(level.data() + l * layerBytes + ((y0 + size_t(y)) * size + x0) * 4, src + size_t(y) * T * 4, size_t(T) * 4);
      }
    auto& chain = out->levels[size_t(mi)];
    uint32_t s = size;
    for (;;) {
      chain.push_back(level);
      if (!mips || s <= 1) break;
      // Box filter; sRGB averaged in linear light, like GPU mipmap generation.
      const uint32_t ns = std::max(1u, s / 2);
      std::vector<uint8_t> next(size_t(ns) * ns * 4 * layers);
      for (uint32_t l = 0; l < layers; ++l) {
        const uint8_t* src = level.data() + size_t(l) * s * s * 4;
        uint8_t* dst = next.data() + size_t(l) * ns * ns * 4;
        for (uint32_t y = 0; y < ns; ++y)
          for (uint32_t x = 0; x < ns; ++x)
            for (int c = 0; c < 4; ++c) {
              double acc = 0;
              for (uint32_t k = 0; k < 4; ++k) {
                const uint32_t sx = std::min(s - 1, x * 2 + (k & 1)), sy = std::min(s - 1, y * 2 + (k >> 1));
                const double v = src[(size_t(sy) * s + sx) * 4 + size_t(c)] / 255.0;
                acc += srgb && c < 3 ? (v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4)) : v;
              }
              acc /= 4;
              if (srgb && c < 3) acc = acc <= 0.0031308 ? acc * 12.92 : 1.055 * std::pow(acc, 1 / 2.4) - 0.055;
              dst[(size_t(y) * ns + x) * 4 + size_t(c)] = uint8_t(std::floor(std::clamp(acc, 0.0, 1.0) * 255 + 0.5));
            }
      }
      level = std::move(next);
      s = ns;
    }
  }
  out->meta = a;
  for (auto& m : out->meta.maps) m.clear();
  return std::shared_ptr<const PreparedImpostor>(std::move(out));
}

Result<void> ImpostorRenderer::setAsset(const format::NeutralAsset& a) {
  IE_TRY_ASSIGN(const auto prepared, prepareImpostor(a, impl_->dev->info().maxTextureDimension2D));
  return setAsset(*prepared);
}

Result<void> ImpostorRenderer::setAsset(const PreparedImpostor& p) {
  Impl& im = *impl_;
  const wgpu::Device& d = im.dev->get();
  if (p.size > im.dev->info().maxTextureDimension2D) return fail("the asset's pose layer is larger than the GPU texture limit");
  const auto upload = [&](const std::vector<std::vector<uint8_t>>& levels, wgpu::TextureFormat format) {
    wgpu::TextureDescriptor td{};
    td.size = {p.size, p.size, p.layers};
    td.format = format;
    td.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    td.mipLevelCount = uint32_t(levels.size());
    wgpu::Texture tex = d.CreateTexture(&td);
    uint32_t s = p.size;
    for (uint32_t m = 0; m < levels.size(); ++m) {
      wgpu::TexelCopyTextureInfo dst{};
      dst.texture = tex;
      dst.mipLevel = m;
      wgpu::TexelCopyBufferLayout lay{};
      lay.bytesPerRow = s * 4;
      lay.rowsPerImage = s;
      const wgpu::Extent3D ext{s, s, p.layers};
      d.GetQueue().WriteTexture(&dst, levels[m].data(), levels[m].size(), &lay, &ext);
      s = std::max(1u, s / 2);
    }
    return tex;
  };
  const wgpu::Texture albedo = upload(p.levels[0], wgpu::TextureFormat::RGBA8UnormSrgb);
  const wgpu::Texture normal = upload(p.levels[1], wgpu::TextureFormat::RGBA8Unorm);
  const wgpu::Texture depth = upload(p.levels[2], wgpu::TextureFormat::RGBA8Unorm);
  const wgpu::Texture orm = upload(p.levels[3], wgpu::TextureFormat::RGBA8Unorm);
  wgpu::TextureViewDescriptor vd{};
  vd.dimension = wgpu::TextureViewDimension::e2DArray;
  wgpu::BindGroupEntry e[6] = {};
  e[0].binding = 0;
  e[0].buffer = im.uniforms;
  e[0].size = sizeof(Uniforms);
  const wgpu::Texture* texs[4] = {&albedo, &normal, &depth, &orm};
  for (uint32_t i = 0; i < 4; ++i) {
    e[i + 1].binding = i + 1;
    e[i + 1].textureView = texs[i]->CreateView(&vd);
  }
  e[5].binding = 5;
  e[5].sampler = im.sampler;
  wgpu::BindGroupDescriptor gd{};
  gd.layout = im.pipeline.GetBindGroupLayout(0);
  gd.entryCount = 6;
  gd.entries = e;
  im.group = d.CreateBindGroup(&gd);
  im.meta = p.meta;
  if (const std::string err = im.dev->takeError(); !err.empty()) return fail("uploading the impostor failed: " + err);
  im.ready = true;
  return {};
}

Result<void> ImpostorRenderer::render(GBuffer& target, const View& view, const Instance& inst, DebugView debug, int steps,
                                      bool depthFilter) {
  Impl& im = *impl_;
  const wgpu::Device& d = im.dev->get();
  target.ensure(d, view.width, view.height);
  bool draw = im.ready;
  Uniforms u{};
  if (draw) {
    const format::NeutralAsset& a = im.meta;
    const double s = inst.scale, H = a.bounds.halfExtent, R = a.bounds.sphereRadius, Rw = s * R;
    const Vec3 sc{a.center[0] * s, a.center[1] * s, a.center[2] * s};
    const Vec3 rc = rotate(inst.rotation, sc);
    const Vec3 Cw{inst.position[0] + rc[0], inst.position[1] + rc[1], inst.position[2] + rc[2]};
    const Vec3 toCam{view.cameraPos[0] - Cw[0], view.cameraPos[1] - Cw[1], view.cameraPos[2] - Cw[2]};
    const double dist = base::length(toCam);
    const base::Quat qInv{-inst.rotation[0], -inst.rotation[1], -inst.rotation[2], inst.rotation[3]};
    auto dirN = base::normalize(rotate(qInv, toCam));
    auto sel = dirN ? base::selectFrames(*dirN, a.gridSize, a.projection) : base::Result<base::FrameSelection>(base::Error{"camera at centre"});
    draw = bool(sel);
    if (draw) {
      for (int i = 0; i < 16; ++i) u.viewProj[i] = float(view.viewProj.m[size_t(i)]);
      put3(u.camPos, view.cameraPos);
      put3(u.center, Cw, float(s));
      for (int i = 0; i < 4; ++i) u.quat[i] = float(inst.rotation[size_t(i)]);
      const int N = a.gridSize, T = a.tileSize();
      u.params[0] = float(H), u.params[1] = float(R), u.params[2] = float(a.alphaCutoff), u.params[3] = float(N * T);
      u.grid[0] = float(N), u.grid[1] = float(T), u.grid[2] = float(a.frameSize), u.grid[3] = float(a.gutter);
      int layer = 0;
      if (inst.clip >= 0 && size_t(inst.clip) < a.clips.size()) {
        int first = 0;
        for (int c = 0; c < inst.clip; ++c) first += a.clips[size_t(c)].sampleCount;
        const auto& clip = a.clips[size_t(inst.clip)];
        layer = base::animationLayer({inst.phase, 1.0 / clip.durationSeconds, first, clip.sampleCount}, inst.time);
      }
      for (int f = 0; f < 3; ++f) {
        u.sel[f] = float(sel->views[size_t(f)]);
        u.weights[f] = float(sel->weights[size_t(f)]);
        const Vec3 dF = base::viewDirection(sel->views[size_t(f)], N, a.projection);
        const base::Basis b = base::captureBasis(dF);
        put3(u.frameD[f], dF);
        put3(u.frameR[f], b.right);
        put3(u.frameU[f], b.up);
      }
      u.sel[3] = float(layer);
      u.weights[3] = float(steps);
      const base::Basis pb = base::captureBasis(*dirN);
      const double D = std::max(dist / Rw, 1.02);
      put3(u.proxyR, pb.right, float(D / std::sqrt(D * D - 1)));
      put3(u.proxyU, pb.up, float(Rw));
      u.mode[0] = uint32_t(debug);
      u.mode[1] = depthFilter ? 1u : 0u;
      u.extra[0] = float(std::max(0.0, std::log2(std::max(a.gutter, 1)) - 0.5));
      d.GetQueue().WriteBuffer(im.uniforms, 0, &u, sizeof u);
    }
  }
  wgpu::RenderPassColorAttachment ca[2] = {};
  const wgpu::Texture* targets[2] = {&target.albedo, &target.normal};
  for (int i = 0; i < 2; ++i) {
    ca[i].view = targets[i]->CreateView();
    ca[i].loadOp = wgpu::LoadOp::Clear;
    ca[i].storeOp = wgpu::StoreOp::Store;
    ca[i].clearValue = {0, 0, 0, 0};
  }
  wgpu::RenderPassDepthStencilAttachment da{};
  da.view = target.depth.CreateView();
  da.depthLoadOp = wgpu::LoadOp::Clear;
  da.depthStoreOp = wgpu::StoreOp::Store;
  da.depthClearValue = 1.0f;
  wgpu::RenderPassDescriptor rp{};
  rp.colorAttachmentCount = 2;
  rp.colorAttachments = ca;
  rp.depthStencilAttachment = &da;
  wgpu::CommandEncoder enc = d.CreateCommandEncoder();
  wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
  if (draw) {
    pass.SetPipeline(im.pipeline);
    pass.SetBindGroup(0, im.group);
    pass.Draw(6);
  }
  pass.End();
  wgpu::CommandBuffer cmd = enc.Finish();
  d.GetQueue().Submit(1, &cmd);
  if (const std::string e = im.dev->takeError(); !e.empty()) return fail("impostor render: " + e);
  return {};
}

struct LightingPass::Impl {
  rhi::Device* dev = nullptr;
  wgpu::RenderPipeline pipeline;
  wgpu::Texture output;
};

LightingPass::LightingPass(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
LightingPass::LightingPass(LightingPass&&) noexcept = default;
LightingPass& LightingPass::operator=(LightingPass&&) noexcept = default;
LightingPass::~LightingPass() = default;
const wgpu::Texture& LightingPass::output() const { return impl_->output; }

Result<LightingPass> LightingPass::create(rhi::Device& device) {
  auto im = std::make_unique<Impl>();
  im->dev = &device;
  const wgpu::Device& d = device.get();
  const wgpu::ShaderModule module = shaderModule(d, kLightingShader);
  wgpu::ColorTargetState color{};
  color.format = wgpu::TextureFormat::RGBA8Unorm;
  wgpu::FragmentState fs{};
  fs.module = module;
  fs.targetCount = 1;
  fs.targets = &color;
  wgpu::RenderPipelineDescriptor pd{};
  pd.vertex.module = module;
  pd.fragment = &fs;
  im->pipeline = d.CreateRenderPipeline(&pd);
  if (const std::string e = device.takeError(); !e.empty()) return fail("lighting pass: " + e);
  return LightingPass(std::move(im));
}

Result<void> LightingPass::run(const wgpu::Texture& albedo, const wgpu::Texture& normal, uint32_t w, uint32_t h) {
  Impl& im = *impl_;
  const wgpu::Device& d = im.dev->get();
  if (!im.output || im.output.GetWidth() != w || im.output.GetHeight() != h) {
    wgpu::TextureDescriptor td{};
    td.size = {w, h, 1};
    td.format = wgpu::TextureFormat::RGBA8Unorm;
    td.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopySrc;
    im.output = d.CreateTexture(&td);
  }
  wgpu::BindGroupEntry e[2] = {};
  e[0].binding = 0;
  e[0].textureView = albedo.CreateView();
  e[1].binding = 1;
  e[1].textureView = normal.CreateView();
  wgpu::BindGroupDescriptor gd{};
  gd.layout = im.pipeline.GetBindGroupLayout(0);
  gd.entryCount = 2;
  gd.entries = e;
  const wgpu::BindGroup group = d.CreateBindGroup(&gd);
  wgpu::RenderPassColorAttachment ca{};
  ca.view = im.output.CreateView();
  ca.loadOp = wgpu::LoadOp::Clear;
  ca.storeOp = wgpu::StoreOp::Store;
  wgpu::RenderPassDescriptor rp{};
  rp.colorAttachmentCount = 1;
  rp.colorAttachments = &ca;
  wgpu::CommandEncoder enc = d.CreateCommandEncoder();
  wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
  pass.SetPipeline(im.pipeline);
  pass.SetBindGroup(0, group);
  pass.Draw(3);
  pass.End();
  wgpu::CommandBuffer cmd = enc.Finish();
  d.GetQueue().Submit(1, &cmd);
  if (const std::string err = im.dev->takeError(); !err.empty()) return fail("lighting: " + err);
  return {};
}

}  // namespace ie::render
