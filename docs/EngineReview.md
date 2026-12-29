# StandaloneEngine review and open-source comparison

Reviewed on 29 December 2026 at revision `b59df60` on `main`.

**StandaloneEngine is a good fit for a small Windows 3D game with Lua gameplay and hand-built levels.** Its strongest example is Relay Arena, a playable shooter with bots and four-player LAN matches. The main constraint on building more varied levels is collision geometry. An imported staircase can look correct while the player collides with a single box around the entire model.

For the next release, prioritize collision and navigation together. For a project that already requires multiple platforms, sophisticated materials or a visual UI designer, evaluate the alternatives below before committing to engine development.

## What developers can use today

| Area | Available now | Practical limit |
|---|---|---|
| Runtime and scripting | C++20 player, embedded Lua 5.4, JSON scenes, 60 Hz simulation independent of rendering | Scene changes create a fresh Lua instance and reset timers. Restart the player to pick up all script changes. |
| Level design | Perspective and orthographic views, asset browser, inspector, group transforms, undo/redo and F5 playtesting of unsaved edits | The editor shows authored objects. Lua-created objects appear during play. F5 runs offline. |
| Graphics | Direct3D 11, textured static and skinned glTF 2.0 or GLB meshes, directional fill and up to 32 point lights | Base-color textures only. No full physically based rendering (PBR) or dynamic shadows. |
| Character animation | Clip playback, crossfades, bone queries and overlays on a bone and its descendants | Animation changes the visible pose. Collision still follows the entity box. |
| Movement and combat | Swept axis-aligned boxes, gravity, jumping, raycasts and trigger crossings | Rotating a mesh does not rotate its collision box. Slopes and irregular geometry need special handling. |
| Navigation | Direct-route checks and shortest paths through authored waypoint links | Queries check point clearance. A route can be too narrow for the character following it. |
| Sound and HUD | PCM WAV playback, looping, positional stereo panning, distance attenuation, text and crosshairs | HUD text uses a printable ASCII bitmap font. Localized menus need a broader text system. |
| Diagnostics | Headless runs, tick-indexed input replay, game-controlled random seeds and BMP captures | A shared seed alone does not guarantee identical runs. The game controls its random generator. |
| Distribution | Portable Windows x64 player and editor with bundled dependencies | No Linux, macOS, mobile or web player in this release. |

Implementation references include the [Lua API](Lua.md), [scene format](Scenes.md), [animation guide](Animation.md), [editor guide](Editor.md) and [audio mixer](../src/audio/Audio.cpp).

## Multiplayer and sample games

The **engine** exposes Lua networking calls for hosting, joining, exchanging inputs, publishing snapshots and sending ordered events. A game defines its own message formats and decides how to apply state. A network match uses one scene.

**Relay Arena** demonstrates how to build a shooter on that API. The host runs game rules and physics at 60 Hz and publishes snapshots at 20 Hz. Clients predict local movement, correct it when the host acknowledges inputs and interpolate remote players. The sample supports up to four people, with bots available for offline play. A new game must implement its own prediction and reconciliation logic.

The intended environment is a trusted LAN or VPN. Anyone who can reach the UDP port and has matching content can join a free slot. There is no password, encryption, server directory or relay. Test saved levels in the standalone player for multiplayer sessions.

**Courtyard Sandbox** is the simpler starting point for exploration or puzzle games. Its lanterns and triggers demonstrate how Lua can add runtime behavior to an authored scene.

See the [game controls](Games.md) and [multiplayer setup and protocol](Multiplayer.md).

## How it compares

The comparison focuses on what a developer would gain or need to build. It uses the other projects’ published feature descriptions. No comparative performance benchmarks were run.

| Engine | Development workflow | Main advantage over StandaloneEngine | When to choose it |
|---|---|---|---|
| **StandaloneEngine** | Edit JSON levels visually, write Lua, press F5, then distribute a game folder with the player | The included shooter connects gameplay, prediction, bots and automated session tests in one working example. | A Windows arena shooter or compact exploration game where the existing workflow fits. |
| [Godot](https://docs.godotengine.org/en/stable/about/list_of_features.html) | Integrated 2D and 3D editor with GDScript or C# | Mesh and convex collision generation, PBR, shadows, global illumination, UI tools and broader export support | A game that needs richer environments, complex menus or several target platforms. Check export support for the chosen scripting language. |
| [Stride](https://www.stride3d.net/features/) | C# with visual scene, UI and material tools | Prefabs, shader and script hot reload, light probes, particles and automatically updated navigation meshes | A C# team building detailed 3D scenes with reusable assets. |
| [Panda3D](https://www.panda3d.org/features/) | Python or C++ with a programmable rendering pipeline and command-line asset tools | Bullet physics integration, flexible graphics APIs and the PStats network profiler | A team that prefers to build its own workflow and needs low-level rendering or profiling access. |

StandaloneEngine’s [third-party notices](../THIRD_PARTY.md) describe dependencies and adapted code. I found no project-wide license at the reviewed revision. Clarify redistribution terms before presenting the engine itself as open source.

## Recommended development priorities

| Order | Work | How to verify the improvement |
|---|---|---|
| 1 | Add static mesh collision and a capsule character controller. | Walk up a ramp, pass through a modeled doorway and slide along a rotated wall. Repeat with a predicted network client. |
| 2 | Account for agent radius in pathfinding, then evaluate navigation meshes. | Give a bot a short, narrow route and a longer passable route. It should take the passable route without getting stuck. |
| 3 | Add directional shadows, normal maps and metallic/roughness materials. | Compare fixed-camera captures of the same glTF scene in the editor and player. Record frame time on the same GPU. |
| 4 | Add reusable prefabs, Lua reload and Unicode HUD text. | Update several instances from one prefab, iterate on a script and display a localized menu. |
| 5 | Add CPU, GPU and network profiling before expanding match size. | Record frame times, simulation cost and bytes per peer during a repeatable four-player match. |

If public internet play becomes a goal, plan authentication, transport security and connection infrastructure before exposing the current LAN workflow.

## Verification and reproduction

The existing Windows build passed **30 of 30 CTest tests in 18.61 seconds**, including rendering, animation, editor, gameplay, portable distribution and multiplayer checks. The measured player was 1.13 MiB and the editor was 1.19 MiB, excluding game assets and notices.

Run these commands from the repository root with a configured build.

```powershell
ctest --test-dir build --output-on-failure -j 4
.\build\GameEngine.exe --game games/Arena --headless --seed 42 --frames 36000
.\build\LevelEditor.exe --game games/Sandbox
```

The test result covers the existing build. A clean rebuild, manual editor walkthrough, multi-machine LAN session and cross-engine performance comparison were outside this review.
