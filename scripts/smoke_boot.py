"""Boot smoke test: launch the recompiled runtime headless and watch it through the debug server.

Usage (from the repo root):
  python3 scripts/smoke_boot.py [--seconds 30] [--max-seconds 600] [--bios bios/SCPH1001.BIN] [--port 0]
                                [--out analysis/smoke] [--disc "disc/Circuit Breakers (USA).cue"]
                                [--exe build-win/CircuitBreakers_Recompiled.exe] [--quit-wait 120]

Starts the runtime (default build-win/CircuitBreakers_Recompiled.exe on Windows, the native build in CLAUDE.md;
build-release/CircuitBreakers_Recompiled elsewhere) with --headless, the given BIOS and disc (default: the disc in
disc/), then every few seconds records two words of the game: 0xA6118, the step of its start-up sequence (22 once the
logos and the intro are over), and 0xA692C, the steps its main loop has run. That count also runs during the intro and
starts again at 0 for the menu, so only a sample with both, sequence over and --expect-steps steps, counts as "menu
running". Nothing is pressed: a healthy boot plays the intro and opens the menu by itself. The window is --seconds
long; if the menu is not running by then, watching goes on until it is, up to --max-seconds. Saves a screenshot per sample and the run report, then sends "quit" and gives the runtime
--quit-wait seconds to exit before terminating it. Exit status 0 only if the runtime stayed up for the whole window,
frames were drawn, the menu ran and the runtime quit by itself. This observes the native runtime only;
the differential test against psx-beetle is a separate step.

The runtime runs with the exe's folder as its working directory, so psx_last_run_report.json lands there.
"""

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

