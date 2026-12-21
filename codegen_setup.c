/* Title config for psxrecomp/host/psxrecomp_codegen_host.
 * Wired only when the build opts into -DPSX_SETUP_WIZARD=ON (the setup launcher, -DCB_SETUP_HOST=ON). */

#include "codegen_setup.h"

#include "psxrecomp_codegen_host.h"

/* CB_KIT_CMAKE_OPTIONS: the flavor every player build gets, from packaging/kit/cmake_options.txt (CMakeLists.txt
 * writes the header; the Windows-only lines are in it when the launcher is built for Windows). */
#include "cb_kit_cmake_options.h"

static const char* const kRebuildCmakeExtra[] = {
    CB_KIT_CMAKE_OPTIONS
    NULL,
};

static const PsxrecompCodegenHostConfig kCodegenConfig = {
    .display_name = "Circuit Breakers",
    .project_root_env = "CIRCUITBREAKERSRECOMP_PROJECT_ROOT",
    .build_dir_env = "CIRCUITBREAKERSRECOMP_BUILD_DIR",
    .force_setup_env = "CIRCUITBREAKERSRECOMP_FORCE_SETUP",
    .psxrecomp_cli_relpath = "psxrecomp/psxrecomp_cli.py",
    .seed_cfg_relpath = "game.toml",
    .game_toml_relpath = "game.toml",
    .gen_marker_relpath = "generated/SLUS_006.97_dispatch.c",
    .build_dir_name = "build-release",
    .cmake_target = "psx-runtime",
    .exe_basename = "CircuitBreakers_Recompiled",
    .prepare_note =
        "Uses your legal disc with the local psxrecomp SDK to generate "
        "BIOS + game C, then cmake --build. The product lives under "
        "build-release/; reopening this setup exe forwards there.",
    .prepare_note_windows =
        "Uses your legal disc with the local psxrecomp SDK to generate "
        "BIOS + game C, then quits and rebuilds via a helper. Afterward, "
        "this setup exe forwards to build-release/ (bios, mods, settings).",
    .prepare_note_no_cmake =
        "Uses your legal disc with the local psxrecomp SDK to generate "
        "BIOS + game C. Rebuild into build-release/, then relaunch this "
        "setup exe (it forwards to the product build).",
    .rebuild_cmake_extra = kRebuildCmakeExtra,
};

void psx_game_codegen_setup_apply(RecompLauncherCGameInfo* gi) {
    psxrecomp_codegen_host_apply(gi, &kCodegenConfig);
}

void psx_game_codegen_relaunch_or_exit(const char* disc_path) {
    psxrecomp_codegen_host_relaunch_or_exit(disc_path);
}

void psx_game_codegen_forward_if_built(int argc, char** argv) {
    psxrecomp_codegen_host_forward_if_built(&kCodegenConfig, argc, argv);
}

