"""Black-box player checks. Game data and the executable live in a clean, unrelated folder."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()
if not exe.is_file():
    raise SystemExit(f"missing standalone player: {exe}")

with tempfile.TemporaryDirectory(prefix="Game Player ") as folder:
    root = Path(folder)
    game = root / "Grünes Spiel"
    game.mkdir()
    player = game / "GameEngine.exe"
    shutil.copyfile(exe, player)

    def invoke(*args, expected=0):
        proc = subprocess.run([player, *args], cwd=root, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=30)
        log = proc.stdout.decode("utf-8", errors="replace")
        if proc.returncode != expected:
            raise AssertionError((args, proc.returncode, log))
        return log

    assert "--game" in invoke("--help")
    assert "game.json" in invoke("--headless", "--frames", "2", expected=2)
    manifest = dict(name="Test", width=640, height=480, scene="start.json", script="main.lua")
    (game / "game.json").write_text(json.dumps(manifest), encoding="utf-8")
    (game / "start.json").write_text('{"entities":[{"name":"first"}]}')
    (game / "next.json").write_text('{"entities":[{"name":"second"}]}')
    (game / "main.lua").write_text("""
local ticks=0
function OnStart()
    assert(Game.headless())
    print('start')
end
function OnUpdate(dt)
    assert(math.abs(dt-1/60)<0.00001)
    ticks=ticks+1
    if World.find('first') then
        if ticks==1 then assert(Input.pressed('space') and Input.down('space')) end
        if ticks==2 then
            assert(not Input.pressed('space') and Input.down('space'))
            Game.changeScene('next.json')
        end
    else
        assert(World.find('second'))
        if ticks==1 then assert(not Input.down('space')) end
        if ticks==2 then print('transition ok') Game.quit() end
    end
end
function OnStop() print('stop') end
""")
    (root / "events.json").write_text('[{"frame":0,"press":"space"},{"frame":2,"release":"space"}]')
    log = invoke("--headless", "--frames", "6", "--input", "events.json")
    assert log.count("start") == 2 and log.count("stop") == 2 and "transition ok" in log, log

    (game / "main.lua").write_text("function OnUpdate(dt) Game.restart() end\nfunction OnStart() print('fresh') end")
    log = invoke("--game", game.name, "--headless", "--frames", "3")
    assert log.count("fresh") == 3, log
    (game / "main.lua").write_text("function OnUpdate(dt) error('bad update') end")
    log = invoke("--headless", "--frames", "1", expected=2)
    assert "bad update" in log and "main.lua:1" in log and "stack traceback" in log, log
    (game / "main.lua").write_text("function OnUpdate(dt) Game.quit() end")
    invoke("--frames", "0", expected=2)
    invoke("--unknown", expected=2)
    invoke("--headless", "--frames", "1")
    (game / "game.json").write_text("{")
    assert "game.json" in invoke("--headless", "--frames", "1", expected=2)
print("Standalone executable, input, Lua lifecycle, game folder and diagnostics passed.")
