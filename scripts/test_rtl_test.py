#!/usr/bin/env python3
"""Tests for rtl_test.py and quick_check.py that need no VCS: the pool's governor
on fake readings, the pool and run_cases on trivial commands (sh, sleep, make),
signals and parent death, the locks, tier selection, output directories, the
simv command against make -n, and make quick's choice of checks.

Run by `make model-test`. Twins, traces, locks and outputs go to temporary
directories, never to build/rtl-test/, runs/ or the real lock files. The real
script runs without VCS_HOME and SNPSLMD_LICENSE_FILE, so it stops before
clearing anything or starting a simulation.
"""

import contextlib
import functools
import hashlib
import io
import json
import math
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import quick_check as qc  # noqa: E402
import rtl_test as rt  # noqa: E402

GIB = rt.GIB
MEM_TOTAL = 62 * GIB
# The full regression's case names in order: without NEWER_CASES, their count and
# the SHA-256 of the names joined by newlines.
BASE_COUNT = 849
BASE_DIGEST = "f92af18bee588d6b518a7317d0cdfad6df1dcda9c63423322ee183d0cc83c09f"
# The miss-cause test traces with hand values, each at seeds 1-3 (30 cases).
MISS_CAUSE_PAIRS = (
    ("miss-causes-exclusive-coherence-v1", "line-exclusive"), ("miss-causes-exclusive-coherence-v1", "default"),
    ("miss-causes-exclusive-coherence-v1", "region-exclusive"),
    ("miss-causes-exclusive-coherence-v1", "region-default"),
    ("miss-causes-exclusive-coherence-v1", "dual-exclusive"), ("miss-causes-exclusive-coherence-v1", "dual-default"),
    ("miss-causes-region-coherence-v1", "region-exclusive"), ("miss-causes-region-coherence-v1", "region-default"),
    ("miss-causes-dual-line-sharer-v1", "dual-exclusive"), ("miss-causes-dual-line-sharer-v1", "dual-default"))
NEWER_CASES = ("options/directed/dual-upgrade-touch-v1/dual-sets-plru-options/seed1",) + tuple(
    f"directed/{trace}/{config}/seed{seed}" for trace, config in MISS_CAUSE_PAIRS for seed in (1, 2, 3))
# Presets added after BASE_DIGEST. Each runs on the three SPARSE_CONFIGS at
# seeds 1-3 (9), the three EXCLUSIVE_CONFIGS at seed 1 (3), and the three
# options twins plus the three forward and three permission configs at seed 1
# (9): 21 cases each.
NEWER_PRESETS = ("partitioned_reuse-tiny", "llm_serve_paged-tiny", "agentic_colocate-tiny",
                 "taskq_steal-tiny", "embed_zipf-tiny")
NEWER_PRESET_CASES = 21 * len(NEWER_PRESETS)
# The sectored region cases, all named sectored/: ten directed pairs at seeds
# 1-3 (30), 19 region replays at one seed, five random configs at 2 agents and
# two at 4 at seeds 1-3 (21), eight tiny presets at one seed, and pkg_check.
SECTORED_CASES = 30 + 19 + 21 + 8 + 1
# The shared pool cases, all named pool/: nine hand-counted pairs at seeds 1-3
# (27), random at 2 agents on five pools at seeds 1-3 and one at seed 1 (16), on
# two options twins at seeds 1-3 (6), at 4 agents on two pools at seeds 1-3 and
# one at seed 1 (7) and at 5 agents (1), 30 dual directed pairs replayed at one
# seed, four tiny presets at one seed, and pkg_check.
POOL_CASES = 27 + 16 + 6 + 7 + 1 + 30 + 4 + 1
# The silent clean eviction cases, all named silent/: seven hand-counted pairs
# at seeds 1-3 (21), four model-checked directed pairs at seeds 1-3 (12), five
# replays at one seed, random on eleven 2-agent and six 4-agent configs at seeds
# 1-3 (51), and pkg_check.
SILENT_CASES = 21 + 12 + 5 + 51 + 1
# The lazy merge cases, all named merge/: thirteen hand-counted pairs at
# seeds 1-3 (39), four model-checked directed pairs at seeds 1-3 (12), random on
# eleven 2-agent and four 4-agent configs at seeds 1-3 (45), and pkg_check.
MERGE_CASES = 39 + 12 + 45 + 1
# The owner bypass cases, all named bypass/: 23 hand-counted pairs at seeds 1-3
# (69), two presets on six twins at seed 1 (12), four more preset runs at seed
# 1, four model-checked directed pairs at seeds 1-3 (12), and pkg_check on two
# twins.
BYPASS_CASES = 69 + 12 + 4 + 12 + 2
# The region buffer cases, all named buffer/: twelve hand-counted pairs at
# seeds 1-3 (36), one model-checked directed pair at seed 1, two presets on four
# twins at seeds 1-3 (24), four more preset runs at seed 1, and pkg_check on four
# twins.
BUFFER_CASES = 36 + 1 + 24 + 4 + 4
# The probe filter cases, all named filter/, last: seven hand-counted resync
# pairs and seven split-filter pairs at seeds 1-3 (42), two model-checked pool
# pairs at seeds 1-3 (6), at seed 1 two presets on six resync twins and six
# split twins (24) and seven more preset runs (7), and pkg_check on four twins.
FILTER_CASES = 42 + 6 + 24 + 7 + 4
# The non-inclusive line directory cases, all named hidden/, last: eight
# hand-counted line-mode pairs and eleven dual-mode pairs at seeds 1-3 (57),
# eight line and twelve dual preset runs at seed 1, and pkg_check on three twins.
HIDDEN_CASES = 57 + 20 + 3
# The environment for running the real script: without these it exits before
# clearing an output directory or taking a lock.
NO_VCS_ENV = {name: value for name, value in os.environ.items()
              if name not in ("VCS_HOME", "SNPSLMD_LICENSE_FILE")}


def idle():
    return 0.5, 30 * GIB, MEM_TOTAL


def run_script(*args):
    return subprocess.run([sys.executable, "scripts/rtl_test.py", *args], cwd=ROOT, env=NO_VCS_ENV,
                          capture_output=True, text=True)


def group_alive(pgid: int) -> bool:
    """Whether any process of group pgid is alive (not a zombie)."""
    for name in os.listdir("/proc"):
        if name.isdigit():
            try:
                fields = Path(f"/proc/{name}/stat").read_text().rsplit(")", 1)[1].split()
            except OSError:
                continue
            if int(fields[2]) == pgid and fields[0] != "Z":
                return True
    return False


def kill_groups(pgids):
    for pgid in pgids:
        with contextlib.suppress(ProcessLookupError, PermissionError):
            os.killpg(pgid, signal.SIGKILL)


