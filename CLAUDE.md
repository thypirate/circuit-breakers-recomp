# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this repo is

An investigation and static-recompilation project for **Circuit Breakers (USA), SLUS-00697** (one disc, 1998, Supersonic
Software), built on the [PSXRecomp](https://github.com/mstan/psxrecomp) framework (PolyForm Noncommercial 1.0.0). Two
goals, in order:

1. **Understand** how the shipped game works (main loop, race pacing, split screen, rendering, CD music) from the
   original bytes. Findings go to `scratchpad.md` with addresses and evidence.
2. **Reproduce and test**: recompile it with PSXRecomp, check the native build against the Beetle PSX reference
   (`psx-beetle`) running the same disc, then add modern features that keep the game's feel (60 fps first: it is a
   racing game).

It uses another engine than the Syphon Filter ports (`thypirate/syphon-filter-1-recomp`, `-2-recomp`, `-3-recomp`) and
Porsche Challenge (`thypirate/porsche-challenge-recomp`). Their framework work, build recipe, launcher and release
process carry over; their hook sites, byte patterns and addresses do not. The layout is PSXRecomp's New Project Layout:
game code and config at the root, `psxrecomp/` as a submodule on the fork `thypirate/psxrecomp`, branch
`main`, and `recomp-ui/` (the launcher) on the fork `thypirate/recomp-ui`, branch `feat/smaa`.

Status (2026-12-23): **v0.1.0 published**, the first release (build kits only, tag on main 38486b5). Playable on
Windows. The user tested all courses (16 race and 16 battle, each also reversed) and the Windows kit (built with
link-time optimisation); the v0.1.0 kit builds from the disc and races with SCPH-1001 and with OpenBIOS. `release.yml`
verified all three kits before publishing, and `check-release.yml` passed on the published release. Nobody has played
the Linux and macOS builds. Features:

| Source file | What it does |
|---|---|
| `src/cb_smooth.c` | 60 fps in races, battles and the 3D menus, drawn by the game's own code |
| `src/cb_widescreen.c`, `src/cb_weather.c` | widescreen up to 21:9; rain and snow in the added sides |
| `src/cb_detail.c` | full car models at any distance, also in the car room |
| `src/cb_geometry.c` | steady geometry (PGXP): the switch, and the underwater courses |
| `src/cb_distance.c` | longer view in races, with larger draw buffers and a second ordering table in added memory |
| `src/cb_course.c` | draws the course pieces natively, with the game's packets, for speed; keeps grid lookups inside the course |
| `src/cb_controls.c` | presents gamepads as the analog pad the game knows: stick, triggers, vibration for players 2-4 |

Next steps: `plan.md` (local) and the newest entries in `scratchpad.md` (local).

## Disc facts

- Nine tracks, one `.bin` each: track 1 is data (MODE2/2352), tracks 2-9 are CD audio with the music. The `.cue` and
  all nine files must stay together.
- The boot EXE `SLUS_006.97` is the whole game: not a loader, not packed. No code overlays are known: a run from boot
  into a race had no interpreted code.
- **The EXE is linked at KUSEG addresses** (load 0x00010000, entry 0x0008CDE8, no 0x80 prefix). Give tools and configs the
  form they expect, and check a "no match" result with the other form.
- Music: the game reads the disc's track list, then plays a whole CD audio track from its start with auto pause, and
  waits for the drive's "data end" interrupt.
- The digests in `game.toml` cover only track 1. `[game] required_disc_fps` covers the rest: the track layout of the
  complete disc. `verify-disc`, `generate`, the launcher and a direct start refuse a dump with missing or cut music files
  and name the missing ones. Changed bytes inside a music file are not found.
- The game's text mentions 1-4 players, battle mode, analog control, vibration and an add-on disc.

## Windows build (primary)

