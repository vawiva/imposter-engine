#include <algorithm>
#include <cmath>
#include <functional>

#include "ie/sceneio/scene.h"

namespace ie::sceneio {
namespace {

using base::fail;

struct Trs {
  Vec3 t;
  Quat r;
  Vec3 s;
  bool animated = false;
};

// Samples one channel at time t (three.js Interpolant semantics: constant outside the key range).
void sample(const Channel& c, double t, int comps, double* out) {
  const auto& k = c.times;
  const bool cubic = c.interpolation == Interpolation::CubicSpline;
  const int stride = cubic ? comps * 3 : comps;
  const int valueOff = cubic ? comps : 0;  // [in-tangent, value, out-tangent] per key
  const size_t keys = k.size();
  if (c.values.size() < keys * size_t(stride)) {  // malformed: keep the node's own value
    return;
  }
  const auto value = [&](size_t i, int j) { return double(c.values[i * size_t(stride) + size_t(valueOff + j)]); };
  if (t <= k.front() || keys == 1) {
    for (int j = 0; j < comps; ++j) out[j] = value(0, j);
    return;
  }
  if (t >= k.back()) {
    for (int j = 0; j < comps; ++j) out[j] = value(keys - 1, j);
    return;
  }
  const size_t i1 = size_t(std::upper_bound(k.begin(), k.end(), float(t)) - k.begin());
  const size_t i0 = i1 - 1;
  const double t0 = k[i0], t1 = k[i1], dt = t1 - t0;
  const double a = dt > 0 ? (t - t0) / dt : 0;
  if (c.interpolation == Interpolation::Step) {
    for (int j = 0; j < comps; ++j) out[j] = value(i0, j);
    return;
  }
  if (cubic) {
    const double pp = a * a, ppp = pp * a;
    const double s2 = -2 * ppp + 3 * pp, s3 = ppp - pp, s0 = 1 - s2, s1 = s3 - pp + a;
    for (int j = 0; j < comps; ++j) {
      const double outTan0 = c.values[i0 * size_t(stride) + size_t(2 * comps + j)];
      const double inTan1 = c.values[i1 * size_t(stride) + size_t(j)];
      out[j] = s0 * value(i0, j) + s1 * dt * outTan0 + s2 * value(i1, j) + s3 * dt * inTan1;
    }
    if (c.path == AnimPath::Rotation) {
      const Quat q = base::normalizeQuat({out[0], out[1], out[2], out[3]});
      std::copy(q.begin(), q.end(), out);
    }
    return;
  }
  if (c.path == AnimPath::Rotation) {
    const Quat q = base::slerp({value(i0, 0), value(i0, 1), value(i0, 2), value(i0, 3)},
                               {value(i1, 0), value(i1, 1), value(i1, 2), value(i1, 3)}, a);
    std::copy(q.begin(), q.end(), out);
    return;
  }
  for (int j = 0; j < comps; ++j) out[j] = value(i0, j) + (value(i1, j) - value(i0, j)) * a;
}

std::vector<Mat4> worldMatrices(const Model& m, int clip, double time) {
  std::vector<Trs> trs(m.nodes.size());
  for (size_t i = 0; i < m.nodes.size(); ++i) trs[i] = {m.nodes[i].translation, m.nodes[i].rotation, m.nodes[i].scale, false};
  if (clip >= 0 && clip < int(m.animations.size())) {
    for (const Channel& c : m.animations[size_t(clip)].channels) {
      if (c.node < 0 || size_t(c.node) >= trs.size() || c.path == AnimPath::Weights) continue;
      Trs& n = trs[size_t(c.node)];
      if (c.path == AnimPath::Translation) sample(c, time, 3, n.t.data());
      if (c.path == AnimPath::Rotation) sample(c, time, 4, n.r.data());
      if (c.path == AnimPath::Scale) sample(c, time, 3, n.s.data());
      n.animated = true;
    }
  }
  std::vector<Mat4> local(m.nodes.size()), world(m.nodes.size());
  for (size_t i = 0; i < m.nodes.size(); ++i)
    local[i] = m.nodes[i].matrix && !trs[i].animated ? *m.nodes[i].matrix : Mat4::compose(trs[i].t, trs[i].r, trs[i].s);
  std::vector<char> done(m.nodes.size(), 0);
  // Iterative depth-first walk from the roots (glTF node graphs are trees; cycles are ignored).
  std::vector<std::pair<int, Mat4>> stack;
  for (int r : m.roots) stack.emplace_back(r, Mat4::identity());
  while (!stack.empty()) {
    auto [n, parent] = stack.back();
    stack.pop_back();
    if (n < 0 || size_t(n) >= m.nodes.size() || done[size_t(n)]) continue;
    done[size_t(n)] = 1;
    world[size_t(n)] = parent * local[size_t(n)];
    for (int c : m.nodes[size_t(n)].children) stack.emplace_back(c, world[size_t(n)]);
  }
  return world;
}

// three.js BufferGeometry.computeVertexNormals: area-weighted face normals summed per vertex.
std::vector<float> vertexNormals(const std::vector<float>& pos, const std::vector<uint32_t>& idx) {
  std::vector<double> acc(pos.size(), 0.0);
  for (size_t f = 0; f + 2 < idx.size(); f += 3) {
    const size_t a = idx[f] * 3ull, b = idx[f + 1] * 3ull, c = idx[f + 2] * 3ull;
    const double cb[3] = {pos[c] - double(pos[b]), pos[c + 1] - double(pos[b + 1]), pos[c + 2] - double(pos[b + 2])};
    const double ab[3] = {pos[a] - double(pos[b]), pos[a + 1] - double(pos[b + 1]), pos[a + 2] - double(pos[b + 2])};
    const double n[3] = {cb[1] * ab[2] - cb[2] * ab[1], cb[2] * ab[0] - cb[0] * ab[2], cb[0] * ab[1] - cb[1] * ab[0]};
    for (size_t v : {a, b, c})
      for (int k = 0; k < 3; ++k) acc[v + size_t(k)] += n[k];
  }
  std::vector<float> out(pos.size());
  for (size_t v = 0; v < acc.size(); v += 3) {
    const double l = std::hypot(acc[v], acc[v + 1], acc[v + 2]);
    const double inv = l > 0 ? 1 / l : 0;
    for (int k = 0; k < 3; ++k) out[v + size_t(k)] = float(acc[v + size_t(k)] * inv);
  }
  return out;
}

}  // namespace

Result<PosedScene> poseModel(const Model& m, int clip, double time, const ImportLimits& limits) {
  const std::vector<Mat4> world = worldMatrices(m, clip, time);
  PosedScene out;
  out.min = {INFINITY, INFINITY, INFINITY};
  out.max = {-INFINITY, -INFINITY, -INFINITY};
  std::vector<char> reachable(m.nodes.size(), 0);
  {
    std::vector<int> stack(m.roots.begin(), m.roots.end());
    while (!stack.empty()) {
      const int n = stack.back();
      stack.pop_back();
      if (n < 0 || size_t(n) >= m.nodes.size() || reachable[size_t(n)]) continue;
      reachable[size_t(n)] = 1;
      for (int c : m.nodes[size_t(n)].children) stack.push_back(c);
    }
  }
  for (size_t ni = 0; ni < m.nodes.size(); ++ni) {
    const Node& node = m.nodes[ni];
    if (!reachable[ni] || node.mesh < 0 || size_t(node.mesh) >= m.meshes.size()) continue;
    const Mat4& M = world[ni];
    const Skin* skin = node.skin >= 0 && size_t(node.skin) < m.skins.size() ? &m.skins[size_t(node.skin)] : nullptr;
    std::vector<Mat4> bones;
    if (skin) {
      for (size_t j = 0; j < skin->joints.size(); ++j) {
        const int jn = skin->joints[j];
        bones.push_back((jn >= 0 && size_t(jn) < world.size() ? world[size_t(jn)] : Mat4::identity()) * skin->inverseBind[j]);
      }
    }
    const Mat4 nm = M.normalMatrix();
    const bool mirrored = M.determinant() < 0;
    for (const Primitive& p : m.meshes[size_t(node.mesh)].primitives) {
      PosedPrimitive pp;
      pp.source = &p;
      pp.mirrored = mirrored;
      const size_t n = p.vertexCount();
      std::vector<float> local = p.positions;
      const bool skinned = skin && !p.joints.empty() && !p.weights.empty();
      if (skinned) {
        // three.js SkinnedMesh with an identity bind matrix: v' = Σ wᵢ·(jointWorldᵢ·inverseBindᵢ)·v, weights normalized.
        for (size_t v = 0; v < n; ++v) {
          double w[4], sum = 0;
          for (int k = 0; k < 4; ++k) sum += std::abs(w[k] = p.weights[v * 4 + size_t(k)]);
          if (sum > 0) for (double& x : w) x /= sum;
          else w[0] = 1, w[1] = w[2] = w[3] = 0;
          const Vec3 src{p.positions[v * 3], p.positions[v * 3 + 1], p.positions[v * 3 + 2]};
          Vec3 acc{0, 0, 0};
          for (int k = 0; k < 4; ++k) {
            if (w[k] == 0) continue;
            const size_t j = p.joints[v * 4 + size_t(k)];
            const Vec3 q = j < bones.size() ? bones[j].transformPoint(src) : src;
            for (int c = 0; c < 3; ++c) acc[size_t(c)] += w[k] * q[size_t(c)];
          }
          for (int c = 0; c < 3; ++c) local[v * 3 + size_t(c)] = float(acc[size_t(c)]);
        }
      }
      // Skinned meshes always get recomputed normals (reference skinnedToStatic); missing normals are generated.
      const std::vector<float> normals = skinned || p.normals.empty() ? vertexNormals(local, p.indices) : p.normals;
      pp.positions.resize(n * 3);
      pp.normals.resize(n * 3);
      for (size_t v = 0; v < n; ++v) {
        const Vec3 w = M.transformPoint({local[v * 3], local[v * 3 + 1], local[v * 3 + 2]});
        if (!std::isfinite(w[0] + w[1] + w[2])) return fail((node.name.empty() ? std::string("mesh") : node.name) + ": non-finite vertex position");
        for (int c = 0; c < 3; ++c) {
          pp.positions[v * 3 + size_t(c)] = float(w[size_t(c)]);
          out.min[size_t(c)] = std::min(out.min[size_t(c)], w[size_t(c)]);
          out.max[size_t(c)] = std::max(out.max[size_t(c)], w[size_t(c)]);
        }
        const Vec3 nn = nm.transformDirection({normals[v * 3], normals[v * 3 + 1], normals[v * 3 + 2]});
        for (int c = 0; c < 3; ++c) pp.normals[v * 3 + size_t(c)] = float(nn[size_t(c)]);
      }
      out.triangles += p.indices.size() / 3;
      if (out.triangles > limits.maxTriangles) return fail("the model has more than " + std::to_string(limits.maxTriangles) + " triangles");
      out.primitives.push_back(std::move(pp));
    }
  }
  if (out.primitives.empty()) return fail("the model contains no visible meshes");
  return out;
}

double sphereRadius(const PosedScene& s, const Vec3& c) {
  double r2 = 0;
  for (const PosedPrimitive& p : s.primitives)
    for (size_t v = 0; v + 2 < p.positions.size(); v += 3) {
      const double dx = p.positions[v] - c[0], dy = p.positions[v + 1] - c[1], dz = p.positions[v + 2] - c[2];
      r2 = std::max(r2, dx * dx + dy * dy + dz * dz);
    }
  return std::max(std::sqrt(r2), 1e-6);
}

bool hasEmissive(const Model& m) {
  return std::any_of(m.materials.begin(), m.materials.end(), [](const Material& x) {
    return x.emissiveTexture.valid() || (x.emissive[0] + x.emissive[1] + x.emissive[2]) * x.emissiveStrength > 1e-3;
  });
}

}  // namespace ie::sceneio
