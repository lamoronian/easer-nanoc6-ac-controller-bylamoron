"""Builds app/public/models/nanoc6-unit-ir.glb from the official M5Stack STL files.

Run headless (see README.md in this folder):
  blender -b -P tools/model3d/build.py -- --out app/public/models/nanoc6-unit-ir.glb [--previews DIR]

The glb contract (checked by tools/model3d/check_glb.mjs, used by the app):
  - root nodes `nanoc6` and `unit_ir`;
  - under `nanoc6`: nanoc6_body, nanoc6_button, nanoc6_led, nanoc6_grove, nanoc6_usb;
  - under `unit_ir`: unit_ir_body, unit_ir_window, unit_ir_grove;
  - 1 unit = 10 mm, Y up; nanoc6 centred at the origin with its long axis on X, USB-C at -X,
    Grove at +X, button and LED on +Y; unit_ir centred at its own origin with its Grove port at -X;
  - one material per mesh, base colour only (no textures, no images, no Draco).

The STL files hold only the plastic shells. Parts that are not in them (the USB-C receptacle, the
Grove sockets, the LED window and the IR windows) are added as small primitives at their real
positions, measured from the shells (spec ruling 6.8). The button is cut out of the NanoC6 cap.
All measurements below are in the STL's own millimetre coordinates.
"""
import argparse
import math
import os
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STL_DIR = os.path.join(REPO, "third_party", "m5stack-hardware")
MAX_BYTES = 1048576
# Decimation starts only when the full-detail file is larger than this (well inside MAX_BYTES).
TARGET_BYTES = 700 * 1024
DECIMATE_RATIOS = [1.0, 0.8, 0.6, 0.45, 0.35, 0.25]
SMOOTH_ANGLE = math.radians(30)

# sRGB colours; roughness. Metallic is 0 everywhere (the app has no environment map).
COLOURS = {
    "nanoc6_body": ("#E9E9E6", 0.55),    # shell: near-white grey
    "nanoc6_button": ("#3C3F44", 0.5),   # button: dark grey
    "nanoc6_led": ("#D3DADF", 0.25),     # LED window: light grey that reads as translucent
    "nanoc6_grove": ("#F7F7F4", 0.6),    # Grove socket: white
    "nanoc6_usb": ("#9AA0A8", 0.3),      # USB-C receptacle: metal grey
    "unit_ir_body": ("#F2C14E", 0.55),   # Unit IR shell: the yellow the app uses today
    "unit_ir_window": ("#2B2D31", 0.2),  # IR emitter and receiver windows: dark smoke
    "unit_ir_grove": ("#F7F7F4", 0.6),   # Grove socket: white
}

# --- NanoC6 (NanoC6.stl). The file holds the assembled cap and base (y 0..12.4) and an exploded
# copy of each (y < 0). Assembled: x 0.10..23.57 (USB-C end at low x), y 0.35..12.35, z -9.5..0.
NANO_ASSEMBLED_MIN_Y = 0.0
NANO_CAP_MAX_X = 17.0           # the cap spans x 0.16..16.68; the base runs on to 23.57
# Button: the cap top has a C-shaped through slot (outer x 6.46..13.90, y 2.34..10.37, 0.6 wide)
# that frees a flap hinged at its -X side, with a nub under it that presses the switch.
BUTTON_HINGE_X = 7.0            # cut across the hinge just past the rounded ends of the slot
BUTTON_HINGE_Y = (2.64, 10.07)  # between the centre lines of the two slot arms
BUTTON_NUB = Vector((11.78, 6.35, -2.6))   # nub under the flap (x 11.05..12.51, y 5.58..7.12)
BUTTON_EXPECTED = ((7.0, 2.9, -2.7), (13.35, 9.8, 0.01))  # bounds the cut-out flap must fit in
# LED window: a through slit in the flap, x 8.76..9.40, y 4.34..8.37.
LED = dict(axis="z", centre=(9.08, 6.355), front=-0.05, sign=+1, depth=0.95,
           outer=(0.58, 3.95, 0.29))
