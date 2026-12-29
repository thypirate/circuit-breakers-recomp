"""Tests for scripts/speed_probe.py with made-up processes, clients and times."""
import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))
import speed_probe as v  # noqa: E402


class FakeProc:
    def __init__(self, pid=4242):
        self.pid = pid
        self.returncode = None
        self.running = True
        self.terminated = False
        self.killed = False
        self.quit_calls = 0

    def poll(self):
        return None if self.running else self.returncode

    def wait(self, timeout=None):
        if self.running:
            raise subprocess.TimeoutExpired(cmd="fake", timeout=timeout)
        return self.returncode

    def terminate(self):
        self.terminated = True
        self.running = False
        self.returncode = -15

    def kill(self):
        self.killed = True
        self.running = False
        self.returncode = -9

    def stop_clean(self, code=0):
        self.running = False
        self.returncode = code


class FakeClock:
    def __init__(self, config):
        self.perf = 1000.0
        self.mono = 100.0
        self.wall = 1000.0
        self.speed = float(config.get("speed", 60.0))
        self.pictures = float(config.get("pictures", 60.0))
        self.cpu_rates = dict(config.get("cpu_rates", {100: 0.5}))
        self.frame_f = 1000.0
        self.passes_f = 5000.0
        self.frame = 1000
        self.passes = 5000
        self.threads = {tid: 0.0 for tid in self.cpu_rates}

    def advance(self, seconds):
        self.perf += seconds
        self.mono += seconds
        self.wall += seconds
        self.frame_f += self.speed * seconds
        self.passes_f += self.pictures * seconds
        self.frame = int(round(self.frame_f))
        self.passes = int(round(self.passes_f))
        for tid, rate in self.cpu_rates.items():
            self.threads[tid] += rate * seconds

    def sleep(self, seconds):
        self.advance(seconds)


class FakeClient:
    def __init__(self, runtime, proc, config):
        self.runtime = runtime
        self.proc = proc
        self.config = config
        self.load_requested = False
        self.frame_calls = 0
        self.quit_calls = 0
        self.post_load_frame = None
        self.post_load_index = 0

    def call(self, cmd, timeout=15, **args):
        self.runtime.client_calls.append((cmd, dict(args)))
        clock = self.runtime.clock
        if cmd == "frame":
            self.frame_calls += 1
            if self.config.get("exit_on_first_frame") and self.frame_calls == 1:
                self.proc.stop_clean(9)
            frame = clock.frame
            steps = self.config.get("post_load_steps")
            if self.load_requested and steps is not None:
                if self.post_load_frame is None:
                    self.post_load_frame = frame
                else:
                    step = steps[self.post_load_index] if self.post_load_index < len(steps) else 0
                    self.post_load_index += 1
                    self.post_load_frame += step
                frame = self.post_load_frame
            cost = float(self.config.get("sample_cost", 0.0))
            if cost:
                clock.advance(cost)
            return {"ok": True, "frame": frame}
        if cmd == "mod_cmd":
            data = {"passes": clock.passes}
            if self.config.get("plain_passes"):
                return {"ok": True, "reply": data}
            return {"ok": True, "reply": json.dumps(data)}
        if cmd == "savestate_status":
            if not self.load_requested:
                return {"ok": True, "generation": 10, "pending": 0, "last_ok": 0}
            mode = self.config.get("load_mode", "ok")
            if self.runtime.load_done_perf is None:
                self.runtime.load_done_perf = clock.perf
            if mode == "ok":
                return {"ok": True, "generation": 11, "pending": 0, "last_ok": 1}
            if mode == "refused":
                return {"ok": True, "generation": 11, "pending": 0, "last_ok": 0}
            return {"ok": True, "generation": 10, "pending": 1, "last_ok": 0}
        if cmd == "savestate":
            self.load_requested = True
            return {"ok": True, "op": args.get("op"), "slot": args.get("slot")}
        if cmd == "quit":
            self.quit_calls += 1
            self.proc.quit_calls += 1
            if not self.config.get("ignore_quit"):
                self.proc.stop_clean(0)
            return {"ok": True}
        return {"ok": False, "error": f"unknown command {cmd}"}


