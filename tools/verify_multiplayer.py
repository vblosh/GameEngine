"""Verify an installed or extracted player from an unrelated working directory."""
import argparse
import json
from pathlib import Path
import socket
import subprocess
import tempfile


def check(exe, output, windows):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="Relay verification ") as temp:
        cwd = Path(temp)
        replay = cwd / "scoreboard.json"
        replay.write_text(json.dumps([{"frame": 5, "press": "tab"}]))

        def launch(name, frames, *args):
            cmd = [exe, *args, "--frames", str(frames), "--input", replay]
            if not windows:
                cmd.extend(["--capture", output / (name + ".bmp")])
            return subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, errors="replace")

        with launch("host", 300, "--host", "--port", str(port)) as host:
            try:
                ready = host.stdout.readline()
                assert "NET_HOST" in ready, ready
                with launch("client", 120, "--join", f"127.0.0.1:{port}") as client:
                    try:
                        joined = client.communicate(timeout=20)[0]
                    finally:
                        if client.poll() is None:
                            client.kill()
                    assert client.returncode == 0 and "ARENA_SNAPSHOT local=2" in joined, joined
                hosted = ready + host.communicate(timeout=20)[0]
                assert host.returncode == 0 and "NET_JOIN slot=2" in hosted and "NET_LEAVE slot=2" in hosted, hosted
                print(hosted, joined, sep="")
                if not windows:
                    for name in ("host", "client"):
                        bmp = (output / (name + ".bmp")).read_bytes()
                        assert bmp.startswith(b"BM") and len(set(bmp[54::263])) > 25
            finally:
                if host.poll() is None:
                    host.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--windows", action="store_true", help="open two real windows instead of capturing offscreen")
    parser.add_argument("--output", type=Path, default=Path("out/network"))
    args = parser.parse_args()
    check(args.exe.resolve(), args.output.resolve(), args.windows)
