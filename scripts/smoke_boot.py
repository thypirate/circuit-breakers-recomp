"""Boot smoke test of this port: the shared smoke_boot.py with Circuit Breakers' values.

Usage (from the repo root):
  python3 scripts/smoke_boot.py [--seconds 30] [--max-seconds 600] [--bios bios/SCPH1001.BIN] [--port 0]
                                [--out analysis/smoke] [--disc "disc/Circuit Breakers (USA).cue"]
                                [--exe build-win/CircuitBreakers_Recompiled.exe] [--quit-wait 120] [--expect-steps 20]

The game's values: the runtime (build-win/CircuitBreakers_Recompiled.exe on Windows, the native build in CLAUDE.md;
build-release/CircuitBreakers_Recompiled elsewhere), the disc in disc/, the BIOS bios/SCPH1001.BIN and two words of
the game: 0xA6118, the step of its start-up sequence (22 once the logos and the intro are over), and 0xA692C, the
steps its main loop has run. That count also runs during the intro and starts again at 0 for the menu, so only a
sample with both, sequence over and --expect-steps steps (default 20), counts as "menu running". Nothing is pressed: a
healthy boot plays the intro and opens the menu by itself.

The test itself is port-common/tools/smoke_boot.py, a pinned copy of the ps1-recomp skill's script
(github.com/thypirate/psx-recomp-skills; port-common/tools/check_skills_sync.py fails when it drifts). This file only
passes the game's values; "python3 scripts/smoke_boot.py --help" lists the shared options, and any of them given here
wins over the defaults below. The run is muted and blocks connected pads; the debug port is a free one (--port 0). It
passes when the runtime stayed up for the whole --seconds window, the frame counter advanced, the menu ran and the
runtime quit cleanly over TCP by itself within --quit-wait seconds (default 120) with a fresh run report. If the menu
is not running after --seconds (a slow, loaded PC), watching goes on until it is, up to --max-seconds (default 600).
Output (samples, screenshots, runtime.log, the run report, result.json) goes to --out. This observes the native
runtime only; the differential test against psx-beetle is a separate step.
"""

import argparse
import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# Loaded under its own name: this file is smoke_boot too.
_spec = importlib.util.spec_from_file_location("port_common_smoke_boot",
                                               ROOT / "port-common" / "tools" / "smoke_boot.py")
shared = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(shared)

EXE = (ROOT / "build-win" / "CircuitBreakers_Recompiled.exe" if sys.platform == "win32"
       else ROOT / "build-release" / "CircuitBreakers_Recompiled")
DISC = ROOT / "disc" / "Circuit Breakers (USA).cue"
BIOS = ROOT / "bios" / "SCPH1001.BIN"
WATCH = {"boot_step": (0x800A6118, 4), "main_steps": (0x800A692C, 4)}
BOOT_DONE = 22  # value of boot_step once the start-up sequence is over


def main(argv=None):
    ap = argparse.ArgumentParser(add_help=False)
    ap.add_argument("--expect-steps", type=int, default=20)
    own, rest = ap.parse_known_args(argv)
    args = ["--exe", str(EXE), "--disc", str(DISC), "--bios", str(BIOS), "--out", str(ROOT / "analysis" / "smoke"),
            "--seconds", "30", "--max-seconds", "600", "--interval", "5", "--quit-wait", "120",
            "--clean-quit", "--consecutive", "1", "--log-grep", "bios_backend=", "--log-grep", "bios phase:"]
    for name, (addr, size) in WATCH.items():
        args += ["--watch", f"{name}=0x{addr:08X}:{size}"]
    args += ["--expect", f"boot_step={BOOT_DONE},main_steps>={own.expect_steps}"]
    return shared.main(args + rest)  # options given on the command line come later and win


if __name__ == "__main__":
    sys.exit(main())
