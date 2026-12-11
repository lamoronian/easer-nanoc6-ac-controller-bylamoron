"use client";
import { useEffect, useRef, useState } from "react";
import type { Material, Mesh as MeshType, MeshStandardMaterial as MaterialType } from "three";
import type { OrbitControls as OrbitControlsType } from "three/addons/controls/OrbitControls.js";
import type { DeviceModel, Part } from "../lib/model3d";
import { t, useLang } from "../i18n";

export type { Part };
const PARTS: Part[] = ["usb", "button", "grove"];
// Used only when the --sky token cannot be read.
const FALLBACK_HIGHLIGHT_HEX = 0x4aa8e0;
const FOV = 35;
const CABLE_RADIUS = 0.12;
// Used only when the --cable token cannot be read.
const FALLBACK_CABLE_HEX = 0x222222;
// Scene constants (not theme colours): the hemisphere light sky and ground, and the sun.
const LIGHT_SKY_HEX = 0xffffff;
const LIGHT_GROUND_HEX = 0x8a8f99;
const SUN_HEX = 0xffffff;
// Glow strength of a highlighted part: steady with reduced motion, otherwise pulsing between LOW and HIGH.
const GLOW_STEADY = 0.8;
const GLOW_LOW = 0.35;
const GLOW_HIGH = 0.95;
// For a material without emissive: how far its colour moves towards --sky when lit.
const TINT = 0.6;

type Api = { setHighlight: (part: Part | null) => void; dispose: () => void };
type Lib = typeof import("../lib/model3d");
type Three = typeof import("three");
/** checking: before mount (no browser yet); webgl: the 3D view; nowebgl / failed: the drawing. */
type View = "checking" | "webgl" | "nowebgl" | "failed";

/** True when a WebGL context can be created here. The 3D view is replaced by a drawing when it cannot. */
export function canUseWebGL(): boolean {
  try {
    const canvas = document.createElement("canvas");
    const gl = (canvas.getContext("webgl2") ?? canvas.getContext("webgl")) as WebGLRenderingContext | WebGL2RenderingContext | null;
    if (!gl) return false;
    gl.getExtension("WEBGL_lose_context")?.loseContext();
    return true;
  } catch {
    return false;
  }
}

function prefersReducedMotion(): boolean {
  return typeof window !== "undefined" && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
}

/**
 * Loads three.js and the glb (on demand, so nothing runs during the static export) and builds the view.
 * Resolves to null when `isCancelled()` turns true during a wait: whatever was made by then is disposed
 * and no canvas is added.
 */
async function createScene(host: HTMLElement, initial: Part | null, isCancelled: () => boolean): Promise<Api | null> {
  const lib = await import("../lib/model3d");
  if (isCancelled()) return null;
  const three = await import("three");
  if (isCancelled()) return null;
  const { OrbitControls } = await import("three/addons/controls/OrbitControls.js");
  if (isCancelled()) return null;
  const bytes = await lib.loadDeviceModel();
  if (isCancelled()) return null;
  const model = await lib.parseDeviceModel(bytes);
  if (isCancelled()) {
    lib.disposeObject(model.root);
    return null;
  }
  try {
    return buildScene(host, initial, model, lib, three, OrbitControls);
  } catch (err) {
    lib.disposeObject(model.root); // e.g. the renderer could not be made
    throw err;
  }
}

