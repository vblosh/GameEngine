"""Play an unsaved scene without changing either scene file on disk."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve(strict=True)

with tempfile.TemporaryDirectory(prefix="Game Preview ") as folder:
    root = Path(folder)
    game = root / "Grünes Spiel"
    game.mkdir()
    (game / "game.json").write_text(json.dumps({
        "name": "Preview test", "multiplayer": True, "scene": "start.json", "script": "main.lua",
    }), encoding="utf-8")
    start = game / "start.json"
    start.write_text('{"entities":[{"name":"saved"}]}', encoding="utf-8")
    (game / "main.lua").write_text("""
        function OnStart()
            local joined, joinError = pcall(Network.join, "127.0.0.1", 49199)
            assert(not joined and joinError:find("disabled") and Network.mode() == 'offline',
                   "preview join entered " .. Network.mode())
            local hosted, hostError = pcall(Network.host, 49199)
            assert(not hosted and hostError:find("disabled") and Network.mode() == 'offline',
                   "preview host entered " .. Network.mode())
            local preview = World.find('unsaved scène')
            local saved = World.find('saved')
            assert((preview and not saved) or (saved and not preview))
            print(preview and 'preview started' or 'saved started')
        end
        function OnUpdate(dt)
            if World.find('unsaved scène') then
                if Input.pressed('space') then
                    Game.changeScene('start.json')
                else
                    Game.restart()
                end
            else
                Game.restart()
            end
        end
    """, encoding="utf-8")
    recording = root / "input.json"
    recording.write_text('[{"frame":1,"press":"space"}]', encoding="utf-8")

    def invoke(payload, expected=0):
        run = subprocess.run(
            [exe, "--game", game, "--preview-stdin", "--headless", "--frames", "4",
             "--input", recording], cwd=root, input=payload, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, timeout=30,
        )
        log = run.stdout.decode("utf-8", errors="replace")
        assert run.returncode == expected, (run.returncode, log)
        return log

    payload = json.dumps({
        "entities": [{"name": "unsaved scène"}], "padding": "x" * (256 * 1024),
    }, ensure_ascii=False).encode("utf-8")
    log = invoke(payload)
    assert log.count("preview started") == 2 and log.count("saved started") == 2, log
    assert start.read_text(encoding="utf-8") == '{"entities":[{"name":"saved"}]}'
    assert "scene root must be an object" in invoke(b"[]", expected=2)
    assert "entity size components must be positive" in invoke(
        b'{"entities":[{"size":[0,1,1]}]}', expected=2,
    )
    assert "preview scene" in invoke(b"", expected=2)
    start.unlink()
    (game / "main.lua").write_text("function OnStart() assert(World.find('unsaved scène')) Game.quit() end",
                                   encoding="utf-8")
    invoke(payload)

print("Unsaved preview, restart, scene transition, and validation passed.")
