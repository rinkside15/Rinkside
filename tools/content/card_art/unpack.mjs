// unpack.mjs <folder of .glb> <output folder> <folder with node_modules>: the public-domain pack's models without the
// compression Blender can't read.
import fs from 'fs';
import path from 'path';
import {createRequire} from 'module';
import {pathToFileURL} from 'url';
const [src, dst, home] = process.argv.slice(2);
const need = createRequire(path.resolve(home, 'x.js'));
const get = async (n) => { const m = await import(pathToFileURL(need.resolve(n))); return {...m.default, ...m}; };
const [{NodeIO}, {ALL_EXTENSIONS}, {dequantize}, {MeshoptDecoder}] = await Promise.all(
    ['@gltf-transform/core', '@gltf-transform/extensions', '@gltf-transform/functions', 'meshoptimizer'].map(get));
await MeshoptDecoder.ready;
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({'meshopt.decoder': MeshoptDecoder});
fs.mkdirSync(dst, {recursive: true});
for (const f of fs.readdirSync(src).filter((f) => f.endsWith('.glb'))) {
  const d = await io.read(`${src}/${f}`);
  await d.transform(dequantize());
  for (const e of d.getRoot().listExtensionsUsed())
    if (['EXT_meshopt_compression', 'KHR_mesh_quantization'].includes(e.extensionName)) e.dispose();
  await io.write(`${dst}/${f}`, d);
}
