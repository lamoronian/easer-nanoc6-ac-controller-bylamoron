// Checks the glb that tools/model3d/build.py writes against the contract the app relies on.
// Usage: node tools/model3d/check_glb.mjs <file.glb>   (exit 1 when there are problems)
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { resolve } from "node:path";

export const MAX_BYTES = 1048576;

/** Mesh nodes that must sit under each root group. */
export const PARTS = {
  nanoc6: ["nanoc6_body", "nanoc6_button", "nanoc6_led", "nanoc6_grove", "nanoc6_usb"],
  unit_ir: ["unit_ir_body", "unit_ir_window", "unit_ir_grove"],
};
export const REQUIRED_NODES = [...Object.keys(PARTS), ...Object.values(PARTS).flat()];

const MAGIC = 0x46546c67; // "glTF"
const CHUNK_JSON = 0x4e4f534a; // "JSON"

/** Reads the header and the JSON chunk. Throws when the buffer is not a glb. */
export function readGlb(buf) {
  if (buf.length < 20) throw new Error("too short to be a glb");
  if (buf.readUInt32LE(0) !== MAGIC) throw new Error("magic is not glTF");
  const version = buf.readUInt32LE(4);
  if (version !== 2) throw new Error(`glb version ${version}, expected 2`);
  const chunkLength = buf.readUInt32LE(12);
  if (buf.readUInt32LE(16) !== CHUNK_JSON) throw new Error("first chunk is not JSON");
  if (20 + chunkLength > buf.length) throw new Error("JSON chunk runs past the end");
  const json = JSON.parse(buf.subarray(20, 20 + chunkLength).toString("utf8"));
  return { json, bytes: buf.length };
}

/** Returns a list of problems; an empty list means the glb meets the contract. */
export function checkGlb(buf) {
  const problems = [];
  if (buf.length > MAX_BYTES) problems.push(`file is ${buf.length} bytes, over the limit of ${MAX_BYTES}`);
  let json;
  try {
    ({ json } = readGlb(buf));
  } catch (e) {
    problems.push(`not a readable glb: ${e.message}`);
    return problems;
  }

  if (json.images?.length) problems.push(`has ${json.images.length} image(s); colours must be material base colours only`);
  if (json.textures?.length) problems.push(`has ${json.textures.length} texture(s); colours must be material base colours only`);
  const extensions = [...(json.extensionsUsed ?? []), ...(json.extensionsRequired ?? [])];
  if (extensions.some((e) => /draco/i.test(e))) problems.push("uses Draco compression");

  const nodes = json.nodes ?? [];
  const byName = new Map(nodes.map((n, i) => [n.name, i]));
  const sceneRoots = json.scenes?.[json.scene ?? 0]?.nodes ?? [];
  const descendants = (index) => {
    const out = new Set();
    const stack = [...(nodes[index]?.children ?? [])];
    while (stack.length) {
      const i = stack.pop();
      if (out.has(i)) continue;
      out.add(i);
      stack.push(...(nodes[i]?.children ?? []));
    }
    return out;
  };

  const usedMaterials = new Map();
  for (const [root, parts] of Object.entries(PARTS)) {
    const rootIndex = byName.get(root);
    if (rootIndex === undefined) {
      problems.push(`missing node ${root}`);
      continue;
    }
    if (!sceneRoots.includes(rootIndex)) problems.push(`node ${root} is not at the root of the scene`);
    const under = descendants(rootIndex);
    for (const part of parts) {
      const index = byName.get(part);
      if (index === undefined) {
        problems.push(`missing node ${part}`);
        continue;
      }
      if (!under.has(index)) problems.push(`node ${part} is not under ${root}`);
      const mesh = json.meshes?.[nodes[index].mesh];
      if (!mesh) {
        problems.push(`node ${part} has no mesh`);
        continue;
      }
      for (const prim of mesh.primitives ?? []) {
        if (prim.material === undefined) {
          problems.push(`node ${part} has a primitive without a material`);
          continue;
        }
        const owner = usedMaterials.get(prim.material);
        if (owner && owner !== part) problems.push(`nodes ${owner} and ${part} share a material`);
        usedMaterials.set(prim.material, part);
      }
    }
  }

  for (const [i, m] of (json.materials ?? []).entries()) {
    const pbr = m.pbrMetallicRoughness ?? {};
    const textured = ["baseColorTexture", "metallicRoughnessTexture"].some((k) => k in pbr) ||
      ["normalTexture", "occlusionTexture", "emissiveTexture"].some((k) => k in m);
    if (textured) problems.push(`material ${m.name ?? i} uses a texture`);
  }
  return problems;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const file = process.argv[2];
  if (!file) {
    console.error("usage: node tools/model3d/check_glb.mjs <file.glb>");
    process.exit(2);
  }
  const buf = readFileSync(file);
  const problems = checkGlb(buf);
  if (problems.length) {
    for (const p of problems) console.error(`problem: ${p}`);
    process.exit(1);
  }
  const { json } = readGlb(buf);
  console.log(`ok: ${file} ${buf.length} bytes, ${json.nodes.length} nodes, ${json.meshes.length} meshes, ${json.materials.length} materials`);
}
