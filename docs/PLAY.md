# Playing Barony on PS3

## Copy the game files from Steam

These steps are for **PS3 port 1.12.3 and later** and **Barony v5.0.2** on Steam (build `22630456`). The game package includes the manifest. You can copy the files directly without a PC setup tool.

1. Install the Barony PS3 game package from the XMB. If you're updating a working installation, keep your existing data and saves. You can skip the copy steps and launch the game.
2. In Steam, right-click **Barony** and choose **Manage → Browse local files**.
3. For a new installation, create the destination folder on the PS3. Copy the items below, including all subfolders, and keep the original capitalization. If you use FTP, select binary transfer mode.

| | Path |
| --- | --- |
| From Steam | `<Steam library>\steamapps\common\Barony` |
| To the PS3 | `/dev_hdd0/game/BNYPS3001/USRDIR/BaronyData/` |

**Copy these 11 folders** into `BaronyData`.

```text
books    data    fonts    images    items    lang
maps     models  music    sound     themes
```

**Copy these five files** from the top level of the Steam folder into the same `BaronyData` folder.

```text
gamecontrollerdb.txt
npcnames-female.txt
npcnames-male.txt
playernames-female.txt
playernames-male.txt
```

Wait for the transfer to finish, then launch **Game → Barony**. Single player works with the PC disconnected.

## If the game can't find the data

Check that `BaronyData/maps/levels.txt` and `BaronyData/gamecontrollerdb.txt` exist under `USRDIR`. An extra `Barony` folder inside `BaronyData` will prevent the game from finding them. Leave `Barony.manifest` next to `EBOOT.BIN` in `USRDIR`.

The game looks for `maps/levels.txt` in the following order. A partial copy in the first folder can take precedence over a complete copy in another location.

1. Installed game folder at `/dev_hdd0/game/BNYPS3001/USRDIR/BaronyData/`
2. Existing game data at `/dev_hdd0/game/BNYPS3001-DATA/USRDIR/BaronyData/`
3. FAT32 USB drive at `/dev_usb000/BaronyData/`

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
