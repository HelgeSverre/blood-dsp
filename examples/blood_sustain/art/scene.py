"""Renders the panel's pictures with Blender (Cycles) into out/. Then run pack.sh.

    blender -b --factory-startup -P scene.py -- base 64
    blender -b --factory-startup -P scene.py -- grille 48 0     (and 1, 2: how many speakers)
    blender -b --factory-startup -P scene.py -- bat 64
    blender -b --factory-startup -P scene.py -- knob 32
    blender -b --factory-startup -P scene.py -- mic 48
    blender -b --factory-startup -P scene.py -- treadle 48

The number is samples per pixel. Positions and colours are in layout.py, in panel pixels.
The badge is set in Yellowtail (yellowtail.ttf, Apache License 2.0, see Yellowtail-LICENSE.txt).
"""
# ruff: noqa: E402, E731, E741, F403, F405

import bpy, sys, math, os, random
import numpy as np

R = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, R)
from layout import *

args = sys.argv[sys.argv.index("--") + 1 :]
MODE = args[0]
Q = int(args[1]) if len(args) > 1 else 64
bpy.ops.wm.read_factory_settings(use_empty=True)
S = bpy.context.scene
D = bpy.data
X = lambda x: (x - W / 2) / 100
Y = lambda y: (H / 2 - y) / 100


def lin(h):
    v = [int(h[i : i + 2], 16) / 255 for i in (1, 3, 5)]
    return tuple(
        (c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4) for c in v
    ) + (1,)


def mat(
    name, col, rough=0.5, metal=0, coat=0, coatr=0.1, bump=None, emit=None, spec=0.5
):
    m = D.materials.new(name)
    m.use_nodes = True
    n = m.node_tree.nodes
    l = m.node_tree.links
    b = n["Principled BSDF"]
    b.inputs["Base Color"].default_value = lin(col) if isinstance(col, str) else col
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    b.inputs["Coat Weight"].default_value = coat
    b.inputs["Coat Roughness"].default_value = coatr
    if emit:
        b.inputs["Emission Color"].default_value = lin(emit[0])
        b.inputs["Emission Strength"].default_value = emit[1]
    if bump:
        kind, scale, strength, dist = bump
        tc = n.new("ShaderNodeTexCoord")
        if kind == "leather":
            t = n.new("ShaderNodeTexVoronoi")
            t.feature = "SMOOTH_F1"
            t.inputs["Scale"].default_value = scale
            out = t.outputs["Distance"]
        else:
            t = n.new("ShaderNodeTexNoise")
            t.inputs["Scale"].default_value = scale
            t.inputs["Detail"].default_value = 6
            out = t.outputs["Fac"]
        l.new(tc.outputs["Object"], t.inputs["Vector"])
        bp = n.new("ShaderNodeBump")
        bp.inputs["Strength"].default_value = strength
        bp.inputs["Distance"].default_value = dist
        l.new(out, bp.inputs["Height"])
        l.new(bp.outputs["Normal"], b.inputs["Normal"])
        if kind == "paint":
            r = n.new("ShaderNodeMapRange")
            r.inputs["To Min"].default_value = rough * 0.7
            r.inputs["To Max"].default_value = rough * 1.5
            l.new(out, r.inputs["Value"])
            l.new(r.outputs["Result"], b.inputs["Roughness"])
    return m


def add(o, m):
    o.data.materials.clear()
    o.data.materials.append(m)
    return o


def box(x0, y0, x1, y1, z0, z1, m, bev=0.05, seg=4):
    bpy.ops.mesh.primitive_cube_add(
        size=1, location=((X(x0) + X(x1)) / 2, (Y(y0) + Y(y1)) / 2, (z0 + z1) / 2)
    )
    o = bpy.context.object
    o.scale = ((x1 - x0) / 100, (y1 - y0) / 100, z1 - z0)
    bpy.ops.object.transform_apply(location=False, scale=True)
    if bev:
        b = o.modifiers.new("b", "BEVEL")
        b.width = bev
        b.segments = seg
        b.limit_method = "ANGLE"
        b.harden_normals = True
        bpy.ops.object.shade_smooth()
    return add(o, m)


