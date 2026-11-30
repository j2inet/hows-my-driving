#!/usr/bin/env python3
"""
Generates the default assets shipped with How's My Driving:

  * assets/models/*.glb          - animated glTF binary models built from simple solids
  * assets/models/*.json         - model descriptors (colliders, defaults, animation names)
  * assets/models/icons/*.png    - palette icons rendered from the model geometry
  * assets/audio/effects/*.wav   - siren, horn, collision and train horn sound effects
  * assets/audio/music/*.wav     - title screen music

Model convention (glTF space): +Y is up, +X is the model's forward direction,
+Z is the model's right side. The application converts glTF space to its Z-up
world (world = (x, -z, y)), so the collider boxes in the JSON descriptors are
expressed in Z-up object space: +X forward, +Y left, +Z up.

Requires Python 3.9+, numpy and Pillow.  Run from the repository root:
    python tools/generate_assets.py
"""
import json
import math
import os
import struct
import uuid
import wave

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODELS = os.path.join(ROOT, "assets", "models")
ICONS = os.path.join(MODELS, "icons")
EFFECTS = os.path.join(ROOT, "assets", "audio", "effects")
MUSIC = os.path.join(ROOT, "assets", "audio", "music")

# Deterministic ids so regenerating does not churn the repository.
NAMESPACE = uuid.UUID("6b1d2f9e-3c55-4c1e-9d8e-2f6a1d7c9b10")


def stable_guid(text_id):
    return str(uuid.uuid5(NAMESPACE, text_id))


# ----------------------------------------------------------------------------
# Geometry helpers. Every helper returns a list of triangles; each triangle is a
# tuple of three (x, y, z) vertices in glTF space, wound counter-clockwise when
# viewed from outside.
# ----------------------------------------------------------------------------

def box(cx, cy, cz, sx, sy, sz):
    hx, hy, hz = sx / 2, sy / 2, sz / 2
    p = [(cx + dx * hx, cy + dy * hy, cz + dz * hz)
         for dx in (-1, 1) for dy in (-1, 1) for dz in (-1, 1)]
    # index = (dx>0)*4 + (dy>0)*2 + (dz>0)
    faces = [
        (4, 6, 7, 5),  # +x
        (0, 1, 3, 2),  # -x
        (2, 3, 7, 6),  # +y
        (0, 4, 5, 1),  # -y
        (1, 5, 7, 3),  # +z
        (0, 2, 6, 4),  # -z
    ]
    tris = []
    for a, b, c, d in faces:
        tris.append((p[a], p[b], p[c]))
        tris.append((p[a], p[c], p[d]))
    return tris


def _axis_frame(axis):
    if axis == "x":
        return lambda u, v, w: (w, u, v)
    if axis == "y":
        return lambda u, v, w: (v, w, u)
    return lambda u, v, w: (u, v, w)  # z


def prism(poly, axis, depth, cx=0.0, cy=0.0, cz=0.0):
    """Extrude a convex counter-clockwise 2D polygon along an axis."""
    f = _axis_frame(axis)
    h = depth / 2
    top = [f(u, v, h) for u, v in poly]
    bot = [f(u, v, -h) for u, v in poly]
    off = lambda p: (p[0] + cx, p[1] + cy, p[2] + cz)
    top = [off(p) for p in top]
    bot = [off(p) for p in bot]
    tris = []
    n = len(poly)
    for i in range(1, n - 1):
        tris.append((top[0], top[i], top[i + 1]))
        tris.append((bot[0], bot[i + 1], bot[i]))
    for i in range(n):
        j = (i + 1) % n
        tris.append((bot[i], bot[j], top[j]))
        tris.append((bot[i], top[j], top[i]))
    return fix_winding(tris, (cx, cy, cz))


def cylinder(cx, cy, cz, radius, length, axis="y", segments=16):
    poly = [(radius * math.cos(2 * math.pi * i / segments),
             radius * math.sin(2 * math.pi * i / segments)) for i in range(segments)]
    return prism(poly, axis, length, cx, cy, cz)


def cone(cx, cy, cz, radius, height, segments=16):
    """Cone along +Y with base centred at (cx, cy, cz)."""
    apex = (cx, cy + height, cz)
    ring = [(cx + radius * math.cos(2 * math.pi * i / segments), cy,
             cz + radius * math.sin(2 * math.pi * i / segments)) for i in range(segments)]
    tris = []
    for i in range(segments):
        a, b = ring[i], ring[(i + 1) % segments]
        tris.append((a, apex, b))
        tris.append((a, b, (cx, cy, cz)))
    return fix_winding(tris, (cx, cy + height * 0.3, cz))


def sphere(cx, cy, cz, r, rings=8, segments=12, sy=1.0):
    tris = []

    def pt(i, j):
        th = math.pi * i / rings
        ph = 2 * math.pi * j / segments
        return (cx + r * math.sin(th) * math.cos(ph), cy + r * sy * math.cos(th),
                cz + r * math.sin(th) * math.sin(ph))

    for i in range(rings):
        for j in range(segments):
            a, b, c, d = pt(i, j), pt(i + 1, j), pt(i + 1, j + 1), pt(i, j + 1)
            if i != 0:
                tris.append((a, b, d))
            if i != rings - 1:
                tris.append((b, c, d))
    return fix_winding(tris, (cx, cy, cz))


def fix_winding(tris, center):
    """Make every triangle face away from a point inside the (convex) solid."""
    out = []
    c = np.array(center)
    for t in tris:
        a, b, cc = (np.array(v) for v in t)
        n = np.cross(b - a, cc - a)
        mid = (a + b + cc) / 3
        if np.dot(n, mid - c) < 0:
            out.append((t[0], t[2], t[1]))
        else:
            out.append(t)
    return out


