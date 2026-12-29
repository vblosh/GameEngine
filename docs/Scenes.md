# Scenes

The `scene` field in a game manifest names a JSON file relative to the game
folder. Coordinates follow +X forward, +Y right and +Z up. Positions and sizes
are in world units. Angles and field of view are in degrees. Colors are RGB or
RGBA arrays with channel values from 0 to 1. Omitted alpha defaults to 1.

```json
{
  "background": [0.06, 0.08, 0.13],
  "camera": { "position": [-4, 0, 1.6], "yaw": 0, "pitch": 0, "fov": 80 },
  "lights": [
    { "position": [0, 0, 4], "color": [1, 0.85, 0.65], "radius": 10, "intensity": 1 }
  ],
  "entities": [
    { "name": "floor", "position": [0, 0, -0.5], "size": [20, 20, 1] },
    { "name": "spawn", "tag": "spawnpoint", "position": [-3, 0, 0.9],
      "visible": false, "solid": false },
    { "name": "checkpoint", "position": [3, 0, 1], "size": [1, 2, 2],
      "visible": false, "trigger": true }
  ],
  "waypoints": [[-3, 0, 0.9], [3, 0, 0.9]],
  "edges": [[0, 1]]
}
```

Each top-level field is optional. The camera defaults to the origin at zero
yaw and pitch with an 80° field of view. Each light defaults to the origin
with white color, radius 10 and intensity 1.

| Entity field | Meaning | Default |
|---|---|---|
| `name`, `tag` | Name for lookup and a label available to scripts | Empty strings |
| `position` | Center of the entity | `[0, 0, 0]` |
| `size` | Full, positive dimensions of its collision box | `[1, 1, 1]` |
| `rotation` | Visual rotation as pitch, yaw, roll | `[0, 0, 0]` |
| `color` | Render tint | White |
| `mesh`, `texture` | Asset paths relative to the game folder | Empty strings, with box geometry and no texture override |
| `animation` | Initial playback settings for an animated mesh | Omitted, with the mesh in its bind pose |
| `visible` | Render the entity | `true` |
| `solid` | Block other entities and raycasts | `true` |
| `trigger` | Report overlaps and crossings while permitting passage | `false` |
| `dynamic` | Update position and velocity during physics steps | `false` |
| `velocity` | Initial velocity in world units per second | `[0, 0, 0]` |
| `gravity` | Downward acceleration in world units per second squared | `0` |
| `owner` | Entity ID used to filter collisions between owners and their entities | `0` |

Entity IDs are assigned in list order starting at 1. Collision boxes stay
axis-aligned regardless of visual rotation. Dynamic bodies sweep against solid
boxes and slide along blocking faces. A dynamic body can collide with solid
boxes even when its own `solid` field is false, which lets a projectile hit
its target without blocking other bodies. A trigger takes precedence over
`solid` for collision and raycast filtering. Each physics step reports distinct
contact pairs with the dynamic body first, including swept trigger crossings.

Add `"animation": { "clip": "Idle", "loop": true, "speed": 1 }` to an
entity to start the named clip as soon as the scene loads. `clip` is required
and must match a clip in the entity's mesh. `loop` defaults to `true` and
the nonnegative `speed` multiplier defaults to `1`. Skeletal animation changes the visual pose. The
entity's collision box follows its position and size.

Each edge joins two zero-based waypoint indices in both directions. Pathfinding
uses the Euclidean length of clear links and considers a direct route first.
It checks static solid boxes along both graph links and the connections from
the query endpoints. Leave enough clearance for the character's box along
waypoint links since the path query checks a point.
