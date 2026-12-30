cmake_minimum_required(VERSION 3.20)
set(PSXRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp" CACHE PATH
    "Path to psxrecomp")
if(NOT EXISTS "${PSXRECOMP_ROOT}/runtime/runtime.cmake")
    message(FATAL_ERROR
        "PSXRecomp runtime is missing: ${PSXRECOMP_ROOT}/runtime/runtime.cmake\n"
        "This project expects the psxrecomp framework checkout at ${PSXRECOMP_ROOT}.\n"
        "Run: git submodule update --init --recursive\n"
        "If psxrecomp/ is not a submodule, set -DPSXRECOMP_ROOT=<path-to-psxrecomp>.")
endif()

project(CircuitBreakersRecomp LANGUAGES C CXX)

# The launcher, the setup launcher (CircuitBreakers.exe in the Windows build kit, codegen_setup.c) and the kit's
# compiled cache: the same steps in every port, explained in port-common/cmake/port_setup.cmake.
option(CB_SETUP_HOST "Build the setup launcher (no game C; first-run generate + rebuild wizard)" OFF)
include("${CMAKE_CURRENT_SOURCE_DIR}/port-common/cmake/port_setup.cmake")
psx_port_setup(CB_SETUP_HOST CircuitBreakers)
include("${PSXRECOMP_ROOT}/runtime/runtime.cmake")

psxrecomp_add_game_runtime(psx-runtime
    # The release version is the VERSION file next to this one, which the framework reads by itself
    # (docs/RELEASING.md, "Versions").
    #
    # This project's own mod catalog. The FRAMEWORK stages it -- together with its
    # builtin psx.* packages -- into <exe-dir>/mods/bundled, and refuses to
    # configure if a catalog exists here but is not declared. Shared Internal
    # Resolution is included even with a builtin allowlist, enabled at 4x on fresh
    # profiles, with 1x..32x choices; do not supply a title-local copy of that id.
    # Never copy the catalog by hand: five titles did, and framework 4cc04be3's rename of the staged
    # directory broke all five silently (bead beads-eio.3.101).
    PRELOADED_MODS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/mods/preloaded"
    # PGXP build flavour: keeps the exact projection of a vertex through stores, reloads and copies.
    PGXP
    # Setup launcher only: its exe name and the setup wizard (psx_port_setup, above).
    ${PSX_PORT_SETUP_ARGS}
    WINDOW_TITLE "CircuitBreakers Recompiled"
    DEFAULT_GAME_CONFIG_PATH "game.toml"
    # The game has 4 players (game.toml). The limit is 5 because the framework leaves the multitap out below 5, and
    # players 3 and 4 need one: one pad on the free port plus four places on the multitap.
    MAX_PLAYERS 5
    # The library's wait for the vblank (0x7A600): counts a timeout on the stack down until the vblank count at 0x8F3DC
    # reaches the target. No other exit depends on the counter and nothing else reads it, so the host may skip the turns.
    NATIVE_IDLE_WAIT_SITES 0x0007A628 0x0007A670
    # No LAUNCHER_BOXART: the launcher ships no cover art and draws its placeholder. Players can add their own in
    # <build dir>/artwork/SLUS-00697/: build-win/ in a checkout, build-release/ in a build kit.
    APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/psxrecomp.ico"
    # Game C from psxrecomp_cli.py generate: local only, never committed (it is derived from the disc).
    # -DPSXRECOMP_REQUIRE_GAME_C=ON makes a checkout without it fail instead of building a setup host.
    GEN_MARKER "generated/SLUS_006.97_dispatch.c"
    GEN_FULL_GLOB "generated/SLUS_006.97_full_*.c"
    # Our own feature code, one file per package in mods/preloaded/packages/.
    EXTRAS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_smooth.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_game_menu.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_widescreen.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_weather.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_detail.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_geometry.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_distance.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_course.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_controls.c"
)

# Stage game.toml, game_options.toml and HOW_TO_RUN.txt next to the exe for direct build/ launches.
psx_port_stage_configs(psx-runtime)

# The in-game menu's drawing, kept in the shared code (port-common/menu, MIT; the font is Oxanium, SIL OFL).
# src/cb_game_menu.c hands it to recomp-ui, which keeps the rows, the input and the settings.
include("${CMAKE_CURRENT_SOURCE_DIR}/port-common/cmake/menu.cmake")
psx_port_add_menu_look(psx-runtime circuit_breakers oxanium_semibold oxanium_extrabold)
