# Animated characters

Copy `games/Arena/models/soldier.glb` to your own game's `models` directory. Add this object to the scene's `entities` array to put a soldier four meters in front of a camera looking along +X. The model's origin is between its feet.

```json
{
  "name": "Guard",
  "mesh": "models/soldier.glb",
  "position": [4, 0, 0],
  "rotation": [0, 180, 0],
  "solid": false,
  "animation": {"clip": "Idle", "loop": true, "speed": 1}
}
```

In an existing script, use the following logic in your update callback to switch gait and test recoil. Hold W and click to see the legs keep moving. This preview runs in place.

```lua
local guard
function OnStart()
    guard = assert(World.find("Guard"))
    print(table.concat(Animation.clips(guard), ", "))
end

function OnUpdate(dt)
    Animation.play(guard, Input.down("w") and "Run" or "Idle", {fade = 0.15})
    if Input.pressed("mouse1") then
        Animation.overlay(guard, "FirePulse", {root = "Spine", fade = 0.05})
        local tip = Animation.bonePosition(guard, "Muzzle")
        print(tip.x, tip.y, tip.z)
    end
    if Input.pressed("escape") then Game.quit() end
end
```

## Playback and physics

The player loads the mesh once per game path. Each entity has independent clip clocks and a pose. The CPU samples the skeleton at 60 Hz during the world step, including in headless mode. The D3D11 vertex shader applies the resulting joint transforms to vertices and normals. Calling `Animation.play` again for the same clip keeps its phase unless you pass `restart = true`. A one-shot with `loop = false` holds its last frame. A new overlay replaces the previous overlay. Use `Animation.stop` to clear both layers before respawning.

Animation never drives a collider. Arena moves an invisible collision box and places the non-solid visual at its bottom face with unit scale. Raycasts and projectiles use the gameplay body. A bone query returns the current pose in world coordinates, including the visual's scale, rotation and position.

| Purpose | Included clips |
| --- | --- |
| Rest and slow movement | `Idle`, `Walk` |
| Directional movement | `Run`, `Backward`, `Left`, `Right`, `ForwardLeft`, `ForwardRight`, `BackwardLeft`, `BackwardRight` |
| Airborne and recovery | `Jump`, `Fall`, `Land` |
| Upper-body actions | `FirePulse`, `FireOrb`, `Hit` |
| Full-body collapse | `Death` |

See the [Lua API](Lua.md#skeletal-animation) for the full interface.

## Export from Blender

1. Use metric scale, with a humanoid about 1.8 meters tall. Face the character toward Blender −Y with Z up. A standard Y-up glTF export maps this to +Z forward and +Y up, then to +X forward and +Z up in the engine.
2. Bind the triangulated mesh to an armature. Use at most 128 joints per skin. Limit and normalize skin weights to four influences per vertex. For a rigid prop, parent its mesh node to the animated hand in the same skinned scene. Its local offset follows the hand without requiring vertex weights. Give attachment points and overlay roots unique names.
3. Give each action a unique name. Keep locomotion in place. Bake constraints into pose keys and retain the actions on the armature or its NLA tracks. For a recoil layer, animate the upper body and leave the legs out of the selected subtree.
4. Choose **File → Export → glTF 2.0**. Use **GLB**, enable skinning and animations, and export the individual actions. Include the armature, mesh and any attachment bones. Leave mesh compression and morph animation disabled. See the [Blender glTF export manual](https://docs.blender.org/manual/en/4.4/addons/import_export/scene_gltf2.html) for action grouping.
5. Copy the file into the game, restart the player and inspect `Animation.clips` for the exported names. Use `Animation.bonePosition` to check attachment alignment. The importer accepts translation, quaternion rotation and scale channels with STEP, LINEAR or CUBICSPLINE interpolation.

The loader rejects duplicate clip names. Unnamed clips receive `animation_0`, `animation_1` and so on using the original zero-based index, with underscores appended to avoid collisions. Keep external buffers and images inside the game directory. Winding follows the skeleton's bind pose, so avoid flipping a joint's scale sign during playback.

The engine reads glTF 2.0 and GLB directly. Native Unreal packages, vertex-frame animation, runtime retargeting, root-motion extraction, inverse kinematics and ragdolls are outside this player’s animation support.

## Reproduce the sample

The source archive includes the original rig and motion generator. From the source directory, run `python -B tools/soldier/generate.py` to recreate the GLB with Python 3.10 or later. No third-party character files are needed. To inspect twelve poses after installing the player into `dist`, run `python tools/capture_animation.py` with Pillow installed. This writes `out/animation.png` using offscreen D3D11 captures.
