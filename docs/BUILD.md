# Build the PS3 executable

The PS3 build uses the public PS3DEV toolchain. You can compile the port and run the offline checks without connecting a PS3 or installing the game. Run commands from the root of this checkout.

## Windows with WSL 2

Start with Git for Windows, PowerShell 7, `curl.exe` and WSL 2 on an x64 PC. For a first setup, read [setup-ppu.ps1](../tools/ps3/setup-ppu.ps1) before running it. It downloads and checks the Ubuntu and PS3DEV archives, registers a distribution named `BaronyPS3-Noble` under `%LOCALAPPDATA%\BaronyPS3`, and installs build dependencies in that distribution. It also fetches PSL1GHT under `out/ps3`. Use a separate distribution if that name already belongs to a different project.

~~~powershell
./tools/ps3/setup-ppu.ps1
wsl.exe -d BaronyPS3-Noble --exec bash tools/ps3/deps.sh
wsl.exe -d BaronyPS3-Noble --exec bash tools/ps3/game-build.sh Release
~~~

The equivalent steps for an existing Linux environment follow below. A checkout in the Linux filesystem can speed up compilation.

## Linux x86-64

The reference setup uses Ubuntu 24.04, [PS3DEV nightly-2026-11-16](https://github.com/ps3dev/ps3dev/releases/tag/nightly-2026-11-16) including portlibs and PPU GCC 13.2.0 under `/opt/ps3dev`. The toolchain file expects that path. Use Bash, Git, GNU coreutils, `flock`, CMake 3.24 or later, Ninja, Make, pkg-config, GCC, G++, Python 3.11 or later, libelf and OpenSSL. The [setup script](../tools/ps3/setup-ppu.ps1) records the exact archive URLs and SHA-256 values.

Use a writable `/opt/barony/deps` dedicated to this project. [deps.sh](../tools/ps3/deps.sh) checks out pinned revisions of PhysicsFS, SDL_net and RapidJSON there. The first build fetches [PSL1GHT](https://github.com/ps3dev/PSL1GHT/tree/dd4e8c9be744e3273d665c393fa6d97a87402e2e) if it is missing.

~~~bash
bash tools/ps3/deps.sh
JOBS=4 bash tools/ps3/game-build.sh Release
~~~

## Output and troubleshooting

The main output is `out/ps3/build/Release/barony.elf`, a stripped PowerPC executable. CMake builds the visibility worker with `spu-gcc` and embeds it in the executable. The same directory contains the unstripped `barony_ppu` and `barony.map` for development. The build stops before packaging, signing or installation. An ELF alone cannot be installed from the XMB.

- If the build reports that `src/Config.hpp` shadows the target configuration, move the old generated file out of the source directory. CMake writes the correct one under the build directory.
- If the worker fails to build, check that the PS3DEV installation includes `spu/bin/spu-gcc`, `spu/bin/spu-strip` and `spu/lib/libsputhread.a`.
- For a constructor-order or import check failure, confirm the toolchain version and the PSL1GHT revision. Those checks depend on the pinned libraries.
- If the compiler runs short of memory, lower `JOBS`. Reuse the same build directory to resume.
- The optional `Debug` configuration is intended for development and expects additional test infrastructure. Use `Release` for standalone data path selection.

## Optional developer console

The default build leaves the network command interface off. To include it, run one of these commands from the repository root.

~~~bash
BARONY_PS3_DEVTOOL=ON JOBS=4 bash tools/ps3/game-build.sh Release
~~~

~~~powershell
wsl.exe -d BaronyPS3-Noble --exec env BARONY_PS3_DEVTOOL=ON bash tools/ps3/game-build.sh Release
~~~

The [PC dashboard](../tools/ps3/devtool/README.md) uses Python 3.10 or newer. Use a dedicated link with the PC at `10.1.1.1` and the PS3 at `10.1.1.2`. The game accepts unauthenticated UDP commands on this link. Keep it isolated. Rebuild without the environment variable to disable the interface again.

## Offline checks

Run these in Linux or the WSL distribution. The Python suite includes synthetic data and gameplay fixtures. Some tests compile small C++ programs with GCC sanitizers.

~~~bash
python3 -B -m unittest discover -s tools/ps3/validation -p 'test_*.py'
python3 -B -m unittest discover -s tools/ps3/devtool -p 'test_*.py'
python3 -B tools/ps3/validation/test_grave_action.py
python3 -B tools/ps3/validation/test_storage_wait.py
python3 -B tools/ps3/validation/test_level_transition.py
python3 -B tools/ps3/validation/test_magic_projectile.py
for test in aoe combat_paths combat_sight dialogue enemy_bar_cache pool_packet skill_sheet visibility view_dither voxel_lighting world_basis; do
    python3 -B "tools/ps3/validation/test_${test}.py"
done
python3 -B platform/ps3/audio/tests/test_streaming.py
g++ -std=c++17 -O2 -pthread tools/ps3/validation/check_live_memory.cpp -o /tmp/barony-check-live-memory
/tmp/barony-check-live-memory
g++ -std=c++17 -O2 -I. tools/ps3/validation/check_launch.cpp -o /tmp/barony-check-launch
/tmp/barony-check-launch
g++ -std=c++17 -O2 platform/ps3/simulation/tile_step_test.cpp -o /tmp/barony-check-tile
/tmp/barony-check-tile
python3 -B platform/ps3/metrics/test_death.py
python3 -B platform/ps3/metrics/test_cadence.py
~~~

With the PS3 toolchain installed, run the following checks for LAN and UPnP behavior, GPU command generation, visibility and save recovery. The network tests use simulated sockets and router responses.

~~~bash
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
bash tools/ps3/validation/test-lan.sh out/ps3/test-lan
bash platform/ps3/gpu/tests/build.sh out/ps3/test-gpu
bash platform/ps3/render_tests/test.sh out/ps3/test-render
bash tools/ps3/validation/test-storage.sh out/ps3/test-storage
~~~

## Game data for local builds

If you're using an installed game package, follow the [Steam copy guide](PLAY.md#copy-the-game-files-from-steam). The package already provides the manifest.

For a build from source, you can verify your own Steam files and generate a private manifest with Python 3.11 or newer. Set `BARONY_ROOT` to the directory containing `maps` and `sound`.

~~~bash
mkdir -p out/ps3
python3 -B tools/ps3/verify_data.py --root "$BARONY_ROOT" --output out/ps3/data-check.json --manifest out/ps3/Barony.manifest
~~~

The standalone game looks for `USRDIR/Barony.manifest` first, then checks for a manifest inside the selected `BaronyData` folder. Keep the manifest, diagnostic report and game files local.

## Optional Windows reference build

The [reference project](../tools/ps3/host) supports comparison with the PC simulation and direct LAN testing. It uses Visual Studio 2022 with the MSVC x64 C++ workload, Windows SDK, CMake, Git and a bootstrapped vcpkg checkout. Use the baseline in [vcpkg.json](../tools/ps3/host/vcpkg.json) and set `VCPKG_ROOT` to that checkout. From PowerShell run `./tools/ps3/build-host.ps1 -Configuration Release`. The PS3 build is independent of this optional target.
