local seed, yaw, pitch
local walker, markers, visited, lastMarker
local names = {"WEST GATE", "CLAY STEPS", "EAST COURT", "SUN WALL", "JADE ARCH"}
local ivory = {1, 0.94, 0.81, 1}
local jade = {0.40, 0.93, 0.78, 1}
local muted = {0.79, 0.85, 0.80, 1}
local ink = {0.072, 0.13, 0.16, 0.90}

local function start()
    seed, yaw, pitch = Game.seed(), 0, 0
    visited, lastMarker, markers = 0, nil, {}
    walker = World.spawn{
        name = "visitor", position = {-9, 0, 0.94}, size = {0.72, 0.72, 1.80},
        visible = false, solid = true, dynamic = true, gravity = 22,
    }
    for i, name in ipairs(names) do
        local id = assert(World.find("marker-" .. i))
        local position = Entity.position(id)
        local lantern = World.spawn{
            name = "lantern-" .. i, position = {position.x, position.y, 0.78},
            size = {0.35, 0.35, 0.47}, color = {0.21, 0.67, 0.57, 1}, solid = false,
        }
        local cap = World.spawn{
            name = "lantern-cap-" .. i, position = {position.x, position.y, 1.08},
            size = {0.43, 0.43, 0.07}, color = jade, solid = false,
        }
        markers[id] = {lantern = lantern, cap = cap, position = position, name = name, visit = false}
    end
end

local function directions()
    local angle = math.rad(yaw)
    return math.cos(angle), math.sin(angle)
end

local function update()
    if Input.pressed("escape") then Game.quit() end
    if Input.pressed("r") then Game.restart() end
    local dx, dy = Input.mouseDelta()
    yaw = (yaw + dx * 0.115) % 360
    pitch = math.max(-83, math.min(83, pitch - dy * 0.115))
    local fx, fy = directions()
    local f, s = 0, 0
    if Input.down("w") or Input.down("up") then f = f + 1 end
    if Input.down("s") or Input.down("down") then f = f - 1 end
    if Input.down("d") or Input.down("right") then s = s + 1 end
    if Input.down("a") or Input.down("left") then s = s - 1 end
    local speed = (Input.down("shift") and 7 or 4.9) / math.max(1, math.sqrt(f * f + s * s))
    Physics.move(walker, {(f * fx - s * fy) * speed, (f * fy + s * fx) * speed, 0})
    if Input.pressed("space") then Physics.jump(walker, 7.6) end

    local now = Game.time()
    for _, marker in pairs(markers) do
        local x, y = marker.position.x, marker.position.y
        local bob = math.sin(now * 2.4 + x * 0.24 + y * 0.18 + seed * 0.1) * 0.13
        Entity.setPosition(marker.lantern, {x, y, 0.78 + bob})
        Entity.setPosition(marker.cap, {x, y, 1.05 + bob})
        Entity.setRotation(marker.lantern, now * 52)
        Entity.setRotation(marker.cap, now * 52)
    end
end

local function collision(a, b)
    local marker
    if a == walker then marker = markers[b] end
    if b == walker then marker = markers[a] end
    if not marker or marker.visit then return end
    visited = visited + 1
    marker.visit, lastMarker = true, marker.name
    Entity.setColor(marker.lantern, {1, 0.59, 0.25, 1})
    Entity.setColor(marker.cap, {1, 0.86, 0.52, 1})
    if visited == #names then Game.log("COURTYARD_COMPLETE markers=5") end
end

local function draw()
    local position = Entity.position(walker)
    Camera.setPosition({position.x, position.y, position.z + 0.67})
    Camera.setRotation(yaw, pitch)
    local width, height = UI.canvasSize()
    local k = math.min(width / 1280, height / 720)
    local function rect(x,y,w,h,color) UI.rect(x*k,y*k,w*k,h*k,color) end
    local function text(value,x,y,size,color) UI.text(value,x*k,y*k,size*k,color) end
    rect(26, 26, 300, 78, ink)
    rect(26, 26, 3, 78, jade)
    text("THE COURTYARD", 40, 37, 1.75, ivory)
    text(string.format("LANTERNS VISITED  %d / %d", visited, #names), 40, 60, 1.15, jade)
    text(lastMarker or "WALK THROUGH EACH JADE LANTERN", 40, 81, 1, muted)
    if visited == #names then text("COURTYARD COMPLETE", 344, 39, 1.35, ivory) end
    UI.crosshair(width / 2, height / 2, 4 * k, {1, 0.96, 0.87, 0.75})
    local footer = height / k - 51
    rect(26, footer - 8, 356, 34, ink)
    text("WASD MOVE    SPACE JUMP    R RESET", 39, footer + 2, 1.15, ivory)
end

return {OnStart = start, OnUpdate = update, OnCollision = collision, OnDraw = draw}
