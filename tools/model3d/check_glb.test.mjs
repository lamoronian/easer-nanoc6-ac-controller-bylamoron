import { test } from "node:test";
import assert from "node:assert/strict";
import { readGlb, checkGlb, MAX_BYTES, REQUIRED_NODES } from "./check_glb.mjs";

const MESH_NODES = [
  "nanoc6_body", "nanoc6_button", "nanoc6_led", "nanoc6_grove", "nanoc6_usb",
  "unit_ir_body", "unit_ir_window", "unit_ir_grove",
];

/**
 * A glTF JSON that meets the contract: 2 root groups and 8 mesh nodes, one material each.
 * `omit` leaves mesh nodes out while keeping the child indices consistent.
 */
function goodJson({ omit = [] } = {}) {
  const parts = MESH_NODES.filter((name) => !omit.includes(name));
  const childIndices = (prefix) =>
    parts.map((name, i) => (name.startsWith(prefix) ? i + 2 : -1)).filter((i) => i >= 0);
  const nodes = [
    { name: "nanoc6", children: childIndices("nanoc6_") },
    { name: "unit_ir", children: childIndices("unit_ir_") },
    ...parts.map((name, i) => ({ name, mesh: i })),
  ];
  return {
    asset: { version: "2.0" },
    scene: 0,
    scenes: [{ nodes: [0, 1] }],
    nodes,
    meshes: parts.map((name, i) => ({ name, primitives: [{ attributes: { POSITION: 0 }, material: i }] })),
    materials: parts.map((name) => ({ name, pbrMetallicRoughness: { baseColorFactor: [0.5, 0.5, 0.5, 1] } })),
  };
}

function pad4(buf, fill) {
  const extra = (4 - (buf.length % 4)) % 4;
  return Buffer.concat([buf, Buffer.alloc(extra, fill)]);
}

/** A glb: 12-byte header, a JSON chunk, and an optional BIN chunk of `binBytes` zero bytes. */
function makeGlb(json, { magic = "glTF", binBytes = null } = {}) {
  const jsonBuf = pad4(Buffer.from(JSON.stringify(json), "utf8"), 0x20);
  const chunks = [];
  const jsonHead = Buffer.alloc(8);
  jsonHead.writeUInt32LE(jsonBuf.length, 0);
  jsonHead.writeUInt32LE(0x4e4f534a, 4); // "JSON"
  chunks.push(jsonHead, jsonBuf);
  if (binBytes !== null) {
    const bin = Buffer.alloc(binBytes);
    const binHead = Buffer.alloc(8);
    binHead.writeUInt32LE(bin.length, 0);
    binHead.writeUInt32LE(0x004e4942, 4); // "BIN\0"
    chunks.push(binHead, bin);
  }
  const body = Buffer.concat(chunks);
  const header = Buffer.alloc(12);
  header.write(magic, 0, 4, "latin1");
  header.writeUInt32LE(2, 4);
  header.writeUInt32LE(12 + body.length, 8);
  return Buffer.concat([header, body]);
}

test("the contract lists the 10 node names", () => {
  assert.deepEqual([...REQUIRED_NODES].sort(), ["nanoc6", "unit_ir", ...MESH_NODES].sort());
  assert.equal(MAX_BYTES, 1048576);
});

test("readGlb returns the JSON chunk and the byte count", () => {
  const buf = makeGlb(goodJson(), { binBytes: 0 });
  const { json, bytes } = readGlb(buf);
  assert.equal(json.nodes[0].name, "nanoc6");
  assert.equal(bytes, buf.length);
});

test("a glb that meets the contract has no problems", () => {
  assert.deepEqual(checkGlb(makeGlb(goodJson())), []);
  assert.deepEqual(checkGlb(makeGlb(goodJson(), { binBytes: 0 })), []);
});

test("a missing mesh node is named", () => {
  const json = goodJson({ omit: ["nanoc6_usb"] });
  const problems = checkGlb(makeGlb(json));
  assert.equal(problems.length, 1);
  assert.match(problems[0], /nanoc6_usb/);
});

test("images are a problem", () => {
  const json = goodJson();
  json.images = [{}];
  assert.equal(checkGlb(makeGlb(json)).length, 1);
});

test("Draco is a problem", () => {
  const json = goodJson();
  json.extensionsUsed = ["KHR_draco_mesh_compression"];
  assert.equal(checkGlb(makeGlb(json)).length, 1);
});

test("a buffer that is not glTF is a problem", () => {
  assert.equal(checkGlb(makeGlb(goodJson(), { magic: "abcd" })).length, 1);
});

test("a file over 1 048 576 bytes is a problem", () => {
  const problems = checkGlb(makeGlb(goodJson(), { binBytes: 1048576 }));
  assert.equal(problems.length, 1);
  assert.match(problems[0], /1048576/);
});