# ----------------------------------------------------------------------------
# Model building
# ----------------------------------------------------------------------------

class Node:
    def __init__(self, name, translation=(0, 0, 0)):
        self.name = name
        self.translation = list(translation)
        self.parts = []  # (color, triangles) relative to node origin
        self.children = []

    def add(self, color, tris):
        self.parts.append((tuple(color), tris))
        return self

    def child(self, name, translation=(0, 0, 0)):
        n = Node(name, translation)
        self.children.append(n)
        return n


class Model:
    def __init__(self, text_id):
        self.text_id = text_id
        self.root = Node(text_id)
        self.animations = []  # (name, [(node_name, path, times, values)])

    def all_nodes(self):
        out = []

        def walk(n):
            out.append(n)
            for c in n.children:
                walk(c)
        walk(self.root)
        return out


def quat_axis_angle(axis, angle):
    s = math.sin(angle / 2)
    ax = {"x": (1, 0, 0), "y": (0, 1, 0), "z": (0, 0, 1)}[axis]
    return (ax[0] * s, ax[1] * s, ax[2] * s, math.cos(angle / 2))


def spin_track(node, axis, duration, direction=-1):
    times = [duration * i / 4 for i in range(5)]
    values = [quat_axis_angle(axis, direction * math.pi / 2 * i) for i in range(5)]
    return (node, "rotation", times, values)


def swing_track(node, axis, duration, amplitude, phase=0.0, steps=8):
    times = [duration * i / steps for i in range(steps + 1)]
    values = [quat_axis_angle(axis, amplitude * math.sin(2 * math.pi * i / steps + phase))
              for i in range(steps + 1)]
    return (node, "rotation", times, values)


def bob_track(node, duration, base, amplitude, steps=8):
    times = [duration * i / steps for i in range(steps + 1)]
    values = [(base[0], base[1] + amplitude * math.sin(2 * math.pi * i / steps), base[2])
              for i in range(steps + 1)]
    return (node, "translation", times, values)


def still_track(node, value_translation):
    return (node, "translation", [0.0, 1.0], [tuple(value_translation)] * 2)


def write_glb(model, path):
    nodes = model.all_nodes()
    node_index = {n.name: i for i, n in enumerate(nodes)}
    bin_data = bytearray()
    buffer_views, accessors, meshes, materials = [], [], [], []
    material_index = {}

    def add_view(data, target=None):
        while len(bin_data) % 4:
            bin_data.append(0)
        off = len(bin_data)
        bin_data.extend(data)
        bv = {"buffer": 0, "byteOffset": off, "byteLength": len(data)}
        if target:
            bv["target"] = target
        buffer_views.append(bv)
        return len(buffer_views) - 1

    def add_accessor(arr, comp_type, acc_type, target=None, minmax=False):
        view = add_view(arr.tobytes(), target)
        acc = {"bufferView": view, "componentType": comp_type, "count": int(arr.shape[0]),
               "type": acc_type}
        if minmax:
            acc["min"] = [float(v) for v in arr.min(axis=0)] if arr.ndim > 1 else [float(arr.min())]
            acc["max"] = [float(v) for v in arr.max(axis=0)] if arr.ndim > 1 else [float(arr.max())]
        accessors.append(acc)
        return len(accessors) - 1

    def get_material(color):
        if color not in material_index:
            r, g, b = color[:3]
            a = color[3] if len(color) > 3 else 1.0
            m = {"name": "mat%d" % len(materials),
                 "pbrMetallicRoughness": {"baseColorFactor": [r, g, b, a],
                                          "metallicFactor": 0.0, "roughnessFactor": 0.8}}
            if a < 1.0:
                m["alphaMode"] = "BLEND"
            materials.append(m)
            material_index[color] = len(materials) - 1
        return material_index[color]

    gltf_nodes = []
    for n in nodes:
        gn = {"name": n.name}
        if any(abs(v) > 1e-9 for v in n.translation):
            gn["translation"] = [float(v) for v in n.translation]
        if n.children:
            gn["children"] = [node_index[c.name] for c in n.children]
        if n.parts:
            by_color = {}
            for color, tris in n.parts:
                by_color.setdefault(color, []).extend(tris)
            prims = []
            for color, tris in by_color.items():
                pos = np.array([v for t in tris for v in t], dtype=np.float32)
                nrm = []
                for t in tris:
                    a, b, c = (np.array(v) for v in t)
                    nn = np.cross(b - a, c - a)
                    l = np.linalg.norm(nn)
                    nn = nn / l if l > 1e-12 else np.array([0, 1, 0])
                    nrm.extend([nn, nn, nn])
                nrm = np.array(nrm, dtype=np.float32)
                idx = np.arange(len(pos), dtype=np.uint32)
                pa = add_accessor(pos, 5126, "VEC3", 34962, True)
                na = add_accessor(nrm, 5126, "VEC3", 34962)
                ia = add_accessor(idx, 5125, "SCALAR", 34963)
                prims.append({"attributes": {"POSITION": pa, "NORMAL": na},
                              "indices": ia, "material": get_material(color)})
            meshes.append({"name": n.name + "_mesh", "primitives": prims})
            gn["mesh"] = len(meshes) - 1
        gltf_nodes.append(gn)

    animations = []
    for anim_name, tracks in model.animations:
        samplers, channels = [], []
        for node_name, path_, times, values in tracks:
            ti = add_accessor(np.array(times, dtype=np.float32), 5126, "SCALAR", None, True)
            comp = "VEC4" if path_ == "rotation" else "VEC3"
            vi = add_accessor(np.array(values, dtype=np.float32), 5126, comp)
            samplers.append({"input": ti, "output": vi, "interpolation": "LINEAR"})
            channels.append({"sampler": len(samplers) - 1,
                             "target": {"node": node_index[node_name], "path": path_}})
        animations.append({"name": anim_name, "samplers": samplers, "channels": channels})

    while len(bin_data) % 4:
        bin_data.append(0)
    gltf = {
        "asset": {"version": "2.0", "generator": "hows-my-driving generate_assets.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": gltf_nodes,
        "meshes": meshes,
        "materials": materials,
        "buffers": [{"byteLength": len(bin_data)}],
        "bufferViews": buffer_views,
        "accessors": accessors,
    }
    if animations:
        gltf["animations"] = animations
    js = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    while len(js) % 4:
        js += b" "
    total = 12 + 8 + len(js) + 8 + len(bin_data)
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, total))
        f.write(struct.pack("<II", len(js), 0x4E4F534A))
        f.write(js)
        f.write(struct.pack("<II", len(bin_data), 0x004E4942))
        f.write(bin_data)


