# Reviewing the PS3 port

This repository starts with a source snapshot. For a baseline comparison, use [TurningWheel/Barony at 962a5ce](https://github.com/TurningWheel/Barony/tree/962a5ce36d10207beef7d8673876e0cebf8e76e4), four commits after the [v5.0.2 tag](https://github.com/TurningWheel/Barony/releases/tag/v5.0.2). The port keeps the game version at 5.0.2. Its PS3-specific files live under `platform/ps3` and `tools/ps3`.

## Before making a snapshot public

- [ ] Review the tracked files and commit history. Exclude Steam data, generated manifests, artwork, saves, captures, logs, credentials, machine paths, SDK components and compiled packages. The ignore rules are a convenience and cannot remove files from history.
- [ ] Keep the [Barony license](LICENSE.txt), file headers and [third-party notices](licenses/README.md) intact. Check the origin and distribution terms of any new code.
- [ ] Follow the [build guide](docs/BUILD.md) in a fresh directory. Run the offline checks and review compiler warnings. The pinned GCC build currently reports `-Wmultichar` in `src/net.cpp` and `src/ui/MainMenu.cpp`. Changes to those packet identifiers need testing on both endian architectures.
- [ ] Verify the [Steam copy instructions](docs/PLAY.md) against your own installation. Keep [locally generated files](docs/BUILD.md#game-data-for-local-builds) out of the repository.
- [ ] Update the [changelog](CHANGELOG.md) and check the links in the [README](README.md). Review any release attachments separately.

## Changes and bug reports

Keep changes focused. Describe the platform, build configuration, expected result, observed result and the shortest reproduction steps you have. For a game issue, include the character class, level and seed if relevant. State which checks ran and whether the result came from a physical PS3, the Windows reference build or a synthetic test.

Please share only the relevant, redacted lines of diagnostics. Leave personal information, private network details, game assets and saved profiles out of issues and pull requests.