# Test runs make no sound: SDL's dummy audio driver (SDL3 reads SDL_AUDIO_DRIVER, SDL2 SDL_AUDIODRIVER).
MUTED = {"SDL_AUDIO_DRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}

ROOT = Path(__file__).resolve().parent.parent
EXE = (ROOT / "build-win" / "CircuitBreakers_Recompiled.exe" if sys.platform == "win32"
       else ROOT / "build-release" / "CircuitBreakers_Recompiled")
DISC = ROOT / "disc" / "Circuit Breakers (USA).cue"
WATCH = {"boot_step": (0x800A6118, 4), "main_steps": (0x800A692C, 4)}
BOOT_DONE = 22  # value of boot_step once the start-up sequence is over


class Client:
    """One connection per command, like psxrecomp/tools/debug_client.py query()."""

    def __init__(self, port):
        self.port = port
        self.next_id = 1
        socket.create_connection(("127.0.0.1", port), timeout=5).close()  # reachability probe

    def call(self, cmd, timeout=15, **args):
        req = {"cmd": cmd, "id": self.next_id, **args}
        self.next_id += 1
        with socket.create_connection(("127.0.0.1", self.port), timeout=timeout) as sock:
            sock.sendall((json.dumps(req) + "\n").encode())
            buf = b""
            while True:
                chunk = sock.recv(65536)
                if chunk:
                    buf += chunk
                # The whole buffer first: some replies span lines (cyc_watch_dump prints "entries":[, each
                # entry and ]} on separate lines), and an entry line alone is valid JSON but not the reply.
                whole = buf.strip()
                if whole.startswith(b"{"):
                    try:
                        return json.loads(whole)
                    except json.JSONDecodeError:
                        pass
                first = whole.split(b"\n", 1)[0].strip()
                if first.startswith(b"{") and first.endswith(b"}") and b"\n" in whole:
                    try:
                        return json.loads(first)  # one-line reply followed by unsolicited lines
                    except json.JSONDecodeError:
                        pass
                if not chunk:
                    raise ConnectionError(f"no reply to {cmd}")


def read_le(client, addr, size):
    r = client.call("read_ram", addr=f"0x{addr:08X}", len=size)
    hexdata = r.get("hex") or r.get("data") or ""
    return int.from_bytes(bytes.fromhex(hexdata[: size * 2]), "little") if hexdata else None


def free_port():
    """A loopback port nobody listens on now, from the OS (bind to port 0).

    The runtime binds its debug port exclusively (SO_EXCLUSIVEADDRUSE on Windows): on an occupied port its
    server does not start, and a client on that port talks to whatever holds it.
    """
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def port_in_use(port):
    try:
        socket.create_connection(("127.0.0.1", port), timeout=1).close()
        return True
    except OSError:
        return False


def connect(port, proc, deadline):
    while time.time() < deadline:
        if proc.poll() is not None:
            return None
        try:
            return Client(port)
        except OSError:
            time.sleep(0.5)
    return None


def stop(proc, quit_wait):
    """Wait for the runtime to exit after "quit"; terminate, then kill, if it does not. Never raises.

    Returns (exited on its own, seconds to exit or None if it was stopped or is still running). On a loaded PC the
    runtime can take well over 15 s to exit after writing its run report.
    """
    t0 = time.time()
    try:
        proc.wait(timeout=quit_wait)
        return True, round(time.time() - t0, 1)
    except subprocess.TimeoutExpired:
        pass
    for end in (proc.terminate, proc.kill):
        end()
        try:
            proc.wait(timeout=30)
            break
        except subprocess.TimeoutExpired:
            continue
    else:
        print(f"WARNING: runtime pid {proc.pid} still running after terminate and kill", file=sys.stderr)
    return False, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=30)
    ap.add_argument("--max-seconds", type=float, default=600,
                    help="keep watching past --seconds until the menu runs, up to this many seconds: the "
                         "menu is a number of game frames away, and a loaded PC runs fewer per second "
                         "(default %(default)s)")
    ap.add_argument("--interval", type=float, default=5)
    ap.add_argument("--bios", type=Path, default=ROOT / "bios" / "SCPH1001.BIN")
    ap.add_argument("--port", type=int, default=0,
                    help="debug port; 0 (default) picks a free one, so a game "
                         "already on another port of this project (4800-4899) is never involved")
    ap.add_argument("--exe", type=Path, default=EXE, help="runtime to test (default: %(default)s)")
    ap.add_argument("--disc", type=Path, default=DISC, help="disc image to boot (default: %(default)s)")
    ap.add_argument("--out", type=Path, default=ROOT / "analysis" / "smoke")
    ap.add_argument("--env", action="append", default=[], metavar="K=V",
                    help="extra runtime environment, e.g. PSX_BIOS_HLE=0 for the full LLE BIOS boot")
    ap.add_argument("--expect-steps", type=int, default=20,
                    help="main loop steps (0xA692C) the menu must have run (default %(default)s)")
    ap.add_argument("--quit-wait", type=float, default=120,
                    help="seconds the runtime gets to exit after quit before it is terminated (default %(default)s)")
    a = ap.parse_args()
    out = a.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    exe = a.exe.resolve()
    if a.port == 0:
        a.port = free_port()
    elif port_in_use(a.port):
        # Never watch, or send quit to, a runtime this test did not start.
        print(f"FAIL: debug port {a.port} is already in use by another process", file=sys.stderr)
        return 1
    print(f"debug port {a.port}")

    cmd = [str(exe), "--headless", "--no-launcher", "--bios", str(a.bios.resolve()),
           "--disc", str(a.disc.resolve()), "--debug-port", str(a.port)]
    log = (out / "runtime.log").open("w")
    # Release builds have no automatic TCP listener; PSX_DEBUG_SERVER=1 opts in (runtime.cmake).
    env = {**os.environ, **MUTED, "PSX_DEBUG_SERVER": "1", **dict(kv.split("=", 1) for kv in a.env)}
    report = exe.parent / "psx_last_run_report.json"
    report.unlink(missing_ok=True)  # a report left by an earlier run must not pass for this one
    proc = subprocess.Popen(cmd, cwd=exe.parent, stdout=log, stderr=subprocess.STDOUT, env=env)
    samples, ok, exited, exit_s = [], False, False, None

    def menu_ran():
        return any(s["boot_step"] == BOOT_DONE and (s["main_steps"] or 0) >= a.expect_steps for s in samples)

    try:
        client = connect(a.port, proc, time.time() + 30)
        if client is None:
            print("FAIL: debug server never answered", file=sys.stderr)
            return 1
        print("bios_info:", json.dumps(client.call("bios_info"))[:300])
        start, extended = time.time(), False
        def watching():
            nonlocal extended
            elapsed = time.time() - start
            if elapsed < a.seconds:
                return True
            if menu_ran():
                return False
            if elapsed >= a.max_seconds:
                print(f"menu not running within {a.max_seconds:.0f}s")
                return False
            if not extended:
                extended = True
                print(f"menu not running after {a.seconds:.0f}s; watching up to {a.max_seconds:.0f}s")
            return True

        while watching():
            if proc.poll() is not None:
                print(f"FAIL: runtime exited with {proc.returncode} at {time.time() - start:.0f}s")
                break
            ping = client.call("ping")
            row = {"t": round(time.time() - start, 1), "pong": ping.get("pong")}
            row.update({k: read_le(client, addr, n) for k, (addr, n) in WATCH.items()})
            shot = out / f"sample_{len(samples):02d}.png"
            row["shot"] = client.call("screenshot_file", path=str(shot)).get("ok", None)
            samples.append(row)
            print(json.dumps(row))
            time.sleep(a.interval)
        else:
            ok = True  # stayed up for the whole window; final verdict below
        try:
            client.call("quit")
        except (OSError, ConnectionError):
            pass
    finally:
        exited, exit_s = stop(proc, a.quit_wait)
        log.close()
        rep = {}
        if report.exists():
            shutil.copy(report, out / "psx_last_run_report.json")
            rep = json.loads(report.read_text())
        (out / "samples.json").write_text(json.dumps(samples, indent=1))
    checks = {
        "stayed_up": ok,
        # The report records the quit; the process must also have exited by itself, not been terminated.
        "clean_quit": rep.get("exit_origin") == "tcp_quit" and exited,
        "frames_advanced": (rep.get("frame") or 0) > 0,
        "menu_ran": menu_ran(),
    }
    ok = all(checks.values())
    boot = [ln.strip() for ln in (out / "runtime.log").read_text(errors="replace").splitlines()
            if "bios_backend=" in ln or "bios phase:" in ln]
    print(json.dumps({"checks": checks, "report_frame": rep.get("frame"),
                      "exit_seconds": exit_s, "boot": boot}))
    print("PASS" if ok else "FAIL", f"({len(samples)} samples, output in {out})")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
