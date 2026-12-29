# Changelog

This file lists notable changes to the Circuit Breakers recompilation, for players and contributors.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Versions follow
[Semantic Versioning](https://semver.org); the `VERSION` file holds the current one, set by each release's
`chore: release X.Y.Z` commit (see `docs/RELEASING.md`). Releases are build kits on the GitHub Releases page.

Settings written as `CB_...=value` are environment variables for test runs. Players set the same options in the
launcher.

## [Unreleased]

### Added

- **New in-game menu.** F10, Ctrl+L, or Select + L3 on a controller now opens a full menu
  in the game's own style: an arena floor where every setting is a glowing disc, drawn for this port in coarse pixels.
  Five pages: Display (fullscreen, window size, scanlines, smoothing, dithering), Graphics (renderer, internal
  resolution, PGXP, antialiasing, CRT filter), Audio (volume), Game (frame rate, picture shape and steady track)
  and System (pause, restart, return to the launcher, quit). L1 and R1 change page, and the mouse works too. Changes are
  saved and show in the launcher. Some settings restart the game when the menu closes, and the menu says so: save first.
  The menu needs the OpenGL renderer; the others keep the small one.
- **Save states screen in the same style.** F7 shows the slots as the numbers on the striped bar, with load, save and
  back as discs and the selected slot's picture in the arena. The keys and buttons are the same as before.
- **Launcher in the same style.** The launcher, its settings and the first-start setup that builds the game from your
  disc use the menu's arena floor, hazard edge, colours and font. Everything is where it was.

### Changed

- **No folder window after a build.** When the Windows build finishes, the game's folder no longer opens in Explorer.
  The build window still shows where the game is.

- **Framework updated to PSXRecomp 12a19be4.** When the game writes the same display mode again (most games do it
  every frame), the renderer no longer stops to wait for the game. The setup program can build the game without a
  window (`--prepare`), for RecompLauncher. Test runs: injected debug input now hands Player 1 back as a neutral pad
  when it ends, so a held direction no longer carries into a savestate. Quitting the game no longer writes a freeze
  report. Reading the disc right after the game pauses it now takes as long as on a console. Builds with the Vulkan
  renderer now follow the dithering setting there too; OpenGL draws the same picture as before.

- **Options are read with the framework's helpers.** The game reads its launcher options through PSXRecomp's shared
  option helpers instead of its own copies of the same code. Every option does what it did before.

- **Release kits come from the shared pipeline in psx-port-common.** The kit scripts, the player scripts (`Build_From_Disc.cmd`, `build_from_disc.sh`, `play.sh`) and the release workflow are now one shared copy; this port keeps only its values in `packaging/port.env`. The player scripts pick up fixes the other ports already had: `build_from_disc.sh` also takes `--bios=`, `--disc` and `--disc=`, and `play.sh` takes `--bios`.

- **No console logo in the launcher.** The launcher no longer shows the PlayStation shapes next to the game title, and
  the build kit no longer carries official box art, disc art or console logos for other consoles.

## [0.1.2] - 2026-12-23

### Fixed

- **RecompLauncher save backups.** The profile now points at the folder the game really writes memory cards to,
  `saves/` at the top of the kit, not `build-release/saves/`. `BUILD_FROM_DISC.txt` and `build_from_disc.sh` named the
  wrong folder too.

## [0.1.1] - 2026-12-23

### Fixed

- **RecompLauncher on Linux and macOS.** The launcher could not start the game from the Linux and macOS kits: their
  start program, `build-release/play.sh`, only exists after a build. Those kits now have `play.sh` at the top. It
  builds the game from your disc on its first start (10 to 30 minutes), then plays; later starts play at once.

## [0.1.0] - 2026-12-23

The first release.

### Added

- **Build kits.** Releases are kits that build the game on your computer from your own disc (USA, SLUS-00697). On
  Windows, double-click `CircuitBreakers.exe`: its setup asks for the disc, installs the build tools and builds the
  game; `Build_From_Disc.cmd` is the alternative. On Linux and macOS, use `build_from_disc.sh`. The build checks the
  disc, including its eight music tracks, and recompiles the game from it. No game data, recompiled game code or BIOS
  is included; the free OpenBIOS is used unless you add your own SCPH-1001 dump. The Windows kit builds with link-time
  optimisation, which saves 7 to 15% of CPU time on average in the busiest races.
- **Smooth Motion, 60 fps.** The game still runs at its original speed; one in-between picture is drawn for each game
  picture, so races, battles and the 3D menus move at 60 fps. The pause menu and the result page stay at 30.
  `CB_60FPS=0` turns it off for a test run.
- **Widescreen**, 16:9 by default and up to 21:9 with "Fit to window", in races, battles and the 3D menus, with nothing
  stretched. Rain and snow fall in the added sides too. The intro and logo screens stay 4:3, and the bars beside them
  can be filled with a dimmed copy of the picture's edges. `CB_WIDESCREEN=4:3` gives the original picture.
- **Full car models.** Every car keeps its detailed model and separate wheels at any distance, also where you choose
  one. `CB_CAR_DETAIL=0` turns it off.
- **Longer view.** In races the course, cars and objects are drawn about twice as far before they fade into the sky.
  `CB_VIEW=0` turns it off.
- **Steady geometry.** Roads, walls and cars no longer wobble and textures no longer bend, also in the underwater
  courses.
- **Analog controls and vibration** for up to four players, through the game's own analog support: the left stick
  steers, the right trigger accelerates, the left trigger brakes, LB changes the weapon and RB uses it. `CB_CONTROLS=0`
  gives the original digital pad.
- **Button remapping** for keyboard and gamepads, in the launcher.
- **First pad pressed is Player 1.** With no pad picked for Player 1 in the launcher, the pad you press first plays.
- **RecompLauncher profile.** Each kit has a `recomplauncher.json`, so RecompLauncher can ask for your disc, start
  the game and find your memory card saves.

### Known issues

- On a slower PC the heaviest courses can drop a little below 60 fps for a few seconds of a lap. "Original" under View
  Distance helps most.
- The Linux and macOS kits have not been played yet.