def render_icon(model, path, size=128):
    """Painter's-algorithm render of the model's rest pose for palette icons."""
    tris = []

    def walk(n, offset):
        o = (offset[0] + n.translation[0], offset[1] + n.translation[1], offset[2] + n.translation[2])
        for color, ts in n.parts:
            for t in ts:
                tris.append((color, [(v[0] + o[0], v[1] + o[1], v[2] + o[2]) for v in t]))
        for c in n.children:
            walk(c, o)
    walk(model.root, (0, 0, 0))

    yaw, pitch = math.radians(-35), math.radians(25)
    cy_, sy_ = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)

    def view(v):
        x, y, z = v
        x, z = x * cy_ - z * sy_, x * sy_ + z * cy_
        y, z = y * cp - z * sp, y * sp + z * cp
        return x, y, z

    light = np.array([0.4, 0.8, 0.45])
    light /= np.linalg.norm(light)
    projected = []
    for color, t in tris:
        a, b, c = (np.array(v) for v in t)
        n = np.cross(b - a, c - a)
        l = np.linalg.norm(n)
        if l < 1e-12:
            continue
        n /= l
        vt = [view(v) for v in t]
        # back-face cull in view space (camera looks down -z toward +z? use z as depth)
        e1 = np.array(vt[1]) - np.array(vt[0])
        e2 = np.array(vt[2]) - np.array(vt[0])
        if np.cross(e1, e2)[2] < 0:
            continue
        shade = 0.45 + 0.55 * max(0.0, float(np.dot(n, light)))
        depth = sum(v[2] for v in vt) / 3
        projected.append((depth, color, shade, vt))
    if not projected:
        return
    xs = [v[0] for p in projected for v in p[3]]
    ys = [v[1] for p in projected for v in p[3]]
    minx, maxx, miny, maxy = min(xs), max(xs), min(ys), max(ys)
    span = max(maxx - minx, maxy - miny, 1e-6)
    ss = 4
    S = size * ss
    margin = S * 0.08
    scale = (S - 2 * margin) / span
    ox = (S - (maxx - minx) * scale) / 2
    oy = (S - (maxy - miny) * scale) / 2
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    projected.sort(key=lambda p: p[0])
    for depth, color, shade, vt in projected:
        r, g, b = color[:3]
        a = color[3] if len(color) > 3 else 1.0
        fill = (int(min(1, r * shade) * 255), int(min(1, g * shade) * 255),
                int(min(1, b * shade) * 255), int(a * 255))
        pts = [(ox + (v[0] - minx) * scale, S - (oy + (v[1] - miny) * scale)) for v in vt]
        d.polygon(pts, fill=fill)
    img = img.resize((size, size), Image.LANCZOS)
    img.save(path)


# ----------------------------------------------------------------------------
# Default model definitions
# ----------------------------------------------------------------------------

BLACK = (0.08, 0.08, 0.08)
TIRE = (0.12, 0.12, 0.12)
GLASS = (0.35, 0.55, 0.75)
WHITE = (0.92, 0.92, 0.92)
GREY = (0.55, 0.55, 0.58)
DARK_GREY = (0.3, 0.3, 0.32)


def add_wheels(model, positions, radius, width, tracks, duration):
    for i, (x, y, z) in enumerate(positions):
        w = model.root.child("wheel%d" % i, (x, y, z))
        w.add(TIRE, cylinder(0, 0, 0, radius, width, "z", 14))
        w.add(GREY, box(0, 0, (width / 2 + 0.01) * (1 if z > 0 else -1), radius * 0.9, radius * 0.9, 0.02))
        tracks.append(spin_track(w.name, "z", duration))