@contextlib.contextmanager
def held(path: Path):
    """Hold path's flock from another process until the block ends."""
    holder = subprocess.Popen([sys.executable, "-c", "import fcntl, sys\n"
                               "lock = open(sys.argv[1], 'a'); fcntl.flock(lock, fcntl.LOCK_EX)\n"
                               "print('held', flush=True); sys.stdin.read()", str(path)],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        assert holder.stdout.readline() == "held\n"
        yield
    finally:
        holder.stdin.close()
        holder.wait(10)
        holder.stdout.close()


def flat_config(path: str) -> dict[str, str]:
    fields = {}
    for line in (ROOT / path).read_text().splitlines():
        if line and not line.startswith("#") and ":" in line:
            key, value = line.split(":", 1)
            fields[key.strip()] = value.strip()
    return fields


class GovernorTest(unittest.TestCase):
    def reason(self, running, load1, mem_available, job_peak=rt.SIM_PEAK, max_jobs=8):
        return rt.wait_reason(max_jobs, [rt.SIM_PEAK] * running, job_peak, load1, 32, mem_available, MEM_TOTAL)

    def test_idle_machine_runs_eight(self):
        self.assertEqual(rt.load_limit(8, 32, 0.3), 8)
        for running in range(8):
            self.assertEqual(self.reason(running, 0.3, 30 * GIB), "")
        self.assertEqual(self.reason(8, 0.3, 30 * GIB), "pool full")

    def test_our_own_load_never_throttles_us_alone(self):
        # Eight jobs that never wait add at most 8 to the load: 32 - 8 - 8 kept free.
        for running in range(8):
            self.assertEqual(self.reason(running, float(running), 30 * GIB), "")
        self.assertEqual(rt.load_limit(8, 32, 8.0), 8)

    def test_busy_machine_drops_to_one_job(self):
        # Load 20 of 32 CPUs: 32 - 20 - 8 kept free leaves 4.
        self.assertEqual(rt.load_limit(8, 32, 20.0), 4)
        self.assertEqual(self.reason(4, 20.0, 30 * GIB), "load limit 4")
        self.assertEqual(self.reason(3, 20.0, 30 * GIB), "")
        self.assertEqual(rt.load_limit(8, 32, 40.0), 1)
        self.assertEqual(self.reason(1, 41.0, 30 * GIB), "load limit 1")
        self.assertEqual(self.reason(0, 40.0, 30 * GIB), "")

    def test_low_memory_runs_one_job(self):
        # Reserve max(8 GiB, 15% of 62 GiB) = 9.3 GiB.
        self.assertAlmostEqual(rt.memory_reserve(MEM_TOTAL) / GIB, 9.3)
        available = 21 * GIB // 2
        self.assertEqual(rt.wait_reason(8, [rt.COMPILE_PEAK] * 2, rt.COMPILE_PEAK, 0.3, 32, available,
                                        MEM_TOTAL), "memory reserve")
        self.assertEqual(rt.wait_reason(8, [rt.COMPILE_PEAK], rt.COMPILE_PEAK, 0.3, 32, available, MEM_TOTAL), "")
        self.assertEqual(self.reason(0, 0.3, 9 * GIB), "")

    def test_memory_floor_stops_everything(self):
        floor = rt.memory_floor(MEM_TOTAL)
        self.assertAlmostEqual(floor / GIB, 4.96)
        self.assertEqual(self.reason(0, 0.3, floor - 1), "memory floor")
        self.assertEqual(self.reason(0, 0.3, floor), "")

    def test_limit_stays_between_one_and_max_jobs(self):
        for max_jobs in range(1, 9):
            for load1 in (0.0, 3.5, 12.0, 25.0, 31.9, 100.0):
                for cpu_count in (4, 8, 32, 64):
                    limit = rt.load_limit(max_jobs, cpu_count, load1)
                    self.assertTrue(1 <= limit <= max_jobs, (max_jobs, load1, cpu_count, limit))

    def test_jobs_argument(self):
        self.assertEqual(rt.parse_jobs("auto"), 8)
        self.assertEqual([rt.parse_jobs(str(n)) for n in range(1, 9)], list(range(1, 9)))
        for bad in ("9", "16", "0", "-1", "x", ""):
            with self.subTest(bad=bad), self.assertRaises(rt.argparse.ArgumentTypeError):
                rt.parse_jobs(bad)
        for bad in ("9", "0", "auto"):
            with self.subTest(case_jobs=bad), self.assertRaises(rt.argparse.ArgumentTypeError):
                rt.parse_case_jobs(bad)
        self.assertEqual(rt.parse_case_jobs("2"), 2)
        with tempfile.TemporaryDirectory() as temp:
            for option in ("-j", "--case-jobs"):
                result = run_script(option, "9", "--tier", "smoke", "--out", temp)
                self.assertEqual(result.returncode, 2, option)
                self.assertIn("never runs more than 8 jobs", result.stderr)

    def test_pinned_cpus(self):
        self.assertEqual(rt.pinned_cpus(set(range(32))), set(range(24, 32)))
        self.assertEqual(rt.pinned_cpus({3, 5, 9}), {3, 5, 9})

    def test_readings(self):
        self.assertEqual(rt.parse_loadavg("0.33 0.39 0.50 1/3221 1280155\n"), 0.33)
        meminfo = "MemTotal:       65358924 kB\nMemFree:         1000 kB\nMemAvailable:   32343500 kB\n"
        self.assertEqual(rt.parse_meminfo(meminfo), (32343500 * 1024, 65358924 * 1024))

    def test_readings_that_are_not_valid_mean_busy(self):
        for load1, available, total in ((math.nan, 30 * GIB, MEM_TOTAL), (math.inf, 30 * GIB, MEM_TOTAL),
                                        (-1.0, 30 * GIB, MEM_TOTAL), (0.5, -1, MEM_TOTAL),
                                        (0.5, math.inf, MEM_TOTAL), (0.5, 30 * GIB, 0)):
            self.assertEqual(rt.wait_reason(8, [], rt.SIM_PEAK, load1, 32, available, total),
                             "machine readings not valid", (load1, available, total))
        for text in ("MemTotal: 1 kB\n", "MemAvailable: x kB\nMemTotal: 1 kB\n"):
            with self.assertRaises((LookupError, ValueError)):
                rt.parse_meminfo(text)
        with self.assertRaises((LookupError, ValueError)):
            rt.parse_loadavg("")

    def test_license_failure(self):
        for text in ("Failed to obtain VCSRuntime_Net license", "Error: Cannot connect to license server system.",
                     "FLEXnet Licensing error:-15,570", "Licensed number of users already reached."):
            self.assertTrue(rt.license_failed(f"Chronologic VCS\n{text}\n"), text)
        banner = ("This program is proprietary and confidential information of Synopsys Inc.\n"
                  "and may be used and disclosed only as authorized in a license agreement\n"
                  "controlling such use and disclosure.\n")
        self.assertFalse(rt.license_failed(banner + 'Fatal: line_trace_tb: seq 3 cache 0 state: rtl M model S\n'))


class PoolTest(unittest.TestCase):
    """The pool on trivial commands (sleep, sh) with faked machine readings."""

    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="rtl-test-pool-"))
        self.log = io.StringIO()

    def tearDown(self):
        shutil.rmtree(self.temp)

    def job(self, name, command):
        return rt.Job(name, command, self.temp, self.temp / f"{name}.log", rt.SIM_PEAK)

    def run_pool(self, pool, jobs):
        done, most = [], [0]

        def finished(job):
            done.append(job)
        original = pool.launch

        def launch(pending):
            original(pending)
            most[0] = max(most[0], len(pool.running))
        pool.launch = launch
        pool.run(jobs, finished)
        return done, most[0]

    def test_throttles_on_a_busy_machine_then_resumes(self):
        calls = [0]

        def readings():
            calls[0] += 1
            return (40.0 if calls[0] < 10 else 0.5), 30 * GIB, MEM_TOTAL
        pool = rt.Pool(8, self.log, readings, cpu_count=32)
        done, most = self.run_pool(pool, [self.job(f"j{i}", ["sleep", "0.3"]) for i in range(8)])
        self.assertEqual(len(done), 8)
        self.assertTrue(all(job.proc.returncode == 0 for job in done))
        self.assertGreater(most, 1)
        text = self.log.getvalue()
        self.assertIn("waiting: load limit 1", text)
        self.assertIn("not throttled", text)

    def test_busy_machine_runs_one_at_a_time(self):
        pool = rt.Pool(8, self.log, lambda: (40.0, 30 * GIB, MEM_TOTAL), cpu_count=32)
        done, most = self.run_pool(pool, [self.job(f"j{i}", ["sleep", "0.1"]) for i in range(4)])
        self.assertEqual((len(done), most), (4, 1))

    def test_memory_floor_waits(self):
        calls = [0]

        def readings():
            calls[0] += 1
            return 0.5, (1 * GIB if calls[0] < 10 else 30 * GIB), MEM_TOTAL
        pool = rt.Pool(8, self.log, readings, cpu_count=32)
        done, _ = self.run_pool(pool, [self.job("j", ["true"])])
        self.assertEqual(len(done), 1)
        self.assertGreaterEqual(calls[0], 10)
        self.assertIn("waiting: memory floor", self.log.getvalue())

    def test_license_failure_is_retried_not_failed(self):
        marker = self.temp / "tried"
        command = ["sh", "-c", f"test -f {marker} && exit 0; touch {marker}; "
                   "echo 'Failed to obtain VCSRuntime_Net license'; exit 1"]
        pool = rt.Pool(8, self.log, idle, cpu_count=32)
        with mock.patch.object(rt, "LICENSE_BACKOFF_SECONDS", (0, 0)):
            done, _ = self.run_pool(pool, [self.job("lic", command)])
        self.assertEqual(len(done), 1)
        self.assertEqual((done[0].proc.returncode, done[0].attempts, pool.max_jobs), (0, 2, 7))
        self.assertEqual((pool.license_failures, pool.license_stopped), (0, False))
        self.assertIn("license checkout failed: lic; no job starts for 0 s", self.log.getvalue())

    def starts(self, pool):
        """Record (time, name, running before) for each job pool starts."""
        starts = []
        original = pool.start

        def start(job):
            starts.append((time.monotonic(), job.name, len(pool.running)))
            original(job)
        pool.start = start
        return starts

    def test_dead_license_server_stops_the_run(self):
        # Every job fails its checkout. The 8 first launches fail together and
        # count once; then one job per back-off, and the third failure in a row stops.
        pool = rt.Pool(8, self.log, idle, cpu_count=32)
        starts = self.starts(pool)
        failing = ["sh", "-c", "sleep 0.1; echo 'Failed to obtain VCSRuntime_Net license'; exit 1"]
        with mock.patch.object(rt, "LICENSE_BACKOFF_SECONDS", (0.3, 0.6)):
            done, _ = self.run_pool(pool, [self.job(f"j{i}", failing) for i in range(20)])
        self.assertEqual(done, [])
        self.assertTrue(pool.license_stopped)
        self.assertEqual(len(starts), 10)
        self.assertEqual([running for _, _, running in starts[8:]], [0, 0])
        self.assertGreaterEqual(starts[8][0] - starts[7][0], 0.3)
        self.assertGreaterEqual(starts[9][0] - starts[8][0], 0.6)
        self.assertEqual(self.log.getvalue().count("started before the last back-off"), 7)
        self.assertIn("3 failures in a row, starting no more jobs", self.log.getvalue())

    def test_license_blip_recovers(self):
        # All 8 running jobs fail their first checkout at once, then succeed.
        pool = rt.Pool(8, self.log, idle, cpu_count=32)
        starts = self.starts(pool)
        jobs = []
        for i in range(8):
            marker = self.temp / f"tried{i}"
            jobs.append(self.job(f"j{i}", ["sh", "-c", f"test -f {marker} && exit 0; touch {marker}; sleep 0.1; "
                                           "echo 'Failed to obtain VCSRuntime_Net license'; exit 1"]))
        with mock.patch.object(rt, "LICENSE_BACKOFF_SECONDS", (0.2, 0.4)):
            done, _ = self.run_pool(pool, jobs)
        self.assertEqual(sorted(job.name for job in done), sorted(job.name for job in jobs))
        self.assertTrue(all(job.proc.returncode == 0 for job in done))
        self.assertFalse(pool.license_stopped)
        # 8, then one alone after the back-off, then the other 7 once it succeeded.
        self.assertEqual(len(starts), 16)
        self.assertEqual(starts[8][2], 0)
        self.assertEqual(starts[9][2], 0)
        self.assertIn("waiting: one job at a time until a license checkout succeeds", self.log.getvalue())

    def test_unreadable_proc_waits(self):
        calls = [0]

        def readings():
            calls[0] += 1
            if calls[0] < 5:
                raise OSError(5, "Input/output error")
            if calls[0] < 10:
                return math.nan, 30 * GIB, MEM_TOTAL
            return idle()
        pool = rt.Pool(8, self.log, readings, cpu_count=32)
        done, _ = self.run_pool(pool, [self.job("j", ["true"])])
        self.assertEqual(len(done), 1)
        self.assertGreaterEqual(calls[0], 10)
        text = self.log.getvalue()
        self.assertIn("waiting: machine readings not valid (OSError: [Errno 5] Input/output error, 0 running)", text)
        self.assertIn("not throttled", text)

    def test_long_wait_says_why_once(self):
        calls = [0]

        def readings():
            calls[0] += 1
            return 0.5, (1 * GIB if calls[0] < 20 else 30 * GIB), MEM_TOTAL
        pool = rt.Pool(8, self.log, readings, cpu_count=32)
        stderr = io.StringIO()
        with mock.patch.object(rt, "WAIT_NOTICE_SECONDS", 0.3), contextlib.redirect_stderr(stderr):
            done, _ = self.run_pool(pool, [self.job("j", ["true"])])
        self.assertEqual(len(done), 1)
        lines = stderr.getvalue().splitlines()
        self.assertEqual(len(lines), 1)
        self.assertTrue(lines[0].startswith("rtl-test: no new job started for 0.3 s: memory floor (load 0.50"), lines)

    def test_stop_lets_a_build_clean_up(self):
        # GROUP_TERM's shell waits for its command, as make waited before: the
        # command's SIGTERM handler finishes before stop() kills the group.
        pool = rt.Pool(8, self.log, idle, cpu_count=32)
        cleaned = self.temp / "cleaned"
        job = self.job("build", rt.GROUP_TERM + ["sh", "-c", f"trap 'sleep 0.5; touch {cleaned}; exit 1' TERM; "
                                                 "sleep 60 & wait"])
        self.addCleanup(lambda: kill_groups([job.proc.pid]))
        pool.start(job)
        time.sleep(0.3)
        pool.stop()
        self.assertTrue(cleaned.exists())
        self.assertEqual(job.proc.returncode, 143)
        self.assertFalse(group_alive(job.proc.pid))
        self.assertEqual([subprocess.run(rt.GROUP_TERM + command).returncode
                          for command in (["true"], ["sh", "-c", "exit 7"])], [0, 7])

    def test_job_is_recorded_if_the_log_close_fails(self):
        pool = rt.Pool(8, self.log, idle, cpu_count=32)
        job = self.job("j", ["sleep", "30"])
        self.addCleanup(lambda: job.proc and kill_groups([job.proc.pid]))
        real_open = open

        class FailingClose:
            def __init__(self, handle):
                self.handle = handle

            def __enter__(self):
                return self.handle

            def __exit__(self, *exc):
                self.handle.close()
                raise OSError(28, "No space left on device")

        def failing_open(path, *args, **kwargs):
            handle = real_open(path, *args, **kwargs)
            return FailingClose(handle) if Path(path) == job.log else handle
        with mock.patch("builtins.open", failing_open), self.assertRaises(OSError):
            pool.run([job], lambda job: None)
        self.assertIsNotNone(job.proc.returncode)
        self.assertFalse(group_alive(job.proc.pid))

    def test_failure_stops_every_job(self):
        jobs = [self.job(f"j{i}", ["sleep", "30"]) for i in range(3)] + [self.job("quick", ["true"])]
        pool = rt.Pool(8, self.log, idle, cpu_count=32)

        def finished(job):
            raise RuntimeError("stop here")
        start = time.monotonic()
        with self.assertRaises(RuntimeError):
            pool.run(jobs, finished)
        self.assertLess(time.monotonic() - start, 10)
        for job in jobs[:3]:
            self.assertIsNotNone(job.proc.returncode)
            with self.assertRaises(ProcessLookupError):
                os.killpg(job.proc.pid, 0)
        self.assertIn("stopped 3 running jobs", self.log.getvalue())


