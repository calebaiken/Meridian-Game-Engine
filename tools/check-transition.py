"""Generate an original Meridian GLB transition calibration, using only Python 3.

Run python -B tools/check-transition.py NEW_DIRECTORY. Inspect iris.meridian
at 0, .7, 1.2, 1.7 and 2.4 seconds. A front view gives a regular eight-sided
opening. The supplied view is deliberately oblique to reveal blade stacking.
"""
import argparse
from hashlib import sha256
import json
from math import acos, cos, hypot, pi, sin, tau
from pathlib import Path
from struct import pack


# Geometry is laid out in millimetres with +Z towards the observer in glTF.
# Meridian reflects Z on import. Both formats use metres in the scene.
OPEN = acos(78.5 / 130)
STROKE = acos(28.5 / 130) - OPEN
FINISH = {
    "Petrol enamel": ("1B474C", 0, .33),
    "Oiled steel": ("303C43", .85, .42),
    "Brass": ("E4B578", 1, .28),
    "Satin nickel": ("78868B", 1, .35),
    "Brushed nickel": ("728086", 1, .43),
    "Honed edge": ("BCCAD1", .72, .32),
    "Ivory diffuser": ("F2E4BD", 0, 1),
    "Vermilion": ("E44821", 0, .27),
}


def srgb(code):
    return [round(v / 255, 8) for v in bytes.fromhex(code)]


def material(name):
    code, metal, rough = FINISH[name]
    rgb = [v / 12.92 if v <= .04045 else ((v + .055) / 1.055)**2.4 for v in srgb(code)]
    m = dict(name=name, pbrMetallicRoughness=dict(baseColorFactor=[round(c, 8) for c in rgb] + [1],
                                                  metallicFactor=metal, roughnessFactor=rough))
    if name == "Ivory diffuser":
        m["extensions"] = {"KHR_materials_unlit": {}}
    return m


def rotation(a):
    return [0, 0, round(sin(a / 2), 10), round(cos(a / 2), 10)]


def circle(n):
    return [(cos(tau * i / n), sin(tau * i / n)) for i in range(n)]


class Mesh:
    def __init__(self):
        self.parts = {}

    def add(self, finish, points, normals, triangles):
        vertices, vectors, indices = self.parts.setdefault(finish, ([], [], []))
        base = len(vertices)
        vertices.extend(tuple(round(v / 1000, 10) for v in p) for p in points)
        vectors.extend(tuple(round(v, 9) for v in n) for n in normals)
        indices.extend((base + i,) for i in triangles)

    def face(self, finish, points):
        # Convex polygon, counterclockwise viewed from the outside.
        a, b, c = points[:3]
        x, y, z = (u - v for u, v in zip(b, a))
        i, j, k = (u - v for u, v in zip(c, a))
        normal = (y*k - z*j, z*i - x*k, x*j - y*i)
        length = hypot(*normal)
        n = tuple(v / length for v in normal)
        self.add(finish, points, [n] * len(points),
                 (v for q in range(2, len(points)) for v in (0, q-1, q)))

    def ring(self, finish, profile, sides=128):
        # Revolve a closed (radius, z) section with smooth circumferential
        # normals and a separate pair of vertices at each machined crease.
        angles = circle(sides)
        for (r, z), (s, w) in zip(profile, profile[1:] + profile[:1]):
            length = hypot(s-r, w-z)
            radial, axial = (w-z) / length, (r-s) / length
            points = [(x*d, y*d, h) for x, y in angles for d, h in ((r, z), (s, w))]
            normals = [(x*radial, y*radial, axial) for x, y in angles for _ in range(2)]
            self.add(finish, points, normals,
                     ((2*i + j) % (2*sides) for i in range(sides) for j in (0, 2, 1, 1, 2, 3)))

    def mark(self, finish, a, r0, r1, w0, w1, z):
        x, y = cos(a), sin(a)
        self.face(finish, [(x*r - y*w/2, y*r + x*w/2, z)
                           for r, w in ((r0, -w0), (r1, -w1), (r1, w1), (r0, w0))])


