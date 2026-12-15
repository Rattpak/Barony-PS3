# PS3 changelog

## 1.14

- Improved frame pacing when moving through rooms with detailed pillars and ceilings. These areas ran close to 60 FPS at 1080p on our test PS3.
- Moved more visibility checks to the SPU so the graphics processor draws fewer hidden surfaces.
- Added triple buffering so the PS3 can start drawing the next frame while waiting for the display to refresh.
- Reduced repeated work on movement, lighting, the HUD and minimap.
- Added SPU timing by task, main processor wait time and missed jobs to the [developer console](tools/ps3/devtool/README.md#reading-the-dashboard).

## 1.13

- Moved visibility checks for sections of the map and ceilings to the SPU. The main processor takes over if a result arrives late.
- Reused projected geometry when only the lighting changes. Torches now reuse shadow ray paths and adjacent chunks share light samples.
- Reduced per-frame work for stationary entities and repeated voxel models.
- Improved performance in large rooms while keeping the original lighting and model detail.

## 1.12.3

- Bundled the manifest in the game package. You can now [copy the game files directly from Steam](docs/PLAY.md#copy-the-game-files-from-steam) without a PC setup tool.
- Kept support for existing HDD and USB data folders.
- Added the Barony icon, background and main menu music to the player package's XMB preview.

## 1.12.2

- The LAN lobby now shows the PS3's local address and UDP port. Direct Connect accepts an IPv4 address and port.
- Added an optional UPnP request for hosts. The lobby reports whether the router accepted the request.
- Added Direct IPv4 alongside ZeroTier in the dev tool's Network tab.

## 1.12.1

- Moved visibility checks and lightmap neighbor checks to an SPU. The PPU takes over if the worker is unavailable or late.
- Skipped hidden ceiling geometry and reused unchanged scenery data.
- Added the PS3 port credit to the startup screen.

## 1.12

- Restored full-detail ceilings and pillars at all distances in the Labyrinth. Removed the extra distance fade and draw limit from 1.11.
- Skipped hidden voxel faces and used nearby walls to reduce shading work.
- Added a benchmark and a tool to compare screenshots.
- Added color-coded usage bars and sortable columns to the dev tool's Memory tab.

## 1.11

- Reduced repeated work in lighting, pathfinding, collision checks, the HUD and minimap.
- Preloaded level-up and combat status icons.

## 1.10

- Added a [Memory tab](tools/ps3/devtool/README.md#memory-pools) to the PC dev tool. It shows current usage, session peaks and changes since entering the floor. You can set warnings for individual pools.
- Added memory snapshots to the log at floor changes and when free XDR runs low.
- Preloaded the level-up banner with the rest of the HUD.

## 1.09

- Reused enemy health bar textures and spell indicator images to prevent memory growth during combat.
- Reserved 5 MiB at startup so the PS3 save service can still read and write profiles when memory runs low.
- Added free XDR and RSX usage to the PC log at floor changes, with warnings at 12 MiB and 5 MiB of free XDR.

## 1.08

- Loaded level artwork in small strips to reduce peak memory use during floor changes.
- Prepared the skills panel and its text before the opening animation.
- Reduced pathfinding and visibility checks in crowds. Reused speech bubbles and skipped redundant health bar updates.
- Buffered active sounds before opening new effects, added more channels for nearby sounds and limited loud stereo peaks.
- Added a [Network tab](tools/ps3/devtool/README.md#join-a-friends-pc-game-over-zerotier) to the PC dev tool. It can relay a PS3 Direct Connect session to a PC hosting a LAN game over ZeroTier.

## 1.07

- Increased the RSX command buffer and skipped hidden faces on large voxel models.
- Reused lighting calculations and font outlines. Preloaded more HUD icons and tooltips.

## 1.06

- Fixed the first Cross press getting lost on the title screen.
- Preloaded common sound effects and reserved channels for nearby sounds.
- Removed the profile popup on death. You can choose a grave option while the save updates.
- Added a loading screen between levels and a small spinner for profile reads and writes.
- Fixed a rounding error that could stop Slow and other projectiles as soon as they spawned.

## 1.05

- The death animation starts immediately while the PS3 deletes the character save. If you choose Restart early, the grave stays on screen until the game confirms the save is gone.

## 1.04

- Pressing Cross on the title screen opens the menu while settings save in the background. Continue may still pause while the game checks your save.
- Prompts show PlayStation buttons until you press a keyboard key. Using the controller switches them back.
- Improved frame pacing during gameplay and reduced pauses when damage indicators first appear.
- Added `/xmb` to the developer console to return to the PS3 home screen.

## 1.03

- Added screenshots and hitch reports to the PC developer console.
- Added cheat controls for solo play. Enabling cheats disables achievements and score uploads for the rest of the run.

## 1.02

- Added an optional [PC developer console](tools/ps3/devtool) for live logs, performance stats and game commands. You can scroll back through the log and save a copy. [Enable the console at build time](docs/BUILD.md#optional-developer-console) for use on an isolated network.

## 1.01

- Fixed missing holiday music and sound effects when Festive Content is enabled.
