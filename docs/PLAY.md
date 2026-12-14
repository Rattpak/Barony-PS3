# Preparing your own data

The utility reads an installed copy of Barony and builds a private `BaronyData` directory. It cannot install the PS3 application. You can check compatibility before preparing any files for transfer.

## Check a Steam installation

The known data set is **Barony v5.0.2, Steam BuildID 22630456**. The utility checks the contents of 13,872 files. Updated versions, mods that replace base files and incomplete installations may fail verification.

1. In Steam, open Barony's **Manage** menu and choose **Browse local files**. Locate the folder containing `maps` and `sound`.
2. Install Python 3.11 or newer. From the repository root in PowerShell, assemble the portable tool. Choose a fresh ZIP filename if the destination already exists.

~~~powershell
New-Item -ItemType Directory -Force out/ps3 | Out-Null
py -3 tools/ps3/data_kit/build.py out/ps3/Barony-PS3-Setup.zip
~~~

3. Extract the ZIP outside the Steam library to a writable folder with at least 1 GB free. Keep `Prepare.py` and the extracted `lib` folder together. Open PowerShell in the folder containing `Prepare.py`. Substitute your Steam installation path below.

~~~powershell
py -3 Prepare.py --check-only "D:\SteamLibrary\steamapps\common\Barony"
~~~

4. After `PASS`, run the command again without `--check-only`, or double-click `Prepare.py` and select the installation. The utility verifies the inputs, copies the required files and verifies the result. An existing `BaronyData` directory is checked in place. It will not be overwritten.

The expected layout has `BaronyData/Barony.manifest` directly inside the generated directory. If verification fails, check the game version and whether any base files changed. Keep the output private. Everyone using the port should generate their own copy.

## Where the standalone build looks

For an already installed, compatible build, the game checks for a readable manifest in this order. The two internal paths require the console to authorize the corresponding content directory.

| Order | Directory | Use |
| --- | --- | --- |
| 1 | `/dev_usb000/BaronyData/` | Copy the entire folder to the root of a PS3-readable FAT32 drive. Leave it connected during play. |
| 2 | `/dev_hdd0/game/BNYPS3001-DATA/USRDIR/BaronyData/` | Separate game data managed by the title. |
| 3 | `/dev_hdd0/game/BNYPS3001/USRDIR/BaronyData/` | Data inside the installed title. |

Avoid overwriting any existing title or save. Development builds used internal storage. A clean standalone installation and running from USB still need hardware verification.

## DualShock 3 controls

These are the default bindings. After a controller reconnects, press Cross or Start to reclaim a player slot. Prompts use PlayStation buttons until you press a physical keyboard key. Using the controller again or disconnecting the keyboard restores PlayStation prompts.

| Input | Action |
| --- | --- |
| Left stick / right stick | Move / look |
| Cross / Circle | Confirm or use / cancel or next hotbar slot |
| Square / Triangle | Previous hotbar slot / select hotbar |
| L1 / R1 | Cast / quick turn |
| L2 / R2 | Defend or sneak / attack |
| L3 / R3 | Call out / toggle minimap |
| D-pad left / right / up | Command NPC / show commands / cycle NPCs |
| D-pad down | Cancel hotbar or cycle interaction prompt |
| Select / Start | Character and inventory / pause |

Some prompts show the touchpad and Options icons for Select and Start. The current virtual controller bridge does not provide rumble.

## Multiplayer

Use matching Barony v5.0.2 builds. On the same network, you can connect directly without a PC relay.

1. On the host PS3, check **Settings → Online → LAN → Port** (default UDP `57165`). Select **Host LAN Party** and share the local IPv4 address and port shown in the lobby with the other player.
2. On the joining PS3, press **Square** in **Lobby Browser** to open Direct Connect. Enter the host's address and port, press **Start** and select **Connect**.
3. Wait until both players appear in the lobby before starting the game.

For internet play, see [PS3 hosting and joining](../tools/ps3/devtool/README.md#ps3-hosting-and-joining). **Request UPnP** is off by default. **UPnP active** confirms a temporary router mapping. Connections can still fail if the host is behind another router or carrier-grade NAT. LAN lobbies have no password.

If the PS3 connects only to a dedicated PC at `10.1.1.1`, use the PC relay with [Direct IPv4](../tools/ps3/devtool/README.md#join-a-ps3-or-pc-host-by-ipv4) or [ZeroTier](../tools/ps3/devtool/README.md#join-a-friends-pc-game-over-zerotier). Join `10.1.1.1:57165` on the PS3. The relay works independently of the optional PS3 command interface.

The PS3 and Windows reference build each hosted a two-player game on a direct cable. The relay and UPnP passed local simulations. A live router, internet play, two PS3s and the retail Steam client still need testing. Steam invites and matchmaking are unavailable.