Native build with the retcomm `cmake-clang-v1` pack (llvm-mingw clang 22, UCRT; ships cmake, ninja, zlib, SDL3 and
Python 3.12). Work in Git Bash and source the pack's `env.sh` first in every shell: Git Bash puts its own
`/mingw64/bin` ahead of the toolchain, and a foreign `libstdc++`/`libc++` DLL makes tools exit non-zero with no
output (`psxrecomp/docs/WINDOWS_TOOLCHAIN_TRAPS.md`). Use the pack's `python` (or `py -3`); a bare `python` or
`python3` outside it is the Microsoft Store stub.

```bash
source ~/.local/share/retcomm/toolchains/cmake-clang-v1/latest/env.sh
./psxrecomp/tools/ci/build_emitters.sh --build-dir build-win-recompiler
export PSXRECOMP_GAME="$PWD/build-win-recompiler/psxrecomp-game.exe" PSXRECOMP_BIOS="$PWD/build-win-recompiler/psxrecomp-bios.exe"
python psxrecomp/psxrecomp_cli.py generate --config game.toml --project-root . \
  --disc "disc/Circuit Breakers (USA).cue" --bios bios/SCPH1001.BIN
python psxrecomp/psxrecomp_cli.py rebuild --config game.toml --project-root . --build-dir build-win --no-pgo
build-win/CircuitBreakers_Recompiled.exe
```

- `--bios` on `generate` builds the retail BIOS backend, needed for the full LLE boot.
- For a first build or after `generate`, use `rebuild`, not a bare `cmake --build`: only `rebuild` stages
  `overlay_toolchain/`, without which every overlay gap stays interpreted.
- Export `PSXRECOMP_GAME`/`PSXRECOMP_BIOS` so the CLI never picks stale emitters from another build folder.
- CMake caches hold absolute paths: after moving the project, delete the build folders and rebuild.
- Symlinks need admin on Windows, so `disc/` and `bios/` hold copies of the user's dump and BIOS.
- Don't switch branches in a checkout while a build runs in it.

## Test runs

- Release builds open the debug TCP server only with `PSX_DEBUG_SERVER=1`. It takes one JSON command per
  connection. Runtime flags: `--headless`, `--no-launcher`, `--bios`, `--disc`, `--debug-port`; there is no
  `--help`, and an unknown flag launches the game. `PSX_BIOS_HLE=0` gives the full LLE BIOS boot.
- **Ports: Circuit Breakers uses 4800-4899** (Porsche Challenge 4700-4799, SF1 4600-4699, SF2 4500-4599, SF3 43xx/44xx
  on this PC). Give each agent or worktree its own port, and check that the listener is the process you started.
- **Muted, controller-blocked test runs.** Set `SDL_AUDIO_DRIVER=dummy` and `SDL_AUDIODRIVER=dummy`, and block a
  connected pad from feeding hidden runs: `SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=0 SDL_XINPUT_ENABLED=0
  SDL_JOYSTICK_RAWINPUT=0 SDL_JOYSTICK_HIDAPI=0 SDL_JOYSTICK_WGI=0 SDL_DIRECTINPUT_ENABLED=0
  SDL_JOYSTICK_DIRECTINPUT=0 SDL_JOYSTICK_GAMEINPUT=0`.
- At most two copies of the game at once. Only stop processes you started.
- The run report (`psx_last_run_report.json` beside the exe) has `overlay_loader.disp_native` / `disp_interp`: the quick
  measure of how much game code ran interpreted. Read it from a default (HLE) boot: a full LLE boot counts mostly BIOS
  kernel code. `screenshot_file` (`path`) saves the native frame.
- For headless runs add `internal_resolution = "1x"` under `[video]` in the `game.toml` of a copied run folder (the key is
  not there by default): about 5 times faster than the 4x default.
- `press` takes `port: 2` and `connected: 1`, which plugs in a second pad for two-player tests.
- CD music check without sound: `audio_wav` with `tap: 1` saves the CD input; a slice of it must be found unchanged in
  one of the track `.bin` files.

