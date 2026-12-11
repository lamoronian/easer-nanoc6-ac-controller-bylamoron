// The device model (glb) behind the 3D view: loading, parsing, layout and camera fit.
// No DOM and no relative imports, so `node --test` can load this file directly.
import { Box3, Vector3, MathUtils } from "three";
import type { Group, Material, Mesh, Object3D } from "three";
import { GLTFLoader } from "three/addons/loaders/GLTFLoader.js";

export type Part = "grove" | "button" | "usb";

export const MODEL_URL = "/models/nanoc6-unit-ir.glb";

/** The glb node lit for each part. */
export const PART_NODE: Record<Part, string> = { grove: "nanoc6_grove", button: "nanoc6_button", usb: "nanoc6_usb" };

/** Nodes lit together with PART_NODE: the LED sits inside the button, so it glows with it. */
export const HIGHLIGHT_EXTRA: Partial<Record<Part, string[]>> = { button: ["nanoc6_led"] };

const NANO_ROOT = "nanoc6";
const UNIT_ROOT = "unit_ir";
const MESH_NODES = [
  "nanoc6_body",
  "nanoc6_button",
  "nanoc6_led",
  "nanoc6_grove",
  "nanoc6_usb",
  "unit_ir_body",
  "unit_ir_window",
  "unit_ir_grove",
] as const;

/** Gap between the NanoC6's +X end and the Unit IR's −X end, in model units (1 = 10 mm). */
export const UNIT_GAP = 1.6;
/**
 * Scale on the bounding-sphere fit. Below 1 the sphere is cut, but the model (flat and long, so far
 * smaller than its sphere) still fits the card at every resting view; the tests check this at 16:9.
 * During the intro turn a corner may be cut briefly.
 */
export const VIEW_MARGIN = 0.95;

/**
 * Where the camera looks from, per highlighted part, so that part faces the viewer.
 * Azimuth: degrees from the front (+Z) towards +X (negative = from the left). Elevation: degrees above the horizon.
 */
export const VIEW_ANGLE: Record<Part | "none", { azimuth: number; elevation: number }> = {
  usb: { azimuth: -35, elevation: 30 }, // front-left: the −X end with the USB-C opening
  grove: { azimuth: 35, elevation: 30 }, // front-right: the +X end and the cable
  button: { azimuth: 30, elevation: 45 }, // front-right, higher: the button and LED on top
  none: { azimuth: 35, elevation: 30 },
};

// Motion. The values come from the --dur-turn / --dur-pulse tokens; these are used when a token cannot be read.
export const TURN_MS_FALLBACK = 1800;
export const PULSE_MS_FALLBACK = 1400;

export type DeviceModel = {
  root: Group;
  parts: Record<Part, Mesh>;
  /** World-space centre of the NanoC6 Grove port. */
  nanoGrove: Vector3;
  /** World-space centre of the Unit IR Grove port; `layoutDeviceModel` keeps it up to date when it moves the unit. */
  unitGrove: Vector3;
};

export function highlightNodes(part: Part): string[] {
  return [PART_NODE[part], ...(HIGHLIGHT_EXTRA[part] ?? [])];
}

function centreOf(obj: Object3D): Vector3 {
  return new Box3().setFromObject(obj).getCenter(new Vector3());
}

/**
 * Parses the glb into a fresh scene graph: every call has its own geometries and materials,
 * so each view can dispose its copy alone. Rejects if a node of the contract is missing.
 */
export function parseDeviceModel(buf: ArrayBuffer): Promise<DeviceModel> {
  return new Promise<DeviceModel>((resolve, reject) => {
    new GLTFLoader().parse(
      buf,
      "",
      (gltf) => {
        const root = gltf.scene;
        const missing = [NANO_ROOT, UNIT_ROOT, ...MESH_NODES].filter((name) => {
          const node = root.getObjectByName(name);
          return !node || ((MESH_NODES as readonly string[]).includes(name) && !(node as Mesh).isMesh);
        });
        if (missing.length) {
          disposeObject(root);
          reject(new Error(`model is missing ${missing.join(", ")}`));
          return;
        }
        root.updateMatrixWorld(true);
        const mesh = (name: string) => root.getObjectByName(name) as Mesh;
        resolve({
          root,
          parts: { grove: mesh(PART_NODE.grove), button: mesh(PART_NODE.button), usb: mesh(PART_NODE.usb) },
          nanoGrove: centreOf(mesh("nanoc6_grove")),
          unitGrove: centreOf(mesh("unit_ir_grove")),
        });
      },
      (err) => reject(err instanceof Error ? err : new Error(String(err))),
    );
  });
}

let bytes: Promise<ArrayBuffer> | null = null;

