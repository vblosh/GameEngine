"""Check multiplayer CLI validation and offline compatibility before opening windows."""
from pathlib import Path
import subprocess
import sys

exe = Path(sys.argv[1]).resolve()
games = Path(__file__).resolve().parents[1] / "games"

def run(*args, expected=2):
    result = subprocess.run([exe, "--game", games / "Arena", *args],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
    assert result.returncode == expected, (args, result.stdout)
    return result.stdout.decode(errors="replace")

help_text = run("--help", expected=0)
assert all(flag in help_text for flag in ("--offline", "--join", "--host", "--port")), help_text
for args in (("--offline", "--host"), ("--host", "--join", "127.0.0.1"),
             ("--join", "192.168.8.1:7777", "--port", "7788")):
    assert "conflict" in run(*args), args
for port in ("0", "65536", "abc", "-1", "99x"):
    assert "port" in run("--host", "--port", port)
for endpoint in ("", "localhost", "300.1.1.1", "1.1.1", "127.0.0.1:", "127.0.0.1:0"):
    assert "address" in run("--join", endpoint) or "port" in run("--join", endpoint)
assert "multiplayer" in run("--game", games / "Sandbox", "--host")
assert "after 2 ticks" in run("--offline", "--headless", "--frames", "2", expected=0)

for mode in (("--host",), ("--join", "127.0.0.1")):
    assert "conflict" in run("--preview-stdin", *mode), mode
