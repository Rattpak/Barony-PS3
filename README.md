# Barony for PlayStation 3

An unofficial native PS3 port of [Barony v5.0.2](https://github.com/TurningWheel/Barony/tree/962a5ce36d10207beef7d8673876e0cebf8e76e4). The game runs on the Cell PPU and renders on the RSX using PS3DEV and PSL1GHT.

**Source only.** You need your own compatible copy of Barony for the maps, models, textures, music and other game data. This repository includes a data preparation utility. It contains no commercial game files, Sony SDK, signed executable or installable package.

[Build the port](docs/BUILD.md) · [Prepare your data](docs/PLAY.md) · [Controls](docs/PLAY.md#dualshock-3-controls) · [Developer console](tools/ps3/devtool) · [Licenses](licenses/README.md)

## PS3 update 1.05

- The death camera starts while the PS3 removes the character save. If you press Restart early, the grave stays on screen until the game verifies the deletion.
- Pressing Cross at the title opens the menu while settings finish saving. Continue still checks the selected save before loading.
- Button prompts default to PlayStation. Press a keyboard key to switch prompts and use the controller to switch back.
- Festive Content now changes the music and sound effects along with the visuals.
- The optional [PC developer console](tools/ps3/devtool) shows live logs, frame times, memory use and hitch reports. It can save logs, capture screenshots and send game commands, including `/xmb`. [Enable it at build time](docs/BUILD.md#optional-developer-console) for use on an isolated link.

## What works so far

These observations come from development builds on a physical PS3 running DEX firmware. The port is experimental. A complete campaign and a fresh standalone installation still need testing.

| Area | Evidence and limits |
| --- | --- |
| Single player | Scripted play covered character creation, inventory, combat and eleven successive regular level exits. The Gnomish Mines were tested separately. |
| Graphics | A scripted two-floor run at 1080p averaged 54.9 displayed fps during movement. Quiet scenes approached 60 fps. Busy rooms can still drop below that. The measurement excludes loading and test captures. |
| Audio | Stereo output with streamed music and effects. A listener confirmed clear music and menu sounds on the console. |
| Saves | Tested a cold reload, death, deletion of both save copies, score recording and restart. Some profile reads, score writes and level changes still pause play. |
| Controllers | DualShock 3 input uses Barony's controller bindings. Two virtual controllers exercised split screen. Extended play with two physical pads needs testing. |
| Networking | A matching Windows reference build and PS3 each hosted a two-player LAN session. Coverage includes joining, movement and disconnecting. Internet play, Steam matchmaking and compatibility with the retail Steam client are unsupported. |

## Where to start in the code

- [Game source](src) contains the upstream game with changes for the PS3 build.
- [PS3 entry point](platform/ps3/game.cpp) sets up the console, selects a data directory and runs the game.
- [Graphics](platform/ps3/gpu), [audio](platform/ps3/audio), [controllers](platform/ps3/pad) and [storage](platform/ps3/storage) contain the platform implementations.
- [Build configuration](tools/ps3/game) and [offline checks](tools/ps3/validation) support development without game data.

## Credits and permissions

Barony was created by Turning Wheel LLC. This repository starts from a source snapshot of [upstream commit `962a5ce`](https://github.com/TurningWheel/Barony/commit/962a5ce36d10207beef7d8673876e0cebf8e76e4). The Barony source and the port changes are distributed under the [BSD 2-Clause license](LICENSE.txt). Third-party components retain their own notices.

The source license does not cover the commercial game assets. Please use your own copy and keep the generated `BaronyData` folder private. See [Turning Wheel's FAQ](https://www.baronygame.com/faq).

This independent project is unaffiliated with Turning Wheel LLC and Sony Interactive Entertainment. Names and trademarks belong to their respective owners.
