"""Install the player in a fresh directory and exercise both games without the source tree."""
from pathlib import Path
import hashlib
import json
import struct
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()


def check_rig_capture(root, run):
    """Red skinned triangle and green rigid child both follow a reflected joint."""
    game = root / "rig"
    game.mkdir()
    (game / "game.json").write_text(json.dumps(dict(name="Rig", width=400, height=300,
                                                   scene="scene.json", script="main.lua")))
    (game / "main.lua").write_text("")
    (game / "scene.json").write_text(json.dumps(dict(background=[0, 0, 0], entities=[
        dict(mesh="rig.gltf", position=[3, 0, 0], animation=dict(clip="Move", loop=False))])))
    data = bytearray()
    views, accessors = [], []

    def field(kind, count, values, joints=False):
        blob = bytes(values) if joints else struct.pack(f"<{len(values)}f", *values)
        views.append(dict(buffer=0, byteOffset=len(data), byteLength=len(blob)))
        data.extend(blob)
        accessors.append(dict(bufferView=len(views)-1, type=kind, count=count,
                              componentType=5121 if joints else 5126))
        return len(accessors)-1

    pos = field("VEC3", 3, [-.35,-.3,0, 0,.3,0, .35,-.3,0])
    joints = field("VEC4", 3, [0]*12, True)
    weights = field("VEC4", 3, [1,0,0,0]*3)
    inverse = field("MAT4", 1, [-1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1])
    times = field("SCALAR", 2, [0,1])
    motion = field("VEC3", 2, [0,0,0, 0,.8,0])
    model = dict(asset=dict(version="2.0"), scenes=[dict(nodes=[0,2])],
                 nodes=[dict(scale=[-1,1,1], children=[1]), dict(mesh=1, translation=[1,0,0]),
                        dict(mesh=0, skin=0)], skins=[dict(joints=[0], inverseBindMatrices=inverse)],
                 buffers=[dict(uri="rig.bin", byteLength=len(data))], accessors=accessors, bufferViews=views,
                 materials=[dict(pbrMetallicRoughness=dict(baseColorFactor=c)) for c in ([1,0,0,1],[0,1,0,1])],
                 meshes=[dict(primitives=[dict(material=0, attributes=dict(POSITION=pos, JOINTS_0=joints,
                                                                            WEIGHTS_0=weights))]),
                         dict(primitives=[dict(material=1, attributes=dict(POSITION=pos))])],
                 animations=[dict(name="Move", samplers=[dict(input=times, output=motion)],
                                  channels=[dict(sampler=0, target=dict(node=0, path="translation"))])])
    (game / "rig.gltf").write_text(json.dumps(model))
    (game / "rig.bin").write_bytes(data)

    def rows(tick):
        path = root / "rig.bmp"
        run("--game", game, "--frames", str(tick), "--capture", path)
        bmp = path.read_bytes()
        offset = struct.unpack_from("<I", bmp, 10)[0]
        for channel in (2, 1):
            hits = [i // 400 for i, pixel in enumerate(bmp[offset+channel::4]) if pixel > 60]
            assert len(hits) > 400, f"culled triangle in BGR channel {channel}"
            yield sum(hits) / len(hits)

    for start, end in zip(rows(1), rows(60), strict=True):
        assert 58 < abs(end-start) < 66, "attachment did not follow joint translation"


with tempfile.TemporaryDirectory(prefix="GameEngine portable ") as folder:
    root = Path(folder)
    install = root / "player"
    subprocess.run(["cmake", "--install", build, "--config", sys.argv[2], "--prefix", install],
                   check=True, stdout=subprocess.DEVNULL)
    source = Path(__file__).resolve().parents[1]
    for notice in ("LICENSE", "THIRD_PARTY.md"):
        assert (install / notice).read_bytes() == (source / notice).read_bytes()
    exe = install / "GameEngine.exe"
    initial = hashlib.sha256(exe.read_bytes()).digest()

    def run(*args):
        result = subprocess.run([exe, *args], check=True, cwd=root, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=60)
        return result.stdout.decode("utf8", errors="replace")

    def snapshot(*args, frames=4):
        target = root / "frame.bmp"
        run(*args, "--frames", str(frames), "--capture", target)
        bmp = target.read_bytes()
        assert bmp[:2] == b"BM"
        width, height = struct.unpack_from("<ii", bmp, 18)
        assert width >= 320 and abs(height) >= 180
        offset = struct.unpack_from("<I", bmp, 10)[0]
        stride = struct.unpack_from("<H", bmp, 28)[0] // 8
        pixels = {bmp[i:i+3] for i in range(offset, len(bmp)-2, stride*79)}
        assert len(pixels) >= 10, "expected a rendered scene, not a flat clear color"
        target.unlink()
        return hashlib.sha256(bmp).digest()

    check_rig_capture(root, run)
    # The Move clip starts at the bind transform. Both editor views must show
    # the same red skinned mesh and green offset socket, including with no clip.
    def rig_view():
        bmp = root / "editor-rig.bmp"
        subprocess.run([install / "LevelEditor.exe", "--game", root / "rig", "--screenshot", bmp],
                       cwd=root, check=True, timeout=30)
        frame = bmp.read_bytes()
        width, height = struct.unpack_from("<ii", frame, 18)
        colors = [[], []]
        for y in range(abs(height) // 6, abs(height) * 3 // 4):
            row = 54 + 4 * (width * y + width // 4)
            for x in range(width // 4, width * 2 // 3):
                b, g, r = frame[row:row+3]
                if r > 65 and r > 3 * max(g, b):
                    colors[0].append(x)
                if g > 65 and g > 3 * max(r, b):
                    colors[1].append(x)
                row += 4
        assert all(len(xs) > 40 for xs in colors), [len(xs) for xs in colors]
        return [sum(xs) / len(xs) for xs in colors]

    first_pose = rig_view()
    scene_file = root / "rig/scene.json"
    bind_scene = json.loads(scene_file.read_text())
    del bind_scene["entities"][0]["animation"]
    scene_file.write_text(json.dumps(bind_scene))
    bind_pose = rig_view()
    assert abs(bind_pose[0] - bind_pose[1]) > 10, "rigid attachment lost bind-pose offset"
    assert all(abs(a-b) < 1 for a,b in zip(first_pose, bind_pose)), (first_pose, bind_pose)
    arena = snapshot()
    sandbox = snapshot("--game", "player/games/Sandbox")
    assert arena != sandbox
    # A click which ends between simulation ticks must still fire once.
    idle = snapshot(frames=40)
    for button in ("mouse1", "mouse2"):
        replay = root / "click.json"
        press = {"frame": 39, "press": button}
        replay.write_text(json.dumps([press]))
        held = snapshot("--input", replay, frames=40)
        replay.write_text(json.dumps([press, {"frame": 39, "release": button}]))
        clicked = snapshot("--input", replay, frames=40)
        assert held != idle and clicked == held, f"missed quick {button} click"
    # Tune a private copy of the bundled game's Lua rules without rebuilding.
    arena_script = install / "games/Arena/arena.lua"
    rules = arena_script.read_text(encoding="utf-8")
    for old, new in (("fragLimit = 8", "fragLimit = 2"),
                     ("pulseDamage = 26", "pulseDamage = 110"),
                     ("botCombatSpeed = 5.3", "botCombatSpeed = 3.1")):
        assert old in rules, old
        rules = rules.replace(old, new)
    arena_script.write_text(rules, encoding="utf-8")
    match = run("--headless", "--frames", "36000", "--seed", "42")
    assert "MATCH_COMPLETE" in match and "frags=2 " in match, match
    print(match.strip())
    # Custom game uses the same binary with an edited scene and new gameplay.
    path = install / "games/Sandbox"
    config = json.loads((path / "game.json").read_text(encoding="utf-8-sig"))
    (path / config["scene"]).write_text('{"entities":[{"name":"new_prop","position":[8,0,0]}]}')
    (path / config["script"]).write_text("""
function OnStart()
    assert(Entity.position(World.find("new_prop")).x == 8)
    print("custom gameplay loaded")
    Game.quit()
end
""")
    assert "custom gameplay loaded" in run("--game", path, "--headless", "--frames", "1")
    assert initial == hashlib.sha256(exe.read_bytes()).digest()
    print("Portable player ran Arena, Sandbox, and a modified game from the same executable.")