function buildScene(host: HTMLElement, initial: Part | null, model: DeviceModel, lib: Lib, three: Three, OrbitControls: typeof OrbitControlsType): Api {
  const { WebGLRenderer, Scene, PerspectiveCamera, HemisphereLight, DirectionalLight, MeshStandardMaterial, TubeGeometry, CatmullRomCurve3, Mesh, Group, Color, Box3, Sphere, Vector3 } = three;
  const reduced = prefersReducedMotion();
  // Colours and timings are design tokens, read when the scene is built.
  const tokens = getComputedStyle(document.documentElement);
  const skyCss = tokens.getPropertyValue("--sky").trim();
  const sky = skyCss ? new Color(skyCss) : new Color(FALLBACK_HIGHLIGHT_HEX);
  const turnMs = lib.durationMs(tokens.getPropertyValue("--dur-turn"), lib.TURN_MS_FALLBACK);
  const cableCss = tokens.getPropertyValue("--cable").trim();
  const cableColor = cableCss ? new Color(cableCss) : new Color(FALLBACK_CABLE_HEX);
  const pulseMs = lib.durationMs(tokens.getPropertyValue("--dur-pulse"), lib.PULSE_MS_FALLBACK);

  // Unit IR beside the NanoC6, and the Grove cable between the two ports. The cable joins the model,
  // so it turns with it and is disposed with it.
  const { nanoGrove, unitGrove } = lib.layoutDeviceModel(model);
  const curve = new CatmullRomCurve3(lib.cablePoints(nanoGrove, unitGrove), false, "centripetal");
  const cable = new Mesh(new TubeGeometry(curve, 48, CABLE_RADIUS, 10, false), new MeshStandardMaterial({ color: cableColor, roughness: 0.6, metalness: 0 }));
  model.root.add(cable);

  // The model turns around the centre of its bounding sphere.
  const sphere = new Box3().setFromObject(model.root).getBoundingSphere(new Sphere());
  const pivot = new Group();
  pivot.position.copy(sphere.center);
  model.root.position.copy(sphere.center).negate();
  pivot.add(model.root);

  const scene = new Scene();
  scene.add(pivot);
  // Soft light from above plus one sun, so the base colours read close to the real ones. No shadows.
  scene.add(new HemisphereLight(LIGHT_SKY_HEX, LIGHT_GROUND_HEX, 1.8));
  // The sun shines from above the camera side (set in aim), so the faces turned to the viewer are lit.
  const sun = new DirectionalLight(SUN_HEX, 2.0);
  sun.target.position.copy(sphere.center);
  scene.add(sun, sun.target);

  const camera = new PerspectiveCamera(FOV, 1, 0.1, 100);
  const target = sphere.center.clone();

  // Highlight: each lit mesh wears a clone of its own material. A material with `emissive` glows in
  // --sky (pulsing); one without it gets its colour tinted towards --sky instead (steady).
  const lit = new Map<Part, MeshType[]>();
  const original = new Map<MeshType, Material>();
  const glow = new Map<MeshType, Material>();
  const emissive = new Set<MaterialType>();
  for (const part of PARTS) {
    const meshes = lib.highlightNodes(part).map((name) => model.root.getObjectByName(name) as MeshType);
    lit.set(part, meshes);
    for (const mesh of meshes) original.set(mesh, mesh.material as Material);
  }
  const makeGlow = (base: Material): Material => {
    const m = base.clone();
    const std = m as Partial<MaterialType>;
    if (std.emissive?.isColor) {
      std.emissive.copy(sky);
      emissive.add(m as MaterialType);
    } else if (std.color?.isColor) {
      std.color.lerp(sky, TINT);
    }
    return m;
  };
  let highlight: Part | null = null;
  let highlightSet = false;
  const setGlow = (strength: number) => {
    emissive.forEach((m) => (m.emissiveIntensity = strength));
  };

  // Everything that can be disposed is created below; `dispose` copes with a build that stopped half way.
  const renderer = new WebGLRenderer({ antialias: true, alpha: true });
  let controls: OrbitControlsType | null = null;
  let observer: ResizeObserver | null = null;
  let frame = 0;
  let stopped = false;
  const render = () => renderer.render(scene, camera);
  let endIntro = () => {};

  const dispose = () => {
    stopped = true;
    cancelAnimationFrame(frame);
    observer?.disconnect();
    controls?.removeEventListener("start", endIntro);
    controls?.removeEventListener("change", render);
    controls?.dispose();
    // Geometries (the cable's too) and the materials in use, then the swapped-out originals and glows.
    lib.disposeObject(scene);
    new Set<Material>([...original.values(), ...glow.values()]).forEach((m) => m.dispose());
    renderer.dispose();
    renderer.forceContextLoss();
    renderer.domElement.remove();
  };

  try {
    const orbit = new OrbitControls(camera, renderer.domElement);
    controls = orbit;
    orbit.target.copy(target);
    orbit.enablePan = false;
    orbit.enableZoom = false; // the panel scrolls; the wheel must not be captured
    orbit.enableDamping = !reduced;

    /** Puts the camera on the part's side of the model, fitted to the current size. */
    const aim = (part: Part | null) => {
      camera.position.copy(lib.cameraPosition(target, sphere.radius, FOV, camera.aspect, part));
      const toSun = lib.viewDirection(part).add(new Vector3(0, 1, 0)).normalize();
      sun.position.copy(target).addScaledVector(toSun, sphere.radius * 2);
      orbit.update();
    };

    /** Follows the host size; the camera keeps its direction and moves to the fitted distance (fitDistance). */
    const size = () => {
      const w = Math.max(host.clientWidth, 1);
      const h = Math.max(host.clientHeight, 1);
      renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
      renderer.setSize(w, h, false);
      camera.aspect = w / h;
      const distance = lib.fitDistance(sphere.radius, FOV, camera.aspect);
      const dir = camera.position.clone().sub(target).normalize();
      camera.position.copy(target).addScaledVector(dir, distance);
      camera.near = Math.max(distance - sphere.radius * 2, distance / 100);
      camera.far = distance + sphere.radius * 2;
      camera.updateProjectionMatrix();
      orbit.update();
    };

    const setHighlight = (part: Part | null) => {
      // A new highlight turns the camera to that part's side; the same one leaves the user's view alone.
      if (!highlightSet || part !== highlight) aim(part);
      highlightSet = true;
      highlight = part;
      for (const p of PARTS) {
        for (const mesh of lit.get(p) ?? []) {
          if (p === highlight) {
            let m = glow.get(mesh);
            if (!m) {
              m = makeGlow(original.get(mesh)!);
              glow.set(mesh, m);
            }
            mesh.material = m;
          } else {
            mesh.material = original.get(mesh)!;
          }
        }
      }
      setGlow(GLOW_STEADY);
      render();
    };

    // Intro: one turn around Y with an ease-out, then stop. A drag ends it where it is.
    let introDone = reduced;
    let introStart = -1;
    endIntro = () => {
      introDone = true;
    };
    orbit.addEventListener("start", endIntro);

    const tick = (now: number) => {
      if (stopped) return;
      if (!introDone) {
        if (introStart < 0) introStart = now;
        const k = Math.min((now - introStart) / turnMs, 1);
        pivot.rotation.y = Math.PI * 2 * (1 - (1 - k) ** 3);
        if (k >= 1) {
          pivot.rotation.y = 0;
          introDone = true;
        }
      }
      orbit.update();
      if (highlight) setGlow(GLOW_LOW + (GLOW_HIGH - GLOW_LOW) * (0.5 + 0.5 * Math.sin((now / pulseMs) * Math.PI * 2)));
      render();
      frame = requestAnimationFrame(tick);
    };

    host.appendChild(renderer.domElement);
    size();
    setHighlight(initial);
    if (reduced) {
      // No animation: a steady glow, drawn again when the user rotates or the size changes.
      orbit.addEventListener("change", render);
    } else {
      frame = requestAnimationFrame(tick);
    }
    observer = new ResizeObserver(() => {
      size();
      render();
    });
    observer.observe(host);
    return { setHighlight, dispose };
  } catch (err) {
    dispose();
    throw err;
  }
}

