local rules = {
    fragLimit = 8, maxHealth = 100, maxCells = 96, maxOrbs = 8,
    body = {0.72, 0.72, 1.80}, gravity = 22,
    walk = 6.35, sprint = 8.2, jump = 7.6, eye = 0.66,
    botCombatSpeed = 5.3, botPursuitSpeed = 6.3,
    pulseDamage = 26, orbDirectDamage = 64, orbSplashDamage = 38, orbSplashRadius = 2.5,
}

local ink = {0.031, 0.064, 0.092, 0.91}
local white = {0.90, 0.98, 1.00, 1.0}
local muted = {0.56, 0.71, 0.77, 1.0}
local teal = {0.29, 0.95, 0.86, 1.0}
local amber = {1.00, 0.65, 0.28, 1.0}
local red = {1.00, 0.36, 0.28, 1.0}
local carbineImage = "ui/carbine.png"
local halfBodyHeight = rules.body[3] * 0.5
local gaitByDirection = {
    "Walk", "ForwardRight", "Right", "BackwardRight",
    "Backward", "BackwardLeft", "Left", "ForwardLeft",
}
-- Authored stance travel in meters per second, from tools/soldier/motion.py.
local gaitSpeed = {
    Walk = 1.06, Run = 6.24, Left = 2.03, Right = 2.03, Backward = 2.45,
    ForwardLeft = 2.46, ForwardRight = 2.46, BackwardLeft = 2.46, BackwardRight = 2.46,
}
local wire = require("arena_wire")
local upperBody = {root = "Spine", fade = 0.05}
local inputActions = {"jump", "pulse", "orb"}
local spawnPoints, pickups, actors, actorById, projectiles
local winner, lastFrag, now, player, runBot, ambient, totals, effects
local yaw, pitch, kick, muzzle, hitFlash, damageFlash, motion, walkBlend
local mode, pickupOrder, serverTime, clientInput, prediction, lastSent, replicatedOrbs

local function v(x, y, z) return {x = x, y = y, z = z} end
local zero = v(0, 0, 0)
local function add(a, b) return v(a.x + b.x, a.y + b.y, a.z + b.z) end
local function sub(a, b) return v(a.x - b.x, a.y - b.y, a.z - b.z) end
local function mul(a, k) return v(a.x * k, a.y * k, a.z * k) end
local function length(a) return math.sqrt(a.x * a.x + a.y * a.y + a.z * a.z) end
local function unit(a)
    local magnitude = length(a)
    if magnitude < 0.0001 then return v(0, 0, 0) end
    return mul(a, 1 / magnitude)
end
local function flat(a) return v(a.x, a.y, 0) end
local function clamp(value, lo, hi) return math.max(lo, math.min(hi, value)) end
local function look(y, p)
    local ry, rp = math.rad(y), math.rad(p)
    local horizontal = math.cos(rp)
    return v(math.cos(ry) * horizontal, math.sin(ry) * horizontal, math.sin(rp))
end
local function alpha(color, opacity)
    return {color[1], color[2], color[3], opacity}
end
local function sound(name, volume, position)
    Audio.play("sounds/" .. name .. ".wav", volume, false, position)
end
local function shape(name, position, size, color)
    return World.spawn{name = name, position = position, size = size, color = color, solid = false}
end
local function eyes(actor)
    return add(Entity.position(actor.body), v(0, 0, rules.eye))
end
local function paintActor(actor, position, angle)
    Entity.setPosition(actor.visual, sub(position, v(0, 0, halfBodyHeight)))
    Entity.setRotation(actor.visual, angle)
end

local function playMotion(actor, clip, loop, speed, fade)
    if actor.clip ~= clip or math.abs(actor.clipSpeed - speed) > 0.02 then
        Animation.play(actor.visual, clip, {loop = loop, fade = fade, speed = speed, restart = false})
        actor.clip, actor.clipSpeed = clip, speed
    end
end

local function animateActor(actor, grounded)
    local velocity = Entity.velocity(actor.body)
    if grounded == nil then grounded = Physics.grounded(actor.body) end
    if not grounded then
        if velocity.z > 0.1 then
            actor.airborne = true
            playMotion(actor, "Jump", false, 1, 0.08)
            return
        elseif actor.airborne or velocity.z < -0.5 then
            actor.airborne = true
            playMotion(actor, "Fall", true, 1, 0.10)
            return
        end
    elseif actor.airborne then
        actor.airborne = false
        playMotion(actor, "Land", false, 1, 0.07)
        return
    end
    if actor.clip == "Land" and not Animation.finished(actor.visual) then return end

    local speed = length(flat(velocity))
    if speed < 0.20 then
        playMotion(actor, "Idle", true, 1, 0.15)
    else
        local direction = math.deg(math.atan(velocity.y, velocity.x)) - actor.angle
        local clip = gaitByDirection[math.floor((direction + 22.5) / 45) % 8 + 1]
        if clip == "Walk" and speed > 2.5 then clip = "Run" end
        playMotion(actor, clip, true, clamp(speed / gaitSpeed[clip], 0.35, 1.35), 0.15)
    end
end

