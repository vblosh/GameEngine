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
local setVisible, setRotation = Entity.setVisible, Entity.setRotation
local visuals, visualByFighter, bodies, deaths = {}, {}, {}, {}
local clips, overlays = {}, {}
local muzzleQueries, muzzleFlashes, muzzleTraces, deathRespawns = 0, 0, 0, 0
local tints = {VANTA = {1, 0.65, 0.28}, KESTREL = {0.66, 0.63, 1}, ROOK = {1, 0.40, 0.52}}
local muzzlePosition, firingClip, pulseOrigin, pulseTrace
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
        assert(tints[fighter] and not visualByFighter[fighter], "unexpected third-person visual")
        for i = 1, 3 do assert(spec.color[i] == tints[fighter][i], "incorrect fighter tint") end
        visuals[id] = fighter
        visualByFighter[fighter] = id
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
        pulseOrigin = firingClip == "FirePulse" and muzzlePosition or nil
        muzzleFlashes = muzzleFlashes + 1
        muzzlePosition = nil
    elseif spec.name == "pulse-trace" and pulseOrigin then
        pulseTrace = {id = id, center = spec.position, half = spec.size[1] / 2}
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
    if death and not visible then
        assert(Game.time() - death.time > 1, "death animation was hidden early")
        death.hidden = Game.time()
    end
    setVisible(id, visible)
end
Entity.setRotation = function(id, rotation)
    if pulseTrace and pulseTrace.id == id then
        local pitch, yaw = math.rad(rotation.x), math.rad(rotation.y)
        local center, half = pulseTrace.center, pulseTrace.half
        local start = {
            x = center.x - math.cos(pitch) * math.cos(yaw) * half,
            y = center.y - math.cos(pitch) * math.sin(yaw) * half,
            z = center.z - math.sin(pitch) * half,
        }
        assert(close(start, pulseOrigin), "pulse trace missed Muzzle")
        pulseTrace, pulseOrigin = nil, nil
        muzzleTraces = muzzleTraces + 1
    end
    setRotation(id, rotation)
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
        if clip == "FirePulse" or clip == "FireOrb" then firingClip = clip end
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
    OnUpdate = function(dt)
        pulseOrigin = nil
        arena.OnUpdate(dt)
    end,
    OnCollision = arena.OnCollision,
    OnDraw = function()
        arena.OnDraw()
        for body, fighter in pairs(bodies) do
            local id = visualByFighter[fighter]
            if id then
                local center = Entity.position(body)
                center.z = center.z - 0.9
                assert(close(center, Entity.position(id)), "rendered bot feet moved away from its body")
            end
        end
    end,
    OnStop = function()
        arena.OnStop()
        local expected = {
            "Idle", "Run", "Left", "Right", "Backward", "ForwardLeft", "ForwardRight",
            "BackwardLeft", "BackwardRight", "Jump", "Fall", "Land", "Death",
        }
        for _, name in ipairs(expected) do
            assert(clips[name], "missing base animation " .. name)
        end
        for _, name in ipairs({"FirePulse", "FireOrb", "Hit"}) do
            assert(overlays[name], "missing overlay " .. name)
        end
        assert(deathRespawns > 0 and muzzleFlashes == muzzleQueries and muzzleTraces > 0)
        local survivors = 0
        for _, name in pairs(bodies) do
            local visual = visualByFighter[name]
            if visual then
                survivors = survivors + 1
                assert(Animation.current(visual) == "Idle", name .. " still moving after victory")
            end
        end
        assert(survivors > 0, "match ended without a surviving bot to check")
        print("Arena animation probe passed")
    end,
}
"""

BASELINE = (
    "MATCH_COMPLETE winner=PILOT frags=8 kills=16 respawns=14 pulse=60 orb=26 "
    "hits=63 pickups=3 seconds=23.67"
)

CORPSE_PROBE = """
local arena = require("arena")
local raycast = Physics.raycast
local target, model, launchedAt, floor, checkedMomentum, checkedFloor
Physics.raycast = function(origin, direction, range, ignore)
    local hit = raycast(origin, direction, range, ignore)
    -- In seed 42 the first lethal pulse kills Kestrel. Change only the
    -- victim's presentation test setup after the original ray finds a hit.
    if not launchedAt and range == 56 and hit and hit.entity == target and Game.time() > 1.60 then
        local position = Entity.position(target)
        local ground = assert(raycast(position, {0, 0, -1}, 10, target))
        floor = ground.position.z
        position.z = floor + 3
        Entity.setPosition(target, position)
        Entity.setVelocity(target, {0, 0, 3})
        launchedAt = Game.time()
    end
    return hit