# Runs a pool in a child process, so a test can signal or kill it: argv is the
# scripts directory, a temporary directory and a scenario. Each job's process
# group goes to pgids as it starts.
POOL_CHILD = """
import io, signal, sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import rtl_test as rt
temp, scenario = Path(sys.argv[2]), sys.argv[3]
rt.STOP_SECONDS = 1
locks = rt.take_locks([temp / "lock"])
pool = rt.Pool(8, open(temp / "run.log", "w"), lambda: (0.5, 30 * rt.GIB, 62 * rt.GIB), cpu_count=32,
               keep_fds=[lock.fileno() for lock in locks])
job = lambda name, command, **kw: rt.Job(name, command, temp, temp / f"{name}.log", rt.SIM_PEAK, **kw)
if scenario == "signal":
    jobs = [job("ignores-term", ["sh", "-c", "trap '' TERM; sleep 60"]),
            job("grandchildren", ["sh", "-c", "sleep 60 & sleep 60 & wait"])]
else:
    # A recipe shell with a child, as VCS's compile is.
    (temp / "Makefile").write_text("all:\\n\\tsleep 60; true\\n")
    jobs = [job("simv", ["sleep", "60"]),
            job("make", rt.GROUP_TERM + ["make", "-s", "-f", str(temp / "Makefile")],
                parent_death_signal=signal.SIGTERM),
            job("outlives", ["sh", "-c", "trap '' TERM; sleep 3"], parent_death_signal=signal.SIGTERM)]
start = pool.start
def record(job):
    start(job)
    with open(temp / "pgids", "a") as pgids:
        pgids.write(f"{job.name} {job.proc.pid}\\n")
pool.start = record
try:
    pool.run(jobs, lambda job: None)
except KeyboardInterrupt:
    sys.exit(130)
except rt.Stopped as stop:
    sys.exit(128 + stop.args[0])
"""