/** The glb bytes, fetched once and shared; a failed fetch is forgotten so a later view can retry. */
export function loadDeviceModel(): Promise<ArrayBuffer> {
  if (!bytes) {
    bytes = fetch(MODEL_URL)
      .then((res) => {
        if (!res.ok) throw new Error(`model fetch failed: ${res.status}`);
        return res.arrayBuffer();
      })
      .catch((err: unknown) => {
        bytes = null;
        throw err;
      });
  }
  return bytes;
}

/**
 * Moves the Unit IR to the right of the NanoC6: UNIT_GAP between their ends, bottoms aligned,
 * same depth. Idempotent: the move is measured from where the unit is now, so a second call moves
 * nothing. `model.unitGrove` is moved with the unit, so the model's fields always match the scene.
 * Returns copies of the two Grove port centres (world space). Call it while the model is not rotated.
 */
export function layoutDeviceModel(model: DeviceModel): { nanoGrove: Vector3; unitGrove: Vector3 } {
  const nano = model.root.getObjectByName(NANO_ROOT)!;
  const unit = model.root.getObjectByName(UNIT_ROOT)!;
  model.root.updateMatrixWorld(true);
  const nanoBox = new Box3().setFromObject(nano);
  const unitBox = new Box3().setFromObject(unit);
  const shift = new Vector3(
    nanoBox.max.x + UNIT_GAP - unitBox.min.x,
    nanoBox.min.y - unitBox.min.y,
    (nanoBox.min.z + nanoBox.max.z) / 2 - (unitBox.min.z + unitBox.max.z) / 2,
  );
  unit.position.add(shift);
  model.unitGrove.add(shift);
  model.root.updateMatrixWorld(true);
  return { nanoGrove: model.nanoGrove.clone(), unitGrove: model.unitGrove.clone() };
}

/** Control points of the cable: out of each port along X, sagging a little below and between them. */
export function cablePoints(from: Vector3, to: Vector3): Vector3[] {
  const span = to.x - from.x;
  const lead = span * 0.2;
  const sag = Math.max(0.15, span * 0.12);
  const low = Math.min(from.y, to.y) - sag;
  const mid = new Vector3((from.x + to.x) / 2, low, (from.z + to.z) / 2);
  return [
    from.clone(),
    new Vector3(from.x + lead, from.y - sag * 0.4, from.z),
    mid,
    new Vector3(to.x - lead, to.y - sag * 0.4, to.z),
    to.clone(),
  ];
}

/**
 * Camera distance for a sphere of `radius`: r / sin(min(vFov, hFov) / 2) × margin. With margin ≥ 1 the
 * whole sphere stays in view whatever way the model is turned. `fovDeg` is the vertical field of view.
 */
export function fitDistance(radius: number, fovDeg: number, aspect: number, margin: number = VIEW_MARGIN): number {
  const halfV = MathUtils.degToRad(fovDeg) / 2;
  const halfH = Math.atan(Math.tan(halfV) * aspect);
  return (radius / Math.sin(Math.min(halfV, halfH))) * margin;
}

/** Unit vector from the target towards the camera for a highlighted part (or none). */
export function viewDirection(part: Part | null): Vector3 {
  const { azimuth, elevation } = VIEW_ANGLE[part ?? "none"];
  const az = MathUtils.degToRad(azimuth);
  const el = MathUtils.degToRad(elevation);
  return new Vector3(Math.sin(az) * Math.cos(el), Math.sin(el), Math.cos(az) * Math.cos(el));
}

/** Camera position looking at `center` from the part's direction, at the fitted distance. */
export function cameraPosition(center: Vector3, radius: number, fovDeg: number, aspect: number, part: Part | null): Vector3 {
  return center.clone().addScaledVector(viewDirection(part), fitDistance(radius, fovDeg, aspect));
}

/** Disposes every geometry and material under `root` (each once). */
export function disposeObject(root: Object3D): void {
  const done = new Set<{ dispose: () => void }>();
  root.traverse((obj) => {
    const mesh = obj as Mesh;
    if (!mesh.isMesh) return;
    done.add(mesh.geometry);
    const mat = mesh.material as Material | Material[];
    (Array.isArray(mat) ? mat : [mat]).forEach((m) => done.add(m));
  });
  done.forEach((d) => d.dispose());
}

/** A CSS time ("1800ms", "1.4s") in milliseconds, or `fallback` when it cannot be read. */
export function durationMs(css: string, fallback: number): number {
  const m = /^\s*(\d*\.?\d+)(ms|s)\s*$/.exec(css);
  if (!m) return fallback;
  return Number(m[1]) * (m[2] === "s" ? 1000 : 1);
}