def car(text_id, body_color, police=False):
    m = Model(text_id)
    r = m.root
    r.add(body_color, box(0, 0.65, 0, 4.5, 0.7, 1.8))
    r.add(body_color, box(-0.25, 1.15, 0, 2.3, 0.5, 1.6))
    r.add(GLASS, box(0.92, 1.15, 0, 0.05, 0.42, 1.5))
    r.add(GLASS, box(-1.42, 1.15, 0, 0.05, 0.42, 1.5))
    r.add(GLASS, box(-0.25, 1.15, 0.81, 2.0, 0.38, 0.02))
    r.add(GLASS, box(-0.25, 1.15, -0.81, 2.0, 0.38, 0.02))
    r.add((1.0, 1.0, 0.8), box(2.24, 0.75, 0.6, 0.04, 0.15, 0.3))
    r.add((1.0, 1.0, 0.8), box(2.24, 0.75, -0.6, 0.04, 0.15, 0.3))
    r.add((0.8, 0.05, 0.05), box(-2.24, 0.75, 0.6, 0.04, 0.15, 0.3))
    r.add((0.8, 0.05, 0.05), box(-2.24, 0.75, -0.6, 0.04, 0.15, 0.3))
    if police:
        r.add(WHITE, box(0, 0.75, 0.905, 1.8, 0.4, 0.02))
        r.add(WHITE, box(0, 0.75, -0.905, 1.8, 0.4, 0.02))
        r.add((0.9, 0.1, 0.1), box(-0.25, 1.47, 0.35, 0.3, 0.14, 0.6))
        r.add((0.1, 0.2, 0.95), box(-0.25, 1.47, -0.35, 0.3, 0.14, 0.6))
    moving = []
    add_wheels(m, [(1.4, 0.35, 0.8), (1.4, 0.35, -0.8), (-1.4, 0.35, 0.8), (-1.4, 0.35, -0.8)],
               0.35, 0.25, moving, 0.6)
    m.animations.append(("Drive", moving))
    m.animations.append(("Parked", [still_track("wheel0", (1.4, 0.35, 0.8))]))
    return m


def train():
    m = Model("vehicle.train.locomotive")
    r = m.root
    blue, yellow = (0.1, 0.25, 0.6), (0.95, 0.8, 0.1)
    r.add(DARK_GREY, box(0, 0.75, 0, 20, 0.5, 2.9))
    r.add(blue, box(-1.5, 2.3, 0, 16, 2.6, 2.9))
    r.add(blue, box(8.0, 2.6, 0, 3.6, 3.2, 3.0))
    r.add(GLASS, box(9.82, 3.3, 0, 0.05, 0.9, 2.4))
    r.add(yellow, box(9.82, 1.6, 0, 0.06, 0.6, 2.9))
    r.add(yellow, box(-9.52, 1.6, 0, 0.06, 0.6, 2.9))
    r.add(DARK_GREY, box(-3, 3.75, 0, 6, 0.3, 1.5))
    moving = []
    pos = []
    for x in (-7.5, -5.8, 5.8, 7.5):
        for z in (0.75, -0.75):
            pos.append((x, 0.5, z))
    add_wheels(m, pos, 0.5, 0.15, moving, 0.9)
    m.animations.append(("Roll", moving))
    m.animations.append(("Stopped", [still_track("wheel0", pos[0])]))
    return m


def boat():
    m = Model("vehicle.boat.motorboat")
    hull = m.root.child("hull", (0, 0, 0))
    white, red = WHITE, (0.75, 0.1, 0.1)
    hull.add(white, prism([(-4, -0.6), (3, -0.6), (4.2, 0.6), (-4, 0.6)], "z", 2.6, 0, 0.0, 0))
    hull.add(red, box(-0.2, -0.45, 0, 7.6, 0.3, 2.62))
    hull.add(white, box(-0.8, 1.2, 0, 2.6, 1.2, 2.0))
    hull.add(GLASS, box(0.52, 1.35, 0, 0.04, 0.7, 1.8))
    hull.add(DARK_GREY, box(-4.2, 0.0, 0, 0.5, 0.9, 0.5))
    m.animations.append(("Cruise", [bob_track("hull", 2.0, (0, 0, 0), 0.08),
                                    swing_track("hull", "x", 2.0, 0.03)]))
    m.animations.append(("Float", [bob_track("hull", 4.0, (0, 0, 0), 0.05)]))
    return m


def plane():
    m = Model("vehicle.plane.propeller")
    r = m.root
    body, accent = (0.95, 0.95, 0.95), (0.85, 0.2, 0.1)
    r.add(body, cylinder(0, 1.2, 0, 0.6, 7.5, "x", 12))
    nose = [tuple((v[1] + 3.75, -v[0] + 1.2, v[2]) for v in t) for t in cone(0, 0, 0, 0.6, 0.7, 12)]
    r.add(accent, fix_winding(nose, (3.95, 1.2, 0)))
    r.add(body, box(0.6, 1.0, 0, 1.6, 0.12, 11.0))
    r.add(accent, box(0.6, 1.0, 5.2, 1.62, 0.13, 0.6))
    r.add(accent, box(0.6, 1.0, -5.2, 1.62, 0.13, 0.6))
    r.add(body, box(-3.3, 1.3, 0, 1.0, 0.1, 3.6))
    r.add(accent, box(-3.3, 2.0, 0, 1.0, 1.3, 0.1))
    r.add(GLASS, box(1.6, 1.75, 0, 1.0, 0.25, 0.9))
    r.add(DARK_GREY, box(1.0, 0.35, 0.9, 0.1, 0.7, 0.1))
    r.add(DARK_GREY, box(1.0, 0.35, -0.9, 0.1, 0.7, 0.1))
    r.add(TIRE, cylinder(1.0, 0.2, 1.0, 0.2, 0.12, "z", 10))
    r.add(TIRE, cylinder(1.0, 0.2, -1.0, 0.2, 0.12, "z", 10))
    prop = m.root.child("propeller", (4.5, 1.2, 0))
    prop.add(BLACK, box(0, 0, 0, 0.08, 2.0, 0.15))
    prop.add(BLACK, box(0, 0, 0, 0.08, 0.15, 2.0))
    m.animations.append(("Fly", [spin_track("propeller", "x", 0.12)]))
    m.animations.append(("Idle", [spin_track("propeller", "x", 1.5)]))
    return m


