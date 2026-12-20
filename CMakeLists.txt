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

# --- Opt-in product surfaces (OFF by default in the framework) -------------
# The shared recomp-ui Dear ImGui launcher is where players pick the disc, the BIOS and their settings. It is
# built from the recomp-ui checkout at the repo root (submodule: the fork thypirate/recomp-ui, branch feat/smaa,
# same commit as the other ports), or from -DRECOMP_UI_ROOT=<checkout>. Without one the game boots
# straight in and settings come only from game.toml, settings.toml and env vars.
# The wizard (WIZARD_CMAKE_BLOCK / ENABLE_SETUP_WIZARD) is the first-run disc
# picker of the build kit's setup launcher; it comes with the release tooling.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/recomp-ui/recomp_ui.cmake" OR
   (RECOMP_UI_ROOT AND EXISTS "${RECOMP_UI_ROOT}/recomp_ui.cmake"))
    set(PSX_RECOMP_UI ON CACHE BOOL "Build the recomp-ui launcher" FORCE)
else()
    message(WARNING "No recomp-ui checkout (recomp-ui/ or -DRECOMP_UI_ROOT): building WITHOUT the launcher")
    set(PSX_RECOMP_UI OFF CACHE BOOL "No recomp-ui checkout" FORCE)
endif()
# Full netplay UI — enable after adding recomp-ui + testing:
# if(EXISTS "${PSXRECOMP_ROOT}/lib/recomp-net/CMakeLists.txt")
#     set(PSX_NETPLAY ON CACHE BOOL "…" FORCE)
# endif()
# First-run setup wizard — enable after testing:
# set(PSX_SETUP_WIZARD ON CACHE BOOL "…" FORCE)
include("${PSXRECOMP_ROOT}/runtime/runtime.cmake")

# This project's own mod catalog. The FRAMEWORK stages it -- together with its
# builtin psx.* packages -- into <exe-dir>/mods/bundled, and refuses to
# configure if a catalog exists here but is not declared. Shared Internal
# Resolution is included even with a builtin allowlist, enabled at 4x on fresh
# profiles, with 1x..32x choices; do not supply a title-local copy of that id.
# Never copy the catalog by hand: five titles did, and framework 4cc04be3's rename of the staged
# directory broke all five silently (bead beads-eio.3.101).
set(PSX_PRELOADED_MODS "${CMAKE_CURRENT_SOURCE_DIR}/mods/preloaded")
if(NOT IS_DIRECTORY "${PSX_PRELOADED_MODS}")
    set(PSX_PRELOADED_MODS "NONE")
endif()

psxrecomp_add_game_runtime(psx-runtime
    PRELOADED_MODS_DIR "${PSX_PRELOADED_MODS}"
    # PGXP build flavour: keeps the exact projection of a vertex through stores, reloads and copies.
    PGXP
    # ENABLE_NETPLAY_IF_PRESENT
    # NETPLAY_LOBBY_URL "ws://netplay.retcomm.net:8765"
    # ENABLE_SETUP_WIZARD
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
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_widescreen.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_weather.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_detail.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_geometry.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_distance.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_course.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/cb_controls.c"
    # CODEGEN_SETUP_SOURCES — add with recomp-ui / wizard later
)

# Stage runtime configs next to the exe for direct build/ launches. Only copy
# files that exist — never fail POST_BUILD when game_options.toml is absent.
foreach(_PSX_RUNTIME_CONFIG game.toml game_options.toml)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}")
        add_custom_command(TARGET psx-runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}"
                "$<TARGET_FILE_DIR:psx-runtime>/${_PSX_RUNTIME_CONFIG}"
            COMMENT "Staging ${_PSX_RUNTIME_CONFIG}"
            VERBATIM)
    endif()
endforeach()
