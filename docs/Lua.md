# Lua game scripts

Each scene starts a Lua 5.4 instance. Set `script` in `game.json` to the Lua entry file relative to the game directory. The entry may return a callback table or declare the callbacks as global functions. Every callback is optional.

```lua
local player

return {
    OnStart = function()
        player = assert(World.find('Player'), 'scene needs an entity named Player')
    end,

    OnUpdate = function(dt)
        local speed = Input.down('w') and 6 or 0
        Physics.move(player, {speed, 0, 0})
        Camera.setPosition(Entity.position(player))
        if Input.pressed('space') then Physics.jump(player, 8) end
    end,

    OnDraw = function()
        local width, height = UI.canvasSize()
        UI.crosshair(width / 2, height / 2, 20)
    end,
}
```

`OnStart()` runs after the engine loads the scene. The engine advances simulation at 60 ticks per second. On a tick it runs due timers, calls `OnUpdate(dt)`, advances physics and animation, then calls `OnCollision(a, b)` for contacts. `a` is the moving entity and `b` is the other entity. Contacts include trigger overlaps, which can occur again on subsequent ticks. Destroying a contact participant can suppress later contacts involving it during the same tick. The engine calls `OnDraw()` before drawing the HUD and calls `OnStop()` when leaving the scene. Scene transitions and restarts create a fresh Lua instance and discard existing timer state.

`require('lib.example')` searches for `lib/example.lua` and `lib/example/init.lua` in the entry script’s directory and then the game directory. The runtime provides the Lua base, package, coroutine, table, string, math, and UTF-8 libraries. File execution functions and native module loading are disabled. Script failures include the callback name and Lua source lines when available.

## Values

Entity IDs are integers. Positions and directions use +X forward, +Y right, and +Z up. Vectors accept `{x, y, z}` or `{x = 0, y = 0, z = 0}`. A missing vector component defaults to zero. Returned vectors support both indexed and named access. Colors use `{r, g, b, a}` or named components between zero and one. Missing color components default to one. Rotation angles are in degrees. Rotation vectors use `{pitch, yaw, roll}` or the corresponding named fields. A scalar rotation is treated as yaw.

## World and entities

| Function | Behavior |
| --- | --- |
| `World.find(name)` | Returns the ID of an entity with that name, or `nil`. |
| `World.spawn(fields)` | Creates an entity and returns its ID. |
| `World.destroy(id)` | Removes an entity. |
| `Entity.exists(id)` | Returns whether the ID refers to a live entity. |
| `Entity.name(id)`, `Entity.tag(id)` | Return the entity’s name or tag. |
| `Entity.position(id)`, `Entity.velocity(id)` | Return the entity’s position or velocity. |
| `Entity.setPosition(id, position)` | Sets the center position directly. |
| `Entity.move(id, delta)` | Adds a displacement directly to the center position. |
| `Entity.setVelocity(id, velocity)` | Sets all velocity components, including the vertical component. |
| `Entity.setRotation(id, rotation)` | Sets the visual rotation. Collision boxes remain axis-aligned. |
| `Entity.setVisible(id, visible)` | Controls rendering. |
| `Entity.setColor(id, color)` | Sets the render color. |

Fields for `World.spawn` are `name`, `tag`, `position`, `size`, `velocity`, `rotation`, `yaw`, `color`, `mesh`, `texture`, `animation`, `visible`, `solid`, `trigger`, `dynamic`, `gravity`, and `owner`. Size gives the full dimensions of the collision box. `mesh` and `texture` are paths relative to the game directory. The default entity is a visible, solid, static white unit box at the origin. Set `dynamic = true` for physics-driven motion. Gravity is a positive downward acceleration. `owner` is an entity ID and allows a projectile to ignore its originator in collision detection. Use `yaw` to override the yaw component in `rotation`.

## Skeletal animation

Start a clip when spawning a skinned model with `animation = {clip = 'Idle', loop = true, speed = 1}`. Only `clip` is required. Clip and bone names match the asset and are case-sensitive. Playback speed is a nonnegative multiplier, and fade lengths are nonnegative and measured in seconds. Animations advance with the simulation in both headless and rendered sessions.

| Function | Behavior |
| --- | --- |
| `Animation.clips(id)` | Returns the mesh's clip names in asset order, or an empty table if the entity has no rig. |
| `Animation.play(id, clip[, options])` | Plays the base clip. Options default to `{loop = true, fade = 0, speed = 1, restart = false}`. Playing the same clip preserves its time unless `restart = true`. |
| `Animation.stop(id)` | Stops playback and restores the bind pose. |
| `Animation.pause(id, paused)` | Pauses or resumes playback using a boolean. |
| `Animation.setSpeed(id, speed)` | Changes the base clip's playback speed. An overlay plays at its authored speed even when the base speed is zero. |
| `Animation.current(id)` | Returns the current base clip name, or `nil`. |
| `Animation.finished(id)` | Returns whether the current non-looping base clip reached its end. |
| `Animation.overlay(id, clip[, options])` | Plays a one-shot clip on the `root` bone and its descendants. Options default to `{root = 'Spine', fade = 0.05}`. |
| `Animation.bonePosition(id, bone)` | Returns the posed bone's world position as a vector. |

Animation changes and bone queries require an animated mesh. An invalid entity ID, clip name, or bone name raises a Lua error.

## Physics

