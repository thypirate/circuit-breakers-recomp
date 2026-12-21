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
# Setup launcher (-DCB_SETUP_HOST=ON): the runtime without any game or BIOS C, plus the first-run setup wizard
# (codegen_setup.c). The Windows build kit ships it as CircuitBreakers.exe at the kit root: on first start it asks for
# the player's disc (and an optional SCPH-1001 dump; OpenBIOS otherwise), generates the game C, builds build-release/
# with the kit's flavor, and from then on forwards to that exe. It holds none of the game's code.
option(CB_SETUP_HOST "Build the setup launcher (no game C; first-run generate + rebuild wizard)" OFF)
if(CB_SETUP_HOST)
    set(PSXRECOMP_FORCE_SETUP_HOST ON CACHE BOOL "Setup host: link no game C" FORCE)
    set(PSX_SETUP_WIZARD ON CACHE BOOL "Advertise first-run setup wizard + Generate & rebuild in recomp-ui" FORCE)
endif()
# Build kit: the Windows kit ships kit-cache/ccache (scripts/build_kit_cache.sh), every framework object (runtime,
# launcher, shared cores, third-party libraries, OpenBIOS) compiled with the kit's flags, so a player's first build
# compiles little more than the game C. A checkout has none; -DPSXRECOMP_CCACHE_SEED_DIR= turns it off.
if(NOT DEFINED PSXRECOMP_CCACHE_SEED_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/kit-cache/ccache")
    set(PSXRECOMP_CCACHE_SEED_DIR "kit-cache/ccache" CACHE PATH "ccache directory shipped with the build kit")
endif()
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

# Release version: scripts/version.sh (SemVer from the commit subjects, docs/RELEASING.md) when git can run it,
# else the VERSION file (source kits without .git). The framework takes it as the VERSION_FILE: a Release build
# without -DPSX_GAME_VERSION uses it, and a PSX_GAME_VERSION that differs from it (a sticky cache) is warned about.
set(_CB_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
if(WIN32)
    find_program(CB_BASH bash PATHS "$ENV{ProgramFiles}/Git/bin" NO_DEFAULT_PATH)
endif()
find_program(CB_BASH bash)
# Not System32's bash.exe: that is WSL, which has no view of this checkout's git.
if(CB_BASH AND NOT CB_BASH MATCHES "[Ss]ystem32" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(COMMAND "${CB_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/version.sh"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _cb_version OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _cb_version_rc ERROR_QUIET)
    if(_cb_version_rc EQUAL 0 AND _cb_version MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        set(_CB_VERSION_FILE "${CMAKE_CURRENT_BINARY_DIR}/cb_version.txt")
        file(WRITE "${_CB_VERSION_FILE}" "${_cb_version}\n")
    endif()
endif()

set(_CB_SETUP_ARGS "")
if(CB_SETUP_HOST)
    # The wizard's rebuild gets the kit's flavor from packaging/kit/cmake_options.txt (the Windows-only lines when the
    # launcher is built for Windows): a header that codegen_setup.c includes.
    set(_cb_kit_options_file "${CMAKE_CURRENT_SOURCE_DIR}/packaging/kit/cmake_options.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_cb_kit_options_file}")
    file(STRINGS "${_cb_kit_options_file}" _cb_kit_lines)
    set(_cb_kit_options "")
    foreach(_cb_line IN LISTS _cb_kit_lines)
        string(STRIP "${_cb_line}" _cb_line)
        if(_cb_line MATCHES "^-D[A-Za-z_][A-Za-z0-9_]*(:[A-Z]+)?=[^ ]+$")
            string(APPEND _cb_kit_options "    \"${_cb_line}\", \\\n")
        elseif(_cb_line MATCHES "^windows: +(-D[A-Za-z_][A-Za-z0-9_]*(:[A-Z]+)?=[^ ]+)$")
            if(WIN32)
                string(APPEND _cb_kit_options "    \"${CMAKE_MATCH_1}\", \\\n")
            endif()
        elseif(NOT _cb_line STREQUAL "" AND NOT _cb_line MATCHES "^#")
            message(FATAL_ERROR "${_cb_kit_options_file}: not an option line: ${_cb_line}")
        endif()
    endforeach()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cb_kit_cmake_options.h" CONTENT
        "/* Generated by CMakeLists.txt from packaging/kit/cmake_options.txt. */\n#define CB_KIT_CMAKE_OPTIONS \\\n${_cb_kit_options}\n"
        @ONLY)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/codegen_setup.c" APPEND PROPERTY INCLUDE_DIRECTORIES
        "${CMAKE_CURRENT_BINARY_DIR}")
    # CircuitBreakers.exe, never the game's CircuitBreakers_Recompiled name: the release checks refuse that name in a
    # kit, and the launcher must not be mistaken for the game it builds into build-release/.
    set(_CB_SETUP_ARGS EXE_NAME CircuitBreakers
        ENABLE_SETUP_WIZARD CODEGEN_SETUP_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/codegen_setup.c")
endif()

psxrecomp_add_game_runtime(psx-runtime
    VERSION_FILE "${_CB_VERSION_FILE}"
    PRELOADED_MODS_DIR "${PSX_PRELOADED_MODS}"
    # PGXP build flavour: keeps the exact projection of a vertex through stores, reloads and copies.
    PGXP
    # ENABLE_NETPLAY_IF_PRESENT
    # NETPLAY_LOBBY_URL "ws://netplay.retcomm.net:8765"
    # Setup launcher only: ENABLE_SETUP_WIZARD + CODEGEN_SETUP_SOURCES (set above, CB_SETUP_HOST).
    ${_CB_SETUP_ARGS}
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