class SignalTest(unittest.TestCase):
    """Signals to a running pool, and the pool's death, with real children."""

    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="rtl-test-signal-"))
        self.pgids = {}

    def tearDown(self):
        kill_groups(self.pgids.values())
        shutil.rmtree(self.temp)

    def start_pool(self, scenario, jobs, ignored=()):
        # SIGINT at its default, as at a terminal, even if this test runs in the
        # background; then the ignored signals.
        def preexec():
            signal.signal(signal.SIGINT, signal.SIG_DFL)
            for signum in ignored:
                signal.signal(signum, signal.SIG_IGN)
        (self.temp / "pgids").unlink(missing_ok=True)
        self.pgids = {}
        child = subprocess.Popen([sys.executable, "-c", POOL_CHILD, str(ROOT / "scripts"), str(self.temp), scenario],
                                 preexec_fn=preexec)
        self.addCleanup(lambda: child.poll() is None and child.kill())
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline and len(self.pgids) < jobs:
            time.sleep(0.05)
            if (self.temp / "pgids").exists():
                self.pgids = dict(line.split() for line in (self.temp / "pgids").read_text().splitlines())
                self.pgids = {name: int(pgid) for name, pgid in self.pgids.items()}
        self.assertEqual(len(self.pgids), jobs)
        time.sleep(0.3)  # let the shells start their children
        return child

    def test_signals_stop_every_group(self):
        # A child that ignores SIGTERM is killed after STOP_SECONDS; grandchildren
        # in a job's group go with it.
        for signum, status in ((signal.SIGTERM, 143), (signal.SIGINT, 130), (signal.SIGHUP, 129)):
            with self.subTest(signal=signum):
                child = self.start_pool("signal", 2)
                self.assertTrue(all(group_alive(pgid) for pgid in self.pgids.values()))
                start = time.monotonic()
                child.send_signal(signum)
                self.assertEqual(child.wait(20), status)
                self.assertLess(time.monotonic() - start, 10)
                for name, pgid in self.pgids.items():
                    self.assertFalse(group_alive(pgid), name)
                self.assertIn("stopped 2 running jobs", (self.temp / "run.log").read_text())

    def test_ignored_sighup_stays_ignored(self):
        # Under nohup SIGHUP does not stop the pool; SIGTERM still does. An
        # ignored SIGINT (a background job of a script) still stops it.
        child = self.start_pool("signal", 2, ignored=(signal.SIGHUP,))
        child.send_signal(signal.SIGHUP)
        time.sleep(0.5)
        self.assertIsNone(child.poll())
        child.send_signal(signal.SIGTERM)
        self.assertEqual(child.wait(20), 143)
        kill_groups(self.pgids.values())
        child = self.start_pool("signal", 2, ignored=(signal.SIGINT,))
        child.send_signal(signal.SIGINT)
        self.assertEqual(child.wait(20), 130)
        for name, pgid in self.pgids.items():
            self.assertFalse(group_alive(pgid), name)

    def test_children_die_with_the_pool(self):
        # SIGKILL of the pool: simv gets SIGKILL; a build's shell gets SIGTERM and
        # passes it to make and everything below. A child that ignores SIGTERM
        # lives on and keeps the lock.
        child = self.start_pool("parent-death", 3)
        child.kill()
        child.wait(10)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and (group_alive(self.pgids["simv"]) or group_alive(self.pgids["make"])):
            time.sleep(0.05)
        self.assertFalse(group_alive(self.pgids["simv"]))
        self.assertFalse(group_alive(self.pgids["make"]))
        self.assertTrue(group_alive(self.pgids["outlives"]))
        with self.assertRaises(rt.LockHeld):
            rt.take_locks([self.temp / "lock"])
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and group_alive(self.pgids["outlives"]):
            time.sleep(0.05)
        self.assertFalse(group_alive(self.pgids["outlives"]))
        for lock in rt.take_locks([self.temp / "lock"]):
            lock.close()


class RunCasesTest(unittest.TestCase):
    """run_cases on fake builds and simulations (sh commands that log when they
    start and end), so phase order, caps, a failed first build and the license stop are the real code's."""

    TESTS = ("plain1", "model_a", "model_b", "plain2", "model_c")

    def setUp(self):
        (ROOT / "build").mkdir(exist_ok=True)
        self.temp = Path(tempfile.mkdtemp(prefix="rtl-test-run-", dir=ROOT / "build"))
        self.events = self.temp / "events"
        self.failing_builds = set()
        self.build_text = "Error-[FAIL] cannot build"
        for target, value in (("Pool", functools.partial(rt.Pool, readings=idle, cpu_count=32)),
                              ("model_linked", lambda test: test.startswith("model")),
                              ("build_dir", lambda case: self.temp / "build" / case.test),
                              ("build_command", self.build_command), ("simv_command", self.simv_command)):
            patcher = mock.patch.object(rt, target, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def tearDown(self):
        shutil.rmtree(self.temp)

    def logged(self, what, name, body):
        return ["sh", "-c", f"echo start {what} {name} $(date +%s.%N) >> {self.events}; {body}; status=$?; "
                f"echo end {what} {name} $(date +%s.%N) >> {self.events}; exit $status"]

    def build_command(self, case):
        directory = self.temp / "build" / case.test
        if case.test in self.failing_builds:
            return self.logged("build", case.test, f"sleep 0.1; echo '{self.build_text}'; false")
        return self.logged("build", case.test, f"sleep 0.2; touch {directory}/simv")

    def simv_command(self, case):
        return self.logged("sim", case.name, "sleep 0.2; echo 'DGC_RESULT: PASS' > sim.log")

    def run_cases(self, jobs=8, case_jobs=2):
        selected = [rt.Case(f"{test}/{i}", test, "flow") for test in self.TESTS for i in (1, 2)]
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as stderr:
            failures = rt.run_cases(selected, self.temp / "out", jobs, case_jobs, io.StringIO())
        return selected, failures, stderr.getvalue()

    def spans(self, what):
        """name -> (start, end) for each build or sim that ran."""
        spans = {}
        for line in self.events.read_text().splitlines() if self.events.exists() else []:
            edge, kind, name, at = line.split()
            if kind == what:
                spans.setdefault(name, [0.0, 0.0])[edge == "end"] = float(at)
        return spans

    def most_at_once(self, spans):
        edges = sorted([(start, 1) for start, _ in spans.values()] + [(end, -1) for _, end in spans.values()])
        most = running = 0
        for _, change in edges:
            running += change
            most = max(most, running)
        return most

    def test_lone_first_model_build_then_parallel_builds_then_capped_cases(self):
        selected, failures, _ = self.run_cases()
        self.assertEqual(failures, 0)
        self.assertTrue(all(case.result["_status"] == "PASS" for case in selected))
        builds = self.spans("build")
        self.assertEqual(set(builds), set(self.TESTS))
        # model_a is the first model-linked build; every other build starts after it ends.
        self.assertTrue(all(start >= builds["model_a"][1] for name, (start, _) in builds.items()
                            if name != "model_a"))
        # The four other builds run in parallel (unless the machine is busy); cases at most 2 at once.
        self.assertGreater(self.most_at_once({k: v for k, v in builds.items() if k != "model_a"}), 2)
        sims = self.spans("sim")
        self.assertEqual(len(sims), len(selected))
        self.assertLessEqual(self.most_at_once(sims), 2)
        self.assertGreaterEqual(min(start for start, _ in sims.values()), max(end for _, end in builds.values()))

    def test_case_jobs_never_exceeds_its_cap(self):
        _, failures, _ = self.run_cases(jobs=8, case_jobs=1)
        self.assertEqual((failures, self.most_at_once(self.spans("sim"))), (0, 1))

    def test_first_model_build_failure_skips_the_other_model_builds(self):
        self.failing_builds = {"model_a"}
        selected, failures, _ = self.run_cases()
        self.assertEqual(set(self.spans("build")), {"model_a", "plain1", "plain2"})
        status = {case.name: (case.result["_status"], case.result.get("_error", "")) for case in selected}
        for test in ("plain1", "plain2"):
            self.assertEqual(status[f"{test}/1"][0], "PASS")
        for test in ("model_a", "model_b", "model_c"):
            self.assertEqual(status[f"{test}/1"][0], "FAIL", test)
            self.assertIn("simv build failed: Error-[FAIL] cannot build", status[f"{test}/1"][1], test)
        self.assertEqual(failures, 6)
        self.assertIn("not built: the first model-linked build", (self.temp / "out/model_b/1/make.log").read_text())

    def test_rejected_build_passes_only_by_stopping_at_g_sram_check(self):
        # model_r stops at the check; model_b builds; neither is the lone first build.
        self.failing_builds = {"model_r"}
        self.build_text = rt.SRAM_CHECK_MESSAGE
        selected = [rt.Case("rejected/r", "model_r", "rejected"), rt.Case("model_a/1", "model_a", "flow"),
                    rt.Case("rejected/b", "model_b", "rejected")]
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            failures = rt.run_cases(selected, self.temp / "out", 8, 2, io.StringIO())
        self.assertEqual([case.result["_status"] for case in selected], ["PASS", "PASS", "FAIL"])
        self.assertEqual(failures, 1)
        self.assertEqual(set(self.spans("sim")), {"model_a/1"})
        builds = self.spans("build")
        self.assertTrue(all(start >= builds["model_a"][1] for name, (start, _) in builds.items()
                            if name != "model_a"))

    def test_license_stop_reports_every_case_not_run(self):
        self.failing_builds = set(self.TESTS)
        self.build_text = "Failed to obtain VCSRuntime_Net license"
        with mock.patch.object(rt, "LICENSE_BACKOFF_SECONDS", (0.05, 0.1)):
            selected, failures, stderr = self.run_cases()
        self.assertEqual(failures, len(selected))
        self.assertEqual({(case.result["_status"], case.result["_error"]) for case in selected},
                         {("NOT RUN", rt.LICENSE_NOT_RUN)})
        self.assertEqual(set(self.spans("build")), {"model_a"})
        self.assertFalse(self.spans("sim"))
        self.assertIn(rt.LICENSE_NOT_RUN, stderr)


class LockTest(unittest.TestCase):
    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="rtl-test-lock-"))
        self.paths = (self.temp / "machine.lock", self.temp / "checkout" / "build" / ".rtl-test.lock")

    def tearDown(self):
        shutil.rmtree(self.temp)

    def test_takes_both_or_refuses(self):
        locks = rt.take_locks(self.paths)
        self.assertEqual(len(locks), 2)
        for lock in locks:
            lock.close()
        for path in self.paths:
            with self.subTest(held=path), held(path):
                with self.assertRaises(rt.LockHeld) as refused:
                    rt.take_locks(self.paths)
                self.assertEqual(refused.exception.args[0], path)
                # A refusal leaves the other lock free.
                other = [p for p in self.paths if p != path]
                for lock in rt.take_locks(other):
                    lock.close()

    def test_make_sim_refuses_while_a_lock_is_held(self):
        # TEST names no test, so make sim could not build or run anything even
        # if the lock let it through.
        command = ["make", "--no-print-directory", "sim", "TEST=no_such_test", "VCS_HOME=/nonexistent",
                   f"SIM_LOCKS={self.paths[0]} {self.paths[1]}"]
        self.paths[1].parent.mkdir(parents=True)
        free = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
        self.assertNotIn("not running", free.stderr)
        self.assertIn("No rule to make target 'tb/sim/no_such_test/no_such_test.f'", free.stderr)
        for target in ("sim", "line-rtl-test"):
            for path in self.paths:
                with self.subTest(target=target, held=path), held(path):
                    refused = subprocess.run([*command[:2], target, *command[3:]], cwd=ROOT,
                                             capture_output=True, text=True)
                    self.assertNotEqual(refused.returncode, 0)
                    self.assertIn(f"{target}: not running: a regression or make sim holds", refused.stderr)
                    self.assertNotIn("No rule", refused.stderr)


