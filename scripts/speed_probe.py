"""Speed probe for Circuit Breakers: measure vblanks, pictures and busiest-thread CPU per slot.

Usage (from the repo root, in Git Bash with the retcomm toolchain loaded):
  python scripts/speed_probe.py --saves DIR --slot N [--slot N ...] --out DIR
      [--seconds 70] [--window 1.0] [--wide 16:9|21:9] [--env NAME=VALUE ...]
      [--exe build-win/CircuitBreakers_Recompiled.exe]
      [--disc "disc/Circuit Breakers (USA).cue"] [--bios bios/SCPH1001.BIN]
      [--port 0]

Each slot starts a fresh game process with a fresh copy of the --saves folder at
<out>/saves-slot<N>, loads the slot, then samples every --window seconds for
--seconds. No input is pressed: this measures the game as it runs with the
probe's fixed settings. slow_windows groups neighbouring windows into
non-overlapping spans of about 1 second and counts each span whose combined
speed is below 58. The probe requires Windows because it reads per-thread CPU
times with ctypes; on another system it prints "Windows only" and exits 2.

Output is one line per window, one line per slot, and a final SUMMARY {json}
line; the same lines are written to <out>/report.txt. The game's own output is in
<out>/runtime-slot<N>.log. Exit 0 means every slot was measured (slow is still 0);
exit 2 means at least one slot failed. Only the process started by this script is
ever stopped.
"""

import argparse
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import time
import traceback
import ctypes
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location(
    "port_common_smoke_boot", ROOT / "port-common" / "tools" / "smoke_boot.py")
shared = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(shared)

QUIET = shared.QUIET
Client = shared.Client
connect = shared.connect
free_port = shared.free_port
port_in_use = shared.port_in_use
stop = shared.stop

EXE = (ROOT / "build-win" / "CircuitBreakers_Recompiled.exe" if sys.platform == "win32"
       else ROOT / "build-release" / "CircuitBreakers_Recompiled")
DISC = ROOT / "disc" / "Circuit Breakers (USA).cue"
BIOS = ROOT / "bios" / "SCPH1001.BIN"

PRELOAD_FRAMES = 120
CONNECT_TIMEOUT = 120.0
PRELOAD_TIMEOUT = 120.0
LOAD_TIMEOUT = 30.0
POLL_SLEEP = 0.05
SLOW_BELOW = 58.0
THREAD_LIST_INTERVAL = 2.0


class ProbeError(RuntimeError):
    pass


def parse_env_arg(value):
    if "=" not in value:
        raise argparse.ArgumentTypeError(f"--env {value!r}: expected NAME=VALUE")
    name, _, val = value.partition("=")
    if not name:
        raise argparse.ArgumentTypeError(f"--env {value!r}: empty name")
    return (name, val)


def build_env(wide, extra_env, base_env=None):
    source = os.environ if base_env is None else base_env
    env = {k: v for k, v in source.items() if not k.startswith(("PSX_", "CB_"))}
    env.update(QUIET)
    env.update({
        "PSX_DEBUG_SERVER": "1",
        "PSX_VSYNC": "0",
        "PSX_INTERNAL_RESOLUTION": "4x",
        "CB_60FPS": "1",
        "CB_WIDESCREEN": wide,
    })
    for item in extra_env:
        if isinstance(item, str):
            name, sep, value = item.partition("=")
            if not sep or not name:
                raise ProbeError(f"bad --env value {item!r}")
        else:
            name, value = item
        env[name] = value
    return env


def window_metrics(vblanks, elapsed, passes_delta, cpu_seconds):
    if vblanks <= 0:
        raise ProbeError("the game stood still")
    if elapsed <= 0:
        raise ProbeError("bad elapsed time")
    return {
        "speed": vblanks / elapsed,
        "pictures": passes_delta / elapsed,
        "cpu": 100.0 * cpu_seconds * 60.0 / vblanks,
    }


def thread_cpu_used(start_times, end_times, tid):
    before = float(start_times.get(tid, 0.0))
    after = float(end_times.get(tid, 0.0))
    used = after - before
    return used if used > 0.0 else 0.0


