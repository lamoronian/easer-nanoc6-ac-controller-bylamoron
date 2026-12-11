// Run in app/: npm run test:model3d (or node --test src/lib/model3d.test.ts, which also prints a module-type warning)
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { Box3, PerspectiveCamera, Sphere, Vector3 } from "three";
import type { Mesh } from "three";
import {
  MODEL_URL,
  PART_NODE,
  highlightNodes,
  parseDeviceModel,
  loadDeviceModel,
  layoutDeviceModel,
  cablePoints,
  fitDistance,
  viewDirection,
  cameraPosition,
  disposeObject,
  durationMs,
  UNIT_GAP,
  VIEW_MARGIN,
  VIEW_ANGLE,
} from "./model3d.ts";

function glbBytes(): ArrayBuffer {
  const buf = readFileSync(new URL("../../public/models/nanoc6-unit-ir.glb", import.meta.url));
  return buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.byteLength) as ArrayBuffer;
}

test("parseDeviceModel finds every part", async () => {
  const m = await parseDeviceModel(glbBytes());
  for (const p of ["grove", "button", "usb"] as const) assert.ok(m.parts[p]);
  assert.ok(m.nanoGrove.x > 0); // Grove is on the +X end of the NanoC6
  assert.ok(m.unitGrove.x < 0); // before placement, the Unit IR Grove faces −X
});

test("parseDeviceModel rejects on bad bytes", async () => {
  await assert.rejects(parseDeviceModel(new TextEncoder().encode("not a glb").buffer as ArrayBuffer));
});

test("each parse gives its own geometries and materials", async () => {
  const a = await parseDeviceModel(glbBytes());
  const b = await parseDeviceModel(glbBytes());
  assert.notEqual(a.parts.button.geometry, b.parts.button.geometry);
  assert.notEqual(a.parts.button.material, b.parts.button.material);
});

test("PART_NODE is the glb contract", () => {
  assert.deepEqual(PART_NODE, { grove: "nanoc6_grove", button: "nanoc6_button", usb: "nanoc6_usb" });
  assert.equal(MODEL_URL, "/models/nanoc6-unit-ir.glb");
});

test("the button highlight also lights the LED inside it, and every name is a mesh", async () => {
  assert.deepEqual(highlightNodes("button"), ["nanoc6_button", "nanoc6_led"]);
  assert.deepEqual(highlightNodes("grove"), ["nanoc6_grove"]);
  const m = await parseDeviceModel(glbBytes());
  for (const p of ["grove", "button", "usb"] as const) {
    for (const name of highlightNodes(p)) assert.equal((m.root.getObjectByName(name) as Mesh | undefined)?.isMesh, true, name);
  }
});

test("layoutDeviceModel puts the Unit IR UNIT_GAP (1.6) units to the right, bottoms aligned", async () => {
  const m = await parseDeviceModel(glbBytes());
  const { nanoGrove, unitGrove } = layoutDeviceModel(m);
  const nano = new Box3().setFromObject(m.root.getObjectByName("nanoc6")!);
  const unit = new Box3().setFromObject(m.root.getObjectByName("unit_ir")!);
  assert.ok(Math.abs(unit.min.x - nano.max.x - UNIT_GAP) < 1e-6);
  assert.ok(Math.abs(unit.min.y - nano.min.y) < 1e-6);
  assert.ok(nanoGrove.x < unitGrove.x);
  assert.ok(unitGrove.x > nano.max.x && unitGrove.x < unit.max.x);
});

test("cablePoints starts and ends at the Grove ports and sags between them", async () => {
  const m = await parseDeviceModel(glbBytes());
  const { nanoGrove, unitGrove } = layoutDeviceModel(m);
  const pts = cablePoints(nanoGrove, unitGrove);
  assert.ok(pts[0].equals(nanoGrove));
  assert.ok(pts[pts.length - 1].equals(unitGrove));
  const low = Math.min(...pts.map((p) => p.y));
  assert.ok(low < Math.min(nanoGrove.y, unitGrove.y));
  for (const p of pts) assert.ok(p.x >= nanoGrove.x && p.x <= unitGrove.x);
});

test("fitDistance follows the narrower field of view; a margin of 1 or more keeps the whole sphere in view", () => {
  const fov = 35;
  const halfV = (fov * Math.PI) / 360;
  for (const aspect of [0.6, 16 / 9, 2.5]) {
    const halfH = Math.atan(Math.tan(halfV) * aspect);
    assert.ok(Math.abs(fitDistance(4, fov, aspect) - (4 / Math.sin(Math.min(halfV, halfH))) * VIEW_MARGIN) < 1e-9);
    const seen = Math.asin(4 / fitDistance(4, fov, aspect, 1.08)); // half-angle the sphere takes up from the camera
    assert.ok(seen < halfV && seen < halfH, `aspect ${aspect}`);
  }
});