def housing():
    m = Mesh()
    # The two shoulders leave a four-millimetre cavity up to r=158.
    m.ring("Petrol enamel", [(100,-24), (102,-26), (156,-26), (160,-22), (160,18), (157,21),
                             (145,21), (143,19), (121,19), (121,13), (100,13), (100,2),
                             (158,2), (158,-2), (100,-2)])
    m.ring("Brass", [(100,13), (108,13), (108,24), (106,26), (102,26), (100,24)])
    m.ring("Brass", [(145,21), (147,21), (147,21.5), (145.5,21.5)])
    m.ring("Oiled steel", [(108,13), (121,13), (121,14), (108,14)])
    m.face("Ivory diffuser", [(100*x, 100*y, -5) for x, y in circle(128)])
    for i in range(11):
        long = i % 5 == 0
        m.mark("Brass", pi/2 + i*STROKE/10, 121.2, 125 if long else 123.4,
               1.6 if long else .9, 1.6 if long else .9, 19.15)
    return m


def screw():
    m = Mesh()
    m.ring("Oiled steel", [(3.7,19), (5,19), (5,20), (3.7,20.5)], 32)
    m.ring("Brass", [(3,19), (3.7,19), (3.7,21), (3,21.7)], 32)
    m.face("Brass", [(3*x, 3*y, 21.7) for x, y in circle(32)])
    m.mark("Oiled steel", pi/4, -2.9, 2.9, .85, .85, 21.8)
    return m


def carrier():
    m = Mesh()
    m.ring("Petrol enamel", [(109,14), (120,14), (120,18), (119,19), (110,19), (109,18)])
    m.mark("Vermilion", pi/2, 110.2, 118.9, 9, 2.5, 19.2)
    return m


def blade(finish):
    # Local s is normal to the working edge, t is tangent. The blade occupies
    # s >= -6. Each (t, outer s) station spans the exposed 45-degree sector.
    stations = [(-4,4), (0,6), (17,6), (50,43), (74,62), (89,69), (102,74),
                (139,74), (152,71), (161,68), (169,65)]
    m = Mesh()
    for (t, s), (u, v) in zip(stations, stations[1:]):
        m.face(finish, [(-5.2,t,0), (s,t,0), (v,u,0), (-5.2,u,0)])
        m.face(finish, [(-6,u,-.12), (v,u,-.12), (s,t,-.12), (-6,t,-.12)])
    m.face("Honed edge", [(-6,-4,0), (-5.2,-4,0), (-5.2,169,0), (-6,169,0)])
    outline = [(-6,-4)] + [(s,t) for t,s in stations] + [(-6,169)]
    for (a,b), (c,d) in zip(outline, outline[1:] + outline[:1]):
        m.face(finish, [(a,b,-.12), (c,d,-.12), (c,d,0), (a,b,0)])
    return m


def iris():
    blob, views, accessors, meshes, nodes, clips = bytearray(), [], [], [], [], []

    def stream(rows, kind, index=False, bounds=False):
        count = {"SCALAR": 1, "VEC3": 3, "VEC4": 4}[kind]
        fmt = "<" + ("H" if index else "f") * count
        raw = b"".join(pack(fmt, *row) for row in rows)
        entry = dict(bufferView=len(views), count=len(rows), type=kind, componentType=5123 if index else 5126)
        if bounds:
            entry.update(min=list(map(min, zip(*rows))), max=list(map(max, zip(*rows))))
        views.append(dict(buffer=0, byteOffset=len(blob), byteLength=len(raw)))
        blob.extend(raw)
        blob.extend(bytes(-len(blob) % 4))
        accessors.append(entry)
        return len(accessors) - 1

    def mesh(name, geometry):
        primitives = []
        for finish, (p, n, i) in geometry.parts.items():
            attributes = dict(POSITION=stream(p, "VEC3", bounds=True), NORMAL=stream(n, "VEC3"))
            primitives.append(dict(material=list(FINISH).index(finish), attributes=attributes,
                                   indices=stream(i, "SCALAR", index=True)))
        meshes.append(dict(name=name, primitives=primitives))
        return len(meshes) - 1

    def node(name, part, p=(0, 0, 0), angle=0):
        nodes.append(dict(name=name, mesh=part, rotation=rotation(angle),
                          translation=[round(v / 1000, 10) for v in p]))
        return len(nodes) - 1

    node("Housing", mesh("Housing", housing()))
    fastener = mesh("Slotted bearing", screw())
    leaves = [mesh(f, blade(f)) for f in ("Satin nickel", "Brushed nickel")]
    moving = [(node("Index", mesh("Index ring", carrier())), 0)]
    for i in range(8):
        a = tau*i/8
        x, y = 130*cos(a), 130*sin(a)
        node(f"Pivot {i+1}", fastener, (x, y, 0), a)
        leaf = node(f"Vane {i+1}", leaves[i % 2], (x, y, (3.5-i)*.25), a + OPEN)
        moving.append((leaf, a + OPEN))

    # LINEAR quaternion channels give constant angular velocity. Both
    # clips are in motion throughout the scene's smoothstep transition.
    for name, times, turns in [("Take up", (0, .1, 1.7), (0, 0, .25)),
                               ("Stop down", (0, 1.6, 1.7), (.75, 1, 1))]:
        clock = stream([(t,) for t in times], "SCALAR", bounds=True)
        samplers, channels = [], []
        for target, angle in moving:
            output = stream([rotation(angle + q*STROKE) for q in turns], "VEC4")
            channels.append(dict(sampler=len(samplers), target=dict(node=target, path="rotation")))
            samplers.append(dict(input=clock, output=output, interpolation="LINEAR"))
        clips.append(dict(name=name, samplers=samplers, channels=channels))

    doc = dict(asset=dict(version="2.0", generator="Meridian iris calibration"),
               extensionsUsed=["KHR_materials_unlit"], scene=0, scenes=[dict(nodes=list(range(len(nodes))))],
               nodes=nodes, meshes=meshes, materials=list(map(material, FINISH)), animations=clips,
               buffers=[dict(byteLength=len(blob))], bufferViews=views, accessors=accessors)
    data = json.dumps(doc, separators=(",", ":"), allow_nan=False).encode("ascii")
    data += b" " * (-len(data) % 4)
    return (pack("<4sIII4s", b"glTF", 2, 28 + len(data) + len(blob), len(data), b"JSON") +
            data + pack("<I4s", len(blob), b"BIN\0") + blob)


