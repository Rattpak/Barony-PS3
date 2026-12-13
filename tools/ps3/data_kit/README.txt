Barony for PlayStation 3 | Preparing your own game data

This utility only prepares files from your own Steam installation. The
source repository does not supply a PS3 application package. The paths
below assume a separately installed, compatible build. Standalone
installation and retail firmware compatibility remain unverified.

1. Install Barony through your own Steam account. In the Steam library,
   use the game's Manage menu to browse local files. Keep that folder open.
   This tool requires the exact v5.0.2 data tested with Steam BuildID
   22630456. A newer or modified installation may fail the hash check.
2. Extract this ZIP to a writable folder outside Steam with 1 GB free.
   Use Python 3.11 or newer with its standard library. Double-click
   Prepare.py and choose the Barony folder containing maps and sound.
   You can also run the following from the extracted folder in PowerShell,
   replacing the example path with your actual game folder.

   py -3 Prepare.py "D:\SteamLibrary\steamapps\common\Barony"

3. Wait for PASS. The utility reads your own files and creates BaronyData
   beside Prepare.py. It verifies 13,872 inputs, writes Barony.manifest,
   then checks the copied files. Keep the generated folder private.
   If the contents differ, it stops without modifying the Steam installation.
   A second run only verifies an existing destination.
4. Copy the entire BaronyData folder to the top of a PS3-readable FAT32 USB
   drive. You should see BaronyData/Barony.manifest. Avoid nesting the
   folder twice. Connect it as /dev_usb000 before launching the game.
   Use an existing compatible installer for the separate Barony application
   package, title BNYPS3001. Stop if another application already uses that ID.
   Keep the drive connected during play. USB standalone play remains unverified.
5. If using an existing authorized file manager instead of USB, the installed
   title also looks for /dev_hdd0/game/BNYPS3001/USRDIR/BaronyData/ when its
   game-content paths are authorized. Copy only into a new folder after
   installation. The console user must be able to read the files. This fallback
   is untested. Leave other games, saves, and existing files alone.

Use Cross to confirm, Circle to cancel, Start to pause and Select for inventory.
The game uses the active PS3 user's own save profile. Remote Internet sessions
and matchmaking are unsupported. This build's LAN mode is specific to the
original development network.

Do not redistribute game data, including the generated folder.
https://www.baronygame.com/faq