## Beetle PSX reference

`psx-beetle` (Beetle PSX standalone with the framework's hook patches) runs the same disc with the same JSON debug
protocol. This port has its own patched copy in `analysis/oracle/beetle-psx-src` (gitignored):
`libretro/beetle-psx-libretro` at 5759277b plus the framework's 7 `psxrecomp/docs/beetle_*.patch` hooks, applied in the
order of `psxrecomp/docs/beetle-linux.md` (any other order fails). `psxrecomp/beetle-psx` is a junction to it. Remove
that junction with `rmdir` before deleting the checkout around it, or the delete goes through it.

```bash
source ~/.local/share/retcomm/toolchains/cmake-clang-v1/latest/env.sh
# once, in analysis/oracle/beetle-psx-src: the static archive comes out named .dll on mingw
mingw32-make platform=mingw_x86_64 STATIC_LINKING=1 HAVE_LIGHTREC=0 -j16
cp mednafen_psx_libretro.dll libmednafen_psx.a
# the reference, from the repo root
cmake -S psxrecomp/runtime -B psxrecomp/runtime/build-win-beetle -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPSX_DEBUG_TOOLS=ON -DPSX_EXECUTION_PROFILE=ENHANCED -DBUILD_TESTING=OFF -DPSX_RECOMP_UI=OFF
cmake --build psxrecomp/runtime/build-win-beetle --target psx-beetle
psxrecomp/runtime/build-win-beetle/psx-beetle.exe analysis/oracle/bios/scph5501.bin \
  --disc "disc/Circuit Breakers (USA).cue" --port 4803
```

- Beetle picks its BIOS by filename: copy SCPH-1001 as `analysis/oracle/bios/scph5501.bin`, or it boots OpenBIOS without
  a message.
- Without a window: `SDL_VIDEODRIVER=dummy` and `SDL_RENDER_DRIVER=software`, plus the mute and pad variables above.
- It reports its frame in `ping`, runs at real-time pace and ignores `quit`, so stop the process you started. Only audio
  tap 0 works. Two pads are always connected.
- Pass absolute paths when another program launches it.

## Layout

- `disc/` (gitignored): the disc's `.cue` and nine `.bin` files, and the boot EXE the probe extracted.
  `bios/SCPH1001.BIN` (gitignored).
- `analysis/` (gitignored): files extracted from the disc, run reports, screenshots, local scripts. Never commit.
- `game.toml`, `catalog_identity.json`, `disc_probe.json`, `.recomp.json`, `seeds/`, `symbols.toml`, `codegen_setup.*`,
  `CMakeLists.txt`: title config, scaffold-generated; edit by hand as evidence comes in.
- `generated/` (gitignored): recompiled game C, produced locally from the player's own disc. Never committed, never
  hand-edited.
- `mods/preloaded/packages/`: option packages, one per feature; their code is in `src/`.
- `assets/`: the app icon, drawn by `tools/icon/draw_icon.py` (Pillow, imagequant), and the README screenshot. Sources and
  rules in `assets/ICON_SOURCE.md`.
- `docs/RELEASING.md`, `CHANGELOG.md`: versions, kit build and release steps. `packaging/kit/`, `packaging/windows/`:
  what a player gets. `scripts/`: `build_setup_host.sh`, `package_source_kit.sh`, `build_kit_cache.sh` and
  `check_release_assets.sh` (the kits), `smoke_boot.py` (boot test; the test itself is `port-common/tools/smoke_boot.py`),
  `port-common/tools/audit_exe.py` (no disc bytes in the
  exe). `.github/workflows/`: `release.yml`, `check-release.yml`. The scaffold's `package_release.sh`,
  `package_prebuilt_release.sh`, `packaging/release*` and `packaging/linux/` make prebuilt packages: not used.
- The kit's build flavor (the cmake options of every player build) is in one file, `packaging/kit/cmake_options.txt`.
  `Build_From_Disc.cmd`, `build_from_disc.sh`, `scripts/build_kit_cache.sh`, the CI compile check in `release.yml` and
  the setup launcher's wizard (`codegen_setup.c`'s `rebuild_cmake_options_file`) all pass it to `psxrecomp_cli.py
  rebuild --cmake-options-file`, which applies the `windows:` lines on Windows only.
  Link-time optimisation (`windows: -DPSX_RUNTIME_IPO=ON`) is in the Windows flavor only: Linux builds with the
  player's own compiler, and no test builds the game code there. `scripts/check_kit_options.py` fails when a path's
  effective options drift; run it after touching any of them.

