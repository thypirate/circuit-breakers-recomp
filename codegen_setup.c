/* Title config for psxrecomp/host/psxrecomp_codegen_host.
 * Wired only when the build opts into -DPSX_SETUP_WIZARD=ON (the setup launcher, -DCB_SETUP_HOST=ON). */

#include "codegen_setup.h"

#include "psxrecomp_codegen_host.h"

/* The flavor the build kits build (packaging/kit/Build_From_Disc.cmd, build_from_disc.sh and
 * scripts/build_kit_cache.sh): ENHANCED execution, SDL3 (the PGXP hook flavor is always on in CMakeLists.txt).
 * Keep the lists in step. */
static const char* const kRebuildCmakeExtra[] = {
    "-DPSX_EXECUTION_PROFILE=ENHANCED",
    "-DPSX_SDL_BACKEND=SDL3",
    "-DPSX_PGXP_VARIANT=OFF",
    "-DBUILD_TESTING=OFF",
#ifdef _WIN32
    /* Windows kit only: link-time optimisation with the kit's own clang. Linux builds with the player's system
     * compiler, which a build without the disc cannot test. */
    "-DPSX_RUNTIME_IPO=ON",
#endif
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