def thread_cpu_deltas(windows):
    """Per-window {tid: CPU seconds}, tracking each thread's last seen cumulative time."""
    last_seen = {}
    deltas = []
    for window in windows:
        start = window["start_threads"]
        end = window["end_threads"]
        for tid, value in start.items():
            if tid not in last_seen:
                last_seen[tid] = float(value)
        used = {}
        for tid, value in end.items():
            value = float(value)
            if tid in last_seen:
                diff = value - last_seen[tid]
                if diff > 0.0:
                    used[tid] = diff
            elif value > 0.0:
                used[tid] = value  # a really new thread counts from 0
            last_seen[tid] = value
        deltas.append(used)
    return deltas


def choose_busiest_thread(windows):
    totals = {}
    for used in thread_cpu_deltas(windows):
        for tid, seconds in used.items():
            totals[tid] = totals.get(tid, 0.0) + seconds
    if not totals:
        return None
    return max(sorted(totals), key=lambda tid: totals[tid])


def parse_passes_reply(response):
    if not isinstance(response, dict):
        raise ProbeError("bad cb_smooth reply")
    if response.get("ok") is False:
        raise ProbeError("cb_smooth command failed")
    value = response.get("reply", response)
    if isinstance(value, str):
        try:
            data = json.loads(value)
        except json.JSONDecodeError as err:
            raise ProbeError("bad cb_smooth JSON") from err
    elif isinstance(value, dict):
        data = value
    else:
        raise ProbeError("bad cb_smooth reply")
    if not isinstance(data, dict) or "passes" not in data:
        raise ProbeError("cb_smooth reply has no passes")
    try:
        return int(data["passes"])
    except (TypeError, ValueError) as err:
        raise ProbeError("cb_smooth passes is not a number") from err


def read_frame(client):
    reply = client.call("frame")
    if not isinstance(reply, dict) or not reply.get("ok"):
        raise ProbeError("frame command failed")
    try:
        return int(reply["frame"])
    except (KeyError, TypeError, ValueError) as err:
        raise ProbeError("frame reply has no frame") from err


def read_passes(client):
    reply = client.call("mod_cmd", name="cb_smooth", args="")
    return parse_passes_reply(reply)


def read_savestate_status(client):
    reply = client.call("savestate_status")
    if not isinstance(reply, dict) or not reply.get("ok"):
        raise ProbeError("savestate_status failed")
    return reply


_thread_cache = {}

TH32CS_SNAPTHREAD = 0x00000004
THREAD_QUERY_INFORMATION = 0x0040


def _win_thread_api():
    from ctypes import wintypes

    class FILETIME(ctypes.Structure):
        _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]

    class THREADENTRY32(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ThreadID", wintypes.DWORD),
            ("th32OwnerProcessID", wintypes.DWORD),
            ("tpBasePri", wintypes.LONG),
            ("tpDeltaPri", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
        ]

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel32.Thread32First.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    kernel32.Thread32First.restype = wintypes.BOOL
    kernel32.Thread32Next.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    kernel32.Thread32Next.restype = wintypes.BOOL
    kernel32.OpenThread.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.OpenThread.restype = wintypes.HANDLE
    kernel32.GetThreadTimes.argtypes = [
        wintypes.HANDLE, ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME),
    ]
    kernel32.GetThreadTimes.restype = wintypes.BOOL
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL
    return kernel32, THREADENTRY32, FILETIME


def close_thread_cpu_times():
    """Close every cached OpenThread handle for this run."""
    states = list(_thread_cache.values())
    _thread_cache.clear()
    for state in states:
        kernel32 = state.get("kernel32")
        if kernel32 is None:
            continue
        for handle in state.get("handles", {}).values():
            try:
                kernel32.CloseHandle(handle)
            except Exception:
                pass


def _refresh_thread_handles(pid, state):
    kernel32 = state["kernel32"]
    THREADENTRY32 = state["THREADENTRY32"]
    invalid = ctypes.c_void_p(-1).value
    snapshot = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, int(pid))
    if not snapshot or snapshot == invalid:
        raise ProbeError("thread snapshot failed")
    handles = state["handles"]
    try:
        entry = THREADENTRY32()
        entry.dwSize = ctypes.sizeof(THREADENTRY32)
        ok = kernel32.Thread32First(snapshot, ctypes.byref(entry))
        while ok:
            if entry.th32OwnerProcessID == pid:
                tid = int(entry.th32ThreadID)
                if tid not in handles:
                    handle = kernel32.OpenThread(
                        THREAD_QUERY_INFORMATION, 0, entry.th32ThreadID)
                    if handle:
                        handles[tid] = handle
            entry.dwSize = ctypes.sizeof(THREADENTRY32)
            ok = kernel32.Thread32Next(snapshot, ctypes.byref(entry))
    finally:
        kernel32.CloseHandle(snapshot)


