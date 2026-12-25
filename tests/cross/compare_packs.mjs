// Compares the maps of two packs of the same asset (e.g. a TypeScript-baked reference pack and a
// C++ bake of the same source with the same settings). Both are read with packages/core readPack.
// usage: node --experimental-transform-types compare_packs.mjs <repoRoot> <reference.zip> <candidate.zip> [--max-coverage-mismatch 0.02] [--max-mean 6]
// Prints per-map statistics over texels both packs cover; exits 1 when a threshold is exceeded.
import { register } from 'node:module';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

register(pathToFileURL(join(import.meta.dirname, 'ts_resolve.mjs')));
const [root, refFile, candFile, ...rest] = process.argv.slice(2);
const opt = (name, dflt) => { const i = rest.indexOf(name); return i >= 0 ? Number(rest[i + 1]) : dflt; };
const maxCoverage = opt('--max-coverage-mismatch', 0.02);
const maxMean = opt('--max-mean', 6);
const core = await import(pathToFileURL(join(root, 'packages/core/src/index.ts')));
const { createWebPDecoder } = await import(pathToFileURL(join(root, 'packages/core/src/webp-decoder.ts')));
const decodeWebP = await createWebPDecoder(readFileSync(join(root, 'node_modules/@jsquash/webp/codec/dec/webp_dec.wasm')));
const read = async (f) => core.readPack(new Uint8Array(readFileSync(f)), { decodeWebP });
const [ref, cand] = [await read(refFile), await read(candFile)];
const a = ref.assets[0], b = cand.assets[0];

const problems = [];
for (const k of ['gridSize', 'frameSize', 'gutter', 'frameCount', 'projection']) if (a[k] !== b[k]) problems.push(`${k}: ${a[k]} vs ${b[k]}`);
const rel = (x, y) => Math.abs(x - y) / Math.max(Math.abs(x), Math.abs(y), 1e-9);
if (rel(a.bounds.sphereRadius, b.bounds.sphereRadius) > 0.01) problems.push(`sphereRadius ${a.bounds.sphereRadius} vs ${b.bounds.sphereRadius}`);
for (let c = 0; c < 3; c++) if (Math.abs(a.center[c] - b.center[c]) > 0.01 * a.bounds.sphereRadius) problems.push(`center[${c}] ${a.center[c]} vs ${b.center[c]}`);
if (problems.length) { console.log(`FAIL ${candFile}: ${problems.join('; ')}`); process.exit(1); }

const A = a.maps.albedo, B = b.maps.albedo;
let covA = 0, covB = 0, both = 0, mismatch = 0;
for (let i = 3; i < A.length; i += 4) {
  const ca = A[i] > 127, cb = B[i] > 127;
  covA += ca; covB += cb; both += ca && cb; mismatch += ca !== cb;
}
const coverageMismatch = mismatch / Math.max(covA, 1);
const lines = [`coverage: ref ${covA} texels, candidate ${covB}, mismatch ${(coverageMismatch * 100).toFixed(2)} % of ref`];
let worst = 0;
for (const kind of ['albedo', 'normal', 'depth', 'orm', 'emissive']) {
  const x = a.maps[kind], y = b.maps[kind];
  if (!x || !y) { if (!x !== !y) lines.push(`${kind}: present in only one pack`); continue; }
  let sum = 0, n = 0, big = 0, max = 0;
  for (let i = 0; i < x.length; i += 4) {
    if (!(A[i + 3] > 127 && B[i + 3] > 127)) continue;
    const ch = kind === 'depth' ? [Math.abs(((x[i] << 8) | x[i + 1]) - ((y[i] << 8) | y[i + 1])) / 256] : [0, 1, 2].map((c) => Math.abs(x[i + c] - y[i + c]));
    for (const d of ch) { sum += d; n++; max = Math.max(max, d); if (d > 16) big++; }
  }
  const mean = sum / Math.max(n, 1);
  worst = Math.max(worst, mean);
  lines.push(`${kind}: mean |Δ| ${mean.toFixed(2)}, max ${max.toFixed(1)}, ${(100 * big / Math.max(n, 1)).toFixed(2)} % over 16${kind === 'depth' ? ' (depth in 1/256 of the 16-bit range)' : ''}`);
}
const ok = coverageMismatch <= maxCoverage && worst <= maxMean;
console.log(`${ok ? 'PASS' : 'FAIL'} ${candFile} vs ${refFile}\n  ${lines.join('\n  ')}`);
process.exit(ok ? 0 : 1);
