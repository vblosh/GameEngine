import base64
import json
import struct
from pathlib import Path

from PIL import Image


assets = Path(__file__).parent
Image.new("RGBA", (2, 1), (255, 0, 0, 128)).save(assets / "red.png")
Image.new("RGB", (2, 1), (24, 75, 120)).save(assets / "blue.jpg", quality=100)

vertices = [(0, 0, 0, 0, 0), (1, 0, 0, 1, 0), (0, 1, 0, 0, 1)]
binary = b"".join(struct.pack("<fffff", *vertex) for vertex in vertices) + struct.pack("<HHH", 0, 1, 2)
document = {
    "asset": {"version": "2.0"},
    "scene": 1,
    "scenes": [{}, {"nodes": [0]}],
    "nodes": [{"translation": [1, 2, 3], "children": [1]}, {"mesh": 0, "scale": [2, 2, 2]}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2, "material": 0}]}],
    "materials": [{
        "pbrMetallicRoughness": {"baseColorFactor": [0.25, 0.5, 0.75, 1], "baseColorTexture": {"index": 0}}
    }],
    "textures": [{"source": 0}],
    "images": [{"uri": "red.png"}],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 0, "byteOffset": 12, "componentType": 5126, "count": 3, "type": "VEC2"},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
    ],
    "bufferViews": [
        {"buffer": 0, "byteLength": 60, "byteStride": 20, "target": 34962},
        {"buffer": 0, "byteOffset": 60, "byteLength": 6, "target": 34963},
    ],
    "buffers": [{"byteLength": len(binary), "uri": "data:application/octet-stream;base64," +
                 base64.b64encode(binary).decode()}],
}
(assets / "triangle.gltf").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")

document["buffers"][0].pop("uri")
binary += b"\x00" * (-len(binary) % 4)
png = (assets / "red.png").read_bytes()
document["bufferViews"].append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(png)})
binary += png
document["images"][0] = {"bufferView": 2, "mimeType": "image/png"}
document["buffers"][0]["byteLength"] = len(binary)
binary += b"\x00" * (-len(binary) % 4)
manifest = json.dumps(document, separators=(",", ":")).encode()
manifest += b" " * (-len(manifest) % 4)
glb = struct.pack("<III", 0x46546C67, 2, 28 + len(manifest) + len(binary))
glb += struct.pack("<II", len(manifest), 0x4E4F534A) + manifest
glb += struct.pack("<II", len(binary), 0x004E4942) + binary
(assets / "triangle.glb").write_bytes(glb)

binary = struct.pack("<12f6B", 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 2, 0, 3, 1)
(assets / "corner data.bin").write_bytes(binary)
document = {
    "asset": {"version": "2.0"},
    "nodes": [{"mesh": 0}],
    "scenes": [{"nodes": [0]}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
    "buffers": [{"byteLength": len(binary), "uri": "corner%20data.bin"}],
    "bufferViews": [{"buffer": 0, "byteLength": 48}, {"buffer": 0, "byteOffset": 48, "byteLength": 6}],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 1]},
        {"bufferView": 1, "componentType": 5121, "count": 6, "type": "SCALAR"},
    ],
}
(assets / "corner.gltf").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
(assets / "truncated.gltf").write_text(
    '{"asset":{"version":"2.0"},"buffers":[{"byteLength":4,"uri":"data:application/octet-stream;base64,Zg=="}]}\n',
    encoding="utf-8",
)
