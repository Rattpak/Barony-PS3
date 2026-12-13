# Source and third-party notices

This source snapshot derives from [TurningWheel/Barony v5.0.2](https://github.com/TurningWheel/Barony/tree/962a5ce36d10207beef7d8673876e0cebf8e76e4). The [original license file](../LICENSE.txt) includes the copyright and BSD 2-Clause terms for Barony, plus upstream notices for Dear ImGui, SDL and RapidJSON. The port changes use the same BSD 2-Clause terms unless a file specifies otherwise.

Keep all applicable notices with redistributed source. The BSD terms also require the copyright, conditions and disclaimer in accompanying documentation or other materials for a binary distribution. Review the licenses of the actual linked components before distributing a binary.

| Component | Notice or source |
| --- | --- |
| Public PS3 development libraries | [PSL1GHT](LICENSE.PSL1GHT.txt) |
| File access | [PhysicsFS at the pinned revision](LICENSE.physfs-pinned.txt) |
| Networking | [SDL_net at the pinned revision](LICENSE.SDL_net-pinned.txt) and the [PS3 changes](../platform/ps3/net/psl1ght.patch) |
| JSON | [RapidJSON at the pinned revision](LICENSE.rapidjson-pinned.txt) |
| Audio and video | [libogg](LICENSE.libogg-1.2.1.txt), [libvorbis](LICENSE.libvorbis-1.3.5.txt) and [libtheora](LICENSE.libtheora-1.1.1.txt) |
| Upstream components | Additional `LICENSE.*.txt` files in the [repository root](../) and notices in individual source files |

The build downloads external dependencies separately. Some upstream notices apply to desktop features that are not linked into the PS3 release. The notice collection documents the source snapshot. It does not grant permission to distribute game data, commercial tools or proprietary platform software.

Barony's artwork, maps, music and other game content are separate from the open source code. Use a locally owned copy. See the [developer FAQ](https://www.baronygame.com/faq).