# USB-C: the cap end wall at x 0.16 has an opening y 1.85..10.85 wide, z -4.7..-1.7 (the base top
# closes it below). The receptacle sits just inside it.
USB = dict(axis="x", centre=(6.35, -3.2), front=0.45, sign=-1, depth=3.5,
           outer=(8.4, 2.8, 1.35), inner=(7.8, 2.2, 1.05, 3.1))
USB_TONGUE = ((0.95, 6.35 - 3.3, -3.2 - 0.35), (3.6, 6.35 + 3.3, -3.2 + 0.35))
# Grove: the base runs on past the cap (x 16.7..23.57) with no lid; the right-angle Grove socket
# sits there with its opening at the +X end, above the end wall (top at z -5.15).
NANO_GROVE = dict(axis="x", centre=(6.35, -3.35), front=23.45, sign=+1, depth=6.4,
                  outer=(10.0, 5.5, 0.3), inner=(8.4, 3.0, 0.2, 4.5))

# --- Unit IR (Unit_IR.stl). The file holds the assembled unit (x 429.27..453.27) and an exploded
# copy of its two shells (x > 460). Assembled: x 429.27..453.27, y 253.22..285.22 (Grove at low
# y), z -2..6 (the IR windows are on the +z face).
IR_ASSEMBLED_MAX_X = 460.0
# Grove: a notch in the shell at the low-y end, x 436.17..446.37, y 253.22..260.22, open above z 1.1.
IR_GROVE = dict(axis="y", centre=(441.27, 3.4), front=253.4, sign=-1, depth=6.7,
                outer=(10.0, 4.6, 0.3), inner=(8.4, 2.8, 0.2, 4.5))
# IR windows: two 5.06 mm holes through the top plate (z 5..6), centres y 277.22, x 436.27/446.27.
IR_WINDOWS = [dict(axis="z", centre=(x, 277.225), front=5.93, sign=+1, depth=0.93,
                   outer=(4.9, 4.9, 2.45)) for x in (436.27, 446.27)]


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser(prog="build.py")
    ap.add_argument("--out", required=True, help="path of the glb to write")
    ap.add_argument("--previews", help="folder for three preview PNGs (optional)")
    return ap.parse_args(argv)


# ---------------------------------------------------------------- geometry helpers

def load_stl(name):
    """Imports an STL unchanged (mm, Z up) and returns its geometry as a bmesh."""
    bpy.ops.wm.stl_import(filepath=os.path.join(STL_DIR, name), global_scale=1.0,
                          forward_axis="Y", up_axis="Z")
    obj = bpy.context.selected_objects[0]
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    mesh = obj.data
    bpy.data.objects.remove(obj)
    bpy.data.meshes.remove(mesh)
    return bm


def bounds(points):
    pts = list(points)
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    return lo, hi


def islands(bm):
    """Splits a bmesh into its loose parts with mesh.separate(type='LOOSE'); one bmesh each,
    in a fixed order (by the low corner of their bounds)."""
    me = bpy.data.meshes.new("loose")
    bm.to_mesh(me)
    obj = bpy.data.objects.new("loose", me)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.separate(type="LOOSE")
    bpy.ops.object.mode_set(mode="OBJECT")
    parts = []
    for o in list(bpy.context.selected_objects):
        part = bmesh.new()
        part.from_mesh(o.data)
        data = o.data
        bpy.data.objects.remove(o)
        bpy.data.meshes.remove(data)
        lo, _ = bounds(v.co for v in part.verts)
        parts.append(((round(lo.x, 4), round(lo.y, 4), round(lo.z, 4), len(part.faces)), part))
    return [part for _, part in sorted(parts, key=lambda p: p[0])]


def merge(*parts):
    out = bmesh.new()
    for part in parts:
        me = bpy.data.meshes.new("tmp")
        part.to_mesh(me)
        out.from_mesh(me)
        bpy.data.meshes.remove(me)
    return out


