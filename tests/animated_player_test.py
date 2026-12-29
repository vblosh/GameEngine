"""Exercise the Lua/scene contract through an installed player, without a renderer."""
from pathlib import Path
import json
import shutil
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="Animated portable ") as temp:
    root = Path(temp)
    game = root / "test"
    game.mkdir()
    (game / "game.json").write_text(json.dumps(dict(name="Rig", scene="scene.json", script="main.lua")))

    def run(entity, script, error=None):
        (game / "scene.json").write_text(json.dumps(dict(entities=[entity])))
        (game / "main.lua").write_text(script)
        p = subprocess.run([exe, "--game", game, "--headless", "--frames", "150"],
                           cwd=root, capture_output=True, text=True, timeout=20)
        log = p.stdout + p.stderr
        if error:
            assert p.returncode != 0 and error in log, log
        else:
            assert p.returncode == 0 and "animation passed" in log, log

    shutil.copyfile(source / "tests/assets/triangle.glb", root / "outside.glb")
    run(dict(mesh="../outside.glb", animation=dict(clip="Idle")), "", "outside the game directory")
    (game / "external.gltf").write_text(json.dumps({
        "asset": {"version": "2.0"},
        "buffers": [{"uri": "../outside.glb", "byteLength": (root / "outside.glb").stat().st_size}],
        "meshes": [],
    }))
    run(dict(mesh="external.gltf"), "", "outside the game directory")
    shutil.copyfile(source / "games/Arena/models/soldier.glb", game / "soldier.glb")
    run(dict(name="actor", mesh="soldier.glb", animation=dict(clip="Run")), """
local a, b, tick, start
function OnStart()
    a = World.find('actor')
    b = World.spawn{mesh='soldier.glb', animation={clip='Death', loop=false, speed=2}}
    assert(Animation.current(a)=='Run' and Animation.current(b)=='Death')
    tick = 0
    start = Animation.bonePosition(b, 'Muzzle')
    Animation.pause(b, true)
end
function OnUpdate(dt)
    tick = tick + 1
    if tick == 10 then
        local p = Animation.bonePosition(b, 'Muzzle')
        assert(p.x==start.x and p.y==start.y and p.z==start.z)
        Animation.pause(b, false)
        Animation.overlay(a, 'FirePulse', {root='Spine', fade=0.05})
    elseif tick == 80 then
        assert(Animation.finished(b) and not Animation.finished(a))
        local p = Animation.bonePosition(b, 'Muzzle')
        assert(math.abs(p.z-start.z)>0.2)
        World.destroy(b)
        assert(Animation.current(a)=='Run')
        print('animation passed')
        Game.quit()
    end
end
""")
