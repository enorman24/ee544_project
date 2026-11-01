#!/usr/bin/env python3
"""Tests for the synthetic trace generators (run by `make workload-test`).

Generated traces are validated by replaying them through model_runner
(DGC_MODEL_RUNNER), never by a Python trace reader. Only the tiny presets are
replayed: the model's per-record full-memory scoreboard makes the small ones
take minutes. Small presets are generated and count-checked.
"""

import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import yaml  # noqa: E402

import generate  # noqa: E402
from dgtrace import GenerationError, Layout, Rng, TraceBuilder  # noqa: E402

ROOT = HERE.parents[1]
RUNNER = ROOT / os.environ.get("DGC_MODEL_RUNNER", "build/model/model_runner")
TINY_CONFIG = ROOT / "configs/oct19-handoff.yml"
SMALL_CONFIG = ROOT / "configs/workloads-small.yml"
PRESETS = HERE / "presets"
LINE = 64
MEMORY = 65536
PATTERNS = ("handoff", "bulk_shared", "gemm", "llm_decode")
TINY = [f"{p}-tiny" for p in PATTERNS]
SMALL = [f"{p}-small" for p in PATTERNS]

# Update together with the pattern's VERSION when output intentionally changes.
GOLDEN_SHA256 = {
    "handoff-tiny": "cd383b020bf7248e2e9b00acf2b0e0336f11cb4b54363276b4624ef99dc2237e",
    "bulk_shared-tiny": "b2fa29a6156dde2e895fe45b8ca0a7a34f3acea41787868929250003318d79ba",
    "gemm-tiny": "cedc30d59d70cad4ad6b9811db9228419777827df4df7a414a52f2af4c95b1dd",
    "llm_decode-tiny": "1aa489eb5a0b64adb11b844587e18474554b23088cc4d6db6c837953aadf3998",
}


def preset(name):
    return generate.load_yaml(PRESETS / f"{name}.yml", "preset")


def config(path):
    return generate.load_yaml(path, "config")


def build(name, seed=0, cfg=TINY_CONFIG, **override):
    return generate.build(preset(name) | override, config(cfg), seed, name)


def body(data):
    """Record lines only (drops comments, which name the seed)."""
    return [l for l in data.decode().splitlines() if l and not l.startswith("#")][1:]


def ops(data):
    """(agent, op, address, size[, peer]) per record; values are left out."""
    out = []
    for r in body(data):
        _, agent, op, addr, size, _, peer = r.split()
        rec = (int(agent), op, int(addr, 16), int(size))
        out.append(rec + (int(peer),) if op == "HANDOFF" else rec)
    return out


def builder(max_records=1000, seed=0):
    return TraceBuilder(LINE, MEMORY, 2, max_records, Rng(seed))


def replay(test, cfg, data):
    trace = test.temp / "trace"
    trace.write_bytes(data)
    run = subprocess.run([str(RUNNER), "--config", str(cfg), "--trace", str(trace)],
                         capture_output=True, text=True)
    test.assertEqual(run.returncode, 0, run.stderr)
    return json.loads(run.stdout)["counters"]


class TempDir(unittest.TestCase):
    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="dgc-gen-test-")).resolve()
        self.addCleanup(shutil.rmtree, self.temp)


class RngTest(unittest.TestCase):
    def test_splitmix64_reference(self):
        # First splitmix64 output for seed 0 (published reference value).
        self.assertEqual(Rng(0).next64(), 0xE220A8397B1DCDAF)

    def test_streams_are_not_shifted_copies(self):
        # Seeds 0, 2, 8, 10 made stream 1 the value stream shifted by one draw
        # under the old seed ^ index * GOLDEN start state.
        for seed in (0, 2, 8, 10, 5, (1 << 32) - 1):
            with self.subTest(seed=seed):
                a, b = Rng.stream(seed, 0), Rng.stream(seed, 1)
                self.assertFalse({a.next64() for _ in range(256)} &
                                 {b.next64() for _ in range(256)})
        for bad in ((-1, 0), (1 << 32, 0), (0, 1 << 32)):
            with self.assertRaises(ValueError):
                Rng.stream(*bad)

    def test_below_bounds(self):
        r = Rng(1)
        values = {r.below(3) for _ in range(200)}
        self.assertEqual(values, {0, 1, 2})
        with self.assertRaises(ValueError):
            r.below(0)


