"""Check the shipped Arena humanoid against the engine's asset contract."""

import json
from pathlib import Path
import struct
import unittest


MODEL = Path(__file__).resolve().parents[1] / "games/Arena/models/soldier.glb"
CLIPS = {
    "Idle", "Walk", "Run", "Backward", "Left", "Right", "ForwardLeft",
    "ForwardRight", "BackwardLeft", "BackwardRight", "Jump", "Fall", "Land",
    "FirePulse", "FireOrb", "Hit", "Death",
}


class SoldierTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        blob = MODEL.read_bytes()
        magic, version, length, json_size, chunk_type = struct.unpack_from("<4sIII4s", blob)
        assert (magic, version, length, chunk_type) == (b"glTF", 2, len(blob), b"JSON")
        cls.model = json.loads(blob[20:20 + json_size])
        cls.binary = blob[28 + json_size:]

    def read(self, index):
        accessor = self.model["accessors"][index]
        view = self.model["bufferViews"][accessor["bufferView"]]
        width = {"SCALAR": 1, "VEC3": 3, "VEC4": 4, "MAT4": 16}[accessor["type"]]
        unit = {5123: "H", 5125: "I", 5126: "f"}[accessor["componentType"]]
        row = struct.Struct("<" + unit * width)
        offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        stride = view.get("byteStride", row.size)
        return [row.unpack_from(self.binary, offset + i * stride) for i in range(accessor["count"])]

    def test_rig_and_bind_bounds(self):
        skin = self.model["skins"][0]
        nodes = self.model["nodes"]
        self.assertIn("Spine", {nodes[joint]["name"] for joint in skin["joints"]})
        self.assertIn("Muzzle", {nodes[joint]["name"] for joint in skin["joints"]})
        positions = []
        triangles = 0
        for mesh in self.model["meshes"]:
            for primitive in mesh["primitives"]:
                attrs = primitive["attributes"]
                positions.extend(self.read(attrs["POSITION"]))
                triangles += len(self.read(primitive["indices"])) // 3
                for joints, weights in zip(self.read(attrs["JOINTS_0"]), self.read(attrs["WEIGHTS_0"]), strict=True):
                    self.assertLess(max(joints), len(skin["joints"]))
                    self.assertAlmostEqual(sum(weights), 1.0, places=5)
        self.assertGreater(triangles, 3000)
        self.assertAlmostEqual(min(point[1] for point in positions), 0.0, places=3)
        self.assertAlmostEqual(max(point[1] for point in positions), 1.8, delta=0.035)

    def test_clips(self):
        nodes = self.model["nodes"]
        root = next(i for i, node in enumerate(nodes) if node.get("name") == "Root")
        spine = next(i for i, node in enumerate(nodes) if node.get("name") == "Spine")

        def descendants(index):
            return {index}.union(*(descendants(child) for child in nodes[index].get("children", [])))

        clips = {clip["name"]: clip for clip in self.model["animations"]}
        self.assertEqual(set(clips), CLIPS)
        upper = descendants(spine)
        for name, clip in clips.items():
            duration = 0.0
            moves = False
            for channel in clip["channels"]:
                node = channel["target"]["node"]
                sampler = clip["samplers"][channel["sampler"]]
                times = [value[0] for value in self.read(sampler["input"])]
                values = self.read(sampler["output"])
                self.assertEqual(len(values), len(times))
                self.assertEqual(times[0], 0)
                self.assertTrue(all(b > a for a, b in zip(times, times[1:])))
                if name in {"FirePulse", "FireOrb", "Hit"}:
                    self.assertIn(node, upper)
                if node == root and channel["target"]["path"] == "translation":
                    for x, _, z in values:
                        self.assertAlmostEqual(x, 0.0, places=5)
                        self.assertAlmostEqual(z, 0.0, places=5)
                duration = max(duration, times[-1])
                moves |= any(value != values[0] for value in values)
            self.assertTrue(moves, name)
            if name == "Death":
                self.assertLess(duration, 1.65)


if __name__ == "__main__":
    unittest.main()
