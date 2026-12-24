# Releasing

A release is the **build kits** for Windows, Linux and macOS: the sources at one commit plus a launcher (Windows,
`CircuitBreakers.exe`) or script that builds the game on the player's computer from their own disc.
`.github/workflows/release.yml` assembles them, checks each on GitHub's runners and publishes the release;
`.github/workflows/check-release.yml` then checks what was published. The tooling is ported from Porsche Challenge.
Circuit Breakers is one disc (USA, SLUS-00697) with nine tracks: one data track and eight music tracks.

The pipeline is shared with the other ports: `release.yml` and `check-release.yml` call the reusable workflows in
`port-common/` (thypirate/psx-port-common, `.github/workflows/kit-release.yml` and `kit-check-release.yml`, pinned
to the commit the `port-common/` submodule pins), and the `scripts/` named here run `port-common/kit/`. This port
keeps only its values, in `packaging/port.env` (`port-common/kit/README.md` lists the keys), and its own
`packaging/kit/BUILD_FROM_DISC.txt` and `cmake_options.txt`. A change to the pipeline itself goes to
psx-port-common first, then a `port-common` bump here.

No prebuilt game is ever published. A built game (`build-win/`, or `build-release/` in a kit) holds the game's code,
translated to C and compiled, so it stays on the machine it was built on.

## Versions