class MainTest(unittest.TestCase):
    """main() in this process, with its locks, CPUs, presets and run_cases faked."""

    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="rtl-test-main-"))
        self.out = self.temp / "out"
        self.locks = (self.temp / "machine.lock", self.temp / "checkout.lock")
        self.allowed = set(range(32))
        self.pinning_applies = True
        self.run = {}
        self.taken = []
        take_locks = rt.take_locks
        self.addCleanup(lambda: [lock.close() for lock in self.taken])
        saved = {signum: signal.getsignal(signum) for signum in (signal.SIGTERM, signal.SIGHUP)}
        self.addCleanup(lambda: [signal.signal(signum, handler) for signum, handler in saved.items()])
        for target, name, value in (
                (rt, "LOCKS", self.locks), (rt.os, "sched_getaffinity", lambda pid: set(self.allowed)),
                (rt.os, "sched_setaffinity", self.set_affinity), (rt.os, "nice", lambda increment: rt.NICE),
                (rt, "generate_presets", lambda root: ({}, {}, {})),
                (rt, "all_cases", lambda *dirs: [rt.Case("smoke", "smoke", "flow")]),
                (rt, "take_locks", lambda paths: self.taken.extend(take_locks(paths)) or self.taken[-2:]),
                (rt, "run_cases", self.run_cases), (os, "environ", dict(os.environ, VCS_HOME="/nonexistent",
                                                                        SNPSLMD_LICENSE_FILE="0@nowhere"))):
            patcher = mock.patch.object(target, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def tearDown(self):
        shutil.rmtree(self.temp)

    def set_affinity(self, pid, cpus):
        if self.pinning_applies:
            self.allowed = set(cpus)

    def run_cases(self, selected, out, jobs, case_jobs, run_log, keep_fds):
        if self.run.get("raise"):
            raise RuntimeError("disk on fire")
        self.run.update(jobs=jobs, case_jobs=case_jobs, keep_fds=len(keep_fds))
        for case in selected:
            case.result = {"_status": "PASS"}
        return 0

    def main(self, *args):
        stdout, stderr = io.StringIO(), io.StringIO()
        with mock.patch.object(sys, "argv", ["rtl_test.py", "--tier", "smoke", "--out", str(self.out), *args]),                 contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            status = rt.main()
        for lock in self.taken:  # released when main's process would exit
            lock.close()
        return status, stdout.getvalue(), stderr.getvalue()

    def test_runs_pinned_with_both_locks_and_writes_the_marker(self):
        status, stdout, _ = self.main()
        self.assertEqual(status, 0, stdout)
        self.assertEqual(self.allowed, set(range(24, 32)))
        self.assertEqual(self.run, {"jobs": 8, "case_jobs": rt.CASE_JOBS, "keep_fds": 2})
        self.assertTrue((self.out / rt.MARKER).exists())
        self.assertFalse(json.loads((self.out / "summary.json").read_text())["complete"])

    def test_refuses_if_the_pinning_does_not_apply(self):
        self.pinning_applies = False
        status, _, stderr = self.main()
        self.assertEqual((status, self.run), (2, {}))
        self.assertIn("could not pin to 8 CPUs; not running", stderr)
        self.assertFalse(self.out.exists())

    def test_jobs_never_exceed_the_callers_cpus(self):
        self.allowed = {0, 1, 2, 3}  # taskset -c 0-3
        self.assertEqual(self.main("-j", "8", "--case-jobs", "8")[0], 0)
        self.assertEqual((self.run["jobs"], self.run["case_jobs"]), (4, 4))
        self.assertEqual(self.main("-j", "1")[0], 0)
        self.assertEqual((self.run["jobs"], self.run["case_jobs"]), (1, 1))

    def test_refuses_while_a_lock_is_held(self):
        for path in self.locks:
            with self.subTest(held=path), held(path):
                status, _, stderr = self.main()
                self.assertEqual((status, self.run), (2, {}))
                self.assertIn(f"{path} is held", stderr)

    def test_an_error_is_one_line_and_fails(self):
        self.run["raise"] = True
        status, _, stderr = self.main()
        self.assertEqual(status, 1)
        self.assertEqual(stderr.splitlines(), ["rtl-test: stopped by an error, every job stopped: "
                                               "RuntimeError: disk on fire"])

    def test_keeps_ignored_sighup(self):
        signal.signal(signal.SIGHUP, signal.SIG_IGN)
        self.assertEqual(self.main()[0], 0)
        self.assertEqual(signal.getsignal(signal.SIGHUP), signal.SIG_IGN)
        self.assertEqual(signal.getsignal(signal.SIGTERM), rt.stop_on_signal)


class CasesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        (ROOT / "build").mkdir(exist_ok=True)
        cls.temp = Path(tempfile.mkdtemp(prefix="rtl-test-selftest-", dir=ROOT / "build"))
        cls.saved = rt.TWIN_ROOT, rt.TRACE_ROOT
        rt.TWIN_ROOT, rt.TRACE_ROOT = cls.temp / "configs", cls.temp / "traces"
        fake = Path("/nonexistent/traces")
        cls.all = rt.all_cases({name: fake / name for name in rt.PRESET_RUNS},
                               {name: fake / f"a4-{name}" for name in rt.A4_PRESET_RUNS},
                               {agents: fake / f"wide-{agents}" for agents in rt.WIDE_AGENT_CONFIGS})
        cls.core = rt.select(cls.all, "core")
        cls.smoke = rt.select(cls.all, "smoke")

    @classmethod
    def tearDownClass(cls):
        rt.TWIN_ROOT, rt.TRACE_ROOT = cls.saved
        shutil.rmtree(cls.temp)

    def names(self, cases):
        return [case.name for case in cases]

    def test_full_is_the_whole_regression_in_order(self):
        names = self.names(rt.select(self.all, "full"))
        sectored = [name for name in names if name.startswith("sectored/")]
        self.assertEqual(len(sectored), SECTORED_CASES)
        pool = [name for name in names if name.startswith("pool/")]
        self.assertEqual(len(pool), POOL_CASES)
        silent = [name for name in names if name.startswith("silent/")]
        self.assertEqual(len(silent), SILENT_CASES)
        merge = [name for name in names if name.startswith("merge/")]
        self.assertEqual(len(merge), MERGE_CASES)
        bypass = [name for name in names if name.startswith("bypass/")]
        self.assertEqual(len(bypass), BYPASS_CASES)
        buffer = [name for name in names if name.startswith("buffer/")]
        self.assertEqual(len(buffer), BUFFER_CASES)
        filters = [name for name in names if name.startswith("filter/")]
        self.assertEqual(len(filters), FILTER_CASES)
        hidden = [name for name in names if name.startswith("hidden/")]
        self.assertEqual(len(hidden), HIDDEN_CASES)
        tail = pool + silent + merge + bypass + buffer + filters + hidden
        self.assertEqual(names[-len(tail):], tail)
        newer_presets = [name for name in names if any(f"/{p}/" in name for p in NEWER_PRESETS) and
                         name not in sectored and name not in pool]
        self.assertEqual(len(newer_presets), NEWER_PRESET_CASES)
        self.assertEqual(len(names), BASE_COUNT + len(NEWER_CASES) + NEWER_PRESET_CASES + SECTORED_CASES +
                         POOL_CASES + SILENT_CASES + MERGE_CASES + BYPASS_CASES + BUFFER_CASES + FILTER_CASES +
                         HIDDEN_CASES)
        self.assertLessEqual(set(NEWER_CASES), set(names))
        self.assertLessEqual(set(rt.SRAM_STALL_CASES), set(names))
        base = [name for name in names if name not in NEWER_CASES and name not in newer_presets and
                name not in sectored and name not in pool and name not in silent and name not in merge and
                name not in bypass and name not in buffer and name not in filters and name not in hidden]
        self.assertEqual(hashlib.sha256("\n".join(base).encode()).hexdigest(), BASE_DIGEST)

    def test_named_cases_exist(self):
        names = set(self.names(self.all))
        for name in rt.CORE_EXTRA + rt.CORE_SEED2 + rt.SMOKE_CASES:
            self.assertIn(name, names)

    def test_smoke_is_a_subset_of_core(self):
        self.assertEqual(len(self.smoke), len(rt.SMOKE_CASES))
        self.assertLessEqual(set(self.names(self.smoke)), set(self.names(self.core)))
        self.assertEqual({rt.config_mode(case) for case in self.smoke}, {None, "line", "region", "dual"})

    def test_core_size(self):
        self.assertTrue(60 <= len(self.core) <= 220, len(self.core))

    def test_core_covers_every_family(self):
        configs = [flat_config(case.config) for case in self.core if case.config]
        values = lambda key: {config.get(key) for config in configs}  # noqa: E731
        self.assertLessEqual({"line", "region", "dual"}, values("mode"))
        self.assertLessEqual({"round_robin", "tree_plru"}, values("replacement"))
        self.assertLessEqual({"shared", "exclusive"}, values("read_grant"))
        self.assertLessEqual({"memory", "forward"}, values("dirty_transfer"))
        self.assertLessEqual({"data", "permission"}, values("upgrade_grant"))
        self.assertLessEqual({"coarse", "sectored"}, values("region_entry"))
        pools = [c for c in configs if c["mode"] == "dual" and c["dual_pool_entries"] != "0"]
        self.assertLessEqual({"round_robin", "tree_plru"}, {c["replacement"] for c in pools})
        self.assertTrue(any(int(c["dual_pool_ways"]) < int(c["dual_pool_entries"]) for c in pools),
                        "no pool with several sets")
        self.assertGreater(max(int(agents) for agents in values("agent_count")), 2)
        self.assertTrue(any(int(c["directory_line_ways"]) < int(c["directory_line_entries"]) or
                            int(c["directory_region_ways"]) < int(c["directory_region_entries"])
                            for c in configs), "no set-associative directory table")
        self.assertTrue(any(int(c["cache_ways"]) < int(c["cpu_cache_lines"]) for c in configs),
                        "no set-associative cache")
        stems = {Path(case.config).stem for case in self.core if case.config}
        for family in ("-options", "-exclusive-forward", "-forward-permission", "-forward-permission-a3",
                       "-forward-permission-a16", "-forward-permission-a5", "-sectored",
                       "-sectored-options"):
            self.assertTrue(any(stem.endswith(family) for stem in stems), family)
        tests = {case.test for case in self.core}
        self.assertLessEqual({"smoke", "pkg_check", "dpi_check"}, tests)
        self.assertEqual(len([case for case in self.core if case.test == "pkg_check"]),
                         len([case for case in self.all if case.test == "pkg_check"]))

    def test_core_has_every_hand_counted_pair(self):
        core_pairs = {(case.trace, case.config) for case in self.core}
        left_out = 0
        for case in self.all:
            if case.expected is None and case.traffic is None:
                continue
            if rt.two_agent_twin(case):
                # Left out only because a core case of the same trace checks the same
                # hand values (and maybe traffic as well).
                left_out += 1
                self.assertTrue(any(core.trace == case.trace and core.expected == case.expected and
                                    case.traffic in (None, core.traffic) for core in self.core), case.name)
            else:
                self.assertIn((case.trace, case.config), core_pairs, case.name)
        self.assertGreater(left_out, 0)

    def test_core_has_seed_two_per_mode(self):
        modes = {rt.config_mode(case) for case in self.core if case.seed == 2}
        self.assertEqual(modes, {"line", "region", "dual"})

    def test_mode_comes_from_the_config(self):
        region = rt.select(self.all, mode="region")
        self.assertTrue(region and all(flat_config(case.config)["mode"] == "region" for case in region))
        # The name has "region", the config is dual mode.
        self.assertNotIn("directed/dual-region-evict-v1/dual-small-e/seed1", self.names(region))
        self.assertIn("directed/dual-region-evict-v1/dual-small-e/seed1", self.names(rt.select(self.all, mode="dual")))

    def test_selectors_combine(self):
        chosen = rt.select(self.all, "core", "line", {2}, "directed")
        self.assertEqual(self.names(chosen), ["directed/producer-consumer-v1/seed2"])
        self.assertTrue(all(case.seed == 3 for case in rt.select(self.all, seeds={3})))

    def test_simv_command_matches_make_sim(self):
        cases = {case.name: case for case in self.all}
        for name in ("smoke", "dpi_check", "pkg_check/wide", "directed/line-evict-v1/region-evict/seed2"):
            case = cases[name]
            command = ["make", "-n", "--no-print-directory", "sim", f"TEST={case.test}", "WAVES=0",
                       f"SEED={case.seed}", "SIM_DEBUG=0"]
            command += [f"SIM_CONFIG={case.config}"] if case.config else []
            command += [f"SIM_TRACE={case.trace}"] if case.trace else []
            printed = subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True).stdout
            run_line = next(line for line in printed.splitlines() if line.startswith("cd runs/"))
            self.assertEqual(run_line.split("&&", 1)[1].split(), rt.simv_command(case), name)


