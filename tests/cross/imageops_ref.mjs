// Writes reference results of packages/core resolveFrame → dilateFrame → analyzeBands for random
// captures, for the C++ parity test (tests/unit/test_bake_parity.cpp).
// usage: node --experimental-transform-types imageops_ref.mjs <repoRoot> <outDir>
import { register } from 'node:module';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

register(pathToFileURL(join(import.meta.dirname, 'ts_resolve.mjs')));
const [root, outDir] = process.argv.slice(2);
const core = await import(pathToFileURL(join(root, 'packages/core/src/index.ts')));
mkdirSync(outDir, { recursive: true });

let seed = 12345;
const rand = () => ((seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) >>> 8) & 255;

const cases = [
  { name: 'ss2', frameSize: 16, gutter: 2, ss: 2, strips: 4, emissive: true, emptyRatio: 0.4 },
  { name: 'ss1', frameSize: 24, gutter: 4, ss: 1, strips: 8, emissive: false, emptyRatio: 0.7 },
  { name: 'ss3', frameSize: 16, gutter: 0, ss: 3, strips: 3, emissive: false, emptyRatio: 0.2 },
  { name: 'empty', frameSize: 16, gutter: 2, ss: 2, strips: 2, emissive: false, emptyRatio: 1.0 },
];
for (const c of cases) {
  const T = c.frameSize + 2 * c.gutter;
  const big = T * c.ss;
  const n = big * big * 4;
  const cap = { albedo: new Uint8Array(n), normal: new Uint8Array(n), depth: new Uint8Array(n), orm: new Uint8Array(n) };
  if (c.emissive) cap.emissive = new Uint8Array(n);
  for (const m of Object.values(cap)) for (let i = 0; i < n; i++) m[i] = rand();
  // Blob-shaped coverage so dilation has work: alpha 0 outside a disc, random partial alpha inside.
  for (let y = 0; y < big; y++)
    for (let x = 0; x < big; x++) {
      const dx = x / big - 0.5, dy = y / big - 0.3;
      const inside = Math.hypot(dx, dy) < 0.5 * (1 - c.emptyRatio) + 0.05 * Math.sin(x);
      if (!inside || c.emptyRatio >= 1) cap.albedo[(y * big + x) * 4 + 3] = 0;
    }
  const tile = core.resolveFrame(cap, T, c.ss, 1);
  core.dilateFrame(tile, T);
  const bands = core.analyzeBands(tile.albedo, T, c.gutter, c.frameSize, c.strips);
  const kinds = ['albedo', 'normal', 'depth', 'orm', 'emissive'];
  const concat = (obj) => Buffer.concat(kinds.filter((k) => obj[k]).map((k) => Buffer.from(obj[k])));
  writeFileSync(join(outDir, `${c.name}.in.bin`), concat(cap));
  writeFileSync(join(outDir, `${c.name}.out.bin`), concat(tile));
  writeFileSync(join(outDir, `${c.name}.json`), JSON.stringify({ ...c, tileSize: T, bands }));
}
console.log(`wrote ${cases.length} imageops reference cases to ${outDir}`);