class LayoutTest(unittest.TestCase):
    def test_alignment_and_bounds(self):
        layout = Layout(MEMORY, 4096)
        self.assertEqual(layout.alloc("a", 100), 0)
        self.assertEqual(layout.alloc("b", 64), 4096)
        with self.assertRaises(GenerationError):
            layout.alloc("a", 64)
        with self.assertRaises(GenerationError):
            layout.alloc("huge", MEMORY)
        with self.assertRaises(GenerationError):
            Layout(MEMORY, 3000)


class GuardTest(unittest.TestCase):
    def test_access_guard(self):
        b = builder()
        for agent, addr, size in [(2, 0, 8), (0, 0, 3), (0, 4, 8), (0, MEMORY - 4, 8),
                                  (0, MEMORY, 1)]:
            with self.subTest(agent=agent, addr=addr, size=size), \
                    self.assertRaises(GenerationError):
                b.read(agent, addr, size)
        self.assertEqual(b.records, [])

    def test_handoff_guard(self):
        b = builder()
        for p, c, addr, size in [(0, 0, 0, 64), (0, 1, 8, 64), (0, 1, 0, 32), (0, 1, 0, 0),
                                 (0, 1, MEMORY - 64, 128), (0, 2, 0, 64)]:
            with self.subTest(p=p, c=c, addr=addr, size=size), \
                    self.assertRaises(GenerationError):
                b.handoff(p, c, addr, size)

    def test_max_records(self):
        b = builder(max_records=2)
        b.read(0, 0, 8)
        b.read(0, 8, 8)
        with self.assertRaises(GenerationError):
            b.read(0, 16, 8)


class ValueTest(unittest.TestCase):
    def test_expected_values_follow_little_endian_writes(self):
        b = builder()
        b.write(0, 0x100, 8)
        full = b.peek(0x100, 8)
        b.write(0, 0x102, 2)
        part = b.peek(0x102, 2)
        expect = (full & ~(0xFFFF << 16)) | (part << 16)
        self.assertEqual(b.peek(0x100, 8), expect)
        b.read(0, 0x100, 8)
        self.assertEqual(b.records[-1], f"2 0 READ 0x100 8 0x{expect:x} -")
        b.read(0, 0x200, 4)
        self.assertEqual(b.records[-1], "3 0 READ 0x200 4 0x0 -")

    def test_writes_never_repeat_current_value(self):
        b = builder()
        for _ in range(600):  # 1-byte writes collide often without the redraw
            old = b.peek(0, 1)
            b.write(0, 0, 1)
            self.assertNotEqual(b.peek(0, 1), old)


