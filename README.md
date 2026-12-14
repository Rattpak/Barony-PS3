# Barony for PlayStation 3

An unofficial native PS3 port of [Barony v5.0.2](https://github.com/TurningWheel/Barony/tree/962a5ce36d10207beef7d8673876e0cebf8e76e4). The game runs on the Cell PPU and renders on the RSX using PS3DEV and PSL1GHT.

[Join the Discord server](https://discord.gg/EzxXaqk3G) to discuss the port and share your PS3 test results.

**Source only.** You need your own compatible copy of Barony for the maps, models, textures, music and other game data. This repository includes a data preparation utility. It contains no commercial game files, Sony SDK, signed executable or installable package.

[Build the port](docs/BUILD.md) · [Prepare your data](docs/PLAY.md) · [Controls](docs/PLAY.md#dualshock-3-controls) · [Developer console](tools/ps3/devtool) · [Changelog](CHANGELOG.md) · [Licenses](licenses/README.md)

## What works so far

These observations come from development builds on a physical PS3 running DEX firmware. The port is experimental. A complete campaign and a fresh standalone installation still need testing.

| Area | Evidence and limits |
| --- | --- |
| Single player | Scripted play covered character creation, inventory, combat and eleven successive regular level exits. The Gnomish Mines were tested separately. |
| Graphics | A 1.12 test at 1080p averaged 53.8 fps across 21 views in the Labyrinth. Two east hall views averaged 30 fps. A separate 1.10 replay with three allies and ten rats averaged 33.3 fps during combat. |
| Audio | Stereo output with streamed music and effects. A listener confirmed clear music and menu sounds on the console. |
| Saves | Tested a cold reload, death, deletion of both save copies, score recording and restart. The death camera keeps moving while the save updates. Some profile operations still pause play. |
| Controllers | DualShock 3 input uses Barony's controller bindings. Two virtual controllers exercised split screen. Extended play with two physical pads needs testing. |
| Networking | A matching Windows build and PS3 each hosted a two-player LAN session. The [ZeroTier relay](tools/ps3/devtool/README.md#join-a-friends-pc-game-over-zerotier) passed local tests with simulated players. A live session with a retail PC host still needs testing. Steam matchmaking is unavailable. |
| Memory | Free XDR stayed stable across 1,536 health bar updates in a development replay. The optional [Memory tab](tools/ps3/devtool/README.md#memory-pools) tracks usage by pool and flags sustained increases above your limits. |

## Where to start in the code

- [Game source](src) contains the upstream game with changes for the PS3 build.
- [PS3 entry point](platform/ps3/game.cpp) sets up the console, selects a data directory and runs the game.
- [Graphics](platform/ps3/gpu), [audio](platform/ps3/audio), [controllers](platform/ps3/pad) and [storage](platform/ps3/storage) contain the platform implementations.
- [Build configuration](tools/ps3/game) and [offline checks](tools/ps3/validation) support development without game data.

## Credits and permissions

Barony was created by Turning Wheel LLC. This repository starts from a source snapshot of [upstream commit `962a5ce`](https://github.com/TurningWheel/Barony/commit/962a5ce36d10207beef7d8673876e0cebf8e76e4). The Barony source and the port changes are distributed under the [BSD 2-Clause license](LICENSE.txt). Third-party components retain their own notices.

The source license does not cover the commercial game assets. Please use your own copy and keep the generated `BaronyData` folder private. See [Turning Wheel's FAQ](https://www.baronygame.com/faq).

This independent project is unaffiliated with Turning Wheel LLC and Sony Interactive Entertainment. Names and trademarks belong to their respective owners.