def person(text_id, shirt, pants):
    m = Model(text_id)
    skin = (0.87, 0.68, 0.53)
    body = m.root.child("body", (0, 0.95, 0))
    body.add(shirt, box(0, 0.32, 0, 0.26, 0.6, 0.42))
    body.add(skin, sphere(0, 0.78, 0, 0.13, 6, 10))
    body.add(BLACK, sphere(0, 0.84, 0, 0.135, 4, 10, 0.55))
    legs = []
    for side, z in (("L", -0.11), ("R", 0.11)):
        leg = m.root.child("leg" + side, (0, 0.95, z))
        leg.add(pants, box(0, -0.45, 0, 0.16, 0.9, 0.17))
        leg.add(BLACK, box(0.05, -0.9, 0, 0.26, 0.08, 0.15))
        legs.append(leg.name)
        arm = m.root.child("arm" + side, (0, 1.5, z * 2.25))
        arm.add(shirt, box(0, -0.18, 0, 0.12, 0.36, 0.11))
        arm.add(skin, box(0, -0.48, 0, 0.1, 0.26, 0.1))
    walk = [swing_track("legL", "z", 1.0, 0.45),
            swing_track("legR", "z", 1.0, 0.45, math.pi),
            swing_track("armL", "z", 1.0, 0.4, math.pi),
            swing_track("armR", "z", 1.0, 0.4)]
    m.animations.append(("Walk", walk))
    m.animations.append(("Stand", [swing_track("armL", "z", 3.0, 0.03),
                                   swing_track("armR", "z", 3.0, 0.03, math.pi)]))
    return m


def stop_sign():
    m = Model("sign.stop")
    r = m.root
    r.add(GREY, cylinder(0, 1.1, 0, 0.04, 2.2, "y", 8))
    oct_ = [(0.38 * math.cos(math.pi / 8 + i * math.pi / 4),
             0.38 * math.sin(math.pi / 8 + i * math.pi / 4)) for i in range(8)]
    r.add((0.8, 0.05, 0.05), prism([(u, v) for u, v in oct_], "x", 0.03, 0.06, 2.3, 0))
    r.add(WHITE, prism([(u * 0.85, v * 0.85) for u, v in oct_], "x", 0.005, 0.078, 2.3, 0))
    r.add((0.8, 0.05, 0.05), prism([(u * 0.75, v * 0.75) for u, v in oct_], "x", 0.005, 0.082, 2.3, 0))
    r.add(WHITE, box(0.086, 2.3, 0, 0.004, 0.12, 0.44))
    return m


def speed_sign():
    m = Model("sign.speed_limit")
    r = m.root
    r.add(GREY, cylinder(0, 1.1, 0, 0.04, 2.2, "y", 8))
    r.add(WHITE, box(0.06, 2.35, 0, 0.03, 0.75, 0.6))
    r.add(BLACK, box(0.078, 2.55, 0, 0.005, 0.08, 0.45))
    r.add(BLACK, box(0.078, 2.25, -0.1, 0.005, 0.3, 0.06))
    r.add(BLACK, box(0.078, 2.25, 0.1, 0.005, 0.3, 0.06))
    return m


def yield_sign():
    m = Model("sign.yield")
    r = m.root
    r.add(GREY, cylinder(0, 1.1, 0, 0.04, 2.2, "y", 8))
    tri = [(-0.45, 0.35), (0.0, -0.42), (0.45, 0.35)]
    tri = [(v, -u) for u, v in tri]  # rotate into (y, z) plane ordering
    r.add((0.85, 0.05, 0.05), prism(tri, "x", 0.03, 0.06, 2.35, 0))
    r.add(WHITE, prism([(u * 0.6, v * 0.6) for u, v in tri], "x", 0.005, 0.078, 2.4, 0))
    return m


def tree_deciduous():
    m = Model("nature.tree.oak")
    r = m.root
    r.add((0.4, 0.26, 0.13), cylinder(0, 1.5, 0, 0.22, 3.0, "y", 10))
    crown = m.root.child("crown", (0, 3.0, 0))
    g = (0.2, 0.55, 0.18)
    crown.add(g, sphere(0, 1.8, 0, 2.2, 8, 12))
    crown.add((0.17, 0.48, 0.15), sphere(0.9, 1.2, 0.8, 1.4, 6, 10))
    crown.add((0.22, 0.6, 0.2), sphere(-0.8, 1.4, -0.7, 1.5, 6, 10))
    sway = [swing_track("crown", "x", 4.0, 0.03), swing_track("crown", "z", 5.0, 0.02)]
    m.animations.append(("Sway", sway))
    return m


def tree_pine():
    m = Model("nature.tree.pine")
    r = m.root
    r.add((0.4, 0.26, 0.13), cylinder(0, 1.0, 0, 0.18, 2.0, "y", 8))
    crown = m.root.child("crown", (0, 1.2, 0))
    g = (0.1, 0.38, 0.18)
    crown.add(g, cone(0, 0, 0, 2.0, 3.5, 12))
    crown.add(g, cone(0, 2.0, 0, 1.6, 3.2, 12))
    crown.add(g, cone(0, 4.0, 0, 1.1, 2.8, 12))
    m.animations.append(("Sway", [swing_track("crown", "x", 4.5, 0.025)]))
    return m