def rounded_rect(w, h, r, seg=6):
    """Counter-clockwise outline of a rounded rectangle centred at 0 (a stadium when r = h/2)."""
    r = min(r, w / 2 * 0.999, h / 2 * 0.999)
    corners = [(w / 2 - r, h / 2 - r, 0), (-w / 2 + r, h / 2 - r, 90),
               (-w / 2 + r, -h / 2 + r, 180), (w / 2 - r, -h / 2 + r, 270)]
    pts = []
    for cx, cy, start in corners:
        for k in range(seg + 1):
            a = math.radians(start + 90 * k / seg)
            pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def prism(axis, centre, front, sign, depth, outer, inner=None):
    """A rounded-rectangle prism along `axis`. Its front face is at `front` and faces `sign`.
    With `inner` = (w, h, r, cavity depth) it gets a socket-like cavity open at the front."""
    def to3(u, v, a):
        return {"x": (a, u, v), "y": (u, a, v), "z": (u, v, a)}[axis]

    bm = bmesh.new()
    back = front - sign * depth

    def ring(w, h, r, a):
        return [bm.verts.new(to3(centre[0] + u, centre[1] + v, a)) for u, v in rounded_rect(w, h, r)]

    of, ob = ring(*outer, front), ring(*outer, back)
    n = len(of)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((of[i], ob[i], ob[j], of[j]))
    bm.faces.new(list(reversed(ob)))
    if inner is None:
        bm.faces.new(of)
    else:
        w, h, r, cavity = inner
        inf, inb = ring(w, h, r, front), ring(w, h, r, front - sign * cavity)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((of[i], of[j], inf[j], inf[i]))
            bm.faces.new((inf[i], inf[j], inb[j], inb[i]))
        bm.faces.new(list(reversed(inb)))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return bm


def box(lo, hi):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    size = Vector(hi) - Vector(lo)
    mid = (Vector(hi) + Vector(lo)) / 2
    bmesh.ops.transform(bm, matrix=Matrix.Translation(mid) @ Matrix.Diagonal(size.to_4d()),
                        verts=bm.verts)
    return bm


def cut_button(cap):
    """Cuts the button flap out of the NanoC6 cap. Returns (cap without flap, flap)."""
    res = bmesh.ops.bisect_plane(cap, geom=cap.verts[:] + cap.edges[:] + cap.faces[:],
                                 plane_co=(BUTTON_HINGE_X, 0, 0), plane_no=(1, 0, 0))
    hinge = [e for e in res["geom_cut"] if isinstance(e, bmesh.types.BMEdge)
             and all(BUTTON_HINGE_Y[0] < v.co.y < BUTTON_HINGE_Y[1] for v in e.verts)]
    if not hinge:
        raise SystemExit("button: no hinge edges found; has NanoC6.stl changed?")
    bmesh.ops.split_edges(cap, edges=hinge)
    parts = islands(cap)
    flap = min(parts, key=lambda p: min((f.calc_center_median() - BUTTON_NUB).length for f in p.faces))
    lo, hi = bounds(v.co for v in flap.verts)
    want_lo, want_hi = (Vector(c) for c in BUTTON_EXPECTED)
    if any(lo[i] < want_lo[i] or hi[i] > want_hi[i] for i in range(3)):
        raise SystemExit(f"button: cut-out flap {tuple(lo)}..{tuple(hi)} is not where expected")
    rest = merge(*[p for p in parts if p is not flap])
    return rest, flap


# ---------------------------------------------------------------- the two devices