def thread_cpu_times(pid):
    """Windows: {thread_id: kernel+user CPU seconds}; handles stay cached between samples."""
    if sys.platform != "win32":
        raise ProbeError("Windows only")
    state = _thread_cache.get(pid)
    if state is None:
        kernel32, THREADENTRY32, FILETIME = _win_thread_api()
        state = {
            "kernel32": kernel32,
            "THREADENTRY32": THREADENTRY32,
            "FILETIME": FILETIME,
            "handles": {},
            "last_list": None,
        }
        _thread_cache[pid] = state
    now = time.perf_counter()
    if (state["last_list"] is None or not state["handles"] or
            now - state["last_list"] >= THREAD_LIST_INTERVAL):
        _refresh_thread_handles(pid, state)
        state["last_list"] = now
    kernel32 = state["kernel32"]
    FILETIME = state["FILETIME"]
    result = {}
    for tid, handle in state["handles"].items():
        creation = FILETIME()
        exited = FILETIME()
        kernel = FILETIME()
        user = FILETIME()
        if kernel32.GetThreadTimes(
                handle, ctypes.byref(creation), ctypes.byref(exited),
                ctypes.byref(kernel), ctypes.byref(user)):
            k = (kernel.dwHighDateTime << 32) | kernel.dwLowDateTime
            u = (user.dwHighDateTime << 32) | user.dwLowDateTime
            result[int(tid)] = (k + u) / 10_000_000.0
    if not result:
        raise ProbeError("no thread CPU times")
    return result


def read_sample(client, pid):
    t = time.perf_counter()
    frame = read_frame(client)
    passes = read_passes(client)
    threads = {int(tid): float(sec) for tid, sec in thread_cpu_times(pid).items()}
    return {"t": t, "frame": frame, "passes": passes, "threads": threads}


def wait_for_frames(client, proc, count=PRELOAD_FRAMES):
    start = read_frame(client)
    target = start + count
    deadline = time.monotonic() + PRELOAD_TIMEOUT
    while True:
        if proc.poll() is not None:
            raise ProbeError("game exited early")
        current = read_frame(client)
        if current >= target:
            return current
        if time.monotonic() >= deadline:
            raise ProbeError(f"timed out waiting for {count} frames")
        time.sleep(POLL_SLEEP)


def wait_for_load(client, proc, slot):
    initial = read_savestate_status(client)
    generation = initial.get("generation")
    reply = client.call("savestate", op="load", slot=slot)
    if not isinstance(reply, dict) or not reply.get("ok"):
        raise ProbeError("savestate refused")
    deadline = time.monotonic() + LOAD_TIMEOUT
    while True:
        if proc.poll() is not None:
            raise ProbeError("game exited early")
        status = read_savestate_status(client)
        if status.get("generation") != generation and status.get("pending") == 0:
            if status.get("last_ok") != 1:
                raise ProbeError("savestate refused")
            return status
        if time.monotonic() >= deadline:
            raise ProbeError("savestate load did not finish")
        time.sleep(POLL_SLEEP)


def format_window_line(slot, time_s, metrics):
    return (f"slot {slot}: t={time_s:.3f}s speed={metrics['speed']:.2f} "
            f"pictures={metrics['pictures']:.2f} cpu={metrics['cpu']:.2f}")


def format_slot_line(slot, summary):
    top = ",".join(f"({t:.3f},{cpu:.2f})" for t, cpu in summary["top_cpu"])
    return (f"slot {slot}: mean_cpu={summary['mean_cpu']:.2f} top_cpu=[{top}] "
            f"min_speed={summary['min_speed']:.2f} "
            f"min_pictures={summary['min_pictures']:.2f} "
            f"slow_windows={summary['slow_windows']}")


