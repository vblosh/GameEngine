"""Run a four-player Arena match in separate processes over loopback UDP."""

from contextlib import ExitStack
import heapq
import itertools
import json
from pathlib import Path
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time


LOOPBACK = "127.0.0.1"
SOURCE = Path(__file__).resolve().parents[1] / "games" / "Arena"

PROBE = """
local arena = require("arena")
local codec = require("arena_wire")
local spawn, drawText = World.spawn, UI.text
local noted = {}
local function note(message)
    if not noted[message] then
        noted[message] = true
        Game.log("PROBE " .. message)
    end
end

World.spawn = function(spec)
    local id = spawn(spec)
    if spec.name == "arc-orb" or spec.name == "pulse-trace" then
        note(spec.name)
    end
    return id
end

UI.text = function(text, ...)
    if text == "ROOK WINS" then note(text) end
    return drawText(text, ...)
end

local function inspect(data)
    local state = assert(codec.readSnapshot(data), "invalid Arena snapshot")
    local humans = 0
    for _, actor in ipairs(state.actors) do
        if actor.flags & 2 ~= 0 then humans = humans + 1 end
    end
    if humans == 4 then note("four active humans") end
    local rook = state.actors[4]
    local human = rook.flags & 2 ~= 0
    if human then
        note("slot 4 human")
        if state.winner == 0 and rook.score == 0 then note("slot 4 score reset") end
        if rook.position.x < 21.5 and rook.position.x > 10 then
            note("slot 4 moved")
        end
    elseif noted["slot 4 human"] then
        note("slot 4 bot restored")
    else
        note("slot 4 bot")
    end
    if state.winner == 4 and rook.score == 1 then
        note("slot 4 won with one frag")
    end
end

local start, save, load, draw = arena.OnStart, arena.OnSaveSnapshot, arena.OnLoadSnapshot, arena.OnDraw
arena.OnStart = function()
    start()
    Game.log("PROBE Arena started slot=" .. Network.localPlayer())
end
arena.OnSaveSnapshot = function(...)
    local data = save(...)
    if data then inspect(data) end
    return data
end
arena.OnLoadSnapshot = function(data, ...)
    load(data, ...)
    inspect(data)
end
arena.OnDraw = function()
    draw()
    if Network.localPlayer() == 2 then
        local body = World.find("fighter-ROOK")
        if body and body ~= 0 and Entity.position(body).x < 21.5 then
            note("slot 4 replica moved")
        end
    end
end
return arena
"""


class Engine:
    def __init__(self, exe, game, *options, frames):
        self.command = [exe, "--game", game, "--headless", "--frames", str(frames), *options]
        self.process = subprocess.Popen(
            self.command, cwd=game.parent, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace",
        )
        self.lines = []
        self.changed = threading.Condition()
        self.closed = False
        self.reader = threading.Thread(target=self.read_output, daemon=True)
        self.reader.start()

    def read_output(self):
        for line in self.process.stdout:
            with self.changed:
                self.lines.append(line.rstrip())
                self.changed.notify_all()
        with self.changed:
            self.closed = True
            self.changed.notify_all()

    def wait_for(self, marker, *, after=0, timeout=9):
        def match():
            return next((i + 1 for i in range(after, len(self.lines)) if marker in self.lines[i]), 0)

        with self.changed:
            self.changed.wait_for(lambda: match() or self.closed, timeout=timeout)
            if result := match():
                return result
            raise AssertionError(f"Missing {marker!r} in {self.command!r}\n{self.output}")

    @property
    def output(self):
        return "\n".join(self.lines)

    def finish(self, code, timeout=9):
        try:
            actual = self.process.wait(timeout=timeout)
        except subprocess.TimeoutExpired as error:
            raise AssertionError(f"Process did not exit: {self.command!r}\n{self.output}") from error
        self.reader.join(timeout=2)
        assert actual == code, f"Expected exit {code}, got {actual}: {self.command!r}\n{self.output}"

    def stop(self):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait(timeout=5)
        self.reader.join(timeout=2)
        self.process.stdout.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.stop()