def cyl(x, y, r, z0, z1, m, bev=0.02, v=96, r2=None):
    if r2 is None:
        bpy.ops.mesh.primitive_cylinder_add(
            vertices=v, radius=r, depth=z1 - z0, location=(X(x), Y(y), (z0 + z1) / 2)
        )
    else:
        bpy.ops.mesh.primitive_cone_add(
            vertices=v,
            radius1=r,
            radius2=r2,
            depth=z1 - z0,
            location=(X(x), Y(y), (z0 + z1) / 2),
        )
    o = bpy.context.object
    if bev:
        b = o.modifiers.new("b", "BEVEL")
        b.width = bev
        b.segments = 4
        b.limit_method = "ANGLE"
        b.angle_limit = 0.6
    bpy.ops.object.shade_smooth_by_angle(angle=0.7) if hasattr(
        bpy.ops.object, "shade_smooth_by_angle"
    ) else bpy.ops.object.shade_smooth()
    return add(o, m)


def sph(x, y, r, z, m, sz=1):
    bpy.ops.mesh.primitive_uv_sphere_add(
        segments=64, ring_count=32, radius=r, location=(X(x), Y(y), z)
    )
    o = bpy.context.object
    o.scale[2] = sz
    bpy.ops.object.shade_smooth()
    return add(o, m)


def poly(pts, z0, z1, m, bev=0.02, loc=(0, 0, 0)):
    me = D.meshes.new("p")
    n = len(pts)
    me.from_pydata(
        [(a, b, z0) for a, b in pts] + [(a, b, z1) for a, b in pts],
        [],
        [list(range(n))[::-1], list(range(n, 2 * n))]
        + [[i, (i + 1) % n, n + (i + 1) % n, n + i] for i in range(n)],
    )
    o = D.objects.new("p", me)
    S.collection.objects.link(o)
    o.location = loc
    b = o.modifiers.new("b", "BEVEL")
    b.width = bev
    b.segments = 4
    b.limit_method = "ANGLE"
    b.angle_limit = 0.5
    me.materials.append(m)
    for f in me.polygons:
        f.use_smooth = True
    w = o.modifiers.new("w", "WEIGHTED_NORMAL")
    return o


def tube(pts, r, m):
    c = D.curves.new("c", "CURVE")
    c.dimensions = "3D"
    c.bevel_depth = r
    c.bevel_resolution = 8
    sp = c.splines.new("BEZIER")
    sp.bezier_points.add(len(pts) - 1)
    for b, p in zip(sp.bezier_points, pts):
        b.co = p
        b.handle_left_type = b.handle_right_type = "AUTO"
    o = D.objects.new("t", c)
    S.collection.objects.link(o)
    c.materials.append(m)
    return o


def image(name, a):
    h, w = a.shape[:2]
    im = D.images.new(name, w, h, float_buffer=False)
    im.pixels.foreach_set(
        np.dstack([a, np.ones((h, w))])[::-1].astype(np.float32).ravel()
    )
    im.update()
    return im


def texmat(name, im, rough=0.6, bump=0.3, coat=0, alpha=None, sc=None, dist=0.01):
    m = mat(name, "#ffffff", rough, coat=coat)
    n = m.node_tree.nodes
    l = m.node_tree.links
    t = n.new("ShaderNodeTexImage")
    t.image = im
    t.extension = "REPEAT"
    b = n["Principled BSDF"]
    tc = n.new("ShaderNodeTexCoord")
    l.new(tc.outputs["Generated"], t.inputs["Vector"])
    l.new(t.outputs["Color"], b.inputs["Base Color"])
    bp = n.new("ShaderNodeBump")
    bp.inputs["Strength"].default_value = bump
    bp.inputs["Distance"].default_value = dist
    l.new(t.outputs["Color"], bp.inputs["Height"])
    l.new(bp.outputs["Normal"], b.inputs["Normal"])
    if alpha is not None:
        b.inputs["Alpha"].default_value = alpha
    return m


black = mat("blackplastic", "#131313", 0.32, coat=0.25)
chrome = mat("chrome", "#E8E8E6", 0.13, 1)
steel = mat("steel", "#B8B8B8", 0.3, 1)
brass = mat("brass", "#D9B36A", 0.22, 1)
rubber = mat("rubber", "#101011", 0.62)
white = mat("white", "#F5F0E2", 0.4)


