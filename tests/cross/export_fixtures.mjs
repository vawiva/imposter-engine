// Exports the procedural test assets of packages/test-assets (the sources of conformance/packs and
// the demo assets) to .glb with three.js GLTFExporter, so the C++ baker can bake the same models.
// usage: node --experimental-transform-types export_fixtures.mjs <repoRoot> <outDir>
// Node has no canvas or FileReader; the two small polyfills below cover what GLTFExporter uses
// (DataTexture → PNG via packages/core's byte-exact encoder, Blob → ArrayBuffer).
import { register } from 'node:module';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

register(pathToFileURL(join(import.meta.dirname, 'ts_resolve.mjs')));
const [root, outDir] = process.argv.slice(2);
const core = await import(pathToFileURL(join(root, 'packages/core/src/index.ts')));

globalThis.ImageData = class { constructor(data, width, height) { Object.assign(this, { data, width, height }); } };
globalThis.OffscreenCanvas = class {
  constructor(width, height) { Object.assign(this, { width, height, pixels: null }); }
  getContext() {
    const canvas = this;
    return {
      putImageData(img) { canvas.pixels = new Uint8Array(img.data.buffer.slice(0)); },
      drawImage(src) { canvas.pixels = new Uint8Array(src.pixels ?? src.data ?? new Uint8Array(canvas.width * canvas.height * 4)); },
      getImageData() { return new ImageData(new Uint8ClampedArray(canvas.pixels.buffer.slice(0)), canvas.width, canvas.height); },
      translate() {}, scale() {},
    };
  }
  async convertToBlob() {
    return new Blob([core.encodePNG(this.pixels ?? new Uint8Array(this.width * this.height * 4), this.width, this.height)], { type: 'image/png' });
  }
};
globalThis.FileReader = class {
  readAsArrayBuffer(blob) { blob.arrayBuffer().then((b) => { this.result = b; this.onloadend?.(); }); }
  readAsDataURL(blob) {
    blob.arrayBuffer().then((b) => { this.result = `data:${blob.type || 'application/octet-stream'};base64,${Buffer.from(b).toString('base64')}`; this.onloadend?.(); });
  }
};

const three = await import(pathToFileURL(join(root, 'node_modules/three/build/three.module.js')));
const { GLTFExporter } = await import(pathToFileURL(join(root, 'node_modules/three/examples/jsm/exporters/GLTFExporter.js')));
const assets = await import(pathToFileURL(join(root, 'packages/test-assets/src/index.ts')));
mkdirSync(outDir, { recursive: true });

const exportGlb = (object, animations = []) =>
  new Promise((resolve, reject) => new GLTFExporter().parse(object, resolve, reject, { binary: true, animations, onlyVisible: true }));

const jobs = [];
for (const [name, make] of Object.entries(assets.FIXTURES)) {
  if (name === 'walker') continue;
  jobs.push([name, make(), []]);
}
const walker = assets.createWalker();
jobs.push(['walker', walker.root, walker.clips]);
for (const [name, make] of Object.entries(assets.DEMO_ASSETS)) jobs.push([`demo-${name}`, make(), []]);

for (const [name, object, clips] of jobs) {
  const scene = new three.Scene();
  scene.add(object);
  const glb = await exportGlb(scene, clips);
  writeFileSync(join(outDir, `${name}.glb`), Buffer.from(glb));
  console.log(`exported ${name}.glb (${glb.byteLength} bytes${clips.length ? `, clips: ${clips.map((c) => c.name).join(', ')}` : ''})`);
}