def fence():
    m = Model("structure.fence.picket")
    r = m.root
    w = (0.93, 0.92, 0.88)
    for i in range(13):
        z = -1.5 + i * 0.25
        r.add(w, box(0, 0.55, z, 0.04, 1.1, 0.09))
        r.add(w, prism([(0, -0.045), (0, 0.045), (0.08, 0)], "x", 0.04, 0, 1.1, z))
    r.add(w, box(-0.04, 0.3, 0, 0.04, 0.08, 3.1))
    r.add(w, box(-0.04, 0.85, 0, 0.04, 0.08, 3.1))
    return m


def house():
    m = Model("building.house")
    r = m.root
    wall, roof = (0.85, 0.78, 0.62), (0.45, 0.18, 0.12)
    r.add(wall, box(0, 1.5, 0, 10, 3.0, 8))
    # Gable roof: triangular profile in the (y, z) plane extruded along x.
    r.add(roof, prism([(3.0, -4.4), (3.0, 4.4), (5.6, 0)], "x", 10.6))
    r.add((0.4, 0.25, 0.15), box(5.01, 1.05, 1.5, 0.04, 2.1, 1.0))
    for z in (-2.2,):
        r.add(GLASS, box(5.01, 1.6, z, 0.04, 1.0, 1.4))
    r.add(GLASS, box(-5.01, 1.6, 2.0, 0.04, 1.0, 1.4))
    r.add(GLASS, box(-5.01, 1.6, -2.0, 0.04, 1.0, 1.4))
    r.add(GLASS, box(2.5, 1.6, 4.01, 1.4, 1.0, 0.04))
    r.add(GLASS, box(-2.5, 1.6, 4.01, 1.4, 1.0, 0.04))
    r.add(GLASS, box(2.5, 1.6, -4.01, 1.4, 1.0, 0.04))
    r.add(GLASS, box(-2.5, 1.6, -4.01, 1.4, 1.0, 0.04))
    r.add((0.5, 0.3, 0.25), box(-2.5, 5.2, 2.0, 0.8, 1.8, 0.8))
    return m


def office():
    m = Model("building.office")
    r = m.root
    concrete = (0.7, 0.72, 0.75)
    r.add(concrete, box(0, 20, 0, 20, 40, 20))
    for floor in range(10):
        y = 2.2 + floor * 4
        for side in (1, -1):
            r.add(GLASS, box(10.02 * side, y, 0, 0.04, 2.4, 18))
            r.add(GLASS, box(0, y, 10.02 * side, 18, 2.4, 0.04))
    r.add(DARK_GREY, box(0, 40.5, 0, 8, 1.0, 8))
    r.add((0.25, 0.2, 0.15), box(10.03, 1.3, 0, 0.06, 2.6, 3))
    return m


def fast_food():
    m = Model("building.fast_food")
    r = m.root
    red, yellow, wall = (0.85, 0.12, 0.1), (0.98, 0.78, 0.1), (0.92, 0.88, 0.8)
    r.add(wall, box(0, 2.25, 0, 15, 4.5, 12))
    r.add(red, box(0, 4.75, 0, 15.4, 0.5, 12.4))
    r.add(yellow, box(7.72, 4.75, 0, 0.04, 0.3, 12.0))
    r.add(GLASS, box(7.51, 1.6, 0, 0.04, 2.2, 9))
    r.add(GREY, cylinder(9, 3.5, 4.8, 0.15, 7, "y", 8))
    sign = m.root.child("sign", (9, 7.5, 4.8))
    sign.add(red, box(0, 0, 0, 0.3, 1.6, 2.8))
    sign.add(yellow, box(0.16, 0, 0, 0.02, 1.0, 2.0))
    sign.add(yellow, box(-0.16, 0, 0, 0.02, 1.0, 2.0))
    m.animations.append(("SignSpin", [spin_track("sign", "y", 8.0, 1)]))
    return m


def retail():
    m = Model("building.retail")
    r = m.root
    wall, trim = (0.78, 0.74, 0.7), (0.15, 0.35, 0.6)
    r.add(wall, box(0, 3, 0, 25, 6, 18))
    r.add(trim, box(12.52, 5.2, 0, 0.06, 1.2, 18))
    r.add(GLASS, box(12.52, 1.6, 0, 0.04, 2.8, 12))
    r.add(DARK_GREY, box(0, 6.2, 0, 25.2, 0.4, 18.2))
    r.add((0.95, 0.95, 0.9), box(12.56, 5.2, 0, 0.02, 0.6, 8))
    return m


# ----------------------------------------------------------------------------
# Descriptors
# ----------------------------------------------------------------------------

def collider(cx, cy, cz, sx, sy, sz):
    """Collider in Z-up object space (x forward, y left, z up)."""
    return {"center": [cx, cy, cz], "size": [sx, sy, sz]}


def descriptor(text_id, name_key, glb, category, colliders, defaults, anim=None, extra=None):
    d = {
        "id": stable_guid(text_id),
        "textId": text_id,
        "name": name_key,
        "category": category,
        "icon": "icons/" + glb.replace(".glb", ".png"),
        "visual": glb,
        "upAxis": "y",
        "scale": 1.0,
        "yawOffsetDegrees": 0.0,
        "colliders": colliders,
        "defaults": defaults,
    }
    if anim:
        d["animationNames"] = anim
    if extra:
        d.update(extra)
    return d


def vehicle_defaults(mass, force, turn, grip, behavior, controllable=True):
    return {"mass": mass, "maxForce": force, "maxTurnRate": turn, "lateralGrip": grip,
            "behavior": behavior, "collider": True, "physicsInteractive": True,
            "userControllable": controllable, "sinkable": False}


def static_defaults(mass=1000.0):
    return {"mass": mass, "maxForce": 0.0, "maxTurnRate": 0.0, "lateralGrip": 0.0,
            "behavior": "stationary", "collider": True, "physicsInteractive": False,
            "userControllable": False, "sinkable": False}