The `VERSION` file at the repository root (one line, `X.Y.Z`, a [Semantic Version](https://semver.org)) is the only
version source. CMake hands it to the build (the runtime's `PSX_GAME_VERSION`), and each kit carries it in its
`VERSION` file; `scripts/build_setup_host.sh`, the kit scripts and `release.yml` read it too. Between releases it
holds the last released version: nothing counts commits, and no tag or script works the version out.

A release sets it in one commit, `chore: release X.Y.Z`, that changes `VERSION` to `X.Y.Z` and renames the CHANGELOG's
`## [Unreleased]` to `## [X.Y.Z] - YYYY-MM-DD` (with a new, empty `## [Unreleased]` above it). Pick X.Y.Z from what
changed since the last release:

| Changes since the last release | Bump | Example |
|---|---|---|
| fixes only (`fix: ...`) | patch | 0.2.0 → 0.2.1 |
| a new feature (`feat: ...`) | minor, patch back to 0 | 0.2.1 → 0.3.0 |
| a breaking change (`feat!: ...`, `BREAKING CHANGE:`) | major (minor while still 0.x) | 0.3.0 → 0.4.0, 1.2.3 → 2.0.0 |

Then run the release workflow (below). Without a version it uses `VERSION`, and it refuses to publish when the tag
`vX.Y.Z` exists already: the bump was forgotten, and publishing would replace the last release's kits.

## 1. Prepare

- Commit everything the release should contain: a kit holds only what is committed (see `--allow-dirty` below).
- Push the framework fork first if `psxrecomp/` points at a new commit
  (`git -C psxrecomp push origin main`), and the launcher fork if `recomp-ui/` moved; then push
  `main`. The kits are made from what is on GitHub.
- Set the version: commit `chore: release X.Y.Z`, with `VERSION` changed to `X.Y.Z` and the CHANGELOG's
  `## [Unreleased]` renamed to `## [X.Y.Z] - YYYY-MM-DD` (see "Versions"). That section's text becomes the release
  notes.

## 2. Playtest

Check the working build first (it needs the disc and a BIOS, so it runs on the developer's machine only):

```bash
python scripts/smoke_boot.py                 # boots build-win without a window, muted, until the menu runs
python -I port-common/tools/audit_exe.py build-win/CircuitBreakers_Recompiled.exe \
  --disc "disc/Circuit Breakers (USA) (Track 1).bin" --against bios/SCPH1001.BIN
```

`audit_exe.py` compares every 32-byte run of the exe with the disc's data track and the BIOS. The exe is compiled from
translated code, so any shared run means disc or BIOS bytes were copied into it. It needs numpy.

Then build the kit and test it the way a player uses it. The release workflow has no disc, so it checks each kit only
with a stand-in: a kit that nobody built from a real disc has not been tested.

```bash
V=X.Y.Z
# The setup launcher CircuitBreakers.exe (no game C, OpenBIOS only), from the tracked files:
scripts/build_setup_host.sh --out dist/setup-host --version $V
# Prebuilt emitters + framework compiler cache, built from a kit of this commit (needs a commit, like the kit):
scripts/package_source_kit.sh --platform windows-x64 --version $V --out-dir dist/prekit --no-setup-host
mkdir -p dist/prekit-x && unzip -q dist/prekit/CircuitBreakers-v$V-windows-x64-build-kit.zip -d dist/prekit-x
scripts/build_kit_cache.sh --kit dist/prekit-x/CircuitBreakers-$V --out dist/kit-cache
scripts/package_source_kit.sh --platform windows-x64 --version $V --setup-host dist/setup-host --kit-cache dist/kit-cache
# dist/CircuitBreakers-vX.Y.Z-windows-x64-build-kit.zip
```

`--allow-dirty` on both `package_source_kit.sh` calls packs the working copy instead of `HEAD` (through a temporary
index; nothing is committed), for testing the tooling itself. Never publish such a kit.

The Windows kit also ships `build-recompiler/` (the recompiler, prebuilt) and `kit-cache/ccache/` (the runtime,
launcher, shared cores, third-party libraries and OpenBIOS, already compiled with the kit's flags), so a player's
first build compiles little more than the game C. `build_kit_cache.sh` makes them from a kit made without them
(ccache keys on source bytes, and a kit's files are not the working copy's), with stub game and SCPH-1001 files that
hold no code and are never compiled, and rebuilds the objects from a second folder to prove they all hit.
`package_source_kit.sh --kit-cache` refuses them unless they match the version, the commit and the staged
framework sources. If the kit's sources ever drift from them, the player's build just compiles as before.

Unzip the kit into a fresh folder outside the repo, with no `PSXRECOMP_*` variables set, and build the way a player
does: double-click `CircuitBreakers.exe`, pick the disc and press Generate & rebuild; then, in another fresh folder,
`Build_From_Disc.cmd` with the disc and the BIOS named. Each build must boot to the menus and start a race. The
owner tests the kit and OKs it before anything is published.

### Setup launcher

The Windows kit's main build path is `CircuitBreakers.exe` at its root: the framework's setup host (the runtime with no
game C and only OpenBIOS, `-DCB_SETUP_HOST=ON`), whose first-run wizard runs `generate` and `rebuild` with the kit's
flavor, then starts `build-release/CircuitBreakers_Recompiled.exe` and forwards there from then on.
`Build_From_Disc.cmd` is the alternative (it needs Python 3.11+, or the Python the launcher's setup installed).
`codegen_setup.c` only names the title and its folders; the wizard is the framework's own. The kit's flavor is
`packaging/kit/cmake_options.txt`, which the wizard, both player scripts, the kit cache and CI pass to
`rebuild --cmake-options-file`. Its Windows-only line adds link-time optimisation (`-DPSX_RUNTIME_IPO=ON`), which the cache reads too.
`scripts/check_kit_options.py` checks that every path still gets the same options.

## 3. Publish

```bash
gh workflow run release.yml --ref main -f version=X.Y.Z -f publish=true -f prerelease=false
gh run watch                      # follow it
```

Run it on the ref the playtested commit is on (`main`, or a release branch) once it is pushed: the kits hold that
ref's sources and the release is created at the commit the workflow ran on. The version defaults to the `VERSION`
file's. The workflow builds a Windows, Linux and macOS kit, checks each on Linux x64, Windows x64 and macOS arm64
with a stand-in disc, then creates the release `vX.Y.Z` with the kits, their `.sha256` files and the CHANGELOG
section as notes, plus a table of the downloads. A full release is marked "Latest"; `-f prerelease=true` makes a
pre-release instead. Running it again for an existing release with `-f version=X.Y.Z` replaces the kits and keeps the
notes. Without `-f publish=true` it only builds and checks the kits (Actions artifacts).

Once the repository is public, a published release and its kits are visible to everyone at once. Before publishing,
check that the CHANGELOG section reads well as release notes.

If the macOS check never starts ("The job was not acquired by Runner of type hosted even after multiple attempts",
GitHub's macOS arm64 runners are often busy), nothing is published. Run it again later, or add
`-f skip_macos_verify=true`: the macOS kit is then built and published without its Mac test build, and the release
notes say so. The Windows and Linux kits are still checked.

Then run `check-release.yml` by hand: it does not start by itself, because a release that `release.yml` creates
with the workflow's own token triggers no other workflow.

```bash
gh workflow run check-release.yml --ref main -f tag=vX.Y.Z
gh run watch
```

It passes only when the release holds nothing but build kits (any other asset, such as a Windows zip, fails it),
each matching its `.sha256`, none holding a built game, disc, BIOS, save or generated content, and the Windows kit
holding the setup launcher. If it fails, delete the bad asset
(`gh release delete-asset vX.Y.Z FILE`). The same checks run offline on a local kit with
`scripts/check_release_assets.sh DIR` (a folder holding the kits and their `.sha256` files).

## Releasing fixes without what came after them (release branch)

When `main` has moved past the commits a release should hold (for example fixes are ready but a newer `feat:` is
not), release from a branch instead.

1. Branch from the last commit to ship: `git worktree add -b release/X.Y.Z build-release-tree <commit>`. Work in
   the worktree **on the branch**, not on a detached HEAD, or the commits never reach the branch.
2. Cherry-pick the fixes from `main` (or squash them into one `fix:` commit listing the `main` commits; the
   version comes from `VERSION` alone, so the number of commits does not matter).
3. Set the version on the branch: a `chore: release X.Y.Z` commit with `VERSION` = `X.Y.Z` and the `## [X.Y.Z] -
   YYYY-MM-DD` CHANGELOG section (see "Versions"), and push the branch.
4. Build and test its kit in the worktree as in step 2.
5. Publish from the branch: `gh workflow run release.yml --ref release/X.Y.Z -f version=X.Y.Z -f publish=true
   -f prerelease=false`.
6. Bring the release into `main` as a `chore:` commit: `VERSION` = `X.Y.Z`, and the `[X.Y.Z]` CHANGELOG section
   in place of the `[Unreleased]` entries it covers (entries for what did not ship stay under `[Unreleased]`).
   Do not merge the branch.
7. Once the release workflow has passed, delete the branch and the worktree. The tag keeps the commits.