test("the camera faces the highlighted part", async () => {
  const m = await parseDeviceModel(glbBytes());
  layoutDeviceModel(m);
  const sphere = new Box3().setFromObject(m.root).getBoundingSphere(new Sphere());
  const at = (part: "usb" | "grove" | "button" | null) => cameraPosition(sphere.center, sphere.radius, 35, 16 / 9, part);
  const usb = at("usb");
  assert.ok(usb.x < 0, "usb: camera on the −X side, facing the USB-C end");
  assert.ok(usb.z > sphere.center.z);
  for (const part of ["grove", "button", null] as const) {
    const p = at(part);
    assert.ok(p.x > sphere.center.x && p.z > sphere.center.z, `${part}: front-right`);
  }
  const elevation = (v: Vector3) => Math.asin(v.clone().sub(sphere.center).normalize().y);
  assert.ok(elevation(at("button")) > elevation(at("grove")));
  assert.ok(Math.abs(viewDirection("usb").length() - 1) < 1e-9);
});

test("parseDeviceModel rejects when a required mesh node is missing", async () => {
  // Rename the LED node in the glb's JSON chunk (same length, so the chunk sizes stay valid).
  const bytes = new Uint8Array(glbBytes().slice(0));
  const jsonLength = new DataView(bytes.buffer).getUint32(12, true);
  const json = new TextDecoder().decode(bytes.subarray(20, 20 + jsonLength));
  assert.ok(json.includes('"nanoc6_led"'));
  bytes.set(new TextEncoder().encode(json.replace('"nanoc6_led"', '"nanoc6_lex"')), 20);
  await assert.rejects(parseDeviceModel(bytes.buffer), /nanoc6_led/);
});

test("layoutDeviceModel is idempotent and keeps unitGrove up to date", async () => {
  const m = await parseDeviceModel(glbBytes());
  const first = layoutDeviceModel(m);
  const unit = m.root.getObjectByName("unit_ir")!;
  const placed = unit.position.clone();
  const second = layoutDeviceModel(m);
  assert.ok(unit.position.distanceTo(placed) < 1e-9);
  assert.ok(second.unitGrove.distanceTo(first.unitGrove) < 1e-9);
  assert.ok(m.unitGrove.distanceTo(first.unitGrove) < 1e-9);
  const grove = new Box3().setFromObject(m.root.getObjectByName("unit_ir_grove")!).getCenter(new Vector3());
  assert.ok(grove.distanceTo(m.unitGrove) < 1e-6);
});

test("disposeObject disposes every geometry and material once", async () => {
  const m = await parseDeviceModel(glbBytes());
  let geometries = 0;
  let materials = 0;
  m.root.traverse((o) => {
    const mesh = o as Mesh;
    if (!mesh.isMesh) return;
    mesh.geometry.addEventListener("dispose", () => geometries++);
    (Array.isArray(mesh.material) ? mesh.material : [mesh.material]).forEach((mat) => mat.addEventListener("dispose", () => materials++));
  });
  disposeObject(m.root);
  assert.equal(geometries, 8);
  assert.equal(materials, 8);
});

test("durationMs reads a CSS time and falls back when it cannot", () => {
  assert.equal(durationMs("1800ms", 1), 1800);
  assert.equal(durationMs(" 1.4s ", 1), 1400);
  assert.equal(durationMs("", 1600), 1600);
  assert.equal(durationMs("fast", 1600), 1600);
});

test("loadDeviceModel caches the bytes and retries after a failed fetch", async () => {
  const real = globalThis.fetch;
  let calls = 0;
  let fail = true;
  globalThis.fetch = (async (url: string) => {
    calls++;
    assert.equal(url, MODEL_URL);
    if (fail) throw new Error("offline");
    return new Response(new Uint8Array([1, 2, 3]));
  }) as typeof fetch;
  try {
    await assert.rejects(loadDeviceModel());
    fail = false;
    const a = await loadDeviceModel();
    const b = await loadDeviceModel();
    assert.equal(a, b);
    assert.equal(a.byteLength, 3);
    assert.equal(calls, 2);
  } finally {
    globalThis.fetch = real;
  }
});

test("at rest, every view keeps the whole model inside a 16:9 card", async () => {
  const m = await parseDeviceModel(glbBytes());
  const { nanoGrove, unitGrove } = layoutDeviceModel(m);
  // The group as the view shows it: both units and the cable between them.
  const box = new Box3().setFromObject(m.root);
  for (const p of cablePoints(nanoGrove, unitGrove)) box.expandByPoint(p);
  const sphere = box.getBoundingSphere(new Sphere());
  const aspect = 16 / 9;
  for (const key of Object.keys(VIEW_ANGLE) as (keyof typeof VIEW_ANGLE)[]) {
    const part = key === "none" ? null : key;
    const camera = new PerspectiveCamera(35, aspect, 0.1, 100);
    camera.position.copy(cameraPosition(sphere.center, sphere.radius, 35, aspect, part));
    camera.lookAt(sphere.center);
    camera.updateMatrixWorld();
    camera.updateProjectionMatrix();
    for (const x of [box.min.x, box.max.x])
      for (const y of [box.min.y, box.max.y])
        for (const z of [box.min.z, box.max.z]) {
          const ndc = new Vector3(x, y, z).project(camera);
          assert.ok(Math.abs(ndc.x) <= 1 && Math.abs(ndc.y) <= 1, `${key}: corner (${x}, ${y}, ${z}) at NDC (${ndc.x}, ${ndc.y})`);
        }
  }
});