def build_all():
    entries = []

    def add(model, file_stem, name_key, category, colliders, defaults, anim=None, extra=None):
        glb = file_stem + ".glb"
        write_glb(model, os.path.join(MODELS, glb))
        render_icon(model, os.path.join(ICONS, file_stem + ".png"))
        d = descriptor(model.text_id, name_key, glb, category, colliders, defaults, anim, extra)
        with open(os.path.join(MODELS, file_stem + ".json"), "w", encoding="utf-8") as f:
            json.dump(d, f, indent=2, ensure_ascii=False)
            f.write("\n")
        entries.append(file_stem)

    car_col = [collider(0, 0, 0.6, 4.5, 1.8, 0.9), collider(-0.25, 0, 1.15, 2.3, 1.6, 0.5)]
    add(car("vehicle.car.sedan", (0.15, 0.35, 0.75)), "car_sedan", "model.car_sedan", "vehicles",
        car_col, vehicle_defaults(1400, 7000, 8.0, 14000, "drive"),
        {"moving": "Drive", "stationary": "Parked"}, {"sounds": {"horn": "horn"}})
    add(car("vehicle.car.hatchback", (0.8, 0.15, 0.12)), "car_hatchback", "model.car_hatchback",
        "vehicles", car_col, vehicle_defaults(1200, 6000, 9.0, 12000, "drive"),
        {"moving": "Drive", "stationary": "Parked"}, {"sounds": {"horn": "horn"}})
    add(car("vehicle.car.police", (0.08, 0.08, 0.1), police=True), "car_police", "model.car_police",
        "vehicles", car_col, vehicle_defaults(1700, 9000, 8.0, 16000, "drive"),
        {"moving": "Drive", "stationary": "Parked"}, {"sounds": {"horn": "horn", "siren": "siren"}})
    add(train(), "train_locomotive", "model.train", "vehicles",
        [collider(0, 0, 2.1, 20, 3.0, 3.8)], vehicle_defaults(120000, 300000, 0.4, 900000, "drive"),
        {"moving": "Roll", "stationary": "Stopped"}, {"sounds": {"horn": "train_horn"}})
    add(boat(), "boat_motorboat", "model.boat", "vehicles",
        [collider(0, 0, 0.6, 8.2, 2.6, 1.8)], vehicle_defaults(2500, 9000, 4.0, 6000, "swim"),
        {"moving": "Cruise", "stationary": "Float"}, {"sounds": {"horn": "horn"}})
    add(plane(), "plane_propeller", "model.plane", "vehicles",
        [collider(0, 0, 1.2, 8.0, 11.0, 2.4)], vehicle_defaults(1100, 5000, 2.0, 8000, "fly"),
        {"moving": "Fly", "stationary": "Idle"})
    add(person("person.pedestrian.blue", (0.2, 0.4, 0.8), (0.2, 0.2, 0.3)), "person_blue",
        "model.person_blue", "people", [collider(0, 0, 0.9, 0.35, 0.5, 1.8)],
        vehicle_defaults(75, 400, 0, 900, "walk"), {"moving": "Walk", "stationary": "Stand"})
    add(person("person.pedestrian.green", (0.25, 0.6, 0.3), (0.35, 0.28, 0.2)), "person_green",
        "model.person_green", "people", [collider(0, 0, 0.9, 0.35, 0.5, 1.8)],
        vehicle_defaults(70, 380, 0, 850, "walk"), {"moving": "Walk", "stationary": "Stand"})
    add(stop_sign(), "sign_stop", "model.sign_stop", "signs",
        [collider(0, 0, 1.3, 0.12, 0.8, 2.6)], static_defaults(30))
    add(speed_sign(), "sign_speed_limit", "model.sign_speed", "signs",
        [collider(0, 0, 1.35, 0.12, 0.65, 2.7)], static_defaults(30))
    add(yield_sign(), "sign_yield", "model.sign_yield", "signs",
        [collider(0, 0, 1.3, 0.12, 0.9, 2.7)], static_defaults(30))
    add(tree_deciduous(), "tree_oak", "model.tree_oak", "nature",
        [collider(0, 0, 1.5, 0.5, 0.5, 3.0), collider(0, 0, 4.8, 4.0, 4.0, 3.6)],
        static_defaults(2000), {"moving": "Sway", "stationary": "Sway"}, {"autoAnimation": "Sway"})
    add(tree_pine(), "tree_pine", "model.tree_pine", "nature",
        [collider(0, 0, 1.0, 0.4, 0.4, 2.0), collider(0, 0, 4.5, 3.6, 3.6, 6.5)],
        static_defaults(1500), {"moving": "Sway", "stationary": "Sway"}, {"autoAnimation": "Sway"})
    add(fence(), "fence_picket", "model.fence", "structures",
        [collider(0, 0, 0.6, 0.12, 3.1, 1.2)], static_defaults(60))
    add(house(), "building_house", "model.house", "buildings",
        [collider(0, 0, 1.5, 10, 8, 3), collider(0, 0, 4.3, 10.6, 8.8, 2.6)], static_defaults(80000))
    add(office(), "building_office", "model.office", "buildings",
        [collider(0, 0, 20, 20, 20, 40)], static_defaults(5000000))
    add(fast_food(), "building_fast_food", "model.fast_food", "buildings",
        [collider(0, 0, 2.5, 15.4, 12.4, 5), collider(9, -4.8, 3.5, 0.3, 0.3, 7)],
        static_defaults(150000), {"moving": "SignSpin", "stationary": "SignSpin"},
        {"autoAnimation": "SignSpin"})
    add(retail(), "building_retail", "model.retail", "buildings",
        [collider(0, 0, 3.2, 25.2, 18.2, 6.4)], static_defaults(400000))
    return entries