class FinishCaseTest(unittest.TestCase):
    """Hand values are checked against counters only; the measured latency in the
    rtl object (docs/metrics.md) is RTL-only and never compared."""

    def judge(self, counters):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            (out / "sim.log").write_text("DGC_RESULT: PASS\n")
            (out / "result.json").write_text(json.dumps({"counters": counters, "rtl": {
                "simulation_seed": 1, "latency_cycles": {"read": {"count": 1, "sum": 5, "max": 5}},
                "trace_cycles": 5}}))
            case = rt.Case("directed/x", "line_trace", "directed", expected=(0,) * len(rt.V3_COUNTERS))
            return rt.finish_case(case, out, 0), case.result

    def test_latency_fields_do_not_affect_hand_values(self):
        passed, result = self.judge({name: 0 for name in rt.V3_COUNTERS})
        self.assertTrue(passed, result.get("_error"))
        self.assertEqual(result["rtl"]["trace_cycles"], 5)

    def test_counter_mismatch_still_fails(self):
        counters = {name: 0 for name in rt.V3_COUNTERS}
        counters[rt.V3_COUNTERS[0]] = 1
        passed, result = self.judge(counters)
        self.assertFalse(passed)
        self.assertIn(rt.V3_COUNTERS[0], result["_error"])


class OutputTest(unittest.TestCase):
    def test_complete_run_writes_runs_rtl_test(self):
        self.assertEqual(rt.output_dir(True, None), rt.OUT)
        self.assertEqual(rt.output_dir(True, rt.OUT), rt.OUT)

    def test_subset_never_writes_runs_rtl_test(self):
        self.assertEqual(rt.output_dir(False, None), rt.SUBSET_OUT)
        for out in (rt.OUT, rt.OUT / "core", ROOT / "runs", ROOT):
            with self.subTest(out=out), self.assertRaises(ValueError):
                rt.output_dir(False, out)
        other = ROOT / "build" / "somewhere"
        self.assertEqual(rt.output_dir(False, other), other)
        result = run_script("--tier", "core", "--out", "runs/rtl-test")
        self.assertEqual(result.returncode, 2)
        self.assertIn("only a complete run writes", result.stderr)

    def test_clears_only_rtl_test_output(self):
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            with mock.patch.object(rt, "OUT", temp / "rtl-test"), mock.patch.object(rt, "SUBSET_OUT", temp / "subset"):
                out = temp / "out"
                rt.check_replaceable(out)
                out.mkdir()
                rt.check_replaceable(out)
                (out / "notes.txt").write_text("keep me\n")
                with self.assertRaisesRegex(ValueError, "has no .rtl-test-output"):
                    rt.check_replaceable(out)
                # A run.log or summary.json alone is not enough outside the two defaults.
                (out / "run.log").write_text("")
                (out / "summary.json").write_text('{"complete": false}\n')
                with self.assertRaises(ValueError):
                    rt.check_replaceable(out)
                (out / rt.MARKER).write_text("")
                rt.check_replaceable(out)
                # A complete run is replaced only at runs/rtl-test, marker or not.
                (out / "summary.json").write_text('{"complete": true}\n')
                with self.assertRaisesRegex(ValueError, "holds a complete run"):
                    rt.check_replaceable(out)
                # The defaults as written before the marker existed.
                for default, name, text in ((rt.OUT, "summary.json", '{"complete": true}\n'),
                                            (rt.SUBSET_OUT, "run.log", "")):
                    (default / "agents4").mkdir(parents=True)
                    with self.assertRaises(ValueError):
                        rt.check_replaceable(default)
                    (default / name).write_text(text)
                    rt.check_replaceable(default)
                (temp / "file").write_text("")
                with self.assertRaisesRegex(ValueError, "not a directory"):
                    rt.check_replaceable(temp / "file")