end
return {
    OnStart = function()
        arena.OnStart()
        target = assert(World.find("fighter-KESTREL"))
        model = assert(World.find("soldier-KESTREL"))
    end,
    OnUpdate = arena.OnUpdate,
    OnCollision = arena.OnCollision,
    OnDraw = function()
        arena.OnDraw()
        if not launchedAt then return end
        assert(not Entity.exists(target), "the fixture shot must be lethal")
        local elapsed = Game.time() - launchedAt
        local feet = Entity.position(model).z
        if elapsed > 0.01 and elapsed < 0.02 then
            local expected = floor + 2.1 + (3 - 22 / 60) / 60
            assert(math.abs(feet - expected) < 0.001, "corpse did not keep vertical momentum")
            checkedMomentum = true
        elseif elapsed > 0.8 then
            assert(math.abs(feet - floor) < 0.001, "corpse did not settle on the floor")
            checkedFloor = true
        end
    end,
    OnStop = function()
        assert(checkedMomentum and checkedFloor, "did not verify the airborne death")
        arena.OnStop()
        print("Arena airborne death probe passed")
    end,
}
"""

SLOW_GAIT_PROBE = """
local arena = require("arena")
local play = Animation.play
local sawWalk
Animation.play = function(id, clip, options)
    if clip == "Walk" and math.abs(options.speed - 0.90 / 1.06) < 0.02 then sawWalk = true end
    assert(clip ~= "Run", "slow fighters selected a run")
    return play(id, clip, options)
end
return {
    OnStart = arena.OnStart,
    OnUpdate = arena.OnUpdate,
    OnCollision = arena.OnCollision,
    OnDraw = arena.OnDraw,
    OnStop = function()
        assert(sawWalk, "slower game rules must slow the walk relative to the authored pace")
        arena.OnStop()
        print("Arena customized gait probe passed")
    end,
}
"""

exe = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parents[1] / "games" / "Arena"
with tempfile.TemporaryDirectory(prefix="Arena animation ") as folder:
    game = Path(folder) / "Arena"
    shutil.copytree(source, game)
    manifest_path = game / "game.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    manifest["script"] = "probe.lua"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")

    def run(probe, ticks):
        (game / "probe.lua").write_text(probe, encoding="utf-8")
        match = subprocess.run(
            [exe, "--game", game, "--headless", "--frames", str(ticks), "--seed", "42"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8",
            errors="replace", timeout=60, check=False,
        )
        assert match.returncode == 0, match.stdout
        return match.stdout

    result = run(PROBE, 1420)
    assert BASELINE in result, result
    assert "Finished Relay Arena after 1420 ticks" in result, result
    assert "Arena animation probe passed" in result, result
    print(result.strip())

    result = run(CORPSE_PROBE, 170)
    assert "Arena airborne death probe passed" in result, result
    print(result.strip())

    arena_script = game / "arena.lua"
    rules = arena_script.read_text(encoding="utf-8")
    default_speeds = "botCombatSpeed = 5.3, botPursuitSpeed = 6.3"
    assert default_speeds in rules
    arena_script.write_text(
        rules.replace(default_speeds, "botCombatSpeed = 0.9, botPursuitSpeed = 0.9"),
        encoding="utf-8",
    )
    result = run(SLOW_GAIT_PROBE, 60)
    assert "Arena customized gait probe passed" in result, result
    print(result.strip())
