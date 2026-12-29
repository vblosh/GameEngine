local wire = {
    forward = 1, backward = 2, left = 4, right = 8, sprint = 16, pulseDown = 32, orbDown = 64,
    alive = 1, human = 2, grounded = 4, corpse = 8,
    pulse = 1, pulseHit = 2, orb = 3, burst = 4, damage = 5, death = 6, respawn = 7, pickup = 8,
}
local version = 1
local inputFormat = "<BBffI4I4I4I4"
local headerFormat = "<BfBBBBfB"
local actorFormat = "<BBBBI4I4fffffffff"
local projectileFormat = "<I4fff"
local eventFormat = "<BBBBffffff"
local inputSize = string.packsize(inputFormat)
local headerSize = string.packsize(headerFormat)
local actorSize = string.packsize(actorFormat)
local projectileSize = string.packsize(projectileFormat)
local eventSize = string.packsize(eventFormat)
local maxProjectiles = 64

local function bounded(value, lo, hi)
    return value >= lo and value <= hi
end

local function vector(x, y, z, max)
    if bounded(x, -max, max) and bounded(y, -max, max) and bounded(z, -max, max) then
        return {x = x, y = y, z = z}
    end
end

function wire.packInput(command)
    return string.pack(inputFormat, version, command.buttons, command.yaw, command.pitch,
        command.jump, command.pulse, command.orb, command.life)
end

function wire.readInput(data)
    if type(data) ~= "string" or #data ~= inputSize then return end
    local schema, buttons, yaw, pitch, jump, pulse, orb, life = string.unpack(inputFormat, data)
    if schema ~= version or buttons > 127 or not bounded(yaw, 0, 360) or not bounded(pitch, -83, 83) then return end
    return {buttons = buttons, yaw = yaw, pitch = pitch, jump = jump, pulse = pulse, orb = orb, life = life}
end

function wire.packSnapshot(state)
    local chunks = {string.pack(headerFormat, version, state.now, state.winner, state.pickups,
        state.killer, state.victim, state.fragTime, #state.projectiles)}
    for _, actor in ipairs(state.actors) do
        local p, speed = actor.position, actor.velocity
        chunks[#chunks + 1] = string.pack(actorFormat, actor.flags, actor.hp, actor.cells, actor.orbs,
            actor.score, actor.deaths, actor.respawn, actor.angle, actor.pitch, p.x, p.y, p.z, speed.x, speed.y, speed.z)
    end
    for _, projectile in ipairs(state.projectiles) do
        local p = projectile.position
        chunks[#chunks + 1] = string.pack(projectileFormat, projectile.id, p.x, p.y, p.z)
    end
    return table.concat(chunks)
end

function wire.readSnapshot(data)
    if type(data) ~= "string" or #data < headerSize + 4 * actorSize then return end
    local schema, time, winner, pickups, killer, victim, fragTime, count, offset = string.unpack(headerFormat, data)
    if schema ~= version or count > maxProjectiles or #data ~= headerSize + 4 * actorSize + count * projectileSize
        or not bounded(time, 0, 1e8) or winner > 4 or pickups > 15 or killer > 4 or victim > 4
        or (killer == 0) ~= (victim == 0) or (killer ~= 0 and killer == victim)
        or not bounded(fragTime, 0, time) then return end
    local state = {
        now = time, winner = winner, pickups = pickups, killer = killer, victim = victim, fragTime = fragTime,
        actors = {}, projectiles = {},
    }
    for i = 1, 4 do
        local flags, hp, cells, orbs, score, deaths, respawn, angle, pitch, x, y, z, vx, vy, vz
        flags, hp, cells, orbs, score, deaths, respawn, angle, pitch, x, y, z, vx, vy, vz, offset =
            string.unpack(actorFormat, data, offset)
        local position, velocity = vector(x, y, z, 4096), vector(vx, vy, vz, 512)
        if not position or not velocity or flags > 15 or hp > 100 or cells > 96 or orbs > 8 or score > 8
            or ((flags & wire.alive ~= 0) ~= (hp > 0)) or not bounded(respawn, 0, 1e8)
            or not bounded(angle, -360, 360) or not bounded(pitch, -90, 90) then return end
        state.actors[i] = {flags = flags, hp = hp, cells = cells, orbs = orbs, score = score, deaths = deaths,
            respawn = respawn, angle = angle, pitch = pitch, position = position, velocity = velocity}
    end
    local ids = {}
    for i = 1, count do
        local id, x, y, z
        id, x, y, z, offset = string.unpack(projectileFormat, data, offset)
        local position = vector(x, y, z, 4096)
        if id == 0 or ids[id] or not position then return end
        ids[id] = true
        state.projectiles[i] = {id = id, position = position}
    end
    return state
end

function wire.packEvent(kind, slot, other, point, target)
    return string.pack(eventFormat, version, kind, slot, other,
        point.x, point.y, point.z, target.x, target.y, target.z)
end

function wire.readEvent(data)
    if type(data) ~= "string" or #data ~= eventSize then return end
    local schema, kind, slot, other, x, y, z, tx, ty, tz = string.unpack(eventFormat, data)
    local point, target = vector(x, y, z, 4096), vector(tx, ty, tz, 4096)
    if schema ~= version or kind < wire.pulse or kind > wire.pickup or slot > 4 or other > 4
        or (slot == 0 and kind ~= wire.burst) or not point or not target then return end
    return kind, slot, other, point, target
end

return wire