class CheckerTest(unittest.TestCase):
    def test_rule1_read_and_write_need_handoff(self):
        for op in ("read", "write"):
            with self.subTest(op=op):
                b = builder()
                b.write(0, 0x40, 8)
                with self.assertRaises(GenerationError):
                    getattr(b, op)(1, 0x48, 8)  # same line, different bytes
                b.handoff(0, 1, 0x40, 64)
                getattr(b, op)(1, 0x48, 8)

    def test_rule1_new_write_needs_new_handoff(self):
        b = builder()
        b.write(0, 0, 8)
        b.handoff(0, 1, 0, 64)
        b.read(1, 0, 8)
        b.write(0, 0, 8)
        with self.assertRaises(GenerationError):
            b.read(1, 0, 8)

    def test_rule1_handoff_must_come_from_last_writer(self):
        # With two agents rule 2 already blocks this, so use three.
        b = TraceBuilder(LINE, MEMORY, 3, 100, Rng(0))
        b.write(0, 0, 8)
        b.handoff(2, 1, 0, 64)  # legal, but 2 is not the last writer: no sync
        with self.assertRaises(GenerationError):
            b.read(1, 0, 8)
        b.handoff(0, 1, 0, 64)
        b.read(1, 0, 8)

    def test_rule2_blocks_handoff_to_unpublished_writer(self):
        b = builder()
        b.write(0, 0, 8)
        b.handoff(0, 1, 0, 64)
        b.write(1, 0, 8)
        with self.assertRaises(GenerationError):
            b.handoff(0, 1, 0, 64)

    def test_unwritten_memory_is_readable_by_anyone(self):
        b = builder()
        b.read(1, 0x400, 8)
        b.write(1, 0x400, 8)

    def test_rule2_consumer_unpublished_line(self):
        b = builder()
        b.write(1, 0x80, 8)
        with self.assertRaises(GenerationError):
            b.handoff(0, 1, 0x40, 128)
        b.handoff(1, 0, 0x80, 64)
        b.handoff(0, 1, 0x40, 128)


class PresetTest(unittest.TestCase):
    def test_rejects_bad_presets_and_configs(self):
        good, cfg = preset("handoff-tiny"), config(TINY_CONFIG)
        bad = [good | {"pattern": "gemm"}, good | {"extra": 1}, good | {"buffers": True},
               good | {"iterations": -1}, good | {"max_records": 0},
               {k: v for k, v in good.items() if k != "in_bytes"}, good | {"buffers": 3},
               good | {"in_bytes": 100}, good | {"buffer_align": 1000},
               good | {"access_bytes": 16}, good | {"access_bytes": 0}]
        for p in bad:
            with self.subTest(p=p), self.assertRaises(GenerationError):
                generate.build(p, cfg, 0, "x")
        for c in [cfg | {"agent_count": 3}, cfg | {"line_bytes": 48},
                  {k: v for k, v in cfg.items() if k != "memory_bytes"}]:
            with self.subTest(c=c), self.assertRaises(GenerationError):
                generate.build(good, c, 0, "x")
        for seed in (-1, 1 << 32, True):
            with self.assertRaises(GenerationError):
                generate.build(good, cfg, seed, "x")

    def test_buffers_must_fit_memory(self):
        # bulk_shared-small needs 2 x 32 KiB private + shared > 64 KiB.
        with self.assertRaises(GenerationError):
            build("bulk_shared-small")

    def test_gemm_and_llm_reject_bad_parameters(self):
        cases = [("gemm-tiny", o) for o in ({"elem_bytes": 2}, {"tile_m": 3}, {"tile_k": 0},
                                             {"iterations": 0},
                                             # A = 1 x 4 doubles = 32 B, not a line
                                             {"m": 1, "tile_m": 1, "k": 4, "tile_k": 4})]
        cases += [("llm_decode-tiny", o) for o in ({"access_bytes": 0}, {"decode_steps": 0},
                                                    {"weight_bytes": 100},
                                                    {"kv_bytes_per_token": 0},
                                                    {"io_bytes": 32})]
        for name, override in cases:
            with self.subTest(name=name, override=override), \
                    self.assertRaises(GenerationError):
                build(name, **override)

    def test_bulk_rejects_bad_parameters(self):
        for override in ({"private_bytes": 96}, {"interleave_lines": 3}, {"shared_every": 0},
                         {"chunk_ops": 0}, {"shared_lines": 0}, {"access_bytes": 0},
                         {"access_bytes": 3}):
            with self.subTest(override=override), self.assertRaises(GenerationError):
                build("bulk_shared-tiny", **override)