class UdpRelay:
    """Drop the first and every fifth datagram in each direction and vary delay."""

    def __init__(self, host_port):
        self.host = (LOOPBACK, host_port)
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind((LOOPBACK, 0))
        self.port = self.socket.getsockname()[1]
        self.stopped = threading.Event()
        self.received = [0, 0]
        self.dropped = [0, 0]
        self.error = None
        self.worker = threading.Thread(target=self.relay, daemon=True)

    def relay(self):
        pending = []
        client = None
        order = itertools.count()
        delays = (0.004, 0.040, 0.008, 0.024)
        try:
            while not self.stopped.is_set():
                ready, _, _ = select.select([self.socket], [], [], 0.005)
                if ready:
                    packet, source = self.socket.recvfrom(65535)
                    to_host = source != self.host
                    if to_host:
                        client = source
                    target = self.host if to_host else client
                    index = int(to_host)
                    self.received[index] += 1
                    count = self.received[index]
                    if count == 1 or count % 5 == 0:
                        self.dropped[index] += 1
                    elif target is not None:
                        due = time.monotonic() + delays[count % len(delays)]
                        heapq.heappush(pending, (due, next(order), packet, target))
                now = time.monotonic()
                while pending and pending[0][0] <= now:
                    _, _, packet, target = heapq.heappop(pending)
                    self.socket.sendto(packet, target)
        except OSError as error:
            self.error = error

    def __enter__(self):
        self.worker.start()
        return self

    def cut_link(self):
        self.stopped.set()
        self.worker.join(timeout=2)

    def __exit__(self, *_):
        self.cut_link()
        self.socket.close()
        if self.error is not None:
            raise self.error


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind((LOOPBACK, 0))
        return probe.getsockname()[1]


def fixture(folder):
    game = folder / "Arena"
    shutil.copytree(SOURCE, game)
    manifest_path = game / "game.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    manifest["script"] = "probe.lua"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    (game / "probe.lua").write_text(PROBE, encoding="utf-8")

    # Keep combat repeatable while exercising the shipped rules, replication and HUD.
    floor = {"name": "floor", "position": [0, 0, -0.5], "size": [120, 140, 1]}
    entities = [floor]
    for i, (x, y) in enumerate([(-23, 0), (0, 54), (0, -54), (23, 0), (42, 40), (-42, -40)], 1):
        entities.append({"name": f"spawn-{i}", "position": [x, y, 0.94], "solid": False, "visible": False})
    for i, name in enumerate(("health-1", "health-2", "ammo-1", "ammo-2")):
        entities.append({"name": name, "position": [i * 3, 60, 0.9], "solid": False, "trigger": True})
    (game / manifest["scene"]).write_text(json.dumps({"entities": entities}), encoding="utf-8")

    rules_path = game / "arena.lua"
    rules = rules_path.read_text(encoding="utf-8")
    for before, after in (
        ("fragLimit = 8", "fragLimit = 1"),
        ("pulseDamage = 26", "pulseDamage = 110"),
        ("botPursuitSpeed = 6.3", "botPursuitSpeed = 0.05"),
    ):
        assert before in rules, f"Fixture could not find Arena rule {before}"
        rules = rules.replace(before, after, 1)
    rules_path.write_text(rules, encoding="utf-8")

    mismatch = folder / "Different map"
    shutil.copytree(game, mismatch)
    with (mismatch / manifest["scene"]).open("a", encoding="utf-8") as file:
        file.write("\n")
    return game, mismatch


def replay(folder, name, *events):
    path = folder / f"{name}.json"
    path.write_text(json.dumps(events), encoding="utf-8")
    return path


