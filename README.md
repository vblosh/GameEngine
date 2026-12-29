# Standalone Game Engine

Run a 3D game from a folder of Lua 5.4 scripts, JSON scenes and assets. The Windows x64 player contains the interpreter, shaders, rendering, collision, input and sound code. It requires no separate engine installation, original game files, build tools or network access.

See the [engine review and open-source comparison](docs/EngineReview.md) for current capabilities, limitations and development priorities.

## Play

Double-click **GameEngine.exe** and choose **Single Player**, **Host Game** or **Join Game**. Up to four people can play Relay Arena on a LAN or VPN. See [multiplayer setup and shortcuts](docs/Multiplayer.md). Use WASD to move, the mouse to look, left and right buttons to fire, Space to jump, and Tab for scores. Escape quits offline or opens the network match menu. To explore the noncombat sample, run this from PowerShell in the extracted package.

```powershell
.\GameEngine.exe --game games/Sandbox
```

See [the two games and their controls](docs/Games.md). Arena's opponents use a skinned soldier with 17 clips. See [animated characters](docs/Animation.md) to use the rig or bring your own.

## Edit a level

Double-click **LevelEditor.exe** and pick a game, or run `.\LevelEditor.exe --game games/Sandbox`. Draw walls and floors, position meshes, edit lights and link waypoints. **F5** plays the current edits offline without saving or opening the multiplayer menu. See the [editor guide](docs/Editor.md) for a walkthrough and shortcuts.

## Create a game

1. Copy `games/Sandbox` to `games/MyGame`. In its `game.json`, change the display name. Paths in the manifest are relative to the game directory.
2. Edit the [scene](docs/Scenes.md) to move a lantern or add a mesh. Edit [Lua callbacks](docs/Lua.md) in `sandbox.lua` to change the rules. Restart the player to pick up all changes.
3. Run `.\GameEngine.exe --game games/MyGame`. To distribute it alone, put the contents of MyGame beside the executable and include the notices and licenses. The player first looks for `game.json` beside itself, then `games/Arena/game.json`. An explicit `--game` overrides both.

A minimal game needs three files. Save the following as `game.json`, `room.json` and `main.lua` in the same folder.

```json
{"name":"First room","width":1280,"height":720,"scene":"room.json","script":"main.lua"}
```

```json
{
  "camera":{"position":[0,0,1.5]},
  "entities":[
    {"name":"Block","position":[4,0,1],"size":[2,2,2],"color":[0.15,0.8,0.9]},
    {"position":[5,0,-0.1],"size":[20,20,0.2],"color":[0.3,0.35,0.46]}
  ]
}
```

```lua
local block
function OnStart()
    block = World.find("Block")
end

function OnUpdate(dt)
    Entity.setRotation(block, 45 * Game.time())
    if Input.pressed("escape") then Game.quit() end
end

function OnDraw()
    UI.text("FIRST ROOM", 30, 30, 2)
end
```

Only run game folders you trust. Script errors print a traceback in the terminal. Use UTF-8 for scripts and JSON. HUD text uses a printable ASCII bitmap font.

## Build from source

Open an x64 Visual Studio developer shell with MSVC, the Windows SDK, CMake 3.25+, Ninja and Python 3.10+ for tests. The project includes its dependencies. Run these commands in the source directory.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
cmake --install build --prefix dist
.\dist\GameEngine.exe
```

For a build without Python or tests, configure with `-DBUILD_TESTING=OFF`. To iterate on source game data before installing, use `.\build\GameEngine.exe --game games/Arena`. The install directory holds copies of both games.

Run `python tools/package.py` after testing the Release build to create the source archive and the portable editor and player ZIP in `out`.

## Run diagnostics

```powershell
.\GameEngine.exe --game games/Arena --headless --seed 42 --frames 36000
.\GameEngine.exe --game games/Arena --frames 60 --capture arena.bmp
```

- `--frames N` limits the number of 60 Hz simulation ticks. Interactive mode renders at the display cadence. Headless mode defaults to 36,000 ticks. Offline headless Arena runs at full speed with an AI pilot. Network sessions run in real time and accept scripted player inputs, including when headless.
- `--capture FILE.bmp` renders the last tick offscreen using Direct3D, defaulting to one tick. Combine with `--headless` for the bot viewpoint. The renderer uses the Windows software adapter when hardware device creation fails.
- `--input FILE.json` replays ordered events on zero-based simulation ticks. For example, `[{"frame":0,"press":"w"},{"frame":12,"dx":50},{"frame":60,"release":"w"}]` moves forward for one second with a mouse turn. Use lowercase key names. Input and capture filenames resolve against the working directory.
- `--seed N` supplies an integer to `Game.seed()`. A game chooses how to seed its random generator. `--help` prints usage.

## Implementation boundaries

The C++20 host owns scene loading, the fixed-step simulation, skeletal playback, audio and rendering. Lua owns game rules and AI. Use static or skinned glTF 2.0 or GLB triangle meshes with base-color textures, PNG or JPEG images and PCM WAV sound effects. Entity size scales imported geometry. The renderer uses directional fill and up to 32 point lights. It does not implement full PBR materials or compressed mesh extensions. Collision uses swept, axis-aligned boxes including for imported meshes. Navigation uses authored waypoint edges. Games can opt into the [Lua networking API](docs/Lua.md#lan-networking). This distribution contains the editor, player and example games.

## License

StandaloneEngine is available under the [MIT License](LICENSE). Keep the license and [third-party notices](THIRD_PARTY.md) with redistributed copies.