local function newActor(name, color, firstPerson)
    local actor = {name = name, color = color, score = 0, deaths = 0}
    if not firstPerson then
        actor.visual = World.spawn{
            name = "soldier-" .. name, mesh = "models/soldier.glb", size = {1, 1, 1},
            color = color, solid = false, visible = false,
        }
    end
    actors[#actors + 1] = actor
    return actor
end

local function bestSpawn(actor)
    if actor.deaths == 0 then return spawnPoints[actor.spawn] end
    local best, highest = spawnPoints[1], -1
    for _, point in ipairs(spawnPoints) do
        local score = 50
        for _, other in ipairs(actors) do
            if other.body then
                score = math.min(score, length(sub(point, Entity.position(other.body))))
            end
        end
        if score > highest then best, highest = point, score end
    end
    return best
end

local function spawnBody(actor, position, dynamic)
    actor.body = World.spawn{
        name = "fighter-" .. actor.name, position = position, size = rules.body,
        dynamic = dynamic, gravity = rules.gravity, solid = dynamic, visible = false,
    }
end

local function publish(kind, actor, other, point, target)
    if mode == "host" then
        Network.sendEvent(wire.packEvent(kind, actor and actor.spawn or 0, other and other.spawn or 0,
            point, target or zero))
    end
end

local function respawn(actor)
    local position = bestSpawn(actor)
    actor.command = nil
    spawnBody(actor, position, true)
    actorById[actor.body] = actor
    actor.hp, actor.cells, actor.orbs = rules.maxHealth, 48, 4
    actor.cooldown, actor.invulnerable = now + 0.4, now + 0.8
    actor.nextPlan, actor.route, actor.waypoint = 0, {}, 1
    actor.target, actor.goal = nil, nil
    actor.strafe = math.random(0, 1) == 0 and -1 or 1
    actor.angle = math.deg(math.atan(-position.y, -position.x))
    actor.pitch = 0
    if actor.visual then
        actor.clip, actor.airborne, actor.corpse = nil, false, nil
        playMotion(actor, "Idle", true, 1, 0)
        paintActor(actor, position, actor.angle)
        Entity.setVisible(actor.visual, true)
    end
    if actor == player then
        yaw, pitch = actor.angle, 0
        kick, damageFlash, hitFlash = 0, 0, 0
    end
    if now > 0 then
        totals.respawns = totals.respawns + 1
        sound("respawn", actor == player and 0.55 or 0.32, position)
        publish(wire.respawn, actor, nil, position)
    end
end

local function makeEffect(name, position, size, color, ttl)
    local id = shape(name, position, size, color)
    effects[#effects + 1] = {id = id, untilTime = now + ttl}
    return id
end

local function fireVisual(actor, clip, direction, tint, position)
    if not actor.visual then return nil end
    local angle = math.deg(math.atan(direction.y, direction.x))
    paintActor(actor, position or Entity.position(actor.body), angle)
    Animation.overlay(actor.visual, clip, upperBody)
    local point = Animation.bonePosition(actor.visual, "Muzzle")
    local flash = makeEffect("bot-muzzle-flash", point, {0.23, 0.13, 0.13}, tint, 0.055)
    Entity.setRotation(flash, v(math.deg(math.atan(direction.z, length(flat(direction)))), angle, 0))
    return point
end

local function updateCorpse(actor, dt)
    local corpse = actor.corpse
    if (actor.visual and Animation.finished(actor.visual)) or (not actor.visual and now >= actor.respawn) then
        if actor.visual then Entity.setVisible(actor.visual, false) end
        actor.corpse = nil
        return
    end
    if corpse.velocity > 0 or corpse.position.z > corpse.floor then
        corpse.velocity = corpse.velocity - rules.gravity * dt
        corpse.position.z = math.max(corpse.floor, corpse.position.z + corpse.velocity * dt)
        if actor.visual then paintActor(actor, corpse.position, actor.angle) end
    end
end

local function endMatch(actor)
    winner = actor
    for _, fighter in ipairs(actors) do
        if fighter.body then
            Physics.move(fighter.body, v(0, 0, 0))
            if fighter.visual then playMotion(fighter, "Idle", true, 1, 0.15) end
        end
    end
    if mode == "host" then
        for id in pairs(projectiles) do
            World.destroy(id)
            projectiles[id] = nil
        end
    end
    sound("victory", 0.8)
    Game.log(string.format(
        "MATCH_COMPLETE winner=%s frags=%d kills=%d respawns=%d pulse=%d orb=%d hits=%d pickups=%d seconds=%.2f",
        actor.name, actor.score, totals.kills, totals.respawns, totals.pulse, totals.orb, totals.hits, totals.pickups, now))
    if runBot then Game.quit() end
end

local function damage(actor, amount, attacker)
    if winner or not actor.body or now < actor.invulnerable then return end
    actor.hp = math.max(0, actor.hp - amount)
    totals.hits = totals.hits + 1
    if actor == player then damageFlash = 0.52 end
    if attacker == player then
        hitFlash = 0.18
        sound("impact", 0.35)
    elseif actor == player then
        sound("impact", 0.32)
    end
    if actor.hp > 0 then
        publish(wire.damage, actor, attacker, Entity.position(actor.body))
        if actor.visual then Animation.overlay(actor.visual, "Hit", upperBody) end
        return
    end

    local position = Entity.position(actor.body)
    local verticalSpeed = Entity.velocity(actor.body).z
    actorById[actor.body] = nil
    World.destroy(actor.body)
    actor.body = nil
    actor.deathPosition = position
    actor.respawn = now + 1.65
    actor.deaths = actor.deaths + 1
    -- The first-person host also has a third-person model on every client.
    if actor.visual or mode == "host" then
        local support = Physics.raycast(position, v(0, 0, -1), 50)
        local floor = support and math.min(position.z, support.position.z + halfBodyHeight) or -math.huge
        actor.corpse = {position = position, velocity = verticalSpeed, floor = floor}
    end
    if actor.visual then
        paintActor(actor, position, actor.angle)
        Animation.stop(actor.visual)
        playMotion(actor, "Death", false, 1, 0)
        local spark = add(add(position, mul(look(actor.angle, 0), 0.28)), v(0, 0, 0.26))
        makeEffect("fighter-spark", spark, {0.17, 0.12, 0.17}, actor.color, 0.10)
    else
        makeEffect("fighter-discharge", position, {0.95, 0.95, 1.2}, actor.color, 0.19)
    end
    publish(wire.death, actor, attacker, position)
    if attacker and attacker ~= actor then
        attacker.score = attacker.score + 1
        totals.kills = totals.kills + 1
        lastFrag = {text = attacker.name .. " > " .. actor.name, time = now, color = attacker.color,
            killer = attacker.spawn, victim = actor.spawn}
        if attacker.score == rules.fragLimit then endMatch(attacker) end
    end
end

local function pulseEffects(actor, origin, point, direction, hit, remote)
    local position = remote and sub(origin, v(0, 0, rules.eye)) or nil
    local span = length(sub(point, origin))
    sound("pulse", actor == player and 0.54 or 0.22, origin)
    if actor == player then kick, muzzle = 13, 0.07 end

    local start = actor == player and 0.72 or 0.55
    local cross = v(-direction.y, direction.x, 0)
    local offset = add(mul(cross, actor == player and 0.23 or 0.15), v(0, 0, -0.18))
    local muzzlePoint = fireVisual(actor, "FirePulse", direction, white, position)
    local startPoint = muzzlePoint or add(add(origin, mul(direction, start)), offset)
    local trace = sub(point, startPoint)
    local beamLength = length(trace)
    local forwardLength = trace.x * direction.x + trace.y * direction.y + trace.z * direction.z
    if (muzzlePoint and forwardLength > 0.12) or (not muzzlePoint and span > start + 0.12) then
        local id = makeEffect("pulse-trace", add(startPoint, mul(trace, 0.5)),
            {beamLength, 0.028, 0.028}, actor.color, 0.055)
        local angle = math.deg(math.atan(trace.y, trace.x))
        local rise = math.deg(math.atan(trace.z, length(flat(trace))))
        Entity.setRotation(id, v(rise, angle, 0))
    end
    if hit then makeEffect("pulse-spark", point, {0.16, 0.16, 0.16}, white, 0.10) end
end

local function firePulse(actor, direction)
    if actor.cells < 1 then return false end
    actor.cells = actor.cells - 1
    actor.cooldown = now + ((actor == player or actor.human) and 0.24 or 0.39)
    totals.pulse = totals.pulse + 1
    local origin = eyes(actor)
    local hit = Physics.raycast(origin, direction, 56, actor.body)
    local point = hit and hit.position or add(origin, mul(direction, 52))
    pulseEffects(actor, origin, point, direction, hit)
    publish(hit and wire.pulseHit or wire.pulse, actor, nil, origin, point)
    local target = hit and actorById[hit.entity]
    if target then damage(target, rules.pulseDamage, actor) end
    return true
end

local function orbEffects(actor, origin, direction, remote)
    sound("orb", actor == player and 0.61 or 0.28, origin)
    if actor == player then kick, muzzle = 24, 0.13 end
    fireVisual(actor, "FireOrb", direction, amber, remote and sub(origin, v(0, 0, rules.eye)) or nil)
end

local function fireOrb(actor, direction)
    if actor.orbs < 1 then return false end
    actor.orbs = actor.orbs - 1
    actor.cooldown = now + ((actor == player or actor.human) and 0.72 or 1.18)
    totals.orb = totals.orb + 1
    local origin = eyes(actor)
    local id = World.spawn{
        name = "arc-orb", position = origin, size = {0.28, 0.28, 0.28},
        color = amber, solid = true, dynamic = true, owner = actor.body,
        velocity = mul(direction, 22),
    }
    projectiles[id] = {owner = actor, endTime = now + 2.4}
    orbEffects(actor, origin, direction)
    publish(wire.orb, actor, nil, origin, direction)
    return true
end

local function burstEffects(position)
    makeEffect("orb-burst", position, {0.67, 0.67, 0.67}, amber, 0.15)
    makeEffect("orb-core", position, {0.28, 0.28, 0.87}, white, 0.10)
    sound("burst", 0.36, position)
end

local function burst(id, direct)
    local projectile = projectiles[id]
    if not projectile then return end
    local position = Entity.position(id)
    projectiles[id] = nil
    World.destroy(id)
    burstEffects(position)
    publish(wire.burst, nil, nil, position)
    for _, actor in ipairs(actors) do
        if actor.body and actor ~= projectile.owner then
            local delta = sub(Entity.position(actor.body), position)
            local distance = length(delta)
            if actor == direct then
                damage(actor, rules.orbDirectDamage, projectile.owner)
            elseif distance < rules.orbSplashRadius then
                local hit = Physics.raycast(position, delta, distance, 0)
                if not hit or hit.entity == actor.body then
                    local amount = math.floor(rules.orbSplashDamage * (1 - distance / rules.orbSplashRadius))
                    if amount > 0 then damage(actor, amount, projectile.owner) end
                end
            end
        end
    end
end

local function addPickup(name, kind, color)
    local trigger = assert(World.find(name), "Missing pickup " .. name)
    local base = Entity.position(trigger)
    local pickup = {position = base, tint = color, kind = kind, untilTime = 0, parts = {}}
    local function part(size, offset)
        local id = shape(name .. "-display", base, size, color)
        pickup.parts[#pickup.parts + 1] = {id = id, offset = offset}
    end
    if kind == "health" then
        part({0.18, 0.66, 0.21}, 0)
        part({0.18, 0.21, 0.66}, 0)
    else
        part({0.45, 0.45, 0.45}, 0)
        part({0.55, 0.55, 0.11}, 0)
    end
    pickups[trigger] = pickup
    pickupOrder[#pickupOrder + 1] = pickup
end

local function takePickup(actor, pickup)
    if winner or now < pickup.untilTime then return end
    if pickup.kind == "health" then
        if actor.hp >= rules.maxHealth then return end
        actor.hp = math.min(rules.maxHealth, actor.hp + 42)
    else
        if actor.cells == rules.maxCells and actor.orbs == rules.maxOrbs then return end
        actor.cells = math.min(rules.maxCells, actor.cells + 32)
        actor.orbs = math.min(rules.maxOrbs, actor.orbs + 3)
    end
    pickup.untilTime = now + 10
    totals.pickups = totals.pickups + 1
    for _, part in ipairs(pickup.parts) do Entity.setVisible(part.id, false) end
    sound("pickup", actor == player and 0.62 or 0.22, pickup.position)
    publish(wire.pickup, actor, nil, pickup.position)
end

local function collision(a, b)
    if mode == "client" then return end
    if projectiles[a] and not pickups[b] then burst(a, actorById[b]) end
    if projectiles[b] and not pickups[a] then burst(b, actorById[a]) end
    if actorById[a] and pickups[b] then takePickup(actorById[a], pickups[b]) end
    if actorById[b] and pickups[a] then takePickup(actorById[b], pickups[a]) end
end

local function scoreOrder()
    local sorted = {}
    for _, actor in ipairs(actors) do sorted[#sorted + 1] = actor end
    table.sort(sorted, function(a, b)
        if a.score ~= b.score then return a.score > b.score end
        if a.deaths ~= b.deaths then return a.deaths < b.deaths end
        return a.spawn < b.spawn
    end)
    return sorted
end

local function canSee(actor, other, origin)
    if now < other.invulnerable then return false end
    local target = add(Entity.position(other.body), v(0, 0, 0.25))
    local delta = sub(target, origin)
    local distance = length(delta)
    if distance > 36 then return false end
    local hit = Physics.raycast(origin, delta, distance, actor.body)
    return hit and hit.entity == other.body
end

local function nearbyPickup(actor, position)
    local kind = actor.hp < 60 and "health" or nil
    if actor.cells < 17 or actor.orbs == 0 then kind = "ammo" end
    if not kind then return nil end
    local best, minimum = nil, 24
    for _, pickup in pairs(pickups) do
        if pickup.kind == kind and now >= pickup.untilTime then
            local distance = length(sub(position, pickup.position))
            if distance < minimum then best, minimum = pickup, distance end
        end
    end
    return best
end

local function botThink(actor, position, origin)
    local visible, chosen, nearest = nil, nil, 100
    local closestVisible = 100
    for _, other in ipairs(actors) do
        if other ~= actor and other.body then
            local distance = length(sub(Entity.position(other.body), position))
            if distance < nearest then chosen, nearest = other, distance end
            if distance < closestVisible and canSee(actor, other, origin) then
                visible, closestVisible = other, distance
            end
        end
    end
    actor.target = visible
    local pickup = nearbyPickup(actor, position)
    actor.goal = pickup and pickup.position or (chosen and Entity.position(chosen.body))
    actor.seekingPickup = pickup ~= nil
    if actor.goal and (not actor.target or actor.seekingPickup) then
        actor.route = Physics.path(position, actor.goal)
    else
        actor.route = {}
    end
    actor.waypoint = 1
    actor.nextPlan = now + 0.36 + math.random() * 0.14
end

local function botMove(actor, dt)
    if actor.visual then animateActor(actor) end
    local position, origin = Entity.position(actor.body), eyes(actor)
    if now >= actor.nextPlan or (actor.target and not actor.target.body) then
        botThink(actor, position, origin)
    end
    local target = actor.target
    local sees = target and target.body and canSee(actor, target, origin)
    local facing, movement = look(actor.angle, 0), v(0, 0, 0)
    if sees then
        local aim = sub(add(Entity.position(target.body), v(0, 0, 0.18)), origin)
        facing = unit(aim)
        if now >= actor.cooldown then
            local spread = actor == player and 0.023 or 0.063
            local direction = unit(add(facing,
                v((math.random() - 0.5) * spread, (math.random() - 0.5) * spread, (math.random() - 0.5) * spread)))
            if actor.orbs > 0 and length(aim) > 3.2 and (actor.cells == 0 or math.random() < 0.23) then
                local lead = mul(Entity.velocity(target.body), math.min(0.82, length(aim) / 22) * 0.72)
                fireOrb(actor, unit(add(direction, mul(lead, 1 / length(aim)))))
            else
                firePulse(actor, direction)
            end
        end
        if not actor.seekingPickup then
            local toward = unit(flat(aim))
            local right = v(-toward.y, toward.x, 0)
            local distance = length(aim)
            local rangeMotion = distance > 9 and 0.75 or (distance < 4 and -0.75 or 0.10)
            if math.random() < dt * 1.1 then actor.strafe = -actor.strafe end
            movement = unit(add(mul(toward, rangeMotion), mul(right, actor.strafe * 0.78)))
            local blocked = Physics.raycast(origin, movement, 0.90, actor.body)
            if blocked then
                actor.strafe = -actor.strafe
                movement = unit(add(mul(toward, rangeMotion), mul(right, actor.strafe * 0.78)))
            end
            if math.random() < dt * 0.48 then Physics.jump(actor.body, rules.jump * 0.8) end
        end
    end
    if not sees or actor.seekingPickup then
        local point = actor.route[actor.waypoint]
        while point and length(flat(sub(point, position))) < 0.78 do
            actor.waypoint = actor.waypoint + 1
            point = actor.route[actor.waypoint]
        end
        point = point or actor.goal
        if point then
            movement = unit(flat(sub(point, position)))
            if not sees then facing = movement end
        end
    end
    if length(flat(facing)) > 0.001 then
        actor.angle = math.deg(math.atan(facing.y, facing.x))
    end
    local speed = sees and rules.botCombatSpeed or rules.botPursuitSpeed
    Physics.move(actor.body, mul(movement, speed))
    actor.pitch = math.deg(math.asin(clamp(facing.z, -1, 1)))
    if actor == player then
        yaw, pitch = actor.angle, actor.pitch
        walkBlend = length(movement) * 0.88
    end
end

local function localControls()
    local dx, dy = Input.mouseDelta()
    yaw = (yaw + dx * 0.115) % 360
    pitch = clamp(pitch - dy * 0.115, -83, 83)
    local buttons = 0
    if Input.down("w") or Input.down("up") then buttons = buttons | wire.forward end
    if Input.down("s") or Input.down("down") then buttons = buttons | wire.backward end
    if Input.down("d") or Input.down("right") then buttons = buttons | wire.right end
    if Input.down("a") or Input.down("left") then buttons = buttons | wire.left end
    if Input.down("shift") then buttons = buttons | wire.sprint end
    if Input.down("mouse1") then buttons = buttons | wire.pulseDown end
    if Input.down("mouse2") then buttons = buttons | wire.orbDown end
    return {yaw = yaw, pitch = pitch, buttons = buttons, jump = Input.pressed("space"),
        pulse = Input.pressed("mouse1"), orb = Input.pressed("mouse2")}
end

local function moveHuman(actor, command, dt)
    local direction, right = look(command.yaw, 0), look(command.yaw + 90, 0)
    local move, buttons = zero, command.buttons
    if buttons & wire.forward ~= 0 then move = add(move, direction) end
    if buttons & wire.backward ~= 0 then move = sub(move, direction) end
    if buttons & wire.right ~= 0 then move = add(move, right) end
    if buttons & wire.left ~= 0 then move = sub(move, right) end
    local speed = buttons & wire.sprint ~= 0 and rules.sprint or rules.walk
    Physics.move(actor.body, mul(unit(move), speed))
    if command.jump then Physics.jump(actor.body, rules.jump) end
    if actor == player then
        local walkGoal = length(move) > 0 and Physics.grounded(actor.body) and 1 or 0
        walkBlend = walkBlend + (walkGoal - walkBlend) * math.min(1, dt * 11)
    end
end

local function idleControls(actor)
    return {yaw = actor.angle % 360, pitch = actor.pitch, buttons = 0}
end

local function hostHuman(actor, dt)
    local command
    if actor == player then
        command = localControls()
    elseif actor.command and actor.command.life == actor.deaths then
        local current = actor.command
        command = {yaw = current.yaw, pitch = current.pitch, buttons = current.buttons,
            jump = current.jump ~= actor.jump, pulse = current.pulse ~= actor.pulse, orb = current.orb ~= actor.orb}
        actor.jump, actor.pulse, actor.orb = current.jump, current.pulse, current.orb
    else
        command = idleControls(actor)
    end
    if actor.visual then animateActor(actor) end
    actor.angle, actor.pitch = command.yaw, command.pitch
    moveHuman(actor, command, dt)
    if now >= actor.cooldown then
        local aim = look(command.yaw, command.pitch)
        if command.buttons & wire.orbDown ~= 0 or command.orb then fireOrb(actor, aim)
        elseif command.buttons & wire.pulseDown ~= 0 or command.pulse then firePulse(actor, aim) end
    end
end

local function updateEffects(dt)
    kick = math.max(0, kick - dt * 114)
    muzzle = math.max(0, muzzle - dt)
    hitFlash = math.max(0, hitFlash - dt)
    damageFlash = math.max(0, damageFlash - dt * 1.6)
    motion = motion + dt * 11
end

local function updateScene()
    for i = #effects, 1, -1 do
        local effect = effects[i]
        if now >= effect.untilTime then
            World.destroy(effect.id)
            table.remove(effects, i)
        end
    end
    for _, pickup in pairs(pickups) do
        local active = mode == "client" and pickup.active or (mode ~= "client" and now >= pickup.untilTime)
        for _, part in ipairs(pickup.parts) do
            if active then
                Entity.setPosition(part.id, add(pickup.position, v(0, 0, part.offset + math.sin(now * 3) * 0.14)))
                Entity.setRotation(part.id, now * 66)
            end
            Entity.setVisible(part.id, active)
        end
    end
end

local function interpolate(proxy, dt)
    if not proxy.from then return end
    proxy.progress = math.min(1, proxy.progress + dt / 0.05)
    Entity.setPosition(proxy.id, add(proxy.from, mul(sub(proxy.to, proxy.from), proxy.progress)))
end

local function lerpProxy(proxy, id, position)
    proxy.id, proxy.from, proxy.to, proxy.progress = id, Entity.position(id), position, 0
end

local function recordPrediction()
    if not lastSent or not player.body then return end
    prediction[lastSent % 256] = {seq = lastSent, position = Entity.position(player.body),
        velocity = Entity.velocity(player.body)}
end

local function clientUpdate(dt)
    recordPrediction()
    if serverTime and player.body and not winner then
        local command = localControls()
        moveHuman(player, command, dt)
        for _, action in ipairs(inputActions) do
            if command[action] then clientInput[action] = (clientInput[action] + 1) & 0xffffffff end
            command[action] = clientInput[action]
        end
        command.life = player.deaths
        lastSent = Network.sendInput(wire.packInput(command))
    end

    for _, actor in ipairs(actors) do
        if actor ~= player and actor.body then
            interpolate(actor.proxy, dt)
            actor.angle = actor.facingFrom + actor.facingDelta * actor.proxy.progress
            if winner then playMotion(actor, "Idle", true, 1, 0.15)
            else animateActor(actor, actor.grounded) end
        end
    end
    for _, orb in pairs(replicatedOrbs) do interpolate(orb, dt) end
end

local function update(dt)
    now = now + dt
    if mode == "offline" and Input.pressed("escape") then Game.quit() end
    if mode ~= "client" and (Input.pressed("r") or (winner and Input.pressed("enter"))) then Game.restart() end
    for _, actor in ipairs(actors) do
        if actor.corpse then updateCorpse(actor, dt) end
        if actor.corpseVisible and Animation.finished(actor.visual) then
            Entity.setVisible(actor.visual, false)
            actor.corpseVisible = false
        end
    end
    if mode == "offline" and winner then return end
    updateEffects(dt)
    if mode == "client" then
        clientUpdate(dt)
    elseif not winner then
        for _, actor in ipairs(actors) do
            if not actor.body and now >= actor.respawn then respawn(actor) end
            if actor.body then
                if actor.human and not runBot then hostHuman(actor, dt) else botMove(actor, dt) end
            end
            if winner then break end
        end
        for id, projectile in pairs(projectiles) do
            if now >= projectile.endTime then burst(id) end
        end
    end
    updateScene()
end

local function hud()
    local width, height = UI.canvasSize()
    local scale = math.min(width / 1280, height / 720)
    local function rect(x, y, w, h, color) UI.rect(x * scale, y * scale, w * scale, h * scale, color) end
    local function text(textValue, x, y, size, color)
        UI.text(textValue, x * scale, y * scale, size * scale, color)
    end
    local function line(x1, y1, x2, y2, color)
        UI.line(x1 * scale, y1 * scale, x2 * scale, y2 * scale, color)
    end
    local function centered(textValue, x, y, size, color)
        text(textValue, x - #textValue * size * 4, y, size, color)
    end

    local w, h = width / scale, height / scale
    local cx, cy = w / 2, h / 2
    for _, actor in ipairs(actors) do
        if actor.body and actor.visual then paintActor(actor, Entity.position(actor.body), actor.angle) end
    end

    if player.body then
        local bob = math.sin(motion * 2) * 0.034 * walkBlend
        Camera.setPosition(add(eyes(player), v(0, 0, bob)))
        Camera.setRotation(yaw, pitch)
        local gunWidth = 495
        local gunHeight = gunWidth * 0.60
        local sway = math.sin(motion) * 6 * walkBlend
        local x = cx - 43 + sway + kick * 0.46
        local y = h - gunHeight + 14 + math.sin(motion * 2) * 4 * walkBlend + kick
        UI.image(carbineImage, x * scale, y * scale, gunWidth * scale, gunHeight * scale, white)
        if muzzle > 0 then
            UI.image("ui/flash.png", (x - 3) * scale, (y + 43) * scale, 172 * scale, 158 * scale,
                alpha(white, math.min(1, muzzle * 22)))
        end
    end

    rect(23, 24, 192, 54, ink)
    rect(23, 24, 3, 54, teal)
    text("RELAY ARENA", 35, 33, 1.6, white)
    text("FIRST TO " .. rules.fragLimit, 35, 56, 1, muted)

    local sorted = scoreOrder()
    for i, actor in ipairs(sorted) do
        local x = cx - 156 + (i - 1) * 80
        rect(x, 24, 75, 43, ink)
        rect(x, 24, 75, 2, actor.color)
        centered(actor.name, x + 37.5, 31, 1, actor.color)
        centered(tostring(actor.score), x + 37.5, 44, 2, white)
    end
    if lastFrag and now - lastFrag.time < 4.3 then
        local fade = clamp((lastFrag.time + 4.3 - now) * 2, 0, 1)
        rect(w - 267, 24, 244, 36, alpha(ink, fade * 0.91))
        text(lastFrag.text, w - 253, 36, 1.2, alpha(lastFrag.color, fade))
    end

    if damageFlash > 0 then
        local damage = alpha(red, damageFlash * 0.44)
        rect(0, 0, w, 9, damage)
        rect(0, h - 9, w, 9, damage)
        rect(0, 9, 9, h - 18, damage)
        rect(w - 9, 9, 9, h - 18, damage)
    end
    if not winner and player.body then
        local aimColor = hitFlash > 0 and amber or alpha(white, 0.79)
        local gap = 4 + kick * 0.14
        local reach = gap + 5.5
        line(cx - reach, cy, cx - gap, cy, aimColor)
        line(cx + gap, cy, cx + reach, cy, aimColor)
        line(cx, cy - reach, cx, cy - gap, aimColor)
        line(cx, cy + gap, cx, cy + reach, aimColor)
        rect(cx - 1, cy - 1, 2, 2, aimColor)
        if hitFlash > 0 then
            line(cx - 10, cy - 10, cx - 5, cy - 5, amber)
            line(cx + 10, cy - 10, cx + 5, cy - 5, amber)
            line(cx - 10, cy + 10, cx - 5, cy + 5, amber)
            line(cx + 10, cy + 10, cx + 5, cy + 5, amber)
        end
    end

    local healthColor = player.hp < 30 and red or teal
    rect(23, h - 97, 240, 56, ink)
    rect(23, h - 97, 3, 56, healthColor)
    text(string.format("%03d", player.hp), 36, h - 84, 3.1, white)
    text("INTEGRITY", 122, h - 84, 1, muted)
    rect(122, h - 64, 124, 6, {0.14, 0.23, 0.26, 1})
    rect(122, h - 64, 124 * player.hp / rules.maxHealth, 6, healthColor)

    rect(w - 270, h - 97, 247, 56, ink)
    rect(w - 270, h - 97, 3, 56, amber)
    rect(w - 149, h - 87, 1, 36, alpha(muted, 0.35))
    text("CELLS", w - 257, h - 85, 1, muted)
    text(string.format("%02d", player.cells), w - 257, h - 69, 2, teal)
    text("ARC ORBS", w - 136, h - 85, 1, muted)
    text(string.format("%02d", player.orbs), w - 136, h - 69, 2, amber)
    rect(23, h - 33, 474, 22, ink)
    text("WASD MOVE   SPACE JUMP   LMB PULSE   RMB ARC   TAB SCORES", 34, h - 27, 1, white)

    if not player.body and not winner then
        rect(cx - 133, cy - 49, 266, 83, ink)
        rect(cx - 133, cy - 49, 266, 2, red)
        if mode == "client" and not serverTime then
            centered("WAITING FOR MATCH", cx, cy - 22, 1.6, white)
        else
            centered("SIGNAL LOST", cx, cy - 31, 1.8, white)
            centered(string.format("RESPAWN IN %.1f", math.max(0, player.respawn - now)), cx, cy - 2, 1.2, muted)
        end
    end
    if winner or Input.down("tab") then
        rect(cx - 250, cy - 142, 500, 280, ink)
        rect(cx - 250, cy - 142, 500, 3, winner and winner.color or teal)
        local title = winner and winner.name .. " WINS" or "MATCH STANDINGS"
        centered(title, cx, cy - 120, 2.4, white)
        text("OPERATOR", cx - 202, cy - 76, 1, muted)
        text("FRAGS", cx + 23, cy - 76, 1, muted)
        text("DEATHS", cx + 117, cy - 76, 1, muted)
        for i, actor in ipairs(sorted) do
            local row = cy - 51 + (i - 1) * 34
            rect(cx - 217, row - 4, 434, 29, alpha(actor.color, 0.09))
            text(actor.name, cx - 202, row + 4, 1.45, actor.color)
            if mode ~= "offline" then
                local label = actor == player and "LOCAL" or (actor.human and "HUMAN" or "BOT")
                text(label, cx - 100, row + 7, 1, muted)
            end
            centered(tostring(actor.score), cx + 44, row + 4, 1.45, white)
            centered(tostring(actor.deaths), cx + 142, row + 4, 1.45, white)
        end
        if winner then
            local restart = mode == "client" and "WAITING FOR HOST" or "ENTER  NEW MATCH"
            centered(restart, cx, cy + 110, 1.15, muted)
        end
    end
end

local function start()
    mode = Network and Network.mode() or "offline"
    runBot = mode == "offline" and Game.headless()
    local localSlot = mode == "offline" and 1 or Network.localPlayer()
    local humans = mode == "offline" and {true, false, false, false} or Network.players()
    serverTime, lastSent = nil, nil
    yaw, pitch = 0, 0
    clientInput, prediction, replicatedOrbs = {jump = 0, pulse = 0, orb = 0}, {}, {}
    pickupOrder = {}
    math.randomseed(Game.seed())
    now, winner, lastFrag = 0, nil, nil
    kick, muzzle, hitFlash, damageFlash, motion, walkBlend = 0, 0, 0, 0, 0, 0
    totals = {kills = 0, respawns = 0, pulse = 0, orb = 0, hits = 0, pickups = 0}
    spawnPoints, actors, actorById, projectiles, pickups, effects = {}, {}, {}, {}, {}, {}
    for i = 1, 6 do
        spawnPoints[i] = Entity.position(assert(World.find("spawn-" .. i), "Missing spawn marker " .. i))
    end
    newActor("PILOT", teal, localSlot == 1)
    newActor("VANTA", amber, localSlot == 2)
    newActor("KESTREL", {0.66, 0.63, 1.00, 1}, localSlot == 3)
    newActor("ROOK", {1.00, 0.40, 0.52, 1}, localSlot == 4)
    player = actors[localSlot]
    for i, actor in ipairs(actors) do
        actor.spawn, actor.human = i, humans[i]
        actor.jump, actor.pulse, actor.orb = 0, 0, 0
        actor.angle, actor.pitch, actor.respawn = 0, 0, 0
        actor.hp, actor.cells, actor.orbs = rules.maxHealth, 48, 4
        actor.proxy = {}
        if mode ~= "client" then respawn(actor) end
    end
    addPickup("health-1", "health", teal)
    addPickup("health-2", "health", teal)
    addPickup("ammo-1", "ammo", amber)
    addPickup("ammo-2", "ammo", amber)
    ambient = Audio.play("sounds/ambient.wav", 0.25, true)
end

local function playerChanged(slot, human)
    if mode ~= "host" or type(slot) ~= "number" or slot % 1 ~= 0 or slot < 2 or slot > 4 then return end
    local actor = actors[slot]
    actor.human, actor.command, actor.inputSeq = human, nil, nil
    actor.jump, actor.pulse, actor.orb = 0, 0, 0
    actor.nextPlan = now
    Game.log(string.format("ARENA_PLAYER_%s slot=%d name=%s", human and "JOIN" or "LEAVE", slot, actor.name))
end

local function networkInput(slot, data, seq)
    if mode ~= "host" or type(slot) ~= "number" or slot % 1 ~= 0 or slot < 2 or slot > 4 then return end
    local actor = actors[slot]
    if not actor.human or not actor.body then return end
    if data == nil then
        actor.command = nil
        return
    end
    local command = wire.readInput(data)
    if not command or math.type(seq) ~= "integer" or seq < 1 or (actor.inputSeq and seq <= actor.inputSeq) then return end
    actor.command, actor.inputSeq = command, seq
end

local function saveSnapshot()
    if mode ~= "host" then return "" end
    local state = {
        now = now, winner = winner and winner.spawn or 0, pickups = 0,
        killer = lastFrag and lastFrag.killer or 0, victim = lastFrag and lastFrag.victim or 0,
        fragTime = lastFrag and lastFrag.time or 0, actors = {}, projectiles = {},
    }
    for i, pickup in ipairs(pickupOrder) do
        if now >= pickup.untilTime then state.pickups = state.pickups | (1 << (i - 1)) end
    end
    for i, actor in ipairs(actors) do
        local body, flags = actor.body, 0
        if body then flags = flags | wire.alive end
        if actor.human then flags = flags | wire.human end
        if body and Physics.grounded(body) then flags = flags | wire.grounded end
        -- A remote client sees even the host's corpse, which has no host-local visual.
        if not body and now < actor.respawn - 0.3 then flags = flags | wire.corpse end
        state.actors[i] = {flags = flags, hp = actor.hp, cells = actor.cells, orbs = actor.orbs,
            score = actor.score, deaths = actor.deaths, respawn = actor.respawn,
            angle = actor.angle, pitch = actor.pitch, position = body and Entity.position(body) or actor.deathPosition,
            velocity = body and Entity.velocity(body) or zero}
    end
    for id in pairs(projectiles) do
        state.projectiles[#state.projectiles + 1] = {id = id, position = Entity.position(id)}
    end
    return wire.packSnapshot(state)
end

local function reconcile(update, ack, snapshotTime)
    recordPrediction()
    -- One command is predicted per 60 Hz tick. The host can keep stepping
    -- the last command between packets, so its sequence alone is not a clock.
    if lastSent and ack and ack > 0 then
        if player.coveredSeq then
            local elapsed = math.floor((snapshotTime - serverTime) * 60 + 0.5)
            local covered = player.coveredSeq + elapsed
            -- A partial acknowledgement can also trail the simulated tick.
            -- Only use a history entry when that tick has actually run locally.
            if covered <= lastSent then ack = math.max(ack, covered) end
        end
        player.coveredSeq = ack
    end
    local current = Entity.position(player.body)
    local sample = math.type(ack) == "integer" and prediction[ack % 256]
    if not sample or sample.seq ~= ack then
        Entity.setPosition(player.body, update.position)
        Entity.setVelocity(player.body, update.velocity)
        return
    end
    local correction = sub(update.position, sample.position)
    if length(correction) > 2.5 then
        Entity.setPosition(player.body, update.position)
        Entity.setVelocity(player.body, update.velocity)
        prediction = {}
        lastSent = nil
        return
    end
    local velocityCorrection = sub(update.velocity, sample.velocity)
    Entity.setPosition(player.body, add(current, correction))
    Entity.setVelocity(player.body, add(Entity.velocity(player.body), velocityCorrection))
    -- Pending samples were measured before this correction. Keep their displacement
    -- relative to the acknowledged prediction when a later acknowledgement arrives.
    for index, pending in pairs(prediction) do
        if pending.seq < ack then
            prediction[index] = nil
        else
            pending.position = add(pending.position, correction)
            pending.velocity = add(pending.velocity, velocityCorrection)
        end
    end
end

local function updateReplica(actor, update, ack, matchEnded, snapshotTime)
    local changedLife = actor.deaths ~= update.deaths
    actor.human = update.flags & wire.human ~= 0
    actor.hp, actor.cells, actor.orbs = update.hp, update.cells, update.orbs
    actor.score, actor.deaths, actor.respawn = update.score, update.deaths, update.respawn
    if update.flags & wire.alive == 0 then
        if actor.body then
            World.destroy(actor.body)
            actor.body = nil
        end
        if actor == player then
            prediction, lastSent = {}, nil
            if not serverTime then Camera.setPosition(add(update.position, v(0, 0, rules.eye))) end
        elseif update.flags & wire.corpse ~= 0 then
            paintActor(actor, update.position, update.angle)
            if changedLife or not serverTime then
                Animation.stop(actor.visual)
                playMotion(actor, "Death", false, 1, 0)
                actor.corpseVisible = true
                Entity.setVisible(actor.visual, true)
            end
        elseif update.flags & wire.corpse == 0 and not actor.corpseVisible then
            Entity.setVisible(actor.visual, false)
        end
        return
    end

    local arrived = not actor.body or changedLife
    if arrived then
        if actor.body then World.destroy(actor.body) end
        spawnBody(actor, update.position, actor == player)
        actor.angle = update.angle
        if actor.visual then
            actor.clip, actor.airborne, actor.corpseVisible = nil, false, false
            playMotion(actor, "Idle", true, 1, 0)
            Entity.setVisible(actor.visual, true)
        end
    end
    if actor == player then
        if arrived then
            yaw, pitch = update.angle % 360, clamp(update.pitch, -83, 83)
            player.coveredSeq = nil
            kick, damageFlash, hitFlash = 0, 0, 0
            prediction, lastSent = {}, nil
        end
        if arrived or matchEnded then
            Entity.setPosition(actor.body, update.position)
            Entity.setVelocity(actor.body, matchEnded and zero or update.velocity)
        else
            reconcile(update, ack, snapshotTime)
        end
    else
        actor.facingFrom = actor.angle
        actor.facingDelta = (update.angle - actor.angle + 180) % 360 - 180
        actor.grounded = update.flags & wire.grounded ~= 0
        Entity.setVelocity(actor.body, update.velocity)
        lerpProxy(actor.proxy, actor.body, update.position)
    end
end

local function loadSnapshot(data, ack)
    if mode ~= "client" then return end
    local state = wire.readSnapshot(data)
    if not state or (serverTime and state.now <= serverTime) then return end

    if not serverTime then Game.log(string.format("ARENA_SNAPSHOT local=%d", player.spawn)) end
    local nextWinner = actors[state.winner]
    if nextWinner and not winner then sound("victory", 0.8) end
    winner = nextWinner
    for i, update in ipairs(state.actors) do updateReplica(actors[i], update, ack, winner ~= nil, state.now) end
    for i, pickup in ipairs(pickupOrder) do pickup.active = state.pickups & (1 << (i - 1)) ~= 0 end
    local visible = {}
    for _, projectile in ipairs(state.projectiles) do
        local orb = replicatedOrbs[projectile.id]
        if not orb then
            orb = {id = shape("arc-orb", projectile.position, {0.28, 0.28, 0.28}, amber)}
            replicatedOrbs[projectile.id] = orb
        end
        lerpProxy(orb, orb.id, projectile.position)
        visible[projectile.id] = true
    end
    for id, orb in pairs(replicatedOrbs) do
        if not visible[id] then
            World.destroy(orb.id)
            replicatedOrbs[id] = nil
        end
    end
    local killer, victim = actors[state.killer], actors[state.victim]
    if killer and victim then
        lastFrag = {text = killer.name .. " > " .. victim.name,
            time = now - (state.now - state.fragTime), color = killer.color}
    end
    player.respawn = now + (player.respawn - state.now)
    serverTime = state.now
end

local function networkEvent(data)
    if mode ~= "client" then return end
    local kind, slot, other, point, target = wire.readEvent(data)
    if not kind then return end
    local actor, attacker = actors[slot], actors[other]
    if kind == wire.pulse or kind == wire.pulseHit then
        pulseEffects(actor, point, target, unit(sub(target, point)), kind == wire.pulseHit, true)
    elseif kind == wire.orb then
        orbEffects(actor, point, target, true)
    elseif kind == wire.burst then
        burstEffects(point)
    elseif kind == wire.damage or kind == wire.death then
        if actor == player then damageFlash = 0.52 end
        if attacker == player then
            hitFlash = 0.18
            sound("impact", 0.35)
        elseif actor == player then
            sound("impact", 0.32)
        end
        if kind == wire.death then
            makeEffect("fighter-discharge", point, {0.95, 0.95, 1.2}, actor.color, 0.19)
        elseif actor.visual and actor.body then
            Animation.overlay(actor.visual, "Hit", upperBody)
        end
    elseif kind == wire.respawn then
        sound("respawn", actor == player and 0.55 or 0.32, point)
    elseif kind == wire.pickup then
        sound("pickup", actor == player and 0.62 or 0.22, point)
    end
end


return {
    OnStart = start,
    OnNetworkInput = networkInput,
    OnSaveSnapshot = saveSnapshot,
    OnLoadSnapshot = loadSnapshot,
    OnNetworkEvent = networkEvent,
    OnPlayerJoined = function(slot) playerChanged(slot, true) end,
    OnPlayerLeft = function(slot) playerChanged(slot, false) end,
    OnUpdate = update,
    OnCollision = collision,
    OnDraw = hud,
    OnStop = function() Audio.stop(ambient) end,
}
