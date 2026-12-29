"""Use real sockets with the graphical loop and a scripted renderer."""
from pathlib import Path
import json
import socket
import subprocess
import sys
import tempfile
import unittest

exe = Path(sys.argv.pop(1)).resolve()


class SessionTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "scene.json").write_text('{"entities":[]}')
        (self.root / "game.lua").write_text("""
function OnUpdate()
    if Input.down("mouse1") or Input.pressed("mouse1") then Game.log("shot") end
end
function OnDraw()
    if Input.down("mouse1") then Game.log("held during draw") end
end
""")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind(("127.0.0.1", 0))
            self.port = sock.getsockname()[1]

    def game(self, name, menu=True):
        data = dict(name=name, multiplayer=True, scene="scene.json", script="game.lua")
        if menu:
            data["menu"] = True
        (self.root / "game.json").write_text(json.dumps(data))
        return [exe, "--game", self.root]

    def test_editor_preview_skips_multiplayer_menu(self):
        args = self.game("Preview")
        (self.root / "game.lua").write_text("""
function OnStart()
    assert(World.find("unsaved"))
    Game.log("editor scene loaded")
    Game.quit()
end
""")
        result = subprocess.run([*args, "--preview-stdin"], input='{"entities":[{"name":"unsaved"}]}',
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("editor scene loaded", result.stdout)
        self.assertNotIn("main visible", result.stdout)

    def test_resume(self):
        result = subprocess.run([*self.game("Resume"), "--host", "--port", str(self.port),
                                 "--frames", "20"], capture_output=True, text=True, timeout=4, check=True)
        self.assertIn("resume visible", result.stdout)
        self.assertEqual(result.stdout.count("shot"), 1, result.stdout)
        self.assertNotIn("held during draw", result.stdout)

    def test_disconnect(self):
        args = self.game("Host")
        with subprocess.Popen([*args, "--host", "--port", str(self.port), "--headless", "--frames", "60"],
                              stdout=subprocess.PIPE, text=True) as host:
            self.assertIn("NET_HOST", host.stdout.readline())
            result = subprocess.run([*args, "--join", f"127.0.0.1:{self.port}", "--frames", "240"],
                                    capture_output=True, text=True, timeout=4)
            self.assertEqual(result.returncode, 2)
            self.assertIn("NET_CONNECTED", result.stdout)
            self.assertIn("Host ended the session", result.stdout)
            self.assertNotIn("main visible", result.stdout)

    def test_rejection(self):
        with subprocess.Popen([*self.game("Host"), "--host", "--port", str(self.port), "--headless",
                               "--frames", "360"], stdout=subprocess.PIPE, text=True) as host:
            try:
                self.assertIn("NET_HOST", host.stdout.readline())
                result = subprocess.run([*self.game("Different"), "--join", f"127.0.0.1:{self.port}",
                                         "--frames", "5"], capture_output=True, text=True, timeout=3)
                self.assertEqual(result.returncode, 2)
                self.assertIn("Game content does not match", result.stdout)
                self.assertNotIn("main visible", result.stdout)
            finally:
                host.terminate()

    def test_opt_out(self):
        result = subprocess.run([*self.game("Custom", False), "--join", f"127.0.0.1:{self.port}",
                                 "--frames", "3"], capture_output=True, text=True, timeout=8)
        self.assertEqual(result.returncode, 2)
        self.assertIn("timed out", result.stdout)
        self.assertNotIn("connecting visible", result.stdout)


if __name__ == "__main__":
    unittest.main()
