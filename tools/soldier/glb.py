"""Small glTF writer and mesh builders for the Arena character."""

from collections import defaultdict
from math import cos, sin, sqrt, tau
import json
import struct


def add(a, b):
    return tuple(x + y for x, y in zip(a, b))


def sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def mul(a, scale):
    return tuple(x * scale for x in a)


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    x, y, z = a
    u, v, w = b
    return (y*w - z*v, z*u - x*w, x*v - y*u)


def norm(a):
    return sqrt(dot(a, a))


def unit(a):
    return mul(a, 1 / norm(a))


class Soldier:
    def __init__(self):
        self.binary = bytearray()
        self.document = {
            "asset": {"version": "2.0", "generator": "Arena soldier builder"},
            "scene": 0, "scenes": [{"nodes": [0]}],
            "nodes": [{"name": "Soldier", "children": [1], "mesh": 0, "skin": 0}],
            "accessors": [], "bufferViews": [], "materials": [], "animations": [],
        }
        self.bones = {}
        self.rest = {}
        self.parts = defaultdict(lambda: ([], [], [], [], []))
        self.materials = {}

    def bone(self, name, parent, world):
        nodes = self.document["nodes"]
        self.bones[name] = len(nodes)
        self.rest[name] = world
        translation = world
        if parent:
            translation = sub(world, self.rest[parent])
            nodes[self.bones[parent]].setdefault("children", []).append(len(nodes))
        nodes.append({"name": name, "translation": translation})

    def material(self, name, color, metallic=0.0, roughness=0.58):
        self.materials[name] = len(self.document["materials"])
        self.document["materials"].append({
            "name": name,
            "pbrMetallicRoughness": {"baseColorFactor": (*color, 1), "metallicFactor": metallic,
                                     "roughnessFactor": roughness},
        })

    def mesh(self, bone, material, points, faces, normals=None):
        positions, directions, joints, weights, indices = self.parts[material]
        for face in faces:
            origin = len(positions)
            if normals is None:
                a, b, c = (points[i] for i in face[:3])
                delta = cross(sub(b, a), sub(c, a))
                if norm(delta) < 1e-10:
                    continue
                normal = unit(delta)
            for i in face:
                positions.append(points[i])
                directions.append(normal if normals is None else normals[i])
                influence = [(bone, 1.0)] if isinstance(bone, str) else bone(points[i])
                padding = 4 - len(influence)
                joints.append(tuple(self.bones[name] - 1 for name, _ in influence) + (0,)*padding)
                weights.append(tuple(weight for _, weight in influence) + (0.0,)*padding)
            for corner in range(1, len(face) - 1):
                indices.extend((origin, origin + corner, origin + corner + 1))

    def loft(self, bone, mat, a, b, rings, sides=16, smooth=True, box=False):
        """Shape a capsule, tapered shell or rounded rectangular prism along a line."""
        axis = unit(sub(b, a))
        ref = (1, 0, 0) if abs(axis[0]) < 0.94 else (0, 0, 1)
        x_axis = unit(sub(ref, mul(axis, dot(ref, axis))))
        z_axis = cross(x_axis, axis)
        if box:
            # Twice around each corner yields four straight edges.
            angles = [(1, .74), (.74, 1), (-.74, 1), (-1, .74),
                      (-1, -.74), (-.74, -1), (.74, -1), (1, -.74)]
            sides = len(angles)
        else:
            angles = [(cos(tau*i/sides), sin(tau*i/sides)) for i in range(sides)]
        points = []
        normals = []
        for index, (t, x, z) in enumerate(rings):
            center = add(a, mul(sub(b, a), t))
            at, ax, az = rings[max(index - 1, 0)]
            bt, bx, bz = rings[min(index + 1, len(rings)-1)]
            height = norm(sub(b, a)) * (bt - at)
            for c, s in angles:
                radial = add(mul(x_axis, x*c), mul(z_axis, z*s))
                points.append(add(center, radial))
                along = add(mul(axis, height), add(mul(x_axis, (bx-ax)*c), mul(z_axis, (bz-az)*s)))
                tangent = add(mul(x_axis, -x*s), mul(z_axis, z*c))
                normals.append(unit(cross(along, tangent)))
        quads = []
        for level in range(len(rings) - 1):
            lower = level*sides
            upper = lower + sides
            for i in range(sides):
                nxt = (i + 1) % sides
                quads.append((lower+i, upper+i, upper+nxt, lower+nxt))
        self.mesh(bone, mat, points, quads, normals if smooth else None)
        top = (len(rings)-1) * sides
        self.mesh(bone, mat, points, [tuple(range(sides)), tuple(reversed(range(top, top+sides)))])

    def box(self, bone, mat, center, size, bevel=0.008, axis=(0, 1, 0)):
        x, y, z = (n/2 for n in size)
        bevel = min(bevel, x*.65, y*.65, z*.65)
        a = sub(center, mul(axis, y))
        b = add(center, mul(axis, y))
        t = bevel / (y*2)
        self.loft(bone, mat, a, b,
                  [(0, x-bevel, z-bevel), (t, x, z), (1-t, x, z), (1, x-bevel, z-bevel)],
                  smooth=False, box=True)

    def oval(self, bone, mat, center, size, sides=16):
        x, y, z = (n/2 for n in size)
        self.loft(bone, mat, sub(center, (0, y, 0)), add(center, (0, y, 0)),
                  [(0, x*.07, z*.07), (.10, x*.60, z*.60), (.27, x*.89, z*.89),
                   (.50, x, z), (.73, x*.89, z*.89), (.90, x*.60, z*.60),
                   (1, x*.07, z*.07)], sides)

    def tube(self, bone, mat, start, end, radius, sides=12, end_radius=None):
        if end_radius is None:
            end_radius = radius
        self.loft(bone, mat, start, end,
                  [(0, radius*.86, radius*.86), (.10, radius, radius),
                   (.90, end_radius, end_radius), (1, end_radius*.86, end_radius*.86)], sides)

    def plate(self, bone, mat, outline, rear, front, bevel=.006):
        """Extrude a convex armor plate defined by counterclockwise XY points."""
        count = len(outline)
        span_x = max(x for x, _ in outline) - min(x for x, _ in outline)
        span_y = max(y for _, y in outline) - min(y for _, y in outline)
        xmid, ymid = (sum(axis)/count for axis in zip(*outline))
        inset_x = max(.5, 1 - 2*bevel/span_x)
        inset_y = max(.5, 1 - 2*bevel/span_y)
        points = [(x, y, rear) for x, y in outline]
        points.extend((x, y, front-bevel*.7) for x, y in outline)
        points.extend((xmid+(x-xmid)*inset_x, ymid+(y-ymid)*inset_y, front) for x, y in outline)
        faces = [tuple(reversed(range(count))), tuple(range(2*count, 3*count))]
        for level in range(2):
            lo = level*count
            hi = lo + count
            for index in range(count):
                nxt = (index + 1) % count
                faces.append((lo+index, lo+nxt, hi+nxt, hi+index))
        self.mesh(bone, mat, points, faces)

    def accessor(self, values, shape, code="f", target=None, bounds=False):
        width = {"SCALAR": 1, "VEC3": 3, "VEC4": 4, "MAT4": 16}[shape]
        layout = struct.Struct("<" + code*width)
        self.binary.extend(bytes(-len(self.binary) % 4))
        start = len(self.binary)
        for value in values:
            self.binary.extend(layout.pack(*value))
        views = self.document["bufferViews"]
        accessors = self.document["accessors"]
        view = {"buffer": 0, "byteOffset": start, "byteLength": len(self.binary)-start}
        if target:
            view["target"] = target
        accessor = {"bufferView": len(views), "componentType": {"f": 5126, "H": 5123, "I": 5125}[code],
                    "type": shape, "count": len(values)}
        if bounds:
            columns = list(zip(*values))
            accessor["min"] = [min(column) for column in columns]
            accessor["max"] = [max(column) for column in columns]
        views.append(view)
        accessors.append(accessor)
        return len(accessors) - 1

    def clip(self, name, times, tracks):
        clip = {"name": name, "samplers": [], "channels": []}
        time_accessor = self.accessor([(t,) for t in times], "SCALAR", bounds=True)
        for (bone, path), poses in tracks.items():
            shape = "VEC4" if path == "rotation" else "VEC3"
            output = self.accessor(poses, shape)
            clip["channels"].append({
                "sampler": len(clip["samplers"]), "target": {"node": self.bones[bone], "path": path},
            })
            clip["samplers"].append({"input": time_accessor, "output": output, "interpolation": "LINEAR"})
        self.document["animations"].append(clip)

    def write(self, filename):
        primitives = []
        for mat, (positions, normals, joints, weights, indices) in self.parts.items():
            attrs = {
                "POSITION": self.accessor(positions, "VEC3", target=34962, bounds=True),
                "NORMAL": self.accessor(normals, "VEC3", target=34962),
                "JOINTS_0": self.accessor(joints, "VEC4", "H", target=34962),
                "WEIGHTS_0": self.accessor(weights, "VEC4", target=34962),
            }
            index_type = "I" if len(positions) > 65535 else "H"
            primitives.append({
                "attributes": attrs, "indices": self.accessor([(i,) for i in indices], "SCALAR", index_type, 34963),
                "material": self.materials[mat],
            })
        inverse_binds = [(1,0,0,0, 0,1,0,0, 0,0,1,0, -x,-y,-z,1)
                         for x, y, z in self.rest.values()]
        self.document["meshes"] = [{"name": "Arena combat armor", "primitives": primitives}]
        self.document["skins"] = [{
            "name": "Soldier skeleton", "skeleton": self.bones["Root"],
            "joints": list(self.bones.values()), "inverseBindMatrices": self.accessor(inverse_binds, "MAT4"),
        }]
        self.binary.extend(bytes(-len(self.binary) % 4))
        self.document["buffers"] = [{"byteLength": len(self.binary)}]
        payload = json.dumps(self.document, separators=(",", ":"), allow_nan=False).encode("ascii")
        payload += b" " * (-len(payload) % 4)
        filename.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28+len(payload)+len(self.binary),
                                         len(payload), b"JSON")
                             + payload + struct.pack("<I4s", len(self.binary), b"BIN\0") + self.binary)
