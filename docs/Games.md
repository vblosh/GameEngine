# Example games

Run these commands from the packaged engine directory. Each game has a `game.json` manifest, a JSON scene, and a Lua entry script. The Arena's models, interface, and sound effects were made for this project.

## Relay Arena

Fight three opponents in a four-way free-for-all around a reactor. Choose **Single Player** for three bots or [host or join a network game](Multiplayer.md) with up to three friends. First to eight frags wins. You respawn automatically, and opponents fight each other while you are down. Teal crosses restore integrity. Amber caches refill both weapons. Pickups return after ten seconds.

```powershell
.\GameEngine.exe --game games/Arena
```

| Control | Action |
| --- | --- |
| Mouse | Look |
| WASD or arrow keys | Move |
| Shift | Sprint |
| Space | Jump |
| Left mouse | Fire a pulse that hits instantly |
| Right mouse | Launch an arc orb with splash damage |
| Tab | Hold to see frags and deaths |
| R | Restart the match (offline or host) |
| Enter | Start a new match from the results (offline or host) |
| Escape | Quit offline or open the live match menu online |

In offline headless mode, an AI controls PILOT using the same weapons, movement and pickups. The game exits at the frag limit and emits a `MATCH_COMPLETE` line containing the winner and gameplay counters. Use a fixed seed to repeat a match.

```powershell
.\GameEngine.exe --game games/Arena --headless --seed 42 --frames 36000
.\GameEngine.exe --game games/Arena --capture arena.bmp --frames 30
```

## Courtyard Sandbox

Explore a courtyard and visit five jade lanterns. Walk into a lantern to turn it amber and mark its location on the HUD. Use the clay steps to try jumping and landing on raised surfaces.

```powershell
.\GameEngine.exe --game games/Sandbox
```

Look with the mouse and move with WASD or the arrow keys. Use Shift to sprint, Space to jump, R to reset the lanterns and Escape to quit.
