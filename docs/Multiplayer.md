# Relay Arena multiplayer

Use the same extracted Windows player package on every computer. Connect the computers to a trusted LAN or VPN that allows direct UDP traffic between participants. The game has no account service, password, encryption, server listing or relay. Anyone who can reach the listening port and has matching content can join a free slot.

## Start a match

1. Launch **GameEngine.exe**. Click **Host Game** or use the arrow keys and Enter. Leave the UDP port at 7777 unless it is already in use, then choose **Start Hosting**.
2. Share the host address on the same LAN or VPN as your friends. The host sees addresses at match start, while holding Tab, and in the Escape menu.
3. Each friend chooses **Join Game**, types the host's address, for example `192.168.1.50:7777`, then chooses **Connect**. Omitting the port uses 7777. Escape cancels a connection attempt.

The host plays PILOT. The other three fighters start as bots. A new player takes the first free fighter with its current name, score, deaths, health, ammunition and respawn timer. Leaving returns that fighter to a bot. A later connection takes the first available slot again. Hold Tab to identify your fighter and see which opponents are human.

The match stays live while the Escape menu is open. Choose **Resume Game** or **Leave Game**. The host can restart with R, or Enter after the first fighter reaches eight frags. Connected players retain their slots. When the host leaves, everyone disconnects.

## Shortcuts

Run these commands from the extracted player folder. For a development build, add `--game games/Arena` when running from the repository root.

```powershell
.\GameEngine.exe --offline
.\GameEngine.exe --host --port 7777
.\GameEngine.exe --join 192.168.1.50:7777
.\GameEngine.exe --join 127.0.0.1
```

The last command joins a host running on the same PC. Automated `--headless`, `--capture`, `--input` and frame-limited launches bypass the startup menu. In a network game the clock runs in real time, including headless sessions. A joining player's frame counter starts when connected.

## Connection problems

- **Timeout** — Check the IPv4 address, port and network. Check that the host's Windows Firewall allows inbound UDP for this copy of GameEngine.exe on the trusted private network. If creating a rule in Windows Defender Firewall with Advanced Security, restrict it to the program, chosen local UDP port, private profile and participating addresses. Remove it when no longer needed. No firewall rules are changed by the player.
- **Session is full** — Wait for a human to leave. A lost connection releases the slot after five seconds. Held inputs expire after 250 milliseconds.
- **Content or protocol mismatch** — Extract the same package again on each computer. The game checks non-hidden files under the game directory, including filenames and bytes. Keep logs, replays and captures outside that directory. Restart after editing game content.
- **Cannot bind** — Close the other host using the port or select a different port and include it when joining.

## Building another game

Enable `"multiplayer": true` in the game's manifest. Use the [Lua Network module](Lua.md#lan-networking) with your own input, state and event formats. The optional `"menu": true` selects the built-in Relay Arena menu. Omit it for a custom interface. The host controls restarts and the network match uses a single scene.

Arena sends player commands each tick at 60 Hz. The host runs game rules and physics, then publishes snapshots at 20 Hz. Clients predict local movement, reconcile it with acknowledged inputs, and interpolate remote fighters. Keep persistent state in snapshots. Ordered events carry transient effects and are retried while connected, with a limit of 256 queued events per peer. A restart discards pending events from the previous round.

For a packaged loopback check from the source directory, run `python tools/verify_multiplayer.py dist/GameEngine.exe`. Add `--windows` to open two short-lived graphical players. Without it the tool saves Direct3D captures under `out/network`.