class QuickTest(unittest.TestCase):
    def test_docs_only(self):
        self.assertEqual(list(qc.choose(["docs/protocol.md", "tb/sim/README.md"])), ["check"])

    def test_systemverilog(self):
        self.assertEqual(list(qc.choose(["rtl/cache/dgc_line_cache.sv"])), ["sv-lint", "sv-format-check", qc.CORE])

    def test_model_or_dpi(self):
        for path in ("model/src/replay.cc", "model/include/dgc/config.hpp", "tb/dpi/dgc_dpi.cc"):
            self.assertEqual(list(qc.choose([path])), ["model-test", qc.CORE], path)

    def test_regression_script(self):
        self.assertEqual(list(qc.choose(["scripts/rtl_test.py"])), [qc.SELF_TEST, qc.CORE])
        self.assertEqual(list(qc.choose(["scripts/test_rtl_test.py"])), [qc.SELF_TEST])

    def test_mixed_changes_run_in_order_with_reasons(self):
        chosen = qc.choose(["scripts/rtl_test.py", "README.md", "rtl/common/dgc_pkg.sv", "configs/default.yml"])
        self.assertEqual(list(chosen), list(qc.CHECKS))
        self.assertEqual(chosen["check"], ["README.md (documentation)"])
        self.assertEqual(len(chosen[qc.CORE]), 3)

    def test_nothing_changed(self):
        self.assertEqual(qc.choose([]), {})

    def test_pins_itself_like_the_regression(self):
        # In a child, so this process keeps its CPUs and priority.
        code = ("import os, sys; sys.path.insert(0, 'scripts'); import quick_check\n"
                "quick_check.changed_paths = lambda: []\n"
                "status = quick_check.main()\n"
                "print(status, len(os.sched_getaffinity(0)), os.nice(0))")
        result = subprocess.run([sys.executable, "-c", code], cwd=ROOT, env=NO_VCS_ENV, capture_output=True,
                                text=True, check=True)
        status, cpus, nice = map(int, result.stdout.split()[-3:])
        self.assertEqual(status, 0)
        self.assertLessEqual(cpus, rt.MAX_JOBS)
        self.assertEqual(nice, max(rt.NICE, os.nice(0)))

    def test_pin_raises_niceness_to_nice_once(self):
        code = ("import os, sys; sys.path.insert(0, 'scripts'); import rtl_test\n"
                "first = rtl_test.pin_process(); second = rtl_test.pin_process()\n"
                "print(len(first), first == second == os.sched_getaffinity(0), os.nice(0))")
        result = subprocess.run([sys.executable, "-c", code], cwd=ROOT, capture_output=True, text=True, check=True)
        self.assertEqual(result.stdout.split(), [str(min(rt.MAX_JOBS, len(os.sched_getaffinity(0)))), "True",
                                                 str(max(rt.NICE, os.nice(0)))])
        restricted = subprocess.run(["taskset", "-c", "0-3", sys.executable, "-c", code], cwd=ROOT,
                                    capture_output=True, text=True, check=True)
        self.assertEqual(restricted.stdout.split()[:2], ["4", "True"])


