"""A Lua callback leaving a session must invalidate the rest of the polled batch."""
from pathlib import Path
import json
import socket
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="Network lifecycle ") as folder:
    root = Path(folder)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    (root / "game.json").write_text(json.dumps(dict(name="Events", multiplayer=True,
        scene="level.json", script="main.lua")))
    (root / "level.json").write_text('{"entities":[]}')
    (root / "main.lua").write_text("""
function OnPlayerJoined(slot)
    for i=1,10 do Network.sendEvent(tostring(i)) end
end
function OnNetworkEvent(data)
    assert(Network.mode() == 'client', 'Old event dispatched after leave')
    assert(data == '1')
    Network.leave()
    Game.log('left on first event')
    Game.quit()
end
""")
    args = [exe, "--game", root, "--frames", "240", "--headless"]
    with subprocess.Popen([*args, "--host", "--port", str(port)], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True) as host:
        try:
            assert "NET_HOST" in host.stdout.readline()
            client = subprocess.run([*args, "--join", f"127.0.0.1:{port}"], capture_output=True,
                                    text=True, timeout=9)
            assert client.returncode == 0 and "left on first event" in client.stdout, (client.stdout, client.stderr)
        finally:
            host.terminate()
