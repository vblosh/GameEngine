"""Verify that Arena's animated bot visuals leave the seeded match unchanged."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


PROBE = """
local arena = require("arena")
local spawn, destroy = World.spawn, World.destroy
local setVisible = Entity.setVisible
local visuals, bodies, deaths = {}, {}, {}
local clips, overlays = {}, {}
local muzzleQueries, muzzleFlashes, deathRespawns = 0, 0, 0
local muzzlePosition
local function close(a, b)
    return math.abs(a.x - b.x) < 0.0001 and math.abs(a.y - b.y) < 0.0001
        and math.abs(a.z - b.z) < 0.0001
end
World.spawn = function(spec)
    local id = spawn(spec)
    if spec.mesh == "models/soldier.glb" then
        assert(spec.solid == false and not spec.dynamic, "visual affects physics")
        assert(spec.color and spec.size[1] == 1 and spec.size[2] == 1 and spec.size[3] == 1)
        local fighter = spec.name:match("^soldier%-(.+)$")
        assert(fighter and fighter ~= "PILOT", "unexpected third-person visual")
        visuals[id] = fighter
    elseif spec.name:match("^fighter%-[A-Z]+$") then
        local fighter = spec.name:sub(9)
        assert(spec.solid and spec.dynamic and spec.visible == false and not spec.mesh)
        assert(spec.size[1] == 0.72 and spec.size[2] == 0.72 and spec.size[3] == 1.80)
        bodies[id] = fighter
        if fighter ~= "PILOT" and deaths[fighter] then
            local death = deaths[fighter]
            assert(death.played and death.hidden and death.hidden < Game.time(), "missing visible death")
            assert(math.abs(Game.time() - death.time - 1.65) < 0.018, "respawn timing changed")
            deaths[fighter] = nil
            deathRespawns = deathRespawns + 1
        end
    elseif spec.name == "bot-muzzle-flash" then
        assert(muzzlePosition and close(spec.position, muzzlePosition), "flash missed Muzzle")
        muzzleFlashes = muzzleFlashes + 1
        muzzlePosition = nil
    end
    return id
end
World.destroy = function(id)
    if bodies[id] then
        deaths[bodies[id]] = {time = Game.time()}
        bodies[id] = nil
    end
    destroy(id)
end
Entity.setVisible = function(id, visible)
    local death = deaths[visuals[id]]
    if death and not visible then death.hidden = Game.time() end
    setVisible(id, visible)
end
if Animation then
    local play, overlay, bonePosition = Animation.play, Animation.overlay, Animation.bonePosition
    Animation.play = function(id, clip, options)
        assert(visuals[id], "animation must target the visual")
        if clip == "Death" then
            assert(not options.loop and deaths[visuals[id]], "death must play once after body removal")
            deaths[visuals[id]].played = true
        end
        clips[clip] = (clips[clip] or 0) + 1
        return play(id, clip, options)
    end
    Animation.overlay = function(id, clip, options)
        assert(visuals[id] and options.root == "Spine", "overlay must be limited to the upper body")
        overlays[clip] = (overlays[clip] or 0) + 1
        return overlay(id, clip, options)
    end
    Animation.bonePosition = function(id, bone)
        local position = bonePosition(id, bone)
        if bone == "Muzzle" then
            assert(visuals[id])
            muzzleQueries = muzzleQueries + 1
            muzzlePosition = position
        end
        return position
    end
end
return {
    OnStart = function()
        arena.OnStart()
        local count = 0
        for _ in pairs(visuals) do count = count + 1 end
        assert(count == 3, "expected three animated soldier visuals, got " .. count)
    end,
    OnUpdate = arena.OnUpdate,
    OnCollision = arena.OnCollision,
    OnDraw = arena.OnDraw,
    OnStop = function()
        arena.OnStop()
        for _, name in ipairs({"Idle", "Run", "Left", "Right", "Jump", "Fall", "Land", "Death"}) do
            assert(clips[name], "missing base animation " .. name)
        end
        for _, name in ipairs({"FirePulse", "FireOrb", "Hit"}) do
            assert(overlays[name], "missing overlay " .. name)
        end
        assert(deathRespawns > 0 and muzzleFlashes == muzzleQueries and muzzleFlashes > 0)
        print("Arena animation probe passed")
    end,
}
"""

BASELINE = (
    "MATCH_COMPLETE winner=PILOT frags=8 kills=16 respawns=14 pulse=60 orb=26 "
    "hits=63 pickups=3 seconds=23.67"
)

exe = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parents[1] / "games" / "Arena"
with tempfile.TemporaryDirectory(prefix="Arena animation ") as folder:
    game = Path(folder) / "Arena"
    shutil.copytree(source, game)
    manifest_path = game / "game.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    manifest["script"] = "probe.lua"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    (game / "probe.lua").write_text(PROBE, encoding="utf-8")

    match = subprocess.run(
        [exe, "--game", game, "--headless", "--frames", "1420", "--seed", "42"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8",
        errors="replace", timeout=60, check=False,
    )
    assert match.returncode == 0, match.stdout
    assert BASELINE in match.stdout, match.stdout
    assert "Finished Relay Arena after 1420 ticks" in match.stdout, match.stdout
    assert "Arena animation probe passed" in match.stdout, match.stdout
    print(match.stdout.strip())