class SramTest(unittest.TestCase):
    """--tables sram: which configurations it runs, and how it reports the rest."""

    @staticmethod
    def fields(**changes):
        fields = flat_config("configs/default.yml")
        fields.update({key: str(value) for key, value in changes.items()})
        return fields

    def test_flags_and_message_are_g_sram_checks(self):
        rtl = (ROOT / "rtl/directory/dgc_line_dir.sv").read_text()
        check = re.search(r"if \(SramTables && \(([^)]*)\)\) begin : g_sram_check\s*\$fatal\(1, \"([^\"]*)\"",
                          rtl)
        self.assertIsNotNone(check)
        self.assertEqual(sorted(re.findall(r"\w+", check.group(1))), sorted(rt.SRAM_CHECK_FLAGS))
        self.assertEqual(check.group(2), rt.SRAM_CHECK_MESSAGE)

    def test_rejection_follows_the_package_flags(self):
        f = self.fields
        expected = (
            (f(), None),
            (f(mode="region"), None),
            (f(mode="dual"), None),
            (f(mode="dual", dual_merge="lazy", dual_pool_entries=8, dual_pool_ways=2), None),
            (f(mode="region", region_entry="sectored"), "sectored"),
            # The region buffer is off in sectored mode, so the entries count as sectored.
            (f(mode="region", region_entry="sectored", owner_bypass_entries=4), "sectored"),
            (f(mode="region", owner_bypass_entries=4), "owner bypass or region buffer"),
            (f(mode="dual", owner_bypass_entries=4), "owner bypass or region buffer"),
            # The owner bypass and its filters are dual only, and their fields inert elsewhere.
            (f(owner_bypass_entries=4), None),
            (f(mode="dual", bypass_resync="held_mask"), None),
            (f(mode="dual", owner_bypass_entries=4, bypass_resync="held_mask"), "filters"),
            (f(mode="dual", owner_bypass_entries=4, split_filter_bits=16), "filters"),
            (f(hidden_filter_buckets=4), "non-inclusive"),
            (f(mode="dual", hidden_filter_buckets=4), "non-inclusive"),
            (f(mode="region", hidden_filter_buckets=4), None))
        for fields, option in expected:
            with self.subTest(fields={k: v for k, v in fields.items() if v != self.fields()[k]}):
                self.assertEqual(rt.sram_rejection(fields), option)

    def test_kinds(self):
        f = self.fields
        self.assertEqual([rt.sram_kind(fields) for fields in (
            f(), f(mode="region"), f(mode="dual"), f(mode="dual", dual_merge="lazy"),
            f(mode="dual", dual_pool_entries=8), f(mode="dual", dual_pool_entries=8, dual_merge="lazy"))],
            list(rt.SRAM_KINDS))

    def test_sram_cases_runs_the_rest_and_builds_one_case_per_rejected_option(self):
        (ROOT / "build").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as temp:
            text = (ROOT / "configs/default.yml").read_text()
            configs = {}
            for name, edits in (("line", ()), ("sectored", (("mode: line", "mode: region"),
                                                            ("region_entry: coarse", "region_entry: sectored"))),
                                ("hidden", (("hidden_filter_buckets: 0", "hidden_filter_buckets: 4"),))):
                edited = text
                for old, new in edits:
                    edited = edited.replace(old, new)
                configs[name] = Path(temp) / f"{name}.yml"
                configs[name].write_text(edited)
            selected = [rt.Case("smoke", "smoke", "flow"),
                        rt.Case("directed/a", "line_trace", "directed", 1, str(configs["line"]), "a.trace"),
                        rt.Case("sectored/b", "line_trace", "directed", 1, str(configs["sectored"]), "b.trace"),
                        rt.Case("sectored/c", "line_trace", "directed", 2, str(configs["sectored"]), "c.trace"),
                        rt.Case("hidden/d", "line_trace", "synthetic", 1, str(configs["hidden"]), "d.trace"),
                        rt.Case(rt.SRAM_STALL_CASES[0], "line_trace", "synthetic", 1, str(configs["line"]),
                                "e.trace")]
            cases, rejected, flow = rt.sram_cases(selected)
            self.assertEqual(rt.build_dir(cases[0]).parent.parent, rt.SRAM_BUILD_ROOT)
            self.assertFalse(any(arg.startswith("+sram_write_stall") for arg in rt.simv_command(cases[1])))
            self.assertIn(f"+sram_write_stall={rt.SRAM_WRITE_STALL_PERCENT}", rt.simv_command(cases[2]))
        self.assertEqual([(case.name, case.kind, case.tables, case.write_stall) for case in cases],
                         [("sram/directed/a", "directed", "sram", 0),
                          (f"sram/{rt.SRAM_STALL_CASES[0]}", "synthetic", "sram", 0),
                          (f"sram/stall/{rt.SRAM_STALL_CASES[0]}", "synthetic", "sram",
                           rt.SRAM_WRITE_STALL_PERCENT),
                          ("sram/rejected/sectored/sectored/b", "rejected", "sram", 0),
                          ("sram/rejected/non-inclusive/hidden/d", "rejected", "sram", 0)])
        self.assertIsNot(cases[1].result, cases[2].result)
        self.assertEqual(rejected, {"sectored": 2, "owner bypass or region buffer": 0, "filters": 0,
                                    "non-inclusive": 1})
        self.assertEqual(flow, 1)
        self.assertIn("SIM_TABLES=sram", rt.build_command(cases[0]))
        self.assertNotIn("SIM_TABLES=sram", rt.build_command(selected[0]))

    def test_report_sums_counts_and_needs_every_kind_and_path(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            case = rt.Case("sram/directed/a", "line_trace", "directed", 1, "configs/default.yml", tables="sram")
            case.result = {"_status": "PASS"}
            (out / case.name).mkdir(parents=True)
            (out / case.name / "sim.log").write_text(
                "line_trace: SRAM tables: 4 lookup reads, 1 merge reads, 2 merge sets held; pool lookups: "
                "3 of one set, 5 of two; 6 lookups waited 7 cycles for writeback\nDGC_RESULT: PASS\n")
            stopped = rt.Case("sram/rejected/sectored/x", "line_trace", "rejected", tables="sram")
            stopped.result = {"_status": "PASS"}
            rejected = {"sectored": 3, "owner bypass or region buffer": 0, "filters": 0, "non-inclusive": 0}
            report, ok = rt.sram_report([case, stopped], rejected, 2, 6, out, complete=False)
            self.assertTrue(ok)
            self.assertEqual(list(report["counts"]["line"].values()), [4, 1, 2, 3, 5, 6, 7])
            self.assertEqual(report["kinds"]["line"], 1)
            self.assertEqual(report["text"][0],
                             "SRAM build: 1 of 6 make rtl-test cases run, and 0 again with +sram_write_stall="
                             f"{rt.SRAM_WRITE_STALL_PERCENT}, all PASS; 3 not run, rejected by the "
                             "parameter check (sectored 3, owner bypass or region buffer 0, filters 0, "
                             "non-inclusive 0); 2 flow checks (smoke, pkg_check, dpi_check) run once, in the "
                             "flip-flop build")
            # A complete run needs every kind; a build that did not stop fails it.
            self.assertFalse(rt.sram_report([case, stopped], rejected, 2, 6, out, complete=True)[1])
            stopped.result = {"_status": "FAIL"}
            self.assertFalse(rt.sram_report([case, stopped], rejected, 2, 6, out, complete=False)[1])

    def test_complete_report_needs_coverage_per_kind_and_waits_in_stalled_runs(self):
        (ROOT / "build").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as temp:
            out = Path(temp)
            text = (ROOT / "configs/default.yml").read_text()
            kinds = {"line": (), "region": (("mode: line", "mode: region"),),
                     "dual": (("mode: line", "mode: dual"),),
                     "dual + merge": (("mode: line", "mode: dual"), ("dual_merge: none", "dual_merge: lazy")),
                     "pool": (("mode: line", "mode: dual"), ("dual_pool_entries: 0", "dual_pool_entries: 8")),
                     "pool + merge": (("mode: line", "mode: dual"), ("dual_pool_entries: 0", "dual_pool_entries: 8"),
                                      ("dual_merge: none", "dual_merge: lazy"))}
            cases = []
            for number, (kind, edits) in enumerate(kinds.items()):
                edited = text
                for old, new in edits:
                    edited = edited.replace(f"\n{old}\n", f"\n{new}\n")
                config = out / f"{number}.yml"
                config.write_text(edited)
                for stall in (0, rt.SRAM_WRITE_STALL_PERCENT):
                    case = rt.Case(f"sram/{number}/{stall}", "line_trace", "synthetic", 1, str(config),
                                   tables="sram", write_stall=stall)
                    case.result = {"_status": "PASS"}
                    cases.append(case)
            self.assertEqual([rt.sram_kind(rt.config_fields(Path(case.config))) for case in cases[::2]],
                             list(rt.SRAM_KINDS))

            def write_logs(dual_merge_reads):
                for case in cases:
                    kind = rt.sram_kind(rt.config_fields(Path(case.config)))
                    merge = dual_merge_reads if kind == "dual + merge" else 1
                    (out / case.name).mkdir(parents=True, exist_ok=True)
                    (out / case.name / "sim.log").write_text(
                        f"line_trace: SRAM tables: 4 lookup reads, {merge} merge reads, 2 merge sets held; pool "
                        f"lookups: 3 of one set, 5 of two; {1 if case.write_stall else 0} lookups waited 7 cycles "
                        "for writeback\n")

            rejected = dict.fromkeys(rt.SRAM_REJECTIONS, 0)
            stall_names = tuple(case.name for case in cases if case.write_stall)
            with mock.patch.object(rt, "SRAM_STALL_CASES", stall_names):
                write_logs(1)
                report, ok = rt.sram_report(cases, rejected, 0, 6, out, complete=True)
                self.assertTrue(ok, report["text"])
                self.assertEqual(report["stalled"], 6)
                self.assertEqual(report["stalled_counts"]["pool"]["lookups that waited"], 1)
                self.assertEqual(report["counts"]["pool"]["lookups that waited"], 0)
                # The pool's merge reads do not stand in for two tables'.
                write_logs(0)
                report, ok = rt.sram_report(cases, rejected, 0, 6, out, complete=True)
                self.assertFalse(ok)
                self.assertEqual(report["text"][-1], "SRAM build: none ran or counted: merge reads (dual + merge)")
                # Unstalled waits do not count; each stalled run needs one.
                write_logs(1)
                (out / cases[-1].name / "sim.log").write_text(
                    "line_trace: SRAM tables: 4 lookup reads, 1 merge reads, 2 merge sets held; pool lookups: "
                    "3 of one set, 5 of two; 0 lookups waited 0 cycles for writeback\n")
                report, ok = rt.sram_report(cases, rejected, 0, 6, out, complete=True)
                self.assertEqual(report["text"][-1],
                                 f"SRAM build: none ran or counted: lookups that waited ({cases[-1].name})")
                # Every listed stall case must run.
                write_logs(1)
                report, ok = rt.sram_report(cases[:-1], rejected, 0, 6, out, complete=True)
                self.assertIn("stalled runs (5 of 6)", report["text"][-1])

    def test_outputs_apart_from_the_flip_flop_runs(self):
        self.assertEqual(rt.output_dir(True, None, "sram"), rt.SRAM_OUT)
        self.assertEqual(rt.output_dir(False, None, "sram"), rt.SRAM_SUBSET_OUT)
        with self.assertRaises(ValueError):
            rt.output_dir(False, rt.SRAM_OUT, "sram")
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / "out"
            out.mkdir()
            (out / rt.MARKER).write_text("")
            (out / "summary.json").write_text('{"complete": true}\n')
            with self.assertRaisesRegex(ValueError, "holds a complete run"):
                rt.check_replaceable(out, rt.SRAM_OUT)
            with mock.patch.object(rt, "SRAM_OUT", out):
                rt.check_replaceable(out, rt.SRAM_OUT)


if __name__ == "__main__":
    unittest.main()
