local helper = require('lib.helper')
local player
local trigger
local wall
local actor
local timerFired = false
local nestedTimerFired = false
local contactSeen = false
local updates = 0

return {
    OnStart = function()
        assert(helper.marker == 54, 'require did not load the game module')
        player = World.spawn { name = 'player', position = {0, 0, 1}, size = {1, 1, 1}, dynamic = true }
        trigger = World.spawn { name = 'pickup', position = {2, 0, 1}, size = {1, 1, 1}, trigger = true }
        wall = World.spawn { name = 'wall', position = {5, 0, 1}, size = {1, 4, 4}, solid = true }
        assert(World.find('player') == player and Entity.exists(player))
        assert(World.find('unknown') == nil)
        assert(Entity.position(player).z == 1)
        assert(#Animation.clips(player) == 0)
        assert(Animation.current(player) == nil and not Animation.finished(player))
        local ok, err = pcall(Animation.play, player, 'Idle')
        assert(not ok and err:find('animation'))
        ok, err = pcall(World.spawn, { name = 'broken', animation = {clip = 'Idle'} })
        assert(not ok and err:find('mesh') and World.find('broken') == nil)
        ok, err = pcall(World.spawn, { animation = {} })
        assert(not ok and err:find('animation.clip', 1, true))

        actor = World.find('animated')
        local clips = Animation.clips(actor)
        assert(#clips == 2 and clips[1] == 'Idle' and clips[2] == 'Move')
        assert(Animation.current(actor) == 'Idle')
        local spine = Animation.bonePosition(actor, 'Spine')
        assert(spine.y == 10 and spine.y == spine[2])
        ok, err = pcall(Animation.play, actor, 'Missing')
        assert(not ok and err:find('Missing') and Animation.current(actor) == 'Idle')
        ok, err = pcall(Animation.bonePosition, actor, 'Missing')
        assert(not ok and err:find('Missing'))
        Animation.overlay(actor, 'Move')
        assert(Animation.current(actor) == 'Idle')
        Animation.stop(actor)
        assert(Animation.current(actor) == nil and not Animation.finished(actor))

        local hit = Physics.raycast({0, 0, 1}, {2, 0, 0}, 10, player)
        assert(hit and hit.entity == wall and math.abs(hit.distance - 4.5) < 0.001)
        assert(hit.position.x == hit.position[1] and hit.normal.x < 0)
        local timer = Game.after(0, function() error('cancelled callback fired') end)
        Game.cancel(timer)
        Game.after(0.01, function()
            timerFired = true
            Game.after(0, function() nestedTimerFired = true end)
        end)
    end,

    OnUpdate = function(dt)
        updates = updates + 1
        assert(dt > 0)
        if updates == 1 then
            assert(timerFired and not nestedTimerFired)
            Animation.play(actor, 'Move', {loop = false})
            Animation.setSpeed(actor, 120)
            Physics.move(player, {x = 600, y = 0, z = 0})
            assert(Input.down('w') and Input.pressed('W'))
            local dx, dy = Input.mouseDelta()
            assert(dx == 3 and dy == -2)
            assert(Game.headless() and Game.time() > 0)
            Camera.setPosition({3, 4, 5})
            Camera.setRotation(30, 15)
        else
            assert(nestedTimerFired and contactSeen)
            assert(Animation.finished(actor))
            assert(math.abs(Animation.bonePosition(actor, 'Spine').x - 4) < 0.001)
            Animation.play(actor, 'Move', {loop = false})
            assert(Animation.finished(actor), 'same clip restarted without restart=true')
            Animation.play(actor, 'Move', {loop = false, speed = 120, restart = true})
            assert(not Animation.finished(actor))
            Animation.pause(actor, true)
            local x = Entity.position(player).x
            assert(x < 4.1 and x > 3.9)
            World.destroy(player)
            assert(not Entity.exists(player))
            Game.changeScene('other.json')
            Game.restart()
        end
    end,

    OnDraw = function()
        assert(not Animation.finished(actor), 'paused animation advanced')
        assert(math.abs(Animation.bonePosition(actor, 'Spine').x) < 0.001)
        UI.text('lua test', 10, 20, 2, {1, 1, 1, 1})
        UI.rect(2, 3, 4, 5, {1, 0, 0})
    end,

    OnCollision = function(a, b)
        if a == player and b == trigger then
            contactSeen = true
        end
    end,

    OnStop = function()
        Game.quit()
    end,
}
