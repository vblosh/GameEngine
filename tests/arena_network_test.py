"""Exercise Arena host and client callbacks with a deterministic Network test double."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


HOST = r"""
local spawn = World.spawn
local bodies, events = {}, {}
local remote = false
local function hex(data)
    return (data:gsub(".", function(byte) return string.format("%02x", byte:byte()) end))
end
Network = {
    mode = function() return "host" end,
    localPlayer = function() return 1 end,
    players = function() return {true, remote, false, false} end,
    sendEvent = function(data) events[#events + 1] = data end,
}
World.spawn = function(spec)
    local id = spawn(spec)
    if spec.name:match("^fighter%-") then bodies[spec.name] = id end
    return id
end
local arena = require("arena")
local elapsed = 0
local function command(flags, yaw, pitch, jump, pulse)
    return string.pack("<BBffI4I4I4I4", 1, flags, yaw, pitch, jump or 0, pulse or 0, 0, 0)
end
return {
    OnStart = function()
        assert(arena.OnNetworkInput and arena.OnSaveSnapshot, "missing Arena host callbacks")
        arena.OnStart()
    end,
    OnUpdate = function(dt)
        elapsed = elapsed + 1
        if elapsed == 1 then
            remote = true
            arena.OnPlayerJoined(2)
        elseif elapsed == 26 then
            -- VANTA runs and fires a pulse while aiming due east.
            arena.OnNetworkInput(2, command(1 | 16 | 32, 0, 0, 0, 1), 1)
        elseif elapsed == 34 then
            assert(Entity.velocity(bodies["fighter-VANTA"]).x > 8, "remote sprint not simulated")
            assert(math.abs(Entity.velocity(bodies["fighter-VANTA"]).y) < 0.01, "remote yaw ignored")
            assert(#events == 1, "remote pulse not published")
            print("SNAPSHOT " .. hex(arena.OnSaveSnapshot()))
            print("EVENT " .. hex(events[1]))
            arena.OnNetworkInput(2, nil, nil)
        elseif elapsed == 35 then
            assert(math.abs(Entity.velocity(bodies["fighter-VANTA"]).x) < 0.01, "stale remote movement persisted")
            arena.OnNetworkInput(2, command(1, 0/0, 0), 2)
            arena.OnNetworkInput(2, command(1, 0, 0) .. "!", 3)
        elseif elapsed == 36 then
            assert(math.abs(Entity.velocity(bodies["fighter-VANTA"]).x) < 0.01, "invalid input changed movement")
            arena.OnNetworkInput(2, command(32, 0, 0, 1, 1), 4)
        elseif elapsed == 37 then
            assert(Entity.velocity(bodies["fighter-VANTA"]).z > 7, "jump serial was not applied")
        elseif elapsed == 43 then
            assert(#events == 2, "joined fighter did not use the human weapon cooldown")
            local wire = require("arena_wire")
            local before = wire.readSnapshot(arena.OnSaveSnapshot()).actors[2]
            remote = false
            arena.OnPlayerLeft(2)
            local after = wire.readSnapshot(arena.OnSaveSnapshot()).actors[2]
            assert(after.flags & wire.human == 0 and after.flags & wire.alive ~= 0, "slot did not return to bot")
            assert(after.cells == before.cells and after.hp == before.hp, "takeover reset the fighter")
            print("Arena host probe passed")
        end
        arena.OnUpdate(dt)
        assert(math.abs(Entity.velocity(bodies["fighter-PILOT"]).x) < 0.01, "host auto-played")
    end,
    OnCollision = arena.OnCollision,
}
"""


CLIENT = r"""
local spawn, play = World.spawn, Audio.play
local fighters, soldiers, sounds, sent = {}, {}, {}, {}
local function unhex(data)
    return (data:gsub("..", function(pair) return string.char(tonumber(pair, 16)) end))
end
Network = {
    mode = function() return "client" end,
    localPlayer = function() return 2 end,
    players = function() return {true, true, false, false} end,
    sendInput = function(data) sent[#sent + 1] = data; return #sent end,
    sendEvent = function() error("client published a gameplay event") end,
}
World.spawn = function(spec)
    local id = spawn(spec)
    if spec.name:match("^fighter%-") then fighters[spec.name] = {id = id, dynamic = spec.dynamic} end
    if spec.name:match("^soldier%-") then soldiers[spec.name] = id end
    return id
end
Audio.play = function(asset, ...)
    sounds[asset] = (sounds[asset] or 0) + 1
    return play(asset, ...)
end
local arena = require("arena")
local wire = require("arena_wire")
local elapsed = 0
local state = wire.readSnapshot(unhex("@SNAPSHOT@"))
local firstAckPosition, remoteStart
local screenshotText = {}
local function close(a, b) return math.abs(a - b) < 0.001 end
UI.text = function(text) screenshotText[text] = true end
Input.down = function(key) return key == "tab" or key == "w" or key == "mouse1" end
Input.pressed = function(key) return key == "r" or key == "enter" end
Game.restart = function() error("client could restart the match") end
return {
    OnStart = function()
        arena.OnStart()
        assert(arena.OnLoadSnapshot and arena.OnNetworkEvent, "missing Arena client callbacks")
        assert(soldiers["soldier-PILOT"] and not soldiers["soldier-VANTA"], "incorrect first-person slot")
        arena.OnLoadSnapshot(unhex("@SNAPSHOT@"), 0)
        arena.OnNetworkEvent(unhex("@EVENT@"))
        assert(fighters["fighter-VANTA"].dynamic, "local movement prediction unavailable")
        assert(not fighters["fighter-PILOT"].dynamic, "remote fighter is dynamic")
        assert(sounds["sounds/pulse.wav"] == 1, "confirmed first-person shot was not played")
        arena.OnNetworkEvent(unhex("@EVENT@") .. "!")
        assert(sounds["sounds/pulse.wav"] == 1, "invalid event played")
        arena.OnLoadSnapshot(unhex("@SNAPSHOT@"):sub(1, -2), 0)
    end,
    OnUpdate = function(dt)
        elapsed = elapsed + 1
        local localId = fighters["fighter-VANTA"].id
        local remoteId = fighters["fighter-PILOT"].id
        if elapsed == 2 then
            local current = Entity.position(localId)
            firstAckPosition = current.x - 0.125
            state.now = state.now + 0.05
            state.actors[2].position.x = firstAckPosition
            state.actors[2].velocity = Entity.velocity(localId)
            remoteStart = Entity.position(remoteId).x
            state.actors[1].position.x = remoteStart + 0.3
            arena.OnLoadSnapshot(wire.packSnapshot(state), 1)
            assert(close(Entity.position(localId).x, firstAckPosition), "prediction did not reconcile to acknowledged input")
            assert(close(Entity.position(remoteId).x, remoteStart), "remote fighter snapped")
        elseif elapsed == 3 then
            local pending = Entity.position(localId).x - firstAckPosition
            state.now = state.now + 0.05
            state.actors[2].position.x = firstAckPosition - 0.125
            arena.OnLoadSnapshot(wire.packSnapshot(state), 1)
            assert(close(Entity.position(localId).x, state.actors[2].position.x + pending),
                "reconciliation discarded movement newer than the acknowledgement")
        end
        arena.OnUpdate(dt)
        if elapsed == 2 then
            assert(#sent == 2, "client did not submit per-tick controls")
            assert(Entity.velocity(localId).x > 6, "local movement was not predicted")
            assert(Entity.position(remoteId).x > remoteStart and Entity.position(remoteId).x < remoteStart + 0.3,
                "remote fighter did not interpolate")
        elseif elapsed == 4 then
            assert(sounds["sounds/pulse.wav"] == 1, "client fired without confirmation")
            arena.OnDraw()
            assert(screenshotText["47"], "expected authoritative ammo in HUD")
            assert(screenshotText["LOCAL"] and screenshotText["HUMAN"] and screenshotText["BOT"], "missing slot labels")
            local fallen, survivor = state.actors[1], state.actors[3]
            fallen.hp, fallen.deaths, fallen.flags = 0, 1, wire.corpse | wire.human
            fallen.position.z = 3
            state.now = state.now + 0.05
            arena.OnLoadSnapshot(wire.packSnapshot(state), 3)
            assert(Animation.current(soldiers["soldier-PILOT"]) == "Death")
            fallen.position.z = 2.7
            state.now, state.winner = state.now + 0.05, 3
            survivor.velocity.z = -4
            survivor.flags = wire.alive
            arena.OnLoadSnapshot(wire.packSnapshot(state), 3)
            arena.OnUpdate(dt)
            assert(close(Entity.position(soldiers["soldier-PILOT"]).z, 1.8),
                "remote death animation ignored the falling body")
            assert(Animation.current(soldiers["soldier-KESTREL"]) == "Idle",
                "remote survivor still moving after victory")
            print("Arena client probe passed")
        end
    end,
    OnCollision = arena.OnCollision,
}
"""


def run(exe, game, probe, frames, marker):
    (game / "probe.lua").write_text(probe, encoding="utf-8")
    match = subprocess.run(
        [exe, "--game", game, "--headless", "--frames", str(frames), "--seed", "42"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8",
        errors="replace", timeout=60, check=False,
    )
    assert match.returncode == 0, match.stdout
    assert marker in match.stdout, match.stdout
    return match.stdout


def encoded(output, key):
    return next(line.split()[-1] for line in output.splitlines() if key + " " in line)


exe = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parents[1] / "games" / "Arena"
with tempfile.TemporaryDirectory(prefix="Arena network ") as folder:
    game = Path(folder) / "Arena"
    shutil.copytree(source, game)
    manifest_path = game / "game.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    manifest["script"] = "probe.lua"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    host = run(exe, game, HOST, 43, "Arena host probe passed")
    client = CLIENT.replace("@SNAPSHOT@", encoded(host, "SNAPSHOT")).replace("@EVENT@", encoded(host, "EVENT"))
    print("\n".join(line for line in host.splitlines() if not line.startswith(("SNAPSHOT ", "EVENT "))))
    print(run(exe, game, client, 4, "Arena client probe passed").strip())