| Function | Behavior |
| --- | --- |
| `Physics.move(id, velocity)` | Sets horizontal velocity for the next physics step. |
| `Physics.jump(id, speed)` | Gives a grounded entity upward velocity. |
| `Physics.grounded(id)` | Returns whether the entity is grounded. |
| `Physics.raycast(origin, direction, range[, ignoreId])` | Returns the nearest solid hit as `{entity, distance, position, normal}`, or `nil`. Triggers are excluded. |
| `Physics.path(from, to)` | Returns a list of positions along the route through scene waypoints. |

## Input and camera

| Function | Behavior |
| --- | --- |
| `Input.down(key)` | Returns whether the key is held. |
| `Input.pressed(key)`, `Input.released(key)` | Return key transitions for the current tick. |
| `Input.mouseDelta()` | Returns `dx, dy`, the relative mouse motion for the current tick. |
| `Camera.setPosition(position)` | Sets the camera position. |
| `Camera.setRotation(yaw, pitch)` | Sets the camera orientation. |
| `Camera.setFov(degrees)` | Sets the camera field of view. |

Input key names are case-insensitive. Common keys include `w`, `space`, `shift`, `ctrl`, `escape`, `up`, `down`, `left`, `right`, and `mouse1` through `mouse3` for the left, right, and middle buttons.

## HUD and audio

HUD coordinates are pixels measured from the top left. Omit the color argument for white. Queue draw commands in `OnDraw()`.

| Function | Behavior |
| --- | --- |
| `UI.canvasSize()` | Returns `width, height` in pixels. |
| `UI.text(text, x, y[, scale[, color]])` | Draws bitmap text at the given position. Scale defaults to one. |
| `UI.rect(x, y, width, height[, color])` | Draws a filled rectangle. |
| `UI.image(path, x, y, width, height[, color])` | Draws a game-relative image with an optional tint. |
| `UI.line(x, y, x2, y2[, color])` | Draws a line between two points. |
| `UI.crosshair(x, y, size[, color])` | Draws a crosshair centered at the given point. |
| `Audio.play(path[, volume[, loop[, position]]])` | Plays a game-relative sound and returns a playback handle. Volume defaults to one. Supply a position for spatial audio. |
| `Audio.stop([handle])` | Stops the given sound. A zero or omitted handle stops all sounds. |

## Game lifecycle and timers

| Function | Behavior |
| --- | --- |
| `Game.restart()` | Reloads the current scene on the next tick. |
| `Game.changeScene(path)` | Loads a scene relative to the game directory on the next tick. |
| `Game.quit()` | Requests exit from the player. |
| `Game.time()` | Returns the current scene's simulation time in seconds. |
| `Game.headless()` | Returns whether the player was started with `--headless`. |
| `Game.seed()` | Returns the integer seed supplied to the player. Pass it to `math.randomseed()` for repeatable gameplay. |
| `Game.log(text)` | Writes text to standard output. |
| `Game.after(seconds, callback)` | Schedules a single callback and returns a timer handle. A zero-delay timer runs on the next update. |
| `Game.cancel(handle)` | Cancels a pending timer and returns whether it was found. |

## LAN networking

Set `"multiplayer": true` in `game.json` to enable LAN sessions. The host runs the authoritative simulation. Games define the binary formats for player input, snapshots, and events. Lua strings preserve all payload bytes, including zero bytes. Slots are numbered 1 through 4, with the host in slot 1. Games can use unoccupied slots for bots.

| Function | Behavior |
| --- | --- |
| `Network.mode()` | Returns `offline`, `host`, `connecting`, or `client`. |
| `Network.localPlayer()` | Returns the local slot. Returns 1 offline and while connecting. |
| `Network.players()` | Returns four booleans indexed by slot. `true` identifies an occupied human slot. Offline, only slot 1 is occupied. While connecting, all four are `false`. |
| `Network.host(port)` | Opens a LAN session on the given UDP port. The game must enable networking, and the session must be offline. |
| `Network.join(address, port)` | Starts joining a host at a numeric IPv4 address and UDP port. The game must enable networking, and the session must be offline. |
| `Network.leave()` | Leaves the current session and returns to offline mode. |
| `Network.sendInput(data)` | Sends up to 256 bytes from a connected client and returns the input sequence number. |
| `Network.sendEvent(data)` | Broadcasts up to 768 bytes from the host to connected clients. |

Ports are integers from 1 to 65535. Invalid arguments, local setup failures, and sending in the wrong mode raise Lua errors. Use `pcall` to handle setup errors in a menu. A remote rejection or timeout arrives via `OnDisconnected(reason)`.

| Callback | Arguments and timing |
| --- | --- |
| `OnConnected(slot)` | A client completed the handshake and was assigned `slot`. |
| `OnDisconnected(reason)` | A connection attempt or remote session ended. `reason` is a string. |
| `OnPlayerJoined(slot)` | A remote human took a slot. |
| `OnPlayerLeft(slot)` | A remote human vacated a slot. |
| `OnNetworkInput(slot, data, seq)` | The host received input `data` with sequence `seq` from `slot`. When input goes stale, `data` is `nil` and `seq` is the last received sequence for that slot. Clear held input for that slot until new input arrives. |
| `OnSaveSnapshot()` | The host serializes simulation state to a binary string of up to 32,768 bytes. It runs at 20 Hz after the tick's collision callbacks. Return an empty string to skip publishing a new snapshot. |
| `OnLoadSnapshot(data, ackSeq)` | The client received an authoritative snapshot. `ackSeq` identifies the last input sequence the host acknowledged for that client. |
| `OnNetworkEvent(data)` | The client received a game-defined event from the host. |