def build_nanoc6():
    shells = [p for p in islands(load_stl("NanoC6.stl"))
              if bounds(v.co for v in p.verts)[0].y >= NANO_ASSEMBLED_MIN_Y]
    caps = [p for p in shells if bounds(v.co for v in p.verts)[1].x < NANO_CAP_MAX_X]
    bases = [p for p in shells if bounds(v.co for v in p.verts)[1].x >= NANO_CAP_MAX_X]
    if len(caps) != 1 or len(bases) != 1:
        raise SystemExit(f"NanoC6.stl: expected 1 cap and 1 base, found {len(caps)} and {len(bases)}")
    cap, flap = cut_button(caps[0])
    body = merge(cap, bases[0])
    usb = merge(prism(**USB), box(*USB_TONGUE))
    parts = {
        "nanoc6_body": body,
        "nanoc6_button": flap,
        "nanoc6_led": prism(**LED),
        "nanoc6_grove": prism(**NANO_GROVE),
        "nanoc6_usb": usb,
    }
    lo, hi = bounds(v.co for v in body.verts)
    centre = (lo + hi) / 2
    # mm -> 1/10, centred; X stays the long axis (USB-C at -X), STL +Z is up.
    transform = Matrix.Scale(0.1, 4) @ Matrix.Translation(-centre)
    return parts, transform, (lo, hi)


def build_unit_ir():
    shells = [p for p in islands(load_stl("Unit_IR.stl"))
              if bounds(v.co for v in p.verts)[1].x <= IR_ASSEMBLED_MAX_X]
    if len(shells) != 1:
        raise SystemExit(f"Unit_IR.stl: expected 1 assembled unit, found {len(shells)}")
    body = shells[0]
    parts = {
        "unit_ir_body": body,
        "unit_ir_window": merge(*[prism(**w) for w in IR_WINDOWS]),
        "unit_ir_grove": prism(**IR_GROVE),
    }
    lo, hi = bounds(v.co for v in body.verts)
    centre = (lo + hi) / 2
    # mm -> 1/10, centred, turned -90 degrees about Z so the Grove port (STL -Y) faces -X.
    transform = Matrix.Scale(0.1, 4) @ Matrix.Rotation(-math.pi / 2, 4, "Z") @ Matrix.Translation(-centre)
    return parts, transform, (lo, hi)


# ---------------------------------------------------------------- scene and export

def srgb_to_linear(hex_colour):
    out = []
    for i in (1, 3, 5):
        c = int(hex_colour[i:i + 2], 16) / 255
        out.append(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4)
    return out