/** The same guidance as a flat drawing, for machines without WebGL or when the model cannot be loaded. */
function Drawing({ highlight }: { highlight: Part | null }) {
  const hl = (part: Part) => (highlight === part ? " model3d-hl" : "");
  return (
    <svg className="model3d-drawing" viewBox="0 0 360 120" role="img" aria-label={t("model3d.aria")}>
      <rect className="m3d-body" x="30" y="30" width="150" height="60" rx="6" />
      <rect className={`m3d-usb${hl("usb")}`} x="12" y="50" width="18" height="20" />
      <circle className={`m3d-button${hl("button")}`} cx="95" cy="60" r="12" />
      <rect className={`m3d-grove${hl("grove")}`} x="180" y="48" width="12" height="24" />
      <rect className="m3d-led" x="58" y="38" width="12" height="8" />
      <path className="m3d-cable" d="M192 60 C215 60 215 85 238 85 C255 85 255 60 270 60" />
      <rect className="m3d-unit" x="270" y="38" width="76" height="44" rx="5" />
      <g className="m3d-labels">
        <text x="21" y="100">{t("model3d.label.usb")}</text>
        <text x="95" y="26">{t("model3d.label.button")}</text>
        <text x="186" y="100">{t("model3d.label.grove")}</text>
        <text x="308" y="100">{t("model3d.label.unit")}</text>
        <text x="64" y="112">{t("model3d.label.led")}</text>
      </g>
    </svg>
  );
}

export default function DeviceModel3D({ highlight = null }: { highlight?: Part | null }) {
  useLang(); // labels follow the language
  const hostRef = useRef<HTMLDivElement>(null);
  const apiRef = useRef<Api | null>(null);
  const highlightRef = useRef<Part | null>(highlight);
  highlightRef.current = highlight;
  // "checking" until mounted: the WebGL check needs the browser, and the static export has none.
  const [view, setView] = useState<View>("checking");

  useEffect(() => {
    setView(canUseWebGL() ? "webgl" : "nowebgl");
  }, []);

  useEffect(() => {
    if (view !== "webgl" || !hostRef.current) return;
    let cancelled = false;
    createScene(hostRef.current, highlightRef.current, () => cancelled)
      .then((api) => {
        if (!api) return;
        if (cancelled) api.dispose();
        else {
          apiRef.current = api;
          api.setHighlight(highlightRef.current);
        }
      })
      .catch((err: unknown) => {
        // Fetch, parse, a missing node or the renderer failed: show the drawing instead.
        console.warn(err);
        if (!cancelled) setView("failed");
      });
    return () => {
      cancelled = true;
      apiRef.current?.dispose();
      apiRef.current = null;
    };
  }, [view]);

  useEffect(() => {
    apiRef.current?.setHighlight(highlight);
  }, [highlight]);

  const drawing = view === "nowebgl" || view === "failed";
  return (
    <figure className="model3d">
      {drawing ? <Drawing highlight={highlight} /> : <div ref={hostRef} className="model3d-view" role="img" aria-label={t("model3d.aria")} />}
      <figcaption className="small">
        {highlight && (
          <strong className="model3d-caption-hl">
            {t(`model3d.label.${highlight}`)}: {t(`model3d.hint.${highlight}`)}
          </strong>
        )}
        <span className="muted"> {view === "failed" ? t("model3d.loadFailed") : view === "nowebgl" ? t("model3d.fallback") : t("model3d.drag")}</span>
      </figcaption>
      <ul className="model3d-legend small muted">
        {(["usb", "button", "grove", "led", "unit"] as const).map((k) => (
          <li key={k}>{t(`model3d.label.${k}`)}</li>
        ))}
      </ul>
    </figure>
  );
}