def chicken(loc, rot):
    a = [
        (0, 0.31),
        (0.05, 0.25),
        (0.095, 0.04),
        (0.15, -0.2),
        (0.11, -0.235),
        (-0.11, -0.235),
        (-0.15, -0.2),
        (-0.095, 0.04),
        (-0.05, 0.25),
    ]
    o = poly(a, 0.03, 0.24, black, 0.03, loc)
    o.rotation_euler[2] = rot
    bpy.ops.mesh.primitive_cylinder_add(
        vertices=96, radius=0.19, depth=0.1, location=(loc[0], loc[1], loc[2] + 0.05)
    )
    c = add(bpy.context.object, black)
    b = c.modifiers.new("b", "BEVEL")
    b.width = 0.02
    b.segments = 3
    bpy.ops.object.shade_smooth()
    l = poly(
        [(-0.014, 0.02), (0.014, 0.02), (0.014, 0.27), (-0.014, 0.27)],
        0.235,
        0.25,
        white,
        0.003,
        loc,
    )
    l.rotation_euler[2] = rot


def lights(k=1):
    w = D.worlds.new("w")
    S.world = w
    w.use_nodes = True
    n = w.node_tree.nodes
    l = w.node_tree.links
    e = n.new("ShaderNodeTexEnvironment")
    p = os.path.join(
        bpy.utils.resource_path("LOCAL"),
        "datafiles",
        "studiolights",
        "world",
        "interior.exr",
    )
    if os.path.exists(p):
        e.image = D.images.load(p)
    tc = n.new("ShaderNodeTexCoord")
    mp = n.new("ShaderNodeMapping")
    mp.inputs["Rotation"].default_value = (math.radians(-60), 0, 0.6)
    l.new(tc.outputs["Generated"], mp.inputs["Vector"])
    l.new(mp.outputs["Vector"], e.inputs["Vector"])
    l.new(e.outputs["Color"], n["Background"].inputs["Color"])
    sx = n.new("ShaderNodeSeparateXYZ")
    mr = n.new("ShaderNodeMapRange")
    mr.interpolation_type = "SMOOTHSTEP"
    l.new(tc.outputs["Generated"], sx.inputs[0])
    l.new(sx.outputs["Z"], mr.inputs["Value"])
    mr.inputs["From Min"].default_value = 0.55
    mr.inputs["From Max"].default_value = 0.97
    mr.inputs["To Min"].default_value = 0.5 * k
    mr.inputs["To Max"].default_value = 0.05 * k
    l.new(mr.outputs["Result"], n["Background"].inputs["Strength"])

    def area(loc, size, power, col, tgt=(0, 0, 0)):
        L = D.lights.new("a", "AREA")
        L.energy = power * k
        L.size = size
        L.color = col
        o = D.objects.new("a", L)
        S.collection.objects.link(o)
        o.location = loc
        from mathutils import Vector

        o.rotation_euler = (
            (Vector(tgt) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        )

    area((-4.5, 7.5, 8), 3.2, 950, (1, 0.93, 0.82))
    area((7, 3, 7), 5, 260, (0.8, 0.88, 1))
    area((0, -7, 5), 6, 90, (1, 0.85, 0.7))


def cam(cx, cy, w, pw, ph):
    c = D.cameras.new("c")
    c.type = "ORTHO"
    c.ortho_scale = w
    o = D.objects.new("c", c)
    S.collection.objects.link(o)
    o.location = (cx, cy, 20)
    S.camera = o
    S.render.resolution_x = pw
    S.render.resolution_y = ph
    c.clip_end = 60


def setup(t=False):
    S.render.engine = "CYCLES"
    S.cycles.samples = Q
    S.cycles.use_denoising = True
    S.render.film_transparent = t
    S.view_settings.view_transform = "AgX"
    S.view_settings.look = "AgX - Medium High Contrast" if True else "None"
    S.view_settings.exposure = 0.35
    p = bpy.context.preferences.addons["cycles"].preferences
    p.compute_device_type = "METAL"
    p.get_devices()
    [setattr(d, "use", True) for d in p.devices]
    S.cycles.device = "GPU"


def rend(f):
    S.render.filepath = f
    S.render.image_settings.file_format = "PNG"
    bpy.ops.render.render(write_still=True)


if MODE == "knob":
    setup(True)
    lights()
    N = 49
    for i in range(N):
        for o in list(S.collection.objects):
            if o.type == "MESH":
                D.objects.remove(o)
        chicken((0, 0, 0), math.radians(140 - 280 * i / (N - 1)))
        if i == 0:
            cam(0, 0, 0.72, 144, 144)
        rend(f"{R}/out/k{i:02d}.png")
    sys.exit()
if MODE in ("treadle", "mic"):
    setup(True)
    lights()
    if MODE == "treadle":
        box(
            374,
            534,
            462,
            716,
            0,
            0.22,
            mat("tre", "#242428", 0.35, 0.6, coat=0.3),
            0.05,
        )
        for i in range(13):
            box(380, 542 + i * 13, 456, 549 + i * 13, 0.2, 0.27, rubber, 0.015)
        cam(X(418), Y(625), 1.86, 186, 372) if False else None
        cam(X(418), Y(625), 1.84, int(0.9 * 200) + 4, 368)
        S.camera.data.sensor_fit = "VERTICAL"
        S.camera.data.ortho_scale = 1.84
    else:
        from mathutils import Vector

        body = mat("micbody", "#2B2C2E", 0.38, 0.7, coat=0.2)
        grill = mat("micgrill", "#8E8F90", 0.35, 1, bump=("leather", 60, 0.6, 0.01))
        a = Vector((0, 0, 0))
        d = Vector((0.42, -0.62, 0.66)).normalized()
        q = d.to_track_quat("Z", "Y")

        def part(t0, t1, r1, r2, m, bv=0.02):
            o = cyl(640, 400, r1, -(t1 - t0) / 2, (t1 - t0) / 2, m, bv, 96, r2)
            o.rotation_euler = q.to_euler()
            o.location = a + d * ((t0 + t1) / 2)
            return o

        part(0, 0.06, 0.15, 0.17, mat("cap2", "#1a1a1b", 0.5))
        part(0.06, 0.34, 0.175, 0.175, grill)
        part(0.34, 0.4, 0.19, 0.19, chrome)
        part(0.4, 0.62, 0.185, 0.15, body)
        part(0.62, 1.5, 0.15, 0.135, body)
        part(1.5, 1.56, 0.14, 0.14, chrome)
        part(1.56, 1.95, 0.105, 0.095, black)
        e = a + d * 1.9
        tube(
            [
                tuple(e),
                tuple(e + d * 0.35),
                tuple(e + Vector((0.45, -1.0, 0.2))),
                tuple(e + Vector((0.4, -2.4, 0.1))),
            ],
            0.045,
            rubber,
        )
        cam(0.75, -1.3, 3.4, 408, 680)
        S.camera.data.sensor_fit = "VERTICAL"
        S.camera.location.z = 18
    rend(f"{R}/out/{MODE}.png")
    sys.exit()
setup()
lights()
rng = np.random.default_rng(3)
# floor boards
h, w = 800, 1280
a = np.zeros((h, w, 3))
base = np.array([0.105, 0.07, 0.048])
for k in range(9):
    x0 = k * 142
    sl = slice(x0, min(w, x0 + 142))
    nn = rng.normal(size=(h, 1)).cumsum(0)
    xs = np.arange(142)[None, : min(w, x0 + 142) - x0]
    q = xs + nn * 0.35 + 14 * np.sin(np.arange(h)[:, None] * 0.006 + k)
    g = (
        0.5
        + 0.2 * np.sin(q * 0.13 + k)
        + 0.16 * np.sin(q * 0.41 + 2 * k)
        + 0.14 * np.sin(q * 1.3) * np.sin(q * 0.07)
    )
    a[:, sl] = (base * (0.6 + 0.35 * rng.random()))[None, None] * (
        0.72 + 0.5 * g[..., None]
    )
    a[:, x0 : x0 + 2] = 0.006
fl = box(
    -60,
    -60,
    1340,
    860,
    -0.3,
    0,
    texmat("floor", image("floor", np.clip(a * 2.1, 0, 1)), 0.38, 0.25),
    0,
)
# amp
tolex = mat(
    "tolex", "#4B0B10", 0.45, coat=0.12, coatr=0.35, bump=("leather", 42, 0.55, 0.012)
)
x0, y0, x1, y1 = AMP
gx0, gy0, gx1, gy1 = GRILLE
px0, py0, px1, py1 = PANEL
T = 1.15
box(x0, y0, x1, py0, 0, T, tolex, 0.09)
box(x0, gy1, x1, y1, 0, T, tolex, 0.09)
box(x0, y0, px0, y1, 0, T, tolex, 0.09)
box(px1, y0, x1, y1, 0, T, tolex, 0.09)
box(px0 - 4, py1, px1 + 4, gy0, 0, T - 0.06, tolex, 0.04)
box(
    px0 - 4,
    py0 - 4,
    px1 + 4,
    py1 + 4,
    0.2,
    T - 0.3,
    mat("panel", "#E9DBB6", 0.34, coat=0.5, coatr=0.12, bump=("paint", 9, 0.03, 0.01)),
    0.02,
)
pipe = mat("piping", "#E6D7AE", 0.38, coat=0.3)
for ax, ay, bx, by in [
    (gx0, gy0, gx1, gy0),
    (gx1, gy0, gx1, gy1),
    (gx1, gy1, gx0, gy1),
    (gx0, gy1, gx0, gy0),
]:
    tube([(X(ax), Y(ay), T - 0.1), (X(bx), Y(by), T - 0.1)], 0.045, pipe)
for cx, cy, sx, sy in [
    (x0, y0, 1, -1),
    (x1, y0, -1, -1),
    (x0, y1, 1, 1),
    (x1, y1, -1, 1),
]:
    s = 0.36
    o = poly(
        [(0, 0), (sx * s, 0), (sx * s * 0.55, sy * s * 0.55), (0, sy * s)]
        if sx * sy > 0
        else [(0, 0), (0, sy * s), (sx * s * 0.55, sy * s * 0.55), (sx * s, 0)],
        T - 0.05,
        T + 0.035,
        chrome,
        0.03,
        (X(cx) - sx * 0.02, Y(cy) - sy * 0.02, 0),
    )
    cyl(cx + sx * 10, cy - sy * 10, 0.035, T + 0.02, T + 0.055, steel, 0.01, 32)
# speakers and cloth
cone = mat("cone", "#0B0A09", 0.7, bump=("paint", 30, 0.2, 0.01))
sur = mat("sur", "#0A0A0A", 0.5)
cap = mat("cap", "#8D8D8A", 0.3, 0.9)
box(gx0, gy0, gx1, gy1, -0.1, 0.1, mat("baffle", "#8A7C66", 0.9), 0)
gy = (gy0 + gy1) / 2
spk = {
    "4": ([196, 496, 784, 1084], 1.17),
    "2": ([360, 920], 1.22),
    "1": ([640], 1.0),
    "0": ([], 0),
}[args[2] if len(args) > 2 else "4"]
for cx in spk[0]:
    r = spk[1]
    bpy.ops.mesh.primitive_torus_add(
        major_radius=r * 0.9,
        minor_radius=0.075,
        location=(X(cx), Y(gy), 0.5),
        major_segments=128,
    )
    bpy.ops.object.shade_smooth()
    add(bpy.context.object, sur)
    bpy.ops.mesh.primitive_torus_add(
        major_radius=r * 1.01,
        minor_radius=0.05,
        location=(X(cx), Y(gy), 0.5),
        major_segments=128,
    )
    bpy.ops.object.shade_smooth()
    add(bpy.context.object, steel)
    bpy.ops.mesh.primitive_cone_add(
        vertices=128,
        radius1=r * 0.25,
        radius2=r * 0.86,
        depth=0.3,
        end_fill_type="NOTHING",
        location=(X(cx), Y(gy), 0.33),
    )
    bpy.ops.object.shade_smooth()
    add(bpy.context.object, cone)
    sph(cx, gy, r * 0.27, 0.2, cap, 0.6)
n = 8
cw, ch = int((gx1 - gx0) * 2), int((gy1 - gy0) * 2)
yy, xx = np.mgrid[0:ch, 0:cw]
u = (xx // n) % 2
v = (yy // n) % 2
warp = (u ^ v) == 0
fx = np.abs(((xx % n) + 0.5) / n - 0.5) * 2
fy = np.abs(((yy % n) + 0.5) / n - 0.5) * 2
prof = np.where(warp, 1 - fx**2 * 0.85, 1 - fy**2 * 0.85)
c = np.where(
    warp[..., None], np.array([0.50, 0.47, 0.40]), np.array([0.085, 0.075, 0.07])
)
gold = ((xx // n) % 22 == 0) & warp
c = np.where(gold[..., None], np.array([0.62, 0.43, 0.16]), c)
c = c * prof[..., None] * (0.9 + 0.2 * rng.random((ch, cw, 1)))
cl = texmat(
    "cloth", image("cloth", np.clip(c**0.6, 0, 1)), 0.8, 0.6, alpha=0.42, dist=0.012
)
box(gx0, gy0, gx1, gy1, T - 0.33, T - 0.3, cl, 0)
# badge
f = D.fonts.load(f"{R}/yellowtail.ttf")
tc = D.curves.new("tx", "FONT")
tc.body = "Blood Sustain"
tc.font = f
tc.size = 0.5
tc.extrude = 0.02
tc.bevel_depth = 0.007
tc.bevel_resolution = 3
tc.align_x = "CENTER"
o = D.objects.new("tx", tc)
S.collection.objects.link(o)
o.location = (X(164), Y(258), T - 0.22)
o.rotation_euler[2] = 0.05
tc.materials.append(mat("badge", "#F3E6C6", 0.16, 1))
# lamp, standby, jack nuts
cyl(*LAMP, 0.25, T - 0.3, T - 0.16, chrome, 0.03)
lampm = mat("jewel", "#8A0606", 0.06, coat=1, emit=("#FF1408", 0.45))
bpy.ops.mesh.primitive_ico_sphere_add(
    subdivisions=2, radius=0.19, location=(X(LAMP[0]), Y(LAMP[1]), T - 0.17)
)
add(bpy.context.object, lampm).scale[2] = 0.7
cyl(*STBY, 0.17, T - 0.3, T - 0.2, steel, 0.02, 6)
cyl(*STBY, 0.115, T - 0.2, T - 0.1, chrome, 0.02)
dn = -1 if MODE == "bat" else 1
tube(
    [(X(STBY[0]), Y(STBY[1]), T - 0.15), (X(STBY[0]), Y(STBY[1]) + dn * 0.3, T + 0.2)],
    0.07,
    chrome,
)
sph(STBY[0], STBY[1] - dn * 30, 0.1, T + 0.2, chrome)
for sx, sy in [
    (px0 + 12, py0 + 12),
    (px1 - 12, py0 + 12),
    (px0 + 12, py1 - 12),
    (px1 - 12, py1 - 12),
]:
    cyl(sx, sy, 0.05, T - 0.31, T - 0.26, chrome, 0.015, 48)


# pedals
def foot(x, y, z):
    cyl(x, y, 0.25, z, z + 0.05, steel, 0.015, 6)
    cyl(x, y, 0.2, z + 0.05, z + 0.1, chrome, 0.02)
    cyl(x, y, 0.155, z + 0.1, z + 0.3, chrome, 0.035)


def pknob(x, y, z, m=black):
    N = 20
    pts = []
    for i in range(N * 4):
        a = 2 * math.pi * i / (N * 4)
        r = 0.185 + 0.009 * math.cos(a * N)
        pts.append((r * math.cos(a), r * math.sin(a)))
    poly(pts, 0, 0.19, m, 0.02, (X(x), Y(y), z))
    cyl(x, y, 0.13, z + 0.18, z + 0.2, m, 0.01)


yt, yb = PEDY
Z = 0.62
for nm, p in PED.items():
    px, pw = p["x"], p["w"]
    if nm == "guitar":
        h, w = 560, 280
        yy, xx = np.mgrid[0:h, 0:w]
        ph = yy * 0.11 + 8 * np.sin(xx * 0.02) + 3 * np.sin(yy * 0.013 + xx * 0.01)
        fl_ = 0.5 + 0.5 * np.sin(ph + np.sin(yy * 0.05) * 1.4)
        d = np.hypot((xx / w - 0.5) * 1.5, (yy / h - 0.45) * 1.35)
        mid = np.array([0.86, 0.50, 0.13])
        edge = np.array([0.36, 0.09, 0.03])
        t = np.clip((d - 0.35) / 0.55, 0, 1)[..., None]
        c = (mid * (1 - t) + edge * t) * (0.72 + 0.42 * fl_[..., None])
        box(
            px,
            yt,
            px + pw,
            yb,
            0,
            Z,
            texmat("maple", image("maple", np.clip(c, 0, 1)), 0.22, 0.03, coat=1),
            0.1,
            6,
        )
        tube(
            [(X(px + 5), Y(yt + 12), Z - 0.03), (X(px + 5), Y(yb - 12), Z - 0.03)],
            0.03,
            pipe,
        )
        tube(
            [
                (X(px + pw - 5), Y(yt + 12), Z - 0.03),
                (X(px + pw - 5), Y(yb - 12), Z - 0.03),
            ],
            0.03,
            pipe,
        )
        gm = mat("goldknob", "#C88A2A", 0.16, 0.55, coat=1)
        for k in p["knobs"]:
            cyl(*k, 0.235, Z, Z + 0.06, gm, 0.02)
            cyl(*k, 0.19, Z + 0.06, Z + 0.26, gm, 0.03, 96, 0.165)
        cyl(86, 556, 0.27, Z, Z + 0.03, mat("poker", "#E9DDBB", 0.4), 0.01)
        cyl(86, 556, 0.1, Z + 0.03, Z + 0.09, chrome, 0.01)
        cyl(120, 704, 0.15, Z, Z + 0.05, steel, 0.015, 6)
        continue
    m = mat(
        "p" + nm,
        p["col"],
        0.3,
        0.35 if nm in ("delay", "drive", "chorus") else 0.05,
        coat=0.9,
        coatr=0.08,
        bump=("paint", 26, 0.05, 0.01),
    )
    box(px, yt, px + pw, yb, 0, Z, m, 0.085, 6)
    for sx, sy in [
        (px + 10, yt + 10),
        (px + pw - 10, yt + 10),
        (px + 10, yb - 10),
        (px + pw - 10, yb - 10),
    ]:
        cyl(sx, sy, 0.035, Z - 0.01, Z + 0.012, steel, 0.008, 32)
    for k in p["knobs"]:
        pknob(*k, Z)
    for q in p["feet"]:
        foot(*q, Z)
    lx, ly = p["led"]
    cyl(lx, ly, 0.085, Z, Z + 0.04, chrome, 0.015)
    sph(lx, ly, 0.055, Z + 0.035, mat("led" + nm, "#3A0604", 0.1, coat=1))
    if nm == "sustain":
        box(182, 536, 340, 592, Z - 0.02, Z + 0.02, mat("bez", "#0A0A0A", 0.3), 0.02)
        box(
            187, 541, 335, 587, Z, Z + 0.03, mat("glass", "#120302", 0.05, coat=1), 0.01
        )
        cyl(316, 628, 0.11, Z, Z + 0.05, steel, 0.01, 6)
# patch leads
for a, b in [
    (140, 190),
    (332, 386),
    (450, 505),
    (690, 752),
    (868, 915),
    (980, 1026),
    (1090, 1142),
]:
    z = 0.3
    tube(
        [
            (X(a), Y(yt + 4), z),
            (X(a), Y(yt - 8), z),
            (X((a + b) / 2), Y(yt - 15), z + 0.05),
            (X(b), Y(yt - 8), z),
            (X(b), Y(yt + 4), z),
        ],
        0.035,
        rubber,
    )
cam(0, 0, 12.8, 2560, 1600)


def crop(a, b, c, d, f):
    S.render.use_border = True
    S.render.use_crop_to_border = True
    S.render.border_min_x = a / W
    S.render.border_max_x = c / W
    S.render.border_min_y = 1 - d / H
    S.render.border_max_y = 1 - b / H
    rend(f)


if MODE == "grille":
    crop(*GRILLE, f"{R}/out/g{args[2]}.png")
elif MODE == "bat":
    crop(1136, 70, 1210, 176, f"{R}/out/bat.png")
else:
    rend(f"{R}/out/base.png")