class FakeRuntime:
    def __init__(self, configs):
        self.configs = list(configs)
        self.procs = []
        self.commands = []
        self.envs = []
        self.cwds = []
        self.client_calls = []
        self.clients = []
        self.clock = FakeClock({})
        self.index = 0
        self.current_client = None
        self.current_config = {}
        self.load_done_perf = None

    def popen(self, cmd, **kwargs):
        config = self.configs[self.index] if self.index < len(self.configs) else {}
        self.index += 1
        self.current_config = config
        if "popen_error" in config:
            raise RuntimeError(config["popen_error"])
        proc = FakeProc(pid=4242 + self.index)
        self.procs.append(proc)
        self.commands.append(list(cmd))
        self.envs.append(kwargs.get("env"))
        self.cwds.append(kwargs.get("cwd"))
        self.clock = FakeClock(config)
        self.load_done_perf = None
        self.current_client = FakeClient(self, proc, config)
        self.clients.append(self.current_client)
        memcard = cmd[cmd.index("--memcard-dir") + 1]
        (Path(memcard) / "written-by-game.bin").write_bytes(b"new card data")
        return proc

    def connect(self, port, proc, deadline):
        return self.current_client

    def thread_cpu_times(self, pid):
        if self.current_config.get("snapshot_fail"):
            raise v.ProbeError("thread snapshot failed")
        return dict(self.clock.threads)


