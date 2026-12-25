#pragma once
// CPU post-processing of captured frames (port of packages/core/src/imageops.ts and analyzeBands of
// silhouette.ts), so C++ and TypeScript bakes of identical captures give identical bytes:
// supersample resolve, nearest-valid dilation (coverage never grows) and silhouette bands.
// All buffers are RGBA8, rows top-down. Pure and thread-safe.

#include <array>
#include <cstdint>
#include <vector>

#include "ie/format/manifest.h"
#include "ie/format/pack.h"

namespace ie::bake {

using base::Result;

using format::Band;
using format::kMapKinds;
using format::MapKind;

/// Per-map RGBA8 images of one frame (index = MapKind); maps[Emissive] empty when not captured.
struct FrameCapture {
  std::array<std::vector<uint8_t>, kMapKinds> maps;
  std::vector<uint8_t>& operator[](MapKind k) { return maps[size_t(k)]; }
  const std::vector<uint8_t>& operator[](MapKind k) const { return maps[size_t(k)]; }
};

/// Resolves `ss`×`ss` supersampled captures (size·ss square) to `size`: coverage = mean sample
/// coverage; albedo/emissive averaged in linear light over covered samples; normals averaged then
/// renormalized; ORM averaged; depth = covered sample nearest the camera (largest q).
FrameCapture resolveFrame(const FrameCapture& captured, int size, int ss);

/// Nearest-valid dilation: texels with albedo alpha 0 copy RGB (and the other maps' RGB) from the
/// nearest covered texel (8-connected BFS). Alpha stays 0. Tiles without coverage are unchanged.
void dilateFrame(FrameCapture& frame, int size);

/// Conservative silhouette bands of one tile from albedo coverage (any alpha > 0), widened by
/// `marginTexels` per side; a texel on a band edge counts for both neighbours.
std::vector<Band> analyzeBands(const uint8_t* albedoTile, int tileSize, int gutter, int frameSize, int stripCount,
                               double marginTexels = 1.5);

/// sRGB byte → linear (float32 table, like the reference), and linear → sRGB byte (rounded).
float srgbToLinear(uint8_t byte);
uint8_t linearToSrgbByte(double v);

}  // namespace ie::bake
