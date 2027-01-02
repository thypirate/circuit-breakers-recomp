# Circuit Breakers Recompiled

![The recompiled port at the start of a race on the CANYON 2 course](assets/cb-canyon-start.jpg)

Static recompilation of **Circuit Breakers** (USA, SLUS-00697) built on
[psxrecomp](https://github.com/mstan/psxrecomp), using the fork
[thypirate/psxrecomp](https://github.com/thypirate/psxrecomp) for this game's fixes.

> [!NOTE]
> Unofficial port. **The game is playable.** You need your own copy of the game, which is not included. A BIOS dump of
> your own console is recommended; without one the free OpenBIOS is used.

# Status

- **Playable** on Windows, with one to four players.
- **Courses**: all 16 race courses and all 16 battle courses work, each also in reverse.
- **Disc**: USA (SLUS-00697), one data track and eight CD audio tracks with the music. The build checks the dump and
  refuses other versions and dumps with missing or cut music files.
- **Runs natively**: the game's code is recompiled from your disc, so almost all of it runs as native code.
- **Linux and macOS**: build kits exist, but nobody has played the game there yet.

# Features

All are on by default. The first six are on the launcher's Mods page, where each one can be switched back to the
original. Cars, courses and handling stay unchanged.

- **Smooth 60 fps**: races, battles and 3D menus show one in-between picture per original picture. The game keeps
  its original speed. The pause menu and result page stay at 30.
- **Widescreen**: races, battles and 3D menus show more at the sides without stretching. Rain and snow appear there
  too. 16:9 is the default, or "Fit to window" goes up to 21:9. Intro and logo screens stay 4:3.
- **Full car models**: every car keeps its detailed model and separate wheels at any distance, also in the room where
  you choose one. The original uses a simpler model further away.
- **Steady geometry (PGXP)**: roads, walls and cars no longer wobble and textures stay straight, also in the underwater
  courses.
- **Far view**: in races, the course, cars and objects are drawn about twice as far before they fade into the sky.
- **Analog controls**: a gamepad's left stick steers gradually, the right trigger accelerates and the left trigger brakes,
  for all four players. LB changes the weapon, RB uses it. The D-pad and other buttons work as before. The smaller
  stick dead zone is optional.
- **Vibration** for all four players.
- **In-game menu** (F10, Ctrl+L or Select + L3): display, graphics, audio, game and system pages.
  The full menu needs the OpenGL renderer; other renderers keep the small menu.
- **Button remapping**: change keyboard and gamepad buttons on the launcher's Controller page. By default, the arrow
  keys steer, X accelerates, Z brakes, W uses a weapon, R changes it and Enter pauses.
- **Notice of a new version** in the launcher. The launcher tells you when a new version is out. It asks GitHub at most
  once a day and downloads nothing. GitHub sees your internet address, as with every visit. You can turn it
  off under Settings, General.

|           |                              |
| --------- | ---------------------------- |
| Players   | 1-4                          |
| Region    | USA                          |
| Discs     | 1                            |
| Developer | Supersonic Software          |
| Publisher | Mindscape                    |
| Year      | 1998                         |

# How to play

You need:

- **Your own copy of Circuit Breakers** (USA, SLUS-00697), dumped as BIN + CUE. Keep the `.cue` and all nine `.bin`
  files together in one folder: tracks 2-9 hold the music.
- **Recommended: an SCPH-1001 BIOS** dumped from your own console. Without one, the bundled
  [OpenBIOS](https://github.com/grumpycoders/pcsx-redux) (a free PS1 BIOS) is used.
- Windows 10 or later (64-bit) and about 3 GB of free disk space. Linux and macOS kits exist but are untested for this
  game.

Get the newest **build kit** from the [Releases](../../releases) page (Windows:
`CircuitBreakers-vX.Y.Z-windows-x64-build-kit.zip`). A kit is not the game: it is the source plus a launcher that
builds the game on your computer from your own disc. It holds no game code, disc data or Sony BIOS.

1. Extract the kit to a short folder, such as `C:\Circuit`.
2. Double-click **`CircuitBreakers.exe`**. The first start downloads the build tools once (about 200 MB, with their own
   Python).
3. Press **Browse Disc** and choose your disc's `.cue` file. A BIOS is optional.
4. Press **Generate & rebuild**. It checks the disc, builds in a few minutes, then starts the game.
5. To play again, double-click `CircuitBreakers.exe`.

A disc that is not the expected dump stops the build and changes nothing. `Build_From_Disc.cmd` runs the same build in
a console window. It needs Python, or uses the one the setup installed. `BUILD_FROM_DISC.txt` has the details and the
Linux and macOS steps.

For two to four players, choose an input under Player 2, 3 and 4 in the launcher.

# Report a bug

Found a bug? [Open a bug report](https://github.com/thypirate/circuit-breakers-recomp/issues/new?template=bug_report.yml).
The form asks for your kit version, system, settings and where in the game it happened. A screenshot, short video or
save state helps most. For a crash or freeze, also attach `psx_last_run_report.json` from the kit folder or its
`build-release` folder. It holds folder paths, so replace your user name in it first.

# Build from source

For development. On Windows, in Git Bash, with the retcomm `cmake-clang-v1` toolchain pack:

```bash
git submodule update --init --recursive
source ~/.local/share/retcomm/toolchains/cmake-clang-v1/latest/env.sh
./psxrecomp/tools/ci/build_emitters.sh --build-dir build-win-recompiler
export PSXRECOMP_GAME="$PWD/build-win-recompiler/psxrecomp-game.exe" PSXRECOMP_BIOS="$PWD/build-win-recompiler/psxrecomp-bios.exe"
python psxrecomp/psxrecomp_cli.py generate --config game.toml --project-root . \
  --disc "disc/Circuit Breakers (USA).cue" --bios bios/SCPH1001.BIN
# Configures, builds, and stages overlay_toolchain/ beside the runtime so
# streamed overlays can be compiled to native code (a bare cmake build
# skips that stage and leaves every overlay gap interpreted).
python psxrecomp/psxrecomp_cli.py rebuild --config game.toml --project-root . --build-dir build-win --no-pgo
build-win/CircuitBreakers_Recompiled.exe
```

Put your dumps in `disc/` and `bios/` first (both are gitignored). `generated/`, the game code recompiled from
your disc, stays on your machine and is never committed.

Cover art for a source build goes in `build-win\artwork\SLUS-00697\`. A file with `front` in its name is shown
first.

# Folder structure

```text
circuit-breakers-recomp/
├── game.toml, game_options.toml   title config: disc identity, video defaults, options
├── symbols.toml                   names of identified game routines and addresses
├── seeds/, codegen_setup.*        recompiler inputs (function entry points)
├── catalog_identity.json, disc_probe.json, .recomp.json   disc identity from the scaffold's probe
├── src/                           feature code, one file per package
├── mods/preloaded/                option packages, one per feature (Mods page in the launcher)
├── assets/                        the app icon and the README screenshot
├── packaging/                     build kit scripts and player instructions
├── scripts/                       build kit, version, boot test and exe check scripts
├── docs/                          RELEASING.md (how a release is made), TESTING.md (test variables)
├── tools/                         app icon drawing (tools/icon, see assets/ICON_SOURCE.md)
├── psxrecomp/                     the framework (submodule: thypirate/psxrecomp fork)
├── recomp-ui/                     the launcher (submodule: thypirate/recomp-ui fork)
├── CHANGELOG.md                   changes per release
└── VERSION                        base version
```

# Legal

This port's original code is licensed under the [MIT License](LICENSE). The exceptions are the files that come
from the [PSXRecomp](https://github.com/mstan/psxrecomp) project template, listed in
[LICENSE-PolyForm.md](LICENSE-PolyForm.md): they stay under the PolyForm Noncommercial License 1.0.0, like
[PSXRecomp](psxrecomp/LICENSE) itself. `recomp-ui/` has its own [MIT license](recomp-ui/LICENSE).

Builds and build kits include PSXRecomp, so they are for noncommercial use only. PSXRecomp's
[additional permissions](psxrecomp/PERMISSIONS.md) (free access, voluntary donations) apply to them. Releases must be
free to download and play.

Circuit Breakers and its artwork belong to their respective owners. This project is not affiliated with or endorsed by them. No game
data is included.

You must own the original game. Disc images under `disc/` are gitignored and
must never be committed. Retail BIOS dumps are not redistributed and no C
derived from one may be committed; releases run on the bundled MIT OpenBIOS.

# Credits

- **Circuit Breakers**: developed by Supersonic Software and published by Mindscape. No game data is included in this
  project (see the disclaimer below).
- **[PSXRecomp](https://github.com/mstan/psxrecomp)** by mstan: the static recompilation framework this port is
  built on. This game's framework fixes live in the [thypirate/psxrecomp](https://github.com/thypirate/psxrecomp)
  fork.
- **[recomp-ui](https://github.com/RetroPortingToolKit/recomp-ui)**: the launcher, used through the
  [thypirate/recomp-ui](https://github.com/thypirate/recomp-ui) fork.
- **[Oxanium](https://github.com/sevmeyer/oxanium)** by the Oxanium Project Authors (SIL Open Font License 1.1): the font
  of the in-game menu, the save states screen and the launcher.
- **[OpenBIOS](https://github.com/grumpycoders/pcsx-redux)** from the PCSX-Redux project: the free PS1 BIOS
  bundled with releases.
- **[Beetle PSX](https://github.com/libretro/beetle-psx-libretro)** (Mednafen): the reference emulator the
  recompiled game is tested against.
- **[Ghidra](https://github.com/NationalSecurityAgency/ghidra)** and **[REA](https://github.com/morluto/rea)**:
  reverse engineering of the game's code.
- **[SDL3](https://github.com/libsdl-org/SDL)**, libchdr, zlib, libwebp, toml11, stb_image, xxHash, json11,
  TinyCC, the Python embeddable package (overlay toolchain) and the other libraries listed in
  [psxrecomp/THIRD_PARTY_ATTRIBUTION.md](psxrecomp/THIRD_PARTY_ATTRIBUTION.md).

# Disclaimer

This is a ai-assisted human-led project, meaning the code, framework fixes and reverse engineering analysis are largely ai-written but i always test the builds and features to make sure the game runs 100% with no issues.