class SpeedProbeTests(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmpdir.cleanup)
        self.tmp = Path(self.tmpdir.name)
        self.exe = self.tmp / "game.exe"
        self.disc = self.tmp / "disc.cue"
        self.bios = self.tmp / "bios.bin"
        for path in (self.exe, self.disc, self.bios):
            path.write_bytes(b"dummy")
        self.saves = self.tmp / "saves"
        self.saves.mkdir()
        (self.saves / "slot3.pst").write_bytes(b"original state")
        (self.saves / "other.dat").write_bytes(b"original other")
        self.out = self.tmp / "out"

    @contextlib.contextmanager
    def fake_run(self, runtime, port_in_use_fn=None):
        def current_clock():
            return runtime.clock
        with mock.patch.object(v.sys, "platform", "win32"), \
                mock.patch.object(v, "connect", side_effect=runtime.connect), \
                mock.patch.object(v, "port_in_use",
                                  side_effect=port_in_use_fn or (lambda port: False)), \
                mock.patch.object(v, "free_port", return_value=4599), \
                mock.patch.object(v.subprocess, "Popen", side_effect=runtime.popen), \
                mock.patch.object(v, "thread_cpu_times", side_effect=runtime.thread_cpu_times), \
                mock.patch.object(v.time, "sleep",
                                  side_effect=lambda seconds: current_clock().sleep(seconds)), \
                mock.patch.object(v.time, "perf_counter",
                                  side_effect=lambda: current_clock().perf), \
                mock.patch.object(v.time, "monotonic",
                                  side_effect=lambda: current_clock().mono), \
                mock.patch.object(v.time, "time",
                                  side_effect=lambda: current_clock().wall):
            yield

    def invoke(self, configs, slots=(3,), extra_args=(), port_in_use_fn=None, env_patch=None,
               out=None):
        runtime = FakeRuntime(configs)
        argv = [
            "--saves", str(self.saves), "--out", str(out or self.out),
            "--exe", str(self.exe), "--disc", str(self.disc), "--bios", str(self.bios),
            "--seconds", "2", "--window", "1",
        ]
        for slot in slots:
            argv += ["--slot", str(slot)]
        argv += list(extra_args)
        stdout = io.StringIO()
        stderr = io.StringIO()
        if env_patch:
            with mock.patch.dict(os.environ, env_patch, clear=False):
                with self.fake_run(runtime, port_in_use_fn):
                    with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                        code = v.main(argv)
        else:
            with self.fake_run(runtime, port_in_use_fn):
                with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                    code = v.main(argv)
        return code, stdout.getvalue(), stderr.getvalue(), runtime

    def summary(self, stdout):
        lines = [line for line in stdout.splitlines() if line.startswith("SUMMARY ")]
        self.assertEqual(len(lines), 1, stdout)
        return lines[0], json.loads(lines[0][len("SUMMARY "):])

    def test_window_numbers_full_slow_zero(self):
        full = v.window_metrics(60, 1.0, 60, 0.5)
        self.assertAlmostEqual(full["speed"], 60.0)
        self.assertAlmostEqual(full["pictures"], 60.0)
        self.assertAlmostEqual(full["cpu"], 50.0)
        slow = v.window_metrics(55, 1.0, 55, 0.55)
        self.assertAlmostEqual(slow["speed"], 55.0)
        self.assertAlmostEqual(slow["pictures"], 55.0)
        self.assertAlmostEqual(slow["cpu"], 60.0)
        with self.assertRaises(v.ProbeError) as caught:
            v.window_metrics(0, 1.0, 0, 0.5)
        self.assertIn("the game stood still", str(caught.exception))

    def test_busiest_thread_late_and_early(self):
        windows = [
            {"start_threads": {1: 0.00}, "end_threads": {1: 0.10, 2: 0.50}},
            {"start_threads": {1: 0.10, 2: 0.50}, "end_threads": {1: 0.20}},
            {"start_threads": {1: 0.20}, "end_threads": {1: 0.30, 3: 0.70}},
        ]
        self.assertEqual(v.choose_busiest_thread(windows), 3)
        self.assertEqual(v.thread_cpu_used({}, {3: 0.70}, 3), 0.70)
        self.assertEqual(v.thread_cpu_used({2: 0.50}, {}, 2), 0.0)
        windows_early_wins = [
            {"start_threads": {1: 0.0}, "end_threads": {1: 0.10, 2: 0.60}},
            {"start_threads": {1: 0.10, 2: 0.60}, "end_threads": {1: 0.20}},
            {"start_threads": {1: 0.20}, "end_threads": {1: 0.30, 3: 0.20}},
        ]
        self.assertEqual(v.choose_busiest_thread(windows_early_wins), 2)

    def test_passes_reply_string_and_plain_json(self):
        self.assertEqual(
            v.parse_passes_reply({"ok": True, "reply": '{"passes": 1234, "on": 1}'}), 1234)
        self.assertEqual(
            v.parse_passes_reply({"ok": True, "reply": {"passes": 4321}}), 4321)
        self.assertEqual(v.parse_passes_reply({"ok": True, "passes": 99}), 99)

    def test_success_output_report_and_summary_no_path(self):
        code, stdout, stderr, runtime = self.invoke([{}], slots=(3,))
        self.assertEqual(code, 0, stderr)
        self.assertIn("slot 3: t=1.000s speed=60.00 pictures=60.00 cpu=50.00", stdout)
        self.assertIn("mean_cpu=50.00", stdout)
        self.assertIn("slow_windows=0", stdout)
        summary_line, summary = self.summary(stdout)
        self.assertEqual(summary["exit_code"], 0)
        self.assertTrue(summary["slots"]["3"]["ok"])
        self.assertEqual(summary["settings"]["wide"], "16:9")
        self.assertEqual((self.out / "report.txt").read_text(encoding="utf-8"), stdout)
        self.assertTrue((self.out / "runtime-slot3.log").is_file())
        self.assertNotIn(str(self.tmp), summary_line)
        self.assertNotIn("/", summary_line)
        self.assertNotIn("\\", summary_line)
        home = str(Path.home())
        if home:
            self.assertNotIn(home, summary_line)

    def test_slow_window_counts_below_58(self):
        config = {"speed": 55.0, "pictures": 55.0, "cpu_rates": {100: 0.55}}
        code, stdout, stderr, runtime = self.invoke([config], slots=(3,))
        self.assertEqual(code, 0, stderr)
        self.assertIn("speed=55.00", stdout)
        self.assertIn("slow_windows=2", stdout)
        summary_line, summary = self.summary(stdout)
        self.assertEqual(summary["slots"]["3"]["min_speed"], 55.0)
        self.assertEqual(summary["slots"]["3"]["slow_windows"], 2)

    def test_refused_savestate_exit2_and_next_slot_measured(self):
        configs = [{"load_mode": "refused"}, {}]
        code, stdout, stderr, runtime = self.invoke(configs, slots=(1, 2))
        self.assertEqual(code, 2)
        self.assertIn("slot 1: FAILED savestate refused", stdout)
        self.assertIn("slot 2: t=1.000s", stdout)
        summary_line, summary = self.summary(stdout)
        self.assertFalse(summary["slots"]["1"]["ok"])
        self.assertIn("savestate refused", summary["slots"]["1"]["error"])
        self.assertTrue(summary["slots"]["2"]["ok"])
        self.assertEqual(len(runtime.procs), 2)

    def test_load_never_finishes_exit2_and_next_slot_measured(self):
        configs = [{"load_mode": "never"}, {}]
        with mock.patch.object(v, "LOAD_TIMEOUT", 0.0):
            code, stdout, stderr, runtime = self.invoke(configs, slots=(1, 2))
        self.assertEqual(code, 2)
        self.assertIn("slot 1: FAILED savestate load did not finish", stdout)
        self.assertIn("slot 2: t=1.000s", stdout)
        summary_line, summary = self.summary(stdout)
        self.assertFalse(summary["slots"]["1"]["ok"])
        self.assertTrue(summary["slots"]["2"]["ok"])
        self.assertEqual(len(runtime.procs), 2)

    def test_game_exits_early_exit2(self):
        code, stdout, stderr, runtime = self.invoke(
            [{"exit_on_first_frame": True}], slots=(3,))
        self.assertEqual(code, 2)
        summary_line, summary = self.summary(stdout)
        self.assertFalse(summary["slots"]["3"]["ok"])
        self.assertIn("game exited early", summary["slots"]["3"]["error"])
        self.assertIsNotNone(runtime.procs[0].poll())

    def test_existing_out_folder_refused(self):
        self.out.mkdir()
        code, stdout, stderr, runtime = self.invoke([{}], slots=(3,))
        self.assertEqual(code, 2)
        self.assertEqual(runtime.procs, [])
        self.assertIn("already exists", stderr)

    def test_busy_port_refused(self):
        code, stdout, stderr, runtime = self.invoke(
            [{}], slots=(3,), extra_args=("--port", "4590"),
            port_in_use_fn=lambda port: True)
        self.assertEqual(code, 2)
        self.assertEqual(runtime.procs, [])
        self.assertIn("already in use", stderr)
        self.assertFalse(self.out.exists())

    def test_env_drops_inherited_and_extra_wins(self):
        code, stdout, stderr, runtime = self.invoke(
            [{}], slots=(3,),
            extra_args=("--env", "PSX_VSYNC=1", "--env", "CB_WIDESCREEN=21:9",
                        "--env", "EXTRA_FLAG=yes"),
            env_patch={"PSX_OLD": "drop", "CB_OLD": "drop", "KEEP_ME": "keep"})
        self.assertEqual(code, 0, stderr)
        env = runtime.envs[0]
        self.assertNotIn("PSX_OLD", env)
        self.assertNotIn("CB_OLD", env)
        self.assertEqual(env["KEEP_ME"], "keep")
        self.assertEqual(env["SDL_AUDIO_DRIVER"], "dummy")
        self.assertEqual(env["SDL_AUDIODRIVER"], "dummy")
        self.assertEqual(env["PSX_DEBUG_SERVER"], "1")
        self.assertEqual(env["PSX_INTERNAL_RESOLUTION"], "4x")
        self.assertEqual(env["CB_60FPS"], "1")
        self.assertEqual(env["PSX_VSYNC"], "1")
        self.assertEqual(env["CB_WIDESCREEN"], "21:9")
        self.assertEqual(env["EXTRA_FLAG"], "yes")
        cmd = runtime.commands[0]
        self.assertIn("--no-launcher", cmd)
        self.assertIn("--hidden-window", cmd)
        self.assertIn("--debug-port", cmd)
        self.assertIn("--memcard-dir", cmd)

    def test_default_wide_and_build_env_direct(self):
        env = v.build_env("16:9", [], base_env={"PSX_X": "1", "CB_Y": "2", "KEEP": "3"})
        self.assertNotIn("PSX_X", env)
        self.assertNotIn("CB_Y", env)
        self.assertEqual(env["KEEP"], "3")
        self.assertEqual(env["CB_WIDESCREEN"], "16:9")
        self.assertEqual(env["PSX_VSYNC"], "0")

    def test_process_stopped_after_error(self):
        code, stdout, stderr, runtime = self.invoke(
            [{"load_mode": "refused", "ignore_quit": True}], slots=(3,))
        self.assertEqual(code, 2)
        proc = runtime.procs[0]
        self.assertIsNotNone(proc.poll())
        self.assertTrue(proc.terminated or proc.killed)
        self.assertEqual(proc.quit_calls, 1)

    def test_original_saves_folder_unchanged(self):
        before = {p.name: p.read_bytes() for p in self.saves.iterdir()}
        code, stdout, stderr, runtime = self.invoke([{}], slots=(3,))
        self.assertEqual(code, 0, stderr)
        after = {p.name: p.read_bytes() for p in self.saves.iterdir()}
        self.assertEqual(before, after)
        copied = self.out / "saves-slot3"
        self.assertEqual((copied / "slot3.pst").read_bytes(), b"original state")
        self.assertTrue((copied / "written-by-game.bin").is_file())

    def test_summary_no_path_on_failure(self):
        code, stdout, stderr, runtime = self.invoke(
            [{"load_mode": "refused"}], slots=(3,))
        self.assertEqual(code, 2)
        summary_line, summary = self.summary(stdout)
        self.assertNotIn(str(self.tmp), summary_line)
        self.assertNotIn(str(self.saves), summary_line)
        self.assertNotIn(str(self.out), summary_line)
        self.assertNotIn("/", summary_line)
        self.assertNotIn("\\", summary_line)

    def test_seconds_shorter_than_window_refused(self):
        runtime = FakeRuntime([{}])
        stdout = io.StringIO()
        stderr = io.StringIO()
        with self.fake_run(runtime):
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                with self.assertRaises(SystemExit) as caught:
                    v.main([
                        "--saves", str(self.saves), "--out", str(self.out),
                        "--exe", str(self.exe), "--disc", str(self.disc),
                        "--bios", str(self.bios), "--seconds", "0.5",
                        "--window", "1", "--slot", "3",
                    ])
        self.assertEqual(caught.exception.code, 2)
        self.assertEqual(runtime.procs, [])
        self.assertFalse(self.out.exists())
        self.assertIn("--seconds", stderr.getvalue())

    def test_unexpected_exception_hides_path_and_continues(self):
        secret = str(self.saves)
        configs = [{"popen_error": f"cannot open {secret}"}, {}]
        code, stdout, stderr, runtime = self.invoke(configs, slots=(1, 2))
        self.assertEqual(code, 2)
        self.assertIn("slot 1: FAILED unexpected error: RuntimeError", stdout)
        self.assertNotIn(secret, stdout)
        self.assertNotIn(str(self.tmp), stdout)
        self.assertIn("slot 2: t=1.000s", stdout)
        summary_line, summary = self.summary(stdout)
        self.assertEqual(summary["slots"]["1"]["error"], "unexpected error: RuntimeError")
        self.assertNotIn(secret, summary_line)
        self.assertTrue(summary["slots"]["2"]["ok"])
        trace = (self.out / "error-slot1.txt").read_text(encoding="utf-8")
        self.assertIn(secret, trace)
        self.assertIn("Traceback", trace)

    def test_env_path_value_is_redacted_only_in_summary(self):
        real_value = r"C:\Users\Someone\private\data"
        code, stdout, stderr, runtime = self.invoke(
            [{}], slots=(3,), extra_args=("--env", f"DATA_DIR={real_value}"))
        self.assertEqual(code, 0, stderr)
        summary_line, summary = self.summary(stdout)
        self.assertEqual(summary["settings"]["env"]["DATA_DIR"], "<path>")
        self.assertEqual(runtime.envs[0]["DATA_DIR"], real_value)
        self.assertNotIn(real_value, stdout)

    def test_failed_thread_snapshot_fails_slot_without_cpu(self):
        code, stdout, stderr, runtime = self.invoke(
            [{"snapshot_fail": True}], slots=(3,))
        self.assertEqual(code, 2)
        self.assertIn("thread snapshot failed", stdout)
        self.assertNotIn("cpu=", stdout)
        self.assertNotIn("mean_cpu", stdout)
        summary_line, summary = self.summary(stdout)
        self.assertFalse(summary["slots"]["3"]["ok"])
        self.assertIn("thread snapshot failed", summary["slots"]["3"]["error"])
        self.assertNotIn("mean_cpu", summary["slots"]["3"])
        self.assertIsNotNone(runtime.procs[0].poll())

    def test_thread_cpu_times_raises_on_snapshot_failure_and_empty_result(self):
        class FakeFunc:
            def __init__(self, result):
                self.result = result
                self.argtypes = None
                self.restype = None

            def __call__(self, *args):
                return self.result

        class FakeKernel32:
            def __init__(self, snapshot, first):
                self.CreateToolhelp32Snapshot = FakeFunc(snapshot)
                self.Thread32First = FakeFunc(first)
                self.Thread32Next = FakeFunc(0)
                self.OpenThread = FakeFunc(0)
                self.GetThreadTimes = FakeFunc(0)
                self.CloseHandle = FakeFunc(1)

        v.close_thread_cpu_times()
        try:
            with mock.patch.object(v.ctypes, "WinDLL", return_value=FakeKernel32(0, 0),
                                   create=True):
                with self.assertRaises(v.ProbeError) as caught:
                    v.thread_cpu_times(9901)
            self.assertIn("thread snapshot failed", str(caught.exception))
            v._thread_cache.pop(9901, None)
            with mock.patch.object(v.ctypes, "WinDLL", return_value=FakeKernel32(123, 0),
                                   create=True):
                with self.assertRaises(v.ProbeError) as caught:
                    v.thread_cpu_times(9902)
            self.assertIn("no thread CPU times", str(caught.exception))
        finally:
            v.close_thread_cpu_times()

    def test_thread_missing_then_returning_has_no_spike(self):
        windows = [
            {"start_threads": {1: 0.0, 2: 5.0}, "end_threads": {1: 0.5}},
            {"start_threads": {1: 0.5}, "end_threads": {1: 1.0, 2: 5.2}},
        ]
        deltas = v.thread_cpu_deltas(windows)
        self.assertEqual(deltas[0].get(2, 0.0), 0.0)
        self.assertAlmostEqual(deltas[1].get(2, 0.0), 0.2)
        self.assertEqual(v.choose_busiest_thread(windows), 1)

    def test_fixed_schedule_finishes_in_about_eight_seconds(self):
        config = {"sample_cost": 0.1}
        code, stdout, stderr, runtime = self.invoke(
            [config], slots=(3,), extra_args=("--seconds", "8", "--window", "0.5"))
        self.assertEqual(code, 0, stderr)
        elapsed = runtime.clock.perf - runtime.load_done_perf
        self.assertGreaterEqual(elapsed, 7.9)
        self.assertLessEqual(elapsed, 8.3)
        window_lines = [line for line in stdout.splitlines() if line.startswith("slot 3: t=")]
        self.assertEqual(len(window_lines), 16)
        self.assertIn("t=8.000s", window_lines[-1])

    def test_slow_windows_require_one_second_spans(self):
        alternating = [
            {"elapsed": 0.5, "vblanks": 29},
            {"elapsed": 0.5, "vblanks": 31},
            {"elapsed": 0.5, "vblanks": 29},
            {"elapsed": 0.5, "vblanks": 31},
        ]
        self.assertEqual(v.count_slow_windows(alternating), 0)
        steady = [{"elapsed": 0.5, "vblanks": 27} for _ in range(4)]
        self.assertGreater(v.count_slow_windows(steady), 0)
        frames = [60, 57, 60, 60, 57, 60, 60, 57, 60, 60]
        almost = [{"elapsed": 0.998, "vblanks": frames_i} for frames_i in frames]
        exact = [{"elapsed": 1.0, "vblanks": frames_i} for frames_i in frames]
        self.assertEqual(v.count_slow_windows(almost), 3)
        self.assertEqual(v.count_slow_windows(exact), 3)

        code, stdout, stderr, runtime = self.invoke(
            [{"post_load_steps": [29, 31] * 4}], slots=(3,),
            extra_args=("--seconds", "4", "--window", "0.5"))
        self.assertEqual(code, 0, stderr)
        summary_line, summary = self.summary(stdout)
        self.assertEqual(summary["slots"]["3"]["slow_windows"], 0)

        code, stdout, stderr, runtime = self.invoke(
            [{"post_load_steps": [27] * 8}], slots=(3,),
            extra_args=("--seconds", "4", "--window", "0.5"),
            out=self.tmp / "out2")
        self.assertEqual(code, 0, stderr)
        summary_line, summary = self.summary(stdout)
        self.assertGreater(summary["slots"]["3"]["slow_windows"], 0)


if __name__ == "__main__":
    unittest.main()