def test(exe, folder):
    game, mismatch = fixture(folder)
    restart = replay(folder, "host", {"frame": 450, "press": "r"}, {"frame": 451, "release": "r"})
    actions = replay(
        folder, "remote",
        {"frame": 24, "press": "r"}, {"frame": 25, "release": "r"},
        {"frame": 45, "press": "w"}, {"frame": 78, "release": "w"},
        {"frame": 101, "press": "mouse2"}, {"frame": 115, "release": "mouse2"},
        {"frame": 151, "press": "mouse1"}, {"frame": 280, "release": "mouse1"},
    )
    port = free_port()
    address = f"{LOOPBACK}:{port}"
    with ExitStack() as stack:
        def engine(game_path, *args, frames=1800):
            return stack.enter_context(Engine(exe, game_path, *args, frames=frames))

        host = engine(game, "--host", "--port", str(port), "--input", restart, frames=1100)
        host.wait_for(f"NET_HOST port={port}")
        host.wait_for("PROBE Arena started slot=1")
        host.wait_for("PROBE slot 4 bot")

        wrong_map = engine(mismatch, "--join", address)
        wrong_map.wait_for("Game content does not match")
        wrong_map.finish(2)
        assert "NET_CONNECTED" not in wrong_map.output, wrong_map.output

        observer = engine(game, "--join", address)
        observer.wait_for("NET_CONNECTED slot=2")
        observer.wait_for("ARENA_SNAPSHOT local=2")
        slot3 = engine(game, "--join", address, frames=650)
        slot3.wait_for("NET_CONNECTED slot=3")
        slot3.wait_for("ARENA_SNAPSHOT local=3")

        relay = stack.enter_context(UdpRelay(port))
        remote = engine(game, "--join", f"{LOOPBACK}:{relay.port}", "--input", actions)
        remote.wait_for("NET_CONNECTED slot=4")
        remote.wait_for("ARENA_SNAPSHOT local=4")
        host.wait_for("ARENA_PLAYER_JOIN slot=4")
        host.wait_for("PROBE slot 4 human")
        observer.wait_for("PROBE four active humans")

        fifth = engine(game, "--join", address)
        fifth.wait_for("Session is full")
        fifth.finish(2)
        assert "NET_CONNECTED" not in fifth.output, fifth.output

        host.wait_for("PROBE slot 4 moved")
        observer.wait_for("PROBE slot 4 moved")
        observer.wait_for("PROBE slot 4 replica moved")
        host.wait_for("PROBE arc-orb")
        observer.wait_for("PROBE arc-orb")
        match = host.wait_for("MATCH_COMPLETE winner=ROOK frags=1")
        for peer in (observer, slot3, remote):
            peer.wait_for("PROBE slot 4 won with one frag")
            peer.wait_for("PROBE ROOK WINS")
        observer.wait_for("PROBE pulse-trace")
        assert all(count >= 5 for count in relay.dropped), relay.dropped

        # The client's earlier restart key must leave the match active.
        host_restart = host.wait_for("NET_RESTART", after=match)
        for number, peer in enumerate((observer, slot3, remote), 2):
            first = peer.wait_for(f"ARENA_SNAPSHOT local={number}")
            restarted = peer.wait_for("NET_RESTART", after=first)
            peer.wait_for(f"ARENA_SNAPSHOT local={number}", after=restarted)
            peer.wait_for("PROBE slot 4 score reset", after=restarted)
            peer.wait_for("PROBE four active humans", after=restarted)

        # Abrupt loss of slot 4 exercises timeout and bot takeover.
        relay.cut_link()
        remote.stop()

        # Slot 3 exits gracefully and must be released before its peer timeout.
        slot3.finish(0)
        host.wait_for("NET_LEAVE slot=3", after=host_restart, timeout=2)
        host.wait_for("NET_LEAVE slot=4", after=host_restart)
        host.wait_for("ARENA_PLAYER_LEAVE slot=4", after=host_restart)
        observer.wait_for("PROBE slot 4 bot restored", after=observer.wait_for("NET_RESTART"))

        # Both vacant slots can be claimed again.
        replacement3 = engine(game, "--join", address)
        replacement3.wait_for("NET_CONNECTED slot=3")
        replacement3.wait_for("ARENA_SNAPSHOT local=3")
        replacement4 = engine(game, "--join", address)
        replacement4.wait_for("NET_CONNECTED slot=4")
        replacement4.wait_for("ARENA_SNAPSHOT local=4")

        host.finish(0)
        assert host.output.count("NET_RESTART") == 1, host.output
        for peer in (observer, replacement3, replacement4):
            peer.wait_for("NET_DISCONNECTED Host ended the session", timeout=3)
            peer.finish(2)
        print("Four-player Arena passed gameplay, packet loss, restart, disconnect, rejoin and rejection checks.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="Arena multiplayer ") as directory:
        test(Path(sys.argv[1]).resolve(), Path(directory))