# ----------------------------------------------------------------------------
# Audio
# ----------------------------------------------------------------------------

def write_wav(path, samples, rate=44100, channels=1):
    s = np.clip(samples, -1, 1)
    data = (s * 32000).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(data.tobytes())


def envelope(n, attack, release, rate):
    env = np.ones(n)
    a = int(attack * rate)
    r = int(release * rate)
    if a:
        env[:a] = np.linspace(0, 1, a)
    if r:
        env[-r:] = np.linspace(1, 0, r)
    return env


def lowpass(x, alpha):
    y = np.zeros_like(x)
    acc = 0.0
    for i in range(len(x)):
        acc += alpha * (x[i] - acc)
        y[i] = acc
    return y


def gen_audio():
    rate = 44100
    # Siren: wail sweeping 650 Hz <-> 1450 Hz, loopable (whole number of cycles).
    dur = 4.0
    t = np.arange(int(dur * rate)) / rate
    freq = 1050 + 400 * np.sin(2 * np.pi * t / dur * 2 - np.pi / 2)
    phase = 2 * np.pi * np.cumsum(freq) / rate
    siren = 0.6 * np.sin(phase) + 0.2 * np.sin(2 * phase)
    write_wav(os.path.join(EFFECTS, "siren.wav"), siren * 0.8)

    # Horn: two detuned square-ish tones.
    dur = 0.7
    t = np.arange(int(dur * rate)) / rate
    horn = sum(np.tanh(4 * np.sin(2 * np.pi * f * t)) for f in (392, 494)) * 0.3
    horn = lowpass(horn, 0.25) * envelope(len(t), 0.02, 0.08, rate)
    write_wav(os.path.join(EFFECTS, "horn.wav"), horn)

    # Collision: noise burst + low thump + metallic ring.
    dur = 1.2
    t = np.arange(int(dur * rate)) / rate
    rng = np.random.default_rng(7)
    noise = rng.uniform(-1, 1, len(t)) * np.exp(-t * 7)
    thump = np.sin(2 * np.pi * (70 * t - 30 * t * t)) * np.exp(-t * 9)
    ring = (np.sin(2 * np.pi * 1730 * t) + 0.6 * np.sin(2 * np.pi * 2450 * t)) * np.exp(-t * 4) * 0.25
    crash = 0.7 * lowpass(noise, 0.5) + 0.8 * thump + ring
    write_wav(os.path.join(EFFECTS, "collision.wav"), crash / np.max(np.abs(crash)) * 0.9)

    # Train horn: minor-ish chord with rich harmonics.
    dur = 2.6
    t = np.arange(int(dur * rate)) / rate
    th = np.zeros_like(t)
    for f in (311.1, 370.0, 440.0, 554.4):
        for h, a in ((1, 1.0), (2, 0.5), (3, 0.3), (4, 0.15)):
            th += a * np.sin(2 * np.pi * f * h * t + h)
    th = th / np.max(np.abs(th)) * envelope(len(t), 0.08, 0.35, rate) * 0.85
    write_wav(os.path.join(EFFECTS, "train_horn.wav"), th)

    # Title music: a gentle loop (I - vi - IV - V) with arpeggio and melody.
    rate_m = 22050
    bpm = 100
    beat = 60 / bpm
    total_beats = 64
    n = int(total_beats * beat * rate_m)
    music = np.zeros(n)

    def note(freq, start_beat, length_beats, amp, shape="sine"):
        s = int(start_beat * beat * rate_m)
        l = int(length_beats * beat * rate_m)
        l = min(l, n - s)
        tt = np.arange(l) / rate_m
        if shape == "sine":
            w = np.sin(2 * np.pi * freq * tt) + 0.3 * np.sin(4 * np.pi * freq * tt)
        else:
            w = np.tanh(2.5 * np.sin(2 * np.pi * freq * tt))
        env = np.exp(-tt * 2.5) * envelope(l, 0.01, min(0.05, l / rate_m / 2), rate_m)
        music[s:s + l] += amp * w * env

    def midi(m):
        return 440 * 2 ** ((m - 69) / 12)

    chords = [(60, 64, 67), (57, 60, 64), (53, 57, 60), (55, 59, 62)]
    melody = [72, 74, 76, 79, 76, 74, 72, 69, 69, 72, 74, 72, 67, 69, 71, 74]
    for bar in range(16):
        ch = chords[bar % 4]
        note(midi(ch[0] - 24), bar * 4, 4, 0.35)
        for i in range(8):
            note(midi(ch[i % 3] + (12 if i >= 4 else 0)), bar * 4 + i * 0.5, 0.5, 0.12)
        if bar >= 4:
            m1 = melody[(bar * 2) % 16]
            m2 = melody[(bar * 2 + 1) % 16]
            note(midi(m1), bar * 4, 2, 0.18, "square")
            note(midi(m2), bar * 4 + 2, 2, 0.18, "square")
    music = lowpass(music, 0.35)
    music = music / np.max(np.abs(music)) * 0.8
    write_wav(os.path.join(MUSIC, "title_theme.wav"), music, rate_m)


if __name__ == "__main__":
    os.makedirs(ICONS, exist_ok=True)
    os.makedirs(EFFECTS, exist_ok=True)
    os.makedirs(MUSIC, exist_ok=True)
    built = build_all()
    print("models:", ", ".join(built))
    gen_audio()
    print("audio written")
