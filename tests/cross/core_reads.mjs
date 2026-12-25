// Cross-producer check: the TypeScript reference reader (packages/core readPack) must accept packs
// written by the C++ writer, and decode every map byte-identically to the reference pack.
// usage: node --experimental-transform-types core_reads.mjs <repoRoot> <reference.zip> <cpp.zip> [<reference.zip> <cpp.zip> ...]
import { register } from 'node:module';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

register(pathToFileURL(join(import.meta.dirname, 'ts_resolve.mjs')));
const [root, ...pairs] = process.argv.slice(2);
const core = await import(pathToFileURL(join(root, 'packages/core/src/index.ts')));
const { createWebPDecoder } = await import(pathToFileURL(join(root, 'packages/core/src/webp-decoder.ts')));
const decodeWebP = await createWebPDecoder(readFileSync(join(root, 'node_modules/@jsquash/webp/codec/dec/webp_dec.wasm')));

const read = async (file) => core.readPack(new Uint8Array(readFileSync(file)), { decodeWebP });
let failures = 0;
for (let i = 0; i < pairs.length; i += 2) {
  const [refFile, cppFile] = [pairs[i], pairs[i + 1]];
  try {
    const [ref, cpp] = [await read(refFile), await read(cppFile)];
    const problems = [];
    if (ref.assets.length !== cpp.assets.length) problems.push('asset count differs');
    ref.assets.forEach((a, k) => {
      const b = cpp.assets[k];
      if (!b || a.id !== b.id || a.frameCount !== b.frameCount) return problems.push(`asset ${a.id} differs`);
      for (const kind of ['albedo', 'normal', 'depth', 'orm', 'emissive']) {
        const x = a.maps[kind], y = b.maps[kind];
        if (!x !== !y || (x && Buffer.compare(Buffer.from(x), Buffer.from(y)) !== 0)) problems.push(`${a.id}.${kind} differs`);
      }
      if (JSON.stringify(a.silhouette) !== JSON.stringify(b.silhouette)) problems.push(`${a.id} silhouette differs`);
    });
    console.log(`${problems.length ? 'FAIL' : 'PASS'} ${cppFile} (format ${cpp.sourceVersion})${problems.length ? ': ' + problems.join(', ') : ''}`);
    failures += problems.length ? 1 : 0;
  } catch (e) {
    console.log(`FAIL ${cppFile}: ${e.message}`);
    failures++;
  }
}
process.exit(failures ? 1 : 0);
