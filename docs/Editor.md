# Level Editor

Open **LevelEditor.exe** and pick Relay Arena, Courtyard Sandbox, or **Browse** for a game's `game.json`. The two executables and their games work from a writable folder on Windows x64. Keep GameEngine.exe beside LevelEditor.exe for playtesting.

```powershell
.\LevelEditor.exe --game games/Sandbox
.\LevelEditor.exe --game games/Arena --scene relay.scene.json
```

The game folder is relative to the working directory. Scene and asset paths are relative to the game folder, including when a level lives in a subdirectory. A source build can run from the project root using `.\build\LevelEditor.exe --game games/Arena`. The installed games in `dist` are separate copies.

## Make your first edit

1. Open Courtyard Sandbox. Use **File → Save as** to save a copy under a new JSON filename in the same game.
2. Type `marker-1` in the scene search and double-click the result. The purple wireframe is an invisible trigger. Press **2** and drag the red or green arrow to move it. For exact coordinates, change Position in the Inspector and press Enter. Escape reverts an uncommitted field.
3. Press **F5**. The player runs your current level, including unsaved edits. Walk to the relocated lantern. Close the player with Escape, then undo the move with **Ctrl+Z**.
4. Save with **Ctrl+S**. To make this level the default when launching the game normally, choose **File → Set as startup scene** and confirm the manifest change.

The editor shows authored objects. Lua creates the lantern visuals and player during play. The game script can also reposition the camera. Opening a scene does not run Lua. Only playtest games you trust.

## Build a room

Choose **File → New scene** within an existing game for an empty level. If a script expects specific names, start with a copy of a working level or adapt the script. Arena requires named spawn and pickup markers. Sandbox requires five named markers.

- Pick **Top** or **Perspective** and press **5**. Drag a rectangle on the Z=0 plane, release, move vertically to set the height, and click to finish. Move down far enough to extrude a floor below zero. Draw four narrower rectangles with positive height for walls. Escape cancels a preview.
- Use **+ Create** to add a unit box, trigger, point light or waypoint near the center of the grid view. Set the height with Move or Position Z. Select **Camera** to edit the authored view or **Scene** to change the background.
- Copy glTF or GLB meshes and their referenced files into the game folder. Click **Refresh** to rescan files and reload meshes, textures, animation poses and picking bounds, even if the filenames stayed the same. Double-click a mesh to place it or a PNG/JPEG texture to assign it to selected entities. Use the Inspector to change the mesh, texture, tint or initial animation. Clear a mesh path for a box. Remove the initial clip before assigning a static mesh.
- Use **Link** to click two waypoints and create a bidirectional edge. Select an edge and press Delete to remove it. Deleting a waypoint also removes its links. Waypoints and edge endpoints use zero-based indices. Entity IDs start at one.
- Use **View → Collision bounds** to check clearance. Collision boxes stay axis-aligned even when geometry rotates. Visual selection uses mesh bounds. The adaptive grid is a guide. The **Snap** menu sets translation and angle increments independently, initially 0.25 units and 15 degrees.

## Controls

| Control | Action |
|---|---|
| Right mouse + WASD, Shift | Look and fly, hold Shift for faster travel |
| Middle drag, wheel | Pan, zoom |
| Click, Ctrl-click | Select, toggle membership in a group |
| F, double-click in tree | Frame selection, or frame the scene when empty |
| 1 / 2 / 3 / 4 | Select / Move / Rotate / Scale |
| 5 / 6 | Draw box / Link waypoints |
| Ctrl+C / Ctrl+V / Ctrl+D | Copy / paste / duplicate in place |
| Delete, Ctrl+Z, Ctrl+Y | Delete, undo, redo |
| Ctrl+N / Ctrl+O | New scene / open scene in this game |
| Ctrl+S / Ctrl+Shift+S | Save / Save as |
| F5 / F11 | Play current edits / toggle expanded viewport |

Select Perspective, Top, Front or Side above the viewport. The editing camera is independent of the scene camera. The View menu also toggles individual panels, grid, collision, light markers, helpers and navigation. Group transforms use a shared pivot. Scale handles follow the first selected entity's local axes. For differently rotated objects, scaling preserves rotation and adjusts each local dimension by the length of its stretched axis. The scene format cannot represent shear. A completed drag is one undo step. Multi-editing a field changes only the edited components on objects of the same kind.

## Saving and troubleshooting

An asterisk in the title indicates unsaved changes. Saving preserves unknown JSON fields and array order, rewrites whitespace, and checks for external changes before replacing the file. The editor repairs owner references and waypoint indices when deleting objects. It cannot rewrite references inside Lua. Preserve names and review any numeric IDs used by scripts.

Look in **Diagnostics** for missing asset paths, duplicate names, and player errors. Missing visible assets have placeholder graphics. The player still requires valid assets. Play stays offline through restarts and scene changes, even in games that offer multiplayer. Lua calls to `Network.host` and `Network.join` are disabled during preview. Launch the player normally for LAN sessions with saved levels. Play sends JSON over standard input to `GameEngine.exe --preview-stdin`. Restart repeats this snapshot until Lua changes scenes. Later scene changes load files normally. Close the running player before starting a new playtest. Closing the editor also stops its active player.

To capture an editor window and exit, use `.\LevelEditor.exe --game games/Arena --screenshot arena-editor.bmp`. Choose a new output name because this replaces the specified BMP.

See [Scene format](Scenes.md), [Lua callbacks](Lua.md) and [Skeletal animation](Animation.md).