def count_slow_windows(windows, threshold=SLOW_BELOW, min_span=0.95):
    slow = 0
    span = 0.0
    vblanks = 0
    for window in windows:
        span += float(window["elapsed"])
        vblanks += int(window["vblanks"])
        if span >= min_span - 1e-9:
            if span > 0.0 and vblanks / span < threshold:
                slow += 1
            span = 0.0
            vblanks = 0
    return slow


def run_slot(slot, args, port, emit):
    saves_copy = args.out / f"saves-slot{slot}"
    log_path = args.out / f"runtime-slot{slot}.log"
    env = build_env(args.wide, args.env)
    cmd = [
        str(args.exe), "--no-launcher", "--hidden-window",
        "--bios", str(args.bios), "--disc", str(args.disc),
        "--debug-port", str(port), "--memcard-dir", str(saves_copy),
    ]
    proc = None
    client = None
    log = None
    try:
        shutil.copytree(args.saves, saves_copy)
        if port_in_use(port):
            raise ProbeError(f"port {port} is in use")
        log = log_path.open("w", encoding="utf-8", errors="replace")
        proc = subprocess.Popen(
            cmd, cwd=str(args.exe.parent), env=env, stdout=log, stderr=subprocess.STDOUT)
        deadline = time.time() + CONNECT_TIMEOUT
        client = connect(port, proc, deadline)
        if client is None:
            raise ProbeError("game exited early" if proc.poll() is not None else "could not connect")
        wait_for_frames(client, proc)
        wait_for_load(client, proc, slot)

        previous = read_sample(client, proc.pid)
        load_time = previous["t"]
        end_time = load_time + args.seconds
        next_target = load_time + args.window
        windows = []
        while True:
            now = time.perf_counter()
            if next_target <= now:
                step = int((now - load_time) // args.window) + 1
                next_target = load_time + step * args.window
            if next_target > end_time + 1e-9:
                break
            wait = next_target - time.perf_counter()
            if wait > 0.0:
                time.sleep(wait)
            end = read_sample(client, proc.pid)
            if proc.poll() is not None:
                raise ProbeError("game exited early")
            vblanks = end["frame"] - previous["frame"]
            passes_delta = end["passes"] - previous["passes"]
            if vblanks <= 0:
                raise ProbeError("the game stood still")
            windows.append({
                "time": end["t"] - load_time,
                "elapsed": end["t"] - previous["t"],
                "vblanks": vblanks,
                "passes_delta": passes_delta,
                "start_threads": previous["threads"],
                "end_threads": end["threads"],
            })
            previous = end
            next_target += args.window
        if not windows:
            raise ProbeError("the game stood still")

        deltas = thread_cpu_deltas(windows)
        busiest = choose_busiest_thread(windows)
        if busiest is None:
            raise ProbeError("no thread CPU times")
        measured = []
        for index, window in enumerate(windows):
            cpu_seconds = deltas[index].get(busiest, 0.0)
            metrics = window_metrics(
                window["vblanks"], window["elapsed"], window["passes_delta"], cpu_seconds)
            measured.append((window["time"], metrics))
            emit(format_window_line(slot, window["time"], metrics))

        cpus = [m["cpu"] for _, m in measured]
        mean_cpu = sum(cpus) / len(cpus)
        top_cpu = sorted(
            ((t, m["cpu"]) for t, m in measured), key=lambda pair: -pair[1])[:5]
        summary = {
            "ok": True,
            "mean_cpu": round(mean_cpu, 2),
            "top_cpu": [[round(t, 3), round(cpu, 2)] for t, cpu in top_cpu],
            "min_speed": round(min(m["speed"] for _, m in measured), 2),
            "min_pictures": round(min(m["pictures"] for _, m in measured), 2),
            "slow_windows": count_slow_windows(windows),
        }
        emit(format_slot_line(slot, summary))
        return summary
    finally:
        try:
            if client is not None and proc is not None:
                try:
                    client.call("quit", timeout=5)
                except (OSError, ConnectionError, ValueError):
                    pass
            if proc is not None:
                try:
                    stop(proc)
                except Exception:
                    try:
                        proc.terminate()
                    except Exception:
                        pass
                    try:
                        proc.wait(timeout=10)
                    except Exception:
                        pass
            if log is not None:
                log.close()
        finally:
            close_thread_cpu_times()


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__.splitlines()[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--saves", type=Path, required=True,
                        help="folder with the savestate set (copied, never written)")
    parser.add_argument("--slot", type=int, action="append", required=True,
                        help="savestate file slot to load (repeatable)")
    parser.add_argument("--seconds", type=float, default=70.0,
                        help="seconds to measure after the load (default 70)")
    parser.add_argument("--window", type=float, default=1.0,
                        help="length of one sample in seconds, minimum 0.25 (default 1.0)")
    parser.add_argument("--wide", choices=("16:9", "21:9"), default="16:9",
                        help="CB_WIDESCREEN value: 16:9 (default) or 21:9")
    parser.add_argument("--env", action="append", type=parse_env_arg, default=[],
                        metavar="NAME=VALUE", help="extra game variable (repeatable; wins over defaults)")
    parser.add_argument("--exe", type=Path, default=EXE,
                        help="recompiled runtime executable")
    parser.add_argument("--disc", type=Path, default=DISC,
                        help="the game disc (.cue)")
    parser.add_argument("--bios", type=Path, default=BIOS,
                        help="the BIOS file")
    parser.add_argument("--port", type=int, default=0,
                        help="debug port; 0 (default) picks a free one; a busy port is refused")
    parser.add_argument("--out", type=Path, required=True,
                        help="new folder for logs and report.txt (refused if it exists)")
    args = parser.parse_args(argv)

    if sys.platform != "win32":
        print("Windows only", file=sys.stderr)
        return 2
    if args.window < 0.25:
        parser.error("--window must be at least 0.25")
    if args.seconds <= 0:
        parser.error("--seconds must be greater than 0")
    if args.seconds < args.window:
        parser.error("--seconds must be at least --window")
    if len(set(args.slot)) != len(args.slot):
        parser.error("--slot values must be unique")
    if any(slot < 0 for slot in args.slot):
        parser.error("--slot must be zero or positive")

    args.out = args.out.resolve()
    args.saves = args.saves.resolve()
    args.exe = args.exe.resolve()
    args.disc = args.disc.resolve()
    args.bios = args.bios.resolve()

    if args.out.exists():
        print(f"error: --out {args.out} already exists; choose a new folder", file=sys.stderr)
        return 2
    if not args.saves.is_dir():
        parser.error(f"--saves {args.saves} is not a directory")
    for label, path in (("--exe", args.exe), ("--disc", args.disc), ("--bios", args.bios)):
        if not path.is_file():
            parser.error(f"{label} {path} does not exist")

    if args.port == 0:
        port = free_port()
    elif args.port < 1 or args.port > 65535:
        parser.error("--port must be 0 or 1..65535")
    else:
        port = args.port
    if port_in_use(port):
        print(f"error: debug port {port} is already in use", file=sys.stderr)
        return 2

    args.out.mkdir(parents=True)
    report_path = args.out / "report.txt"
    slots_summary = {}
    exit_code = 0
    settings = {
        "seconds": args.seconds,
        "window": args.window,
        "wide": args.wide,
        "slots": list(args.slot),
        "env": {
            "PSX_DEBUG_SERVER": "1",
            "PSX_VSYNC": "0",
            "PSX_INTERNAL_RESOLUTION": "4x",
            "CB_60FPS": "1",
            "CB_WIDESCREEN": args.wide,
        },
    }
    for name, value in args.env:
        settings["env"][name] = "<path>" if ("/" in value or "\\" in value) else value
    with report_path.open("w", encoding="utf-8") as report:
        def emit(line):
            print(line, flush=True)
            report.write(line + "\n")
            report.flush()

        for slot in args.slot:
            try:
                summary = run_slot(slot, args, port, emit)
            except Exception as exc:  # a failed slot is reported, then the next slot runs
                if isinstance(exc, ProbeError):
                    message = str(exc) or "ProbeError"
                else:
                    message = f"unexpected error: {type(exc).__name__}"
                    try:
                        (args.out / f"error-slot{slot}.txt").write_text(
                            traceback.format_exc(), encoding="utf-8")
                    except OSError:
                        pass
                emit(f"slot {slot}: FAILED {message}")
                summary = {"ok": False, "error": message}
                exit_code = 2
            slots_summary[str(slot)] = summary

        summary_line = "SUMMARY " + json.dumps(
            {"exit_code": exit_code, "settings": settings, "slots": slots_summary},
            sort_keys=True, separators=(",", ":"))
        emit(summary_line)
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
