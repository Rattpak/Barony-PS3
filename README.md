# Barony for PlayStation 3

An unofficial native port of [Barony v5.0.2](https://github.com/TurningWheel/Barony) for PlayStation 3. Explore the dungeon solo, share a screen in local co-op, or host a LAN party.

[Join the Discord server](https://discord.gg/EzxXaqk3G) · [What's new in 1.14](CHANGELOG.md#114) · [Contributing](CONTRIBUTING.md)

## Playing on PS3

You'll need a PS3 that can run homebrew, a compatible Barony PS3 package and your own copy of Barony on Steam. This repository contains the port's source code and development tools. The installable package and commercial game files are separate.

1. Install the package from the XMB.
2. In Steam, right-click **Barony** and choose **Manage → Browse local files**.
3. Copy the [11 folders and five text files](docs/PLAY.md#copy-the-game-files-from-steam) into `/dev_hdd0/game/BNYPS3001/USRDIR/BaronyData/` on the PS3. The package includes the manifest.
4. Launch **Game → Barony**. Once the files are on the console you can play offline with the PC disconnected.

**Updating from 1.13?** Install the new package over the existing one. Keep your game data and saves in place.

The port uses [DualShock 3 controls](docs/PLAY.md#dualshock-3-controls) and switches prompts when you use a keyboard. It targets 60 FPS at 1080p. Frame rate can still dip in busy scenes.

## Multiplayer

Use matching game versions. Choose **Host LAN Party** and share the address and port shown in the lobby. Other players can press **Square** in the lobby browser to open **Direct Connect**. The default port is UDP `57165`.

The [multiplayer guide](docs/PLAY.md#multiplayer) covers LAN setup, hosting and joining by IP. If your PS3 connects to a PC over a dedicated Ethernet cable, the [PC relay](tools/ps3/devtool/README.md#join-a-friends-pc-game-over-zerotier) can forward the connection over ZeroTier. Steam invites and matchmaking are unavailable.

## Building and debugging

The [build guide](docs/BUILD.md) covers Linux and Windows with WSL 2. The PS3DEV and PSL1GHT toolchain produces a PowerPC ELF with an embedded SPU worker. You can compile it and run the [offline checks](docs/BUILD.md#offline-checks) without a console or game files.

The optional [PC developer console](tools/ps3/devtool/README.md) shows live frame times, memory use, SPU work and game logs. It can also capture screenshots and run game commands. [Enable it at build time](docs/BUILD.md#optional-developer-console) for use on an isolated network. The multiplayer relay works with the default build.

## Credits and permissions

Barony was created by Turning Wheel LLC and ported to PS3 by Rattpak. The port is based on [upstream commit `962a5ce`](https://github.com/TurningWheel/Barony/commit/962a5ce36d10207beef7d8673876e0cebf8e76e4). The source is distributed under the [BSD 2-Clause license](LICENSE.txt). See the [third-party notices](licenses/README.md) for individual dependencies.

The source license does not cover the commercial game assets. Keep your `BaronyData` folder private. See [Turning Wheel's FAQ](https://www.baronygame.com/faq).

This independent project is unaffiliated with Turning Wheel LLC and Sony Interactive Entertainment. Names and trademarks belong to their respective owners.