## Rules

- **Never commit** disc images, the BIOS, files extracted or unpacked from the disc, runtime dumps, savestates,
  `generated/`, `evidence/`, `analysis/`, build trees, zips, `scratchpad.md`, `plan.md`, `why.md` or
  `SKILL-FEEDBACK.md`. Committed paths are repo-relative, never absolute.
- **Framework rules apply** (`psxrecomp/CLAUDE.md`): faithful core over per-game hacks, no printf debugging or log
  files (use the debug server), unknown is acceptable, guessing is not. `psxrecomp/AGENTS.md` (Beads, `F:/` paths)
  is the upstream author's machine setup and does not apply here. Framework fixes go only to the fork
  `thypirate/psxrecomp`, on their own branch with a PR into `main`, never upstream, never as patch files
  here.
- **Evidence over inference.** A finding cites an address plus a debug-server observation or a disassembly
  reference; mark each line O (observed) or I (inferred). Anything else is an open question.
- **Same feel.** Features clean up or smooth what the game already shows. No new effects, no AI art or upscales, no
  change to how the cars handle. No official art (logo, cover, box art) in the repo, README or kits; the app icon is
  our own drawing.
- **Branches and commits.** Every fix, feature or chore gets its own new branch from `main`. Commit only after the user
  has tested and OK'd the change; push and open PRs only when asked (push the fork first when the submodule pointer
  moved). Subjects `feat: …`, `fix: …`, `chore: …`; the body says why and gives the evidence. The repo's local git
  config commits as "Ricardo Barros" with the GitHub noreply email. PRs are merged with merge commits; afterwards,
  offer to delete the branch.
- **Remote.** GitHub `thypirate/circuit-breakers-recomp`, private until the first release. Non-commercial use only:
  players bring their own disc and BIOS. Releases are build kits only.

## Conventions

- `scratchpad.md` (local) is the running log: baseline facts, findings, decisions, open questions, and a "Session
  handoff" at the end. `plan.md` (local) holds the phases and the next steps. Read both first; update both after every
  change or decision.
- **Agent skills.** Load `ps1-recomp` before PSXRecomp work. It is a copy from `thypirate/psx-recomp-skills` in
  `.claude/skills/` and `.agents/skills/` (gitignored). Re-copy it after each skills release. A new worktree doesn't get
  it from git, so copy it in too, and name it in every Codex brief. The `eidetic-engine` and
  `team-soho-engine` skills do not apply to this game.
- **This port tests the general skill.** Where `ps1-recomp` is wrong or missing something, start a `scratchpad.md` entry
  with `[skill:ps1]`, for the next skills harvest.
- **Learn from the earlier ports** for framework, feature and release work: local clones
  next to this one: `../_porsche-challenge-recomp` (closest example, newest release tooling),
  `../_syphon-filter-1-recomp`, `../_syphon-filter-2-recomp` and
  `../_syphon-filter-3-recomp/syphon-filter-3-recomp`. Port the approach, then find every hook site in this game from
  its own code.
- Bump a submodule deliberately and record why in `scratchpad.md`. The submodule pointers are the only record of the
  framework commits; `scripts/package_source_kit.sh` refuses a submodule checked out elsewhere.
- Python that reads disc data runs with `-I`; extractor output goes in `analysis/`, never next to scripts.
