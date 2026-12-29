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
local upperBody = {root = "Spine", fade = 0.05}
local spawnPoints, pickups, actors, actorById, projectiles
local winner, lastFrag, now, player, runBot, ambient, totals, effects
local yaw, pitch, kick, muzzle, hitFlash, damageFlash, motion, walkBlend

local function v(x, y, z) return {x = x, y = y, z = z} end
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

local function animateActor(actor)
    local velocity = Entity.velocity(actor.body)
    if not Physics.grounded(actor.body) then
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

local function respawn(actor)
    local position = bestSpawn(actor)
    actor.body = World.spawn{
        name = "fighter-" .. actor.name, position = position, size = rules.body,
        dynamic = true, gravity = rules.gravity, solid = true, visible = false,
    }
    actorById[actor.body] = actor
    actor.hp, actor.cells, actor.orbs = rules.maxHealth, 48, 4
    actor.cooldown, actor.invulnerable = now + 0.4, now + 0.8
    actor.nextPlan, actor.route, actor.waypoint = 0, {}, 1
    actor.target, actor.goal = nil, nil
    actor.strafe = math.random(0, 1) == 0 and -1 or 1
    actor.angle = math.deg(math.atan(-position.y, -position.x))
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
    end
end

local function makeEffect(name, position, size, color, ttl)
    local id = shape(name, position, size, color)
    effects[#effects + 1] = {id = id, untilTime = now + ttl}
    return id
end

local function fireVisual(actor, clip, direction, tint)
    if not actor.visual then return nil end
    local angle = math.deg(math.atan(direction.y, direction.x))
    paintActor(actor, Entity.position(actor.body), angle)
    Animation.overlay(actor.visual, clip, upperBody)
    local point = Animation.bonePosition(actor.visual, "Muzzle")
    local flash = makeEffect("bot-muzzle-flash", point, {0.23, 0.13, 0.13}, tint, 0.055)
    Entity.setRotation(flash, v(math.deg(math.atan(direction.z, length(flat(direction)))), angle, 0))
    return point
end

local function updateCorpse(actor, dt)
    local corpse = actor.corpse
    if Animation.finished(actor.visual) then
        Entity.setVisible(actor.visual, false)
        actor.corpse = nil
        return
    end
    if corpse.velocity > 0 or corpse.position.z > corpse.floor then
        corpse.velocity = corpse.velocity - rules.gravity * dt
        corpse.position.z = math.max(corpse.floor, corpse.position.z + corpse.velocity * dt)
        paintActor(actor, corpse.position, actor.angle)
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
        if actor.visual then Animation.overlay(actor.visual, "Hit", upperBody) end
        return
    end

    local position = Entity.position(actor.body)
    local verticalSpeed = actor.visual and Entity.velocity(actor.body).z
    actorById[actor.body] = nil
    World.destroy(actor.body)
    actor.body = nil
    actor.deathTime = now
    actor.respawn = now + 1.65
    actor.deaths = actor.deaths + 1
    if actor.visual then
        local support = Physics.raycast(position, v(0, 0, -1), 50)
        local floor = support and math.min(position.z, support.position.z + halfBodyHeight) or -math.huge
        actor.corpse = {position = position, velocity = verticalSpeed, floor = floor}
        paintActor(actor, position, actor.angle)
        Animation.stop(actor.visual)
        playMotion(actor, "Death", false, 1, 0)
        local spark = add(add(position, mul(look(actor.angle, 0), 0.28)), v(0, 0, 0.26))
        makeEffect("fighter-spark", spark, {0.17, 0.12, 0.17}, actor.color, 0.10)
    else
        makeEffect("fighter-discharge", position, {0.95, 0.95, 1.2}, actor.color, 0.19)
    end
    if attacker and attacker ~= actor then
        attacker.score = attacker.score + 1
        totals.kills = totals.kills + 1
        lastFrag = {text = attacker.name .. " > " .. actor.name, time = now, color = attacker.color}
        if attacker.score == rules.fragLimit then endMatch(attacker) end
    end
end

local function firePulse(actor, direction)
    if actor.cells < 1 then return false end
    actor.cells = actor.cells - 1
    actor.cooldown = now + (actor == player and 0.24 or 0.39)
    totals.pulse = totals.pulse + 1
    local origin = eyes(actor)
    local hit = Physics.raycast(origin, direction, 56, actor.body)
    local point = hit and hit.position or add(origin, mul(direction, 52))
    local span = length(sub(point, origin))
    sound("pulse", actor == player and 0.54 or 0.22, origin)
    if actor == player then kick, muzzle = 13, 0.07 end

    local start = actor == player and 0.72 or 0.55
    local cross = v(-direction.y, direction.x, 0)
    local offset = add(mul(cross, actor == player and 0.23 or 0.15), v(0, 0, -0.18))
    local muzzlePoint = fireVisual(actor, "FirePulse", direction, white)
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
    if hit then
        makeEffect("pulse-spark", point, {0.16, 0.16, 0.16}, white, 0.10)
        local target = actorById[hit.entity]
        if target then damage(target, rules.pulseDamage, actor) end
    end
    return true
end

local function fireOrb(actor, direction)
    if actor.orbs < 1 then return false end
    actor.orbs = actor.orbs - 1
    actor.cooldown = now + (actor == player and 0.72 or 1.18)
    totals.orb = totals.orb + 1
    local origin = eyes(actor)
    local id = World.spawn{
        name = "arc-orb", position = origin, size = {0.28, 0.28, 0.28},
        color = amber, solid = true, dynamic = true, owner = actor.body,
        velocity = mul(direction, 22),
    }
    projectiles[id] = {owner = actor, endTime = now + 2.4}
    sound("orb", actor == player and 0.61 or 0.28, origin)
    if actor == player then kick, muzzle = 24, 0.13 end
    fireVisual(actor, "FireOrb", direction, amber)
    return true
end

local function burst(id, direct)
    local projectile = projectiles[id]
    if not projectile then return end
    local position = Entity.position(id)
    projectiles[id] = nil
    World.destroy(id)
    makeEffect("orb-burst", position, {0.67, 0.67, 0.67}, amber, 0.15)
    makeEffect("orb-core", position, {0.28, 0.28, 0.87}, white, 0.10)
    sound("burst", 0.36, position)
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
end

local function collision(a, b)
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
    if actor == player then
        yaw, pitch = actor.angle, math.deg(math.asin(clamp(facing.z, -1, 1)))
        walkBlend = length(movement) * 0.88
    end
end

local function playerMove(dt)
    local dx, dy = Input.mouseDelta()
    yaw = (yaw + dx * 0.115) % 360
    pitch = clamp(pitch - dy * 0.115, -83, 83)
    local direction, right = look(yaw, 0), look(yaw + 90, 0)
    local move = v(0, 0, 0)
    if Input.down("w") or Input.down("up") then move = add(move, direction) end
    if Input.down("s") or Input.down("down") then move = sub(move, direction) end
    if Input.down("d") or Input.down("right") then move = add(move, right) end
    if Input.down("a") or Input.down("left") then move = sub(move, right) end
    local speed = Input.down("shift") and rules.sprint or rules.walk
    Physics.move(player.body, mul(unit(move), speed))
    if Input.pressed("space") then Physics.jump(player.body, rules.jump) end
    local walkGoal = length(move) > 0 and Physics.grounded(player.body) and 1 or 0
    walkBlend = walkBlend + (walkGoal - walkBlend) * math.min(1, dt * 11)
    if now >= player.cooldown then
        local aim = look(yaw, pitch)
        if Input.down("mouse2") or Input.pressed("mouse2") then fireOrb(player, aim)
        elseif Input.down("mouse1") or Input.pressed("mouse1") then firePulse(player, aim) end
    end
end

local function update(dt)
    now = now + dt
    if Input.pressed("escape") then Game.quit() end
    if Input.pressed("r") or (winner and Input.pressed("enter")) then Game.restart() end
    for _, actor in ipairs(actors) do
        if actor.corpse then updateCorpse(actor, dt) end
    end
    if winner then return end

    kick = math.max(0, kick - dt * 114)
    muzzle = math.max(0, muzzle - dt)
    hitFlash = math.max(0, hitFlash - dt)
    damageFlash = math.max(0, damageFlash - dt * 1.6)
    motion = motion + dt * 11

    for _, actor in ipairs(actors) do
        if not actor.body and now >= actor.respawn then respawn(actor) end
        if actor.body then
            if actor ~= player or runBot then botMove(actor, dt) else playerMove(dt) end
        end
        if winner then break end
    end
    for id, projectile in pairs(projectiles) do
        if now >= projectile.endTime then burst(id) end
    end
    for i = #effects, 1, -1 do
        local effect = effects[i]
        if now >= effect.untilTime then
            World.destroy(effect.id)
            table.remove(effects, i)
        end
    end
    for _, pickup in pairs(pickups) do
        local active = now >= pickup.untilTime
        for _, part in ipairs(pickup.parts) do
            if active then
                Entity.setPosition(part.id, add(pickup.position, v(0, 0, part.offset + math.sin(now * 3) * 0.14)))
                Entity.setRotation(part.id, now * 66)
            end
            Entity.setVisible(part.id, active)
        end
    end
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
        centered("SIGNAL LOST", cx, cy - 31, 1.8, white)
        centered(string.format("RESPAWN IN %.1f", math.max(0, player.respawn - now)), cx, cy - 2, 1.2, muted)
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
            centered(tostring(actor.score), cx + 44, row + 4, 1.45, white)
            centered(tostring(actor.deaths), cx + 142, row + 4, 1.45, white)
        end
        if winner then centered("ENTER  NEW MATCH", cx, cy + 110, 1.15, muted) end
    end
end

local function start()
    runBot = Game.headless()
    math.randomseed(Game.seed())
    now, winner, lastFrag = 0, nil, nil
    kick, muzzle, hitFlash, damageFlash, motion, walkBlend = 0, 0, 0, 0, 0, 0
    totals = {kills = 0, respawns = 0, pulse = 0, orb = 0, hits = 0, pickups = 0}
    spawnPoints, actors, actorById, projectiles, pickups, effects = {}, {}, {}, {}, {}, {}
    for i = 1, 6 do
        spawnPoints[i] = Entity.position(assert(World.find("spawn-" .. i), "Missing spawn marker " .. i))
    end
    player = newActor("PILOT", teal, true)
    newActor("VANTA", amber)
    newActor("KESTREL", {0.66, 0.63, 1.00, 1})
    newActor("ROOK", {1.00, 0.40, 0.52, 1})
    for i, actor in ipairs(actors) do
        actor.spawn = i
        respawn(actor)
    end
    addPickup("health-1", "health", teal)
    addPickup("health-2", "health", teal)
    addPickup("ammo-1", "ammo", amber)
    addPickup("ammo-2", "ammo", amber)
    ambient = Audio.play("sounds/ambient.wav", 0.25, true)
end

return {
    OnStart = start,
    OnUpdate = update,
    OnCollision = collision,
    OnDraw = hud,
    OnStop = function() Audio.stop(ambient) end,
}