def scene():
    # The normalized model fills its import bounds. The stand remains
    # separate so that the optical axis stays at the world origin.
    entities = [dict(id=1, name="Eight-leaf iris", shape="model", path="iris.glb", size=[.32, .32, .052],
                     color=[1]*3, roughness=1, metallic=0,
                     animation=dict(clip=0, nextClip=1, loop=False, transitionStart=.7, transitionDuration=1))]

    def block(name, y, size, code, bevel, metal=0, rough=.38):
        entities.append(dict(id=len(entities)+1, name=name, shape="box", position=[0,y,0], size=size,
                             color=srgb(code), roughness=rough, metallic=metal,
                             bevel=dict(radius=bevel, segments=3)))

    block("Mount", -.165, [.13,.056,.036], "1B474C", .005)
    block("Collar", -.188, [.164,.01,.084], "303C43", .003, .8)
    block("Shoe", -.202, [.428,.018,.184], "1B474C", .004)
    block("Isolation pad", -.2135, [.422,.005,.178], "303337", .0015, rough=.68)
    block("Bench", -.236, [24,.04,28], "89847B", 0, rough=.74)

    for name, position, tint, intensity, reach in [
            ("Rim", [.29,.26,.17], [1,.79,.56], .082, 1.1),
            ("Fill", [.39,.18,-.51], [.78,.89,1], .13, 1.4)]:
        light = dict(kind="point", color=tint, intensity=intensity, range=reach,
                     radius=.04, hideMesh=True, shadows=False)
        entities.append(dict(id=len(entities)+1, name=name, position=position, light=light))
    return dict(version=1, name="Iris calibration", dimension="3D", style="cinematic", duration=2.4,
                camera=dict(position=[.36,.272,-1.26], target=[.001,-.052,0], fov=22.9),
                environment=dict(sun=[-.72,1,-.54], sunColor=[1,.93,.816], sunDiameter=1.2, intensity=3.1,
                                 ambient=.28, exposure=1, shadows=True, background=[.19,.21,.22]),
                entities=entities)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="New directory for iris.glb and iris.meridian")
    out = parser.parse_args().output
    asset = iris()
    shot = (json.dumps(scene(), indent=2, allow_nan=False) + "\n").encode("ascii")
    try:
        out.mkdir(parents=True, exist_ok=False)
        for name, data in (("iris.glb", asset), ("iris.meridian", shot)):
            with (out / name).open("xb") as stream:
                stream.write(data)
            print(name, len(data), sha256(data).hexdigest())
    except OSError as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