def make_material(name):
    hex_colour, roughness = COLOURS[name]
    rgba = (*srgb_to_linear(hex_colour), 1.0)
    mat = bpy.data.materials.new(name)
    bsdf = next(n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled")
    bsdf.inputs["Base Color"].default_value = rgba
    bsdf.inputs["Metallic"].default_value = 0.0
    bsdf.inputs["Roughness"].default_value = roughness
    mat.diffuse_color = rgba  # for the Workbench previews
    mat.roughness = roughness
    mat.metallic = 0.0
    return mat


def make_object(name, bm, transform, parent):
    bm.transform(transform)
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    me.shade_smooth()
    me.set_sharp_from_angle(angle=SMOOTH_ANGLE)
    me.materials.append(make_material(name))
    obj = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(obj)
    # Origin at the centre of the part's bounds, so the app can scale a part in place.
    lo, hi = bounds(v.co for v in me.vertices)
    mid = (lo + hi) / 2
    me.transform(Matrix.Translation(-mid))
    obj.location = mid
    obj.parent = parent
    return obj


def build_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    report = {}
    for root_name, builder in (("nanoc6", build_nanoc6), ("unit_ir", build_unit_ir)):
        parts, transform, stl_bounds = builder()
        root = bpy.data.objects.new(root_name, None)
        bpy.context.scene.collection.objects.link(root)
        for name, bm in parts.items():
            make_object(name, bm, transform, root)
        report[root_name] = stl_bounds
    return report


def decimate(ratio):
    """Lowers the face count of the STL-derived meshes (primitives are already small)."""
    if ratio >= 1.0:
        return
    for name in ("nanoc6_body", "nanoc6_button", "unit_ir_body"):
        obj = bpy.data.objects[name]
        mod = obj.modifiers.new("decimate", "DECIMATE")
        mod.decimate_type = "COLLAPSE"
        mod.ratio = ratio
        depsgraph = bpy.context.evaluated_depsgraph_get()
        new_mesh = bpy.data.meshes.new_from_object(obj.evaluated_get(depsgraph))
        old = obj.data
        obj.modifiers.remove(mod)
        obj.data = new_mesh
        new_mesh.name = name
        bpy.data.meshes.remove(old)


def export(path):
    bpy.ops.export_scene.gltf(
        filepath=path,
        export_format="GLB",
        export_draco_mesh_compression_enable=False,
        export_image_format="NONE",
        export_materials="EXPORT",
        export_texcoords=False,
        export_normals=True,
        export_tangents=False,
        export_vertex_color="NONE",
        export_attributes=False,
        export_yup=True,
        export_apply=True,
        export_extras=False,
        export_cameras=False,
        export_lights=False,
        export_animations=False,
        export_skins=False,
        export_morph=False,
    )
    return os.path.getsize(path)


# ---------------------------------------------------------------- previews

def render_previews(folder):
    """Three Workbench renders (about 800x600) with the material colours: three-quarter front,
    top, and the -X end with the USB-C port. Unit IR is moved aside for the pictures only."""
    os.makedirs(folder, exist_ok=True)
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "MATERIAL"
    scene.display.shading.show_cavity = True  # darkens creases, so the ports and the slit read
    scene.display.shading.show_object_outline = False
    scene.render.resolution_x, scene.render.resolution_y = 800, 600
    scene.render.film_transparent = False
    world = bpy.data.worlds.new("preview")
    world.color = (0.045, 0.05, 0.06)  # dark, so the light greys and the metal stand out
    scene.world = world
    unit = bpy.data.objects["unit_ir"]
    unit.location = (4.2, 0, 0)  # 1 unit = 10 mm; Blender X = glTF X

    cam_data = bpy.data.cameras.new("preview")
    cam = bpy.data.objects.new("preview", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam

    def look(eye, target, ortho=None, lens=50):
        cam.location = Vector(eye)
        forward = (Vector(target) - cam.location).normalized()
        up = Vector((0, 0, 1)) if abs(forward.z) < 0.99 else Vector((0, 1, 0))
        right = forward.cross(up).normalized()
        cam_up = right.cross(forward)
        cam.rotation_euler = Matrix((right, cam_up, -forward)).transposed().to_euler()
        cam_data.type = "ORTHO" if ortho else "PERSP"
        if ortho:
            cam_data.ortho_scale = ortho
        cam_data.lens = lens

    shots = [
        ("three-quarter-front.png", dict(eye=(-2.5, -7.5, 5.0), target=(2.3, 0, 0), lens=50), False),
        ("top.png", dict(eye=(2.3, 0, 10), target=(2.3, 0, 0), ortho=8.4), False),
        ("usb-end.png", dict(eye=(-6.0, -1.6, 1.3), target=(-1.0, 0, 0.05), lens=110), True),
    ]
    written = []
    for filename, view, hide_unit in shots:
        for obj in [unit, *unit.children]:
            obj.hide_render = hide_unit
        look(**view)
        scene.render.filepath = os.path.join(folder, filename)
        bpy.ops.render.render(write_still=True)
        written.append(scene.render.filepath)
    return written


def main():
    args = parse_args()
    out = os.path.abspath(args.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    stl_bounds = build_scene()
    for name, (lo, hi) in stl_bounds.items():
        print(f"[model3d] {name} STL bounds (mm): {tuple(round(c, 3) for c in lo)} .. "
              f"{tuple(round(c, 3) for c in hi)}")
    size = None
    for ratio in DECIMATE_RATIOS:
        if ratio < 1.0:
            build_scene()
            decimate(ratio)
        size = export(out)
        print(f"[model3d] decimate ratio {ratio}: {size} bytes")
        if size <= TARGET_BYTES:
            break
    if size > MAX_BYTES:
        raise SystemExit(f"glb is {size} bytes, over {MAX_BYTES}")
    faces = {o.name: len(o.data.polygons) for o in bpy.data.objects if o.type == "MESH"}
    print(f"[model3d] wrote {out} ({size} bytes); faces {faces}")
    if args.previews:
        for path in render_previews(os.path.abspath(args.previews)):
            print(f"[model3d] preview {path}")


main()