class PatternTest(TempDir):
    def test_determinism_and_seed_effects(self):
        for name in TINY:
            with self.subTest(name=name):
                a, _ = build(name, seed=1)
                self.assertEqual(a, build(name, seed=1)[0])
                b, _ = build(name, seed=2)
                addrs = lambda d: [r.split()[1:5] for r in body(d)]
                self.assertNotEqual(body(a), body(b))
                if name.startswith("bulk_shared"):  # the only seed-chosen addresses
                    self.assertNotEqual(addrs(a), addrs(b))
                else:
                    self.assertEqual(addrs(a), addrs(b))

    def test_golden_tiny_traces(self):
        for name, digest in GOLDEN_SHA256.items():
            with self.subTest(name=name):
                data, fields = build(name)
                self.assertEqual(fields["generator_version"],
                                 generate.PATTERNS[fields["pattern"]].VERSION)
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)

    def test_preset_file_name_not_in_trace(self):
        p, c = preset("handoff-tiny"), config(TINY_CONFIG)
        self.assertEqual(generate.build(p, c, 0, "handoff-tiny")[0],
                         generate.build(p, c, 0, "renamed copy é")[0])

    def test_mixed_width_writes_replay(self):
        # Partial little-endian writes and reads of every size, across a
        # handoff each way; replay checks every expected READ value.
        b = builder()
        for addr, size in ((0x100, 8), (0x101, 1), (0x102, 2), (0x104, 4), (0x107, 1)):
            b.write(0, addr, size)
        for addr, size in ((0x100, 8), (0x100, 4), (0x106, 2), (0x103, 1)):
            b.read(0, addr, size)
        b.handoff(0, 1, 0x100, 64)
        for addr, size in ((0x100, 8), (0x104, 4), (0x102, 2), (0x105, 1)):
            b.read(1, addr, size)
        b.write(1, 0x106, 2)
        b.write(1, 0x100, 1)
        b.handoff(1, 0, 0x100, 64)
        b.read(0, 0x100, 8)
        c = replay(self, TINY_CONFIG, b.render(["mixed widths"]))
        self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]), (9, 7, 2))

    def test_handoff_closed_form_counts(self):
        for name, cfg in (("handoff-tiny", TINY_CONFIG), ("handoff-small", SMALL_CONFIG)):
            with self.subTest(name=name):
                p = preset(name)
                _, f = build(name, cfg=cfg)
                per = (p["in_bytes"] + p["out_bytes"]) // p["access_bytes"]
                self.assertEqual(f["record_counts"], {"READ": p["iterations"] * per,
                                                      "WRITE": p["iterations"] * per,
                                                      "HANDOFF": 2 * p["iterations"]})

    def test_bulk_closed_form_counts(self):
        for name, cfg in (("bulk_shared-tiny", TINY_CONFIG), ("bulk_shared-small", SMALL_CONFIG)):
            with self.subTest(name=name):
                p = preset(name)
                _, f = build(name, cfg=cfg)
                private = p["passes"] * p["private_bytes"] // p["access_bytes"]
                ops = 2 * (private + private // p["shared_every"])
                self.assertEqual(f["record_counts"]["READ"], ops)
                self.assertEqual(f["record_counts"]["WRITE"], ops)
                self.assertLessEqual(f["record_counts"]["HANDOFF"],
                                     2 * (private // p["shared_every"]))
                self.assertGreater(f["record_counts"]["HANDOFF"], 0)

    def test_gemm_closed_form_counts(self):
        for name, cfg in (("gemm-tiny", TINY_CONFIG), ("gemm-small", SMALL_CONFIG)):
            with self.subTest(name=name):
                p = preset(name)
                _, f = build(name, cfg=cfg)
                m, n, k, it = p["m"], p["n"], p["k"], p["iterations"]
                tiles = (m // p["tile_m"]) * (n // p["tile_n"]) * (k // p["tile_k"])
                acc_reads = it * tiles * (p["tile_m"] * p["tile_k"] + p["tile_k"] * p["tile_n"])
                self.assertEqual(f["record_counts"], {
                    "READ": acc_reads + it * m * n,
                    "WRITE": k * n + it * m * k + it * m * n,
                    "HANDOFF": 2 * it + 1})

    def test_llm_closed_form_counts(self):
        for name, cfg in (("llm_decode-tiny", TINY_CONFIG), ("llm_decode-small", SMALL_CONFIG)):
            with self.subTest(name=name):
                p = preset(name)
                _, f = build(name, cfg=cfg)
                a = p["access_bytes"]
                w, i, kv = p["weight_bytes"] // a, p["io_bytes"] // a, p["kv_bytes_per_token"] // a
                pt, s = p["prompt_tokens"], p["decode_steps"]
                self.assertEqual(f["record_counts"], {
                    "READ": s * (2 * i + w) + kv * (s * pt + s * (s - 1) // 2),
                    "WRITE": w + pt * kv + s * (2 * i + kv),
                    "HANDOFF": 1 + 2 * s})

    def test_gemm_nonsquare_full_sequence(self):
        # m, n, k and the three tile sizes all differ, so a stride, bound or
        # loop-order mistake changes addresses rather than coinciding.
        M, N, K, TM, TN, TK, E = 8, 16, 4, 4, 8, 2, 8
        data, f = build("gemm-tiny", m=M, n=N, k=K, tile_m=TM, tile_n=TN, tile_k=TK,
                        iterations=2)
        A, B, C = (f["buffers"][x]["base"] for x in "ABC")
        a = lambda i, kk: (A + (i * K + kk) * E, E)
        b = lambda kk, j: (B + (kk * N + j) * E, E)
        c = lambda i, j: (C + (i * N + j) * E, E)
        expect = [(0, "WRITE", *b(kk, j)) for kk in range(K) for j in range(N)]
        for it in range(2):
            expect += [(0, "WRITE", *a(i, kk)) for i in range(M) for kk in range(K)]
            if it == 0:
                expect.append((0, "HANDOFF", B, K * N * E, 1))
            expect.append((0, "HANDOFF", A, M * K * E, 1))
            for i0 in range(0, M, TM):
                for j0 in range(0, N, TN):
                    for k0 in range(0, K, TK):
                        expect += [(1, "READ", *a(i, kk)) for i in range(i0, i0 + TM)
                                   for kk in range(k0, k0 + TK)]
                        expect += [(1, "READ", *b(kk, j)) for kk in range(k0, k0 + TK)
                                   for j in range(j0, j0 + TN)]
                    expect += [(1, "WRITE", *c(i, j)) for i in range(i0, i0 + TM)
                               for j in range(j0, j0 + TN)]
            expect.append((1, "HANDOFF", C, M * N * E, 0))
            expect += [(0, "READ", *c(i, j)) for i in range(M) for j in range(N)]
        self.assertEqual(ops(data), expect)

    def test_llm_full_sequence(self):
        data, f = build("llm_decode-tiny")
        p = preset("llm_decode-tiny")
        S, W, KV, IO = (p[k] for k in ("access_bytes", "weight_bytes", "kv_bytes_per_token",
                                       "io_bytes"))
        base = {k: v["base"] for k, v in f["buffers"].items()}
        span = lambda agent, op, start, length: [(agent, op, x, S)
                                                 for x in range(start, start + length, S)]
        expect = span(0, "WRITE", base["weights"], W)
        expect.append((0, "HANDOFF", base["weights"], W, 1))
        expect += span(1, "WRITE", base["kv_cache"], p["prompt_tokens"] * KV)
        for t in range(p["decode_steps"]):
            pos = p["prompt_tokens"] + t
            expect += span(0, "WRITE", base["io_in"], IO)
            expect.append((0, "HANDOFF", base["io_in"], IO, 1))
            expect += span(1, "READ", base["io_in"], IO)
            expect += span(1, "READ", base["weights"], W)
            expect += span(1, "READ", base["kv_cache"], pos * KV)          # entries 0..pos-1
            expect += span(1, "WRITE", base["kv_cache"] + pos * KV, KV)   # append entry pos
            expect += span(1, "WRITE", base["io_out"], IO)
            expect.append((1, "HANDOFF", base["io_out"], IO, 0))
            expect += span(0, "READ", base["io_out"], IO)
        self.assertEqual(ops(data), expect)

    def test_gemm_tile_order(self):
        # First accelerator reads: A tile (0..3, 0..3) row by row, then the B tile.
        data, f = build("gemm-tiny")
        acc = [r.split() for r in body(data) if r.split()[1] == "1"][:32]
        a, b = f["buffers"]["A"]["base"], f["buffers"]["B"]["base"]
        expect = [a + (i * 8 + kk) * 8 for i in range(4) for kk in range(4)]
        expect += [b + (kk * 8 + j) * 8 for kk in range(4) for j in range(4)]
        self.assertEqual([int(r[3], 16) for r in acc], expect)
        self.assertTrue(all(r[2] == "READ" for r in acc))

    def test_bulk_layouts(self):
        for k in (0, 1, 2):
            with self.subTest(interleave_lines=k):
                data, f = build("bulk_shared-tiny", interleave_lines=k)
                shared = f["buffers"]["shared"]
                lines = {0: set(), 1: set()}
                for r in body(data):
                    _, agent, op, addr = r.split()[:4]
                    a = int(addr, 16)
                    if op != "HANDOFF" and not shared["base"] <= a < shared["base"] + 4 * LINE:
                        lines[int(agent)].add(a // LINE)
                self.assertFalse(lines[0] & lines[1])
                self.assertEqual(len(lines[0]), 8)
                if k:
                    base = f["buffers"]["private_interleaved"]["base"] // LINE
                    expect0 = {base + (2 * (j // k)) * k + j % k for j in range(8)}
                    self.assertEqual(lines[0], expect0)
                else:
                    self.assertEqual(set(f["buffers"]), {"private0", "private1", "shared"})

    def test_tiny_presets_replay_in_line_mode(self):
        for name in TINY:
            with self.subTest(name=name):
                data, f = build(name)
                c = replay(self, TINY_CONFIG, data)
                self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                                 (f["record_counts"]["READ"], f["record_counts"]["WRITE"],
                                  f["record_counts"]["HANDOFF"]))

    @unittest.skipUnless(os.environ.get("DGC_WORKLOAD_SLOW") == "1",
                         "small-preset replay takes minutes; set WORKLOAD_SLOW=1")
    def test_small_presets_replay_in_line_mode(self):
        for name in SMALL:
            with self.subTest(name=name):
                data, f = build(name, cfg=SMALL_CONFIG)
                c = replay(self, SMALL_CONFIG, data)
                self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                                 (f["record_counts"]["READ"], f["record_counts"]["WRITE"],
                                  f["record_counts"]["HANDOFF"]))

    def test_handoff_hand_derived_counters(self):
        # One iteration, one 64-byte line each way, 8-byte accesses:
        # CPU write miss GetM (mem read 1) then 7 hits; acc read miss GetS
        # probes the CPU's M copy (writeback = mem write 1, downgrade 1, then
        # mem read 2) then 7 hits; acc write miss on `out` (mem read 3) then
        # 7 hits; CPU read miss probes acc (mem write 2, downgrade 2, mem
        # read 4) then 7 hits. HANDOFF is a no-op in line mode.
        data, _ = build("handoff-tiny", iterations=1, buffers=1, in_bytes=64, out_bytes=64)
        c = replay(self, TINY_CONFIG, data)
        self.assertEqual(c, {
            "read_ops": 16, "write_ops": 16, "handoff_ops": 2, "cache_read_hits": 14,
            "cache_write_hits": 14, "cache_data_misses": 4, "cache_permission_misses": 0,
            "directory_demand_lookups": 4, "directory_release_lookups": 0,
            "memory_line_reads": 4, "memory_line_writes": 2, "downgraded_lines": 2,
            "invalidated_lines": {"coherence": 0, "cache_replacement": 0,
                                  "directory_replacement": 0},
            "dirty_writeback_lines": {"coherence": 2, "cache_replacement": 0,
                                      "directory_replacement": 0},
        })


class CliTest(TempDir):
    def cli(self, *args):
        env = dict(os.environ, PYTHONPATH="")
        return subprocess.run([sys.executable, str(HERE / "generate.py"), *map(str, args)],
                              capture_output=True, text=True, env=env, cwd=ROOT)

    def test_manifest_and_unique_run_dirs(self):
        out = self.temp / "out root"
        args = ("--preset", PRESETS / "handoff-tiny.yml", "--config", TINY_CONFIG,
                "--seed", 7, "--out-root", out)
        first, second = self.cli(*args), self.cli(*args)
        self.assertEqual((first.returncode, second.returncode), (0, 0), first.stderr)
        d1, d2 = Path(first.stdout.strip()), Path(second.stdout.strip())
        self.assertNotEqual(d1, d2)
        self.assertEqual((d1 / "trace").read_bytes(), (d2 / "trace").read_bytes())
        m = json.loads((d1 / "manifest.json").read_text())
        data = (d1 / "trace").read_bytes()
        self.assertEqual(m["trace"], {"name": "trace", "sha256": hashlib.sha256(data).hexdigest(),
                                      "bytes": len(data)})
        self.assertEqual(m["config"]["sha256"],
                         hashlib.sha256(TINY_CONFIG.read_bytes()).hexdigest())
        self.assertEqual((m["pattern"], m["seed"], m["synthetic"], m["generator_version"]),
                         ("handoff", 7, True, 2))
        self.assertEqual(m["preset"]["sha256"], hashlib.sha256(
            (PRESETS / "handoff-tiny.yml").read_bytes()).hexdigest())
        self.assertEqual((m["python"], m["pyyaml"]),
                         (platform.python_version(), yaml.__version__))
        self.assertEqual(m["argv"][1:], [str(a) for a in args])
        src = m["generator_source"]
        expect = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                  for p in HERE.glob("*.py") if not p.name.startswith("test_")}
        self.assertEqual(src["files"], expect)
        self.assertEqual(src["aggregate_sha256"], hashlib.sha256("".join(
            f"{n} {h}\n" for n, h in sorted(expect.items())).encode()).hexdigest())
        head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True,
                              text=True)
        if head.returncode == 0:
            self.assertEqual(src["git"]["commit"], head.stdout.strip())
            status = subprocess.run(["git", "status", "--porcelain", "--untracked-files=all",
                                     "--", "workloads/generators"], cwd=ROOT,
                                    capture_output=True, text=True, check=True)
            self.assertEqual(src["git"]["generators_modified"], bool(status.stdout.strip()))
        self.assertEqual(d1.stat().st_mode & 0o777, 0o700)  # same as run_model.py
        self.assertEqual(m["parameters"],
                         {k: v for k, v in preset("handoff-tiny").items() if k != "pattern"})
        self.assertEqual(m["records"], sum(m["record_counts"].values()))
        self.assertIn("generate.py", m["generator_source"]["files"])
        self.assertNotIn("test_generators.py", m["generator_source"]["files"])
        self.assertEqual(sorted(p.name for p in d1.iterdir()), ["manifest.json", "trace"])

    def test_failures_leave_nothing(self):
        out = self.temp / "out"
        run = self.cli("--preset", PRESETS / "bulk_shared-small.yml", "--config", TINY_CONFIG,
                       "--seed", 0, "--out-root", out)
        self.assertEqual(run.returncode, 1)
        self.assertIn("does not fit memory_bytes", run.stderr)
        self.assertEqual(run.stdout, "")
        self.assertFalse(out.exists())
        out.mkdir()
        self.assertEqual(self.cli("--preset", PRESETS / "bulk_shared-small.yml", "--config",
                                  TINY_CONFIG, "--seed", 0, "--out-root", out).returncode, 1)
        self.assertEqual(list(out.iterdir()), [])
        missing = self.cli("--preset", self.temp / "nope.yml", "--config", TINY_CONFIG,
                           "--seed", 0, "--out-root", out)
        self.assertEqual(missing.returncode, 1)
        self.assertEqual(self.cli("--preset", "x").returncode, 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
