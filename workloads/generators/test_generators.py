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
import random
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import yaml  # noqa: E402

import bfs  # noqa: E402
import generate  # noqa: E402
import realdata  # noqa: E402
import spmv  # noqa: E402
from dgtrace import GenerationError, Layout, TraceBuilder, rng_stream  # noqa: E402

ROOT = HERE.parents[1]
RUNNER = ROOT / os.environ.get("DGC_MODEL_RUNNER", "build/model/model_runner")
TINY_CONFIG = ROOT / "configs/default.yml"
SMALL_CONFIG = ROOT / "configs/workloads-small.yml"
PRESETS = HERE / "presets"
LINE = 64
MEMORY = 65536
PATTERNS = ("handoff", "bulk_shared", "gemm", "llm_decode", "sparse_gather", "flag_queue",
            "random", "read_shared")
TINY = [f"{p}-tiny" for p in PATTERNS]
SMALL = [f"{p}-small" for p in PATTERNS]
SEED_CHOSEN_ADDRESSES = ("bulk_shared", "sparse_gather", "random", "read_shared")

# Update together with the pattern's VERSION when output intentionally changes.
EXPECTED_TRACE_HASHES = {
    "handoff-tiny": "2b443dfdefe91a6f21bc58fccbcc4257eaede3498419e0cb0c87fc8dabf791d0",
    "bulk_shared-tiny": "f14b8db795db539d001553653c369484b55a3bd683375ce2c575b9bdc4b82e8c",
    "gemm-tiny": "9e5f83dfd36805b62b447ad38d6ac3dd6dc6957afb19b9bec974035286e70df6",
    "llm_decode-tiny": "c1191f137f8a44071070a64c1352e8de105cfe986ef3547d5496b369b6784ac7",
    "sparse_gather-tiny": "13932bf904d5f43bd7641565313de683ef55c84c35374188c8f1d4297cb8e92f",
    "flag_queue-tiny": "840cc16843f9ba7ea8473246a5645270291f443aa07900c874ff35bc744c1992",
    "random-tiny": "fd734129591b671a6b3c868efd755b8031e677da54133b26d0afd5f57cffdadf",
    "read_shared-tiny": "ba30976c6a2e31eb500f312b69949e312a44621e42aceb64d7bfe98573970c7d",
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
    return TraceBuilder(LINE, MEMORY, max_records, random.Random(seed))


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
    def test_streams_are_reproducible_and_distinct(self):
        for seed in (0, 2, 8, 10, 5, (1 << 32) - 1):
            with self.subTest(seed=seed):
                a, again, b = rng_stream(seed, 0), rng_stream(seed, 0), rng_stream(seed, 1)
                draws = [a.getrandbits(64) for _ in range(256)]
                self.assertEqual(draws, [again.getrandbits(64) for _ in range(256)])
                self.assertFalse(set(draws) & {b.getrandbits(64) for _ in range(256)})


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
        for c in [cfg | {"line_bytes": 48}, cfg | {"memory_bytes": 1 << 32},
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

    def test_new_patterns_reject_bad_parameters(self):
        cases = [("sparse_gather-tiny", o) for o in (
            {"access_bytes": 3}, {"steps": 0}, {"lookups_per_step": 0}, {"update_every": 0},
            {"table_bytes": 100}, {"out_bytes": 0}, {"updates": 65})]
        cases += [("flag_queue-tiny", o) for o in (
            {"separate_control": 2}, {"batch": 9}, {"batch": 0}, {"slots": 0},
            {"messages": 0}, {"slot_bytes": 96}, {"access_bytes": 0})]
        cases += [("random-tiny", o) for o in (
            {"hot_lines": 0}, {"hot_lines": 24}, {"hot_percent": 101}, {"write_percent": 101},
            {"ops": 0}, {"lines": 100000})]
        cases += [("read_shared-tiny", o) for o in (
            {"data_bytes": 100}, {"passes": 0}, {"chunk_ops": 0}, {"updates": 0},
            {"updates": 13}, {"access_bytes": 16})]
        for name, override in cases:
            with self.subTest(name=name, override=override), \
                    self.assertRaises(GenerationError):
                build(name, **override)

    def test_small_new_presets_fit_small_config(self):
        for name in ("sparse_gather-small", "flag_queue-small", "random-small",
                     "read_shared-small"):
            with self.subTest(name=name):
                build(name, cfg=SMALL_CONFIG)

    def test_flag_queue_control_placement(self):
        # separate_control 0: head, tail and ring share one allocation, so the
        # first slots share a region with the control lines.
        _, together = build("flag_queue-tiny", separate_control=0)
        _, apart = build("flag_queue-tiny", separate_control=1)
        self.assertEqual(set(together["buffers"]), {"control_and_ring"})
        self.assertEqual(set(apart["buffers"]), {"control", "ring"})
        self.assertGreaterEqual(apart["buffers"]["ring"]["base"] // (4 * LINE),
                                1 + apart["buffers"]["control"]["base"] // (4 * LINE))

    def test_random_hands_off_before_sharing(self):
        # build() would raise on a missing handoff; also check sharing happens.
        _, f = build("random-tiny")
        self.assertGreater(f["record_counts"]["HANDOFF"], 0)
        self.assertEqual(f["buffers"]["pool"]["bytes"], 24 * LINE)

    def test_read_shared_counts_and_no_updates(self):
        p = preset("read_shared-tiny")
        elements = p["data_bytes"] // p["access_bytes"]
        _, f = build("read_shared-tiny")
        self.assertEqual(f["record_counts"]["READ"], 2 * p["passes"] * elements)
        # Only pass 2 updates: 2 lines, one handoff each.
        self.assertEqual(f["record_counts"]["HANDOFF"], 1 + p["updates"])
        _, f = build("read_shared-tiny", update_every=0, updates=0)
        self.assertEqual(f["record_counts"]["HANDOFF"], 1)
        self.assertEqual(f["record_counts"]["WRITE"], elements)

    def test_bulk_rejects_bad_parameters(self):
        for override in ({"private_bytes": 96}, {"interleave_lines": 3}, {"shared_every": 0},
                         {"chunk_ops": 0}, {"shared_lines": 0}, {"access_bytes": 0},
                         {"access_bytes": 3}):
            with self.subTest(override=override), self.assertRaises(GenerationError):
                build("bulk_shared-tiny", **override)


class StatisticsTest(unittest.TestCase):
    def hand_counted_builder(self):
        # 64-byte lines. CPU: lines 0x000, 0x040, 0x100. Accelerator: 0x080, 0x100,
        # 0x400 (0x108 repeats line 0x100). The HANDOFF covering 0x300 touches nothing.
        b = builder()
        b.write(0, 0x000, 8)
        b.write(0, 0x040, 8)
        b.write(0, 0x100, 8)
        b.write(1, 0x080, 8)
        b.handoff(0, 1, 0x100, 64)
        b.read(1, 0x100, 8)
        b.read(1, 0x108, 8)
        b.rmw(1, 0x400, 8)
        b.handoff(0, 1, 0x300, 64)
        return b

    def test_four_line_regions(self):
        # Regions of 256 B: {0x000, 0x040, 0x080} is region 0, 0x100 region 1, 0x400
        # region 4. Both agents use regions 0 and 1; only region 1 shares a line.
        self.assertEqual(self.hand_counted_builder().statistics(4), {
            "region_lines": 4, "lines_touched": 5, "lines_touched_by_agent": [3, 3],
            "lines_touched_by_both": 1, "regions_touched": 3, "regions_touched_by_both": 2,
            "regions_touched_by_both_without_shared_line": 1,
            "mean_lines_per_region": 5 / 3, "max_lines_per_region": 3})

    def test_one_line_regions(self):
        # A region is one line, so regions follow lines and no region is falsely shared.
        s = self.hand_counted_builder().statistics(1)
        self.assertEqual((s["regions_touched"], s["regions_touched_by_both"],
                          s["regions_touched_by_both_without_shared_line"],
                          s["mean_lines_per_region"], s["max_lines_per_region"]),
                         (5, 1, 0, 1.0, 1))

    def test_empty_trace(self):
        s = builder().statistics(4)
        self.assertEqual((s["lines_touched"], s["regions_touched"], s["mean_lines_per_region"],
                          s["max_lines_per_region"]), (0, 0, 0.0, 0))

    def test_manifest_has_statistics_that_follow_region_lines(self):
        data, f = build("bulk_shared-tiny")
        self.assertEqual(f["trace_statistics"]["region_lines"], 4)
        _, wide = generate.build(preset("bulk_shared-tiny"), config(TINY_CONFIG) | {"region_lines": 8},
                                 0, "bulk_shared-tiny")
        self.assertEqual(wide["trace_statistics"]["region_lines"], 8)
        self.assertEqual(wide["trace_statistics"]["lines_touched"], f["trace_statistics"]["lines_touched"])
        self.assertNotEqual(wide["trace_statistics"]["regions_touched"],
                            f["trace_statistics"]["regions_touched"])
        for bad in (0, 3, True, "4"):
            with self.subTest(region_lines=bad), self.assertRaises(GenerationError):
                generate.build(preset("bulk_shared-tiny"), config(TINY_CONFIG) | {"region_lines": bad},
                               0, "x")

    def test_comparison_variant_presets(self):
        _, interleaved = build("bulk_shared-small", cfg=SMALL_CONFIG)
        _, contiguous = build("bulk_shared-small-interleave0", cfg=SMALL_CONFIG)
        self.assertLess(contiguous["trace_statistics"]["regions_touched_by_both_without_shared_line"],
                        interleaved["trace_statistics"]["regions_touched_by_both_without_shared_line"])
        _, separate = build("flag_queue-small-separate", cfg=SMALL_CONFIG)
        self.assertEqual(set(separate["buffers"]), {"control", "ring"})


class PatternTest(TempDir):
    def test_determinism_and_seed_effects(self):
        for name in TINY:
            with self.subTest(name=name):
                a, _ = build(name, seed=1)
                self.assertEqual(a, build(name, seed=1)[0])
                b, _ = build(name, seed=2)
                addrs = lambda d: [r.split()[1:5] for r in body(d)]
                self.assertNotEqual(body(a), body(b))
                if name.split("-")[0] in SEED_CHOSEN_ADDRESSES:
                    self.assertNotEqual(addrs(a), addrs(b))
                else:
                    self.assertEqual(addrs(a), addrs(b))

    def test_expected_tiny_traces(self):
        for name, digest in EXPECTED_TRACE_HASHES.items():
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
        # read 4) then 7 hits. Both entries remain live, with no replacements;
        # HANDOFF is a no-op in line mode.
        data, _ = build("handoff-tiny", iterations=1, buffers=1, in_bytes=64, out_bytes=64)
        c = replay(self, TINY_CONFIG, data)
        self.assertEqual(c, {
            "read_ops": 16, "write_ops": 16, "handoff_ops": 2, "cache_read_hits": 14,
            "cache_write_hits": 14, "cache_data_misses": 4, "cache_permission_misses": 0,
            "directory_demand_lookups": 4, "directory_release_lookups": 0,
            "memory_line_reads": 4, "memory_line_writes": 2, "downgraded_lines": 2,
            "invalidated_lines": {"coherence": 0, "cache_replacement": 0,
                                  "directory_replacement": 0, "split_replacement": 0},
            "dirty_writeback_lines": {"coherence": 2, "cache_replacement": 0,
                                      "directory_replacement": 0, "split_replacement": 0},
            "false_invalidated_lines": 0, "collateral_downgraded_lines": 0,
            "line_directory_evictions": 0, "region_directory_evictions": 0,
            "peak_line_entries_live": 2, "peak_region_entries_live": 0,
            "split_line_allocations": 0, "split_owner_transfers": 0,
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
                         ("handoff", 7, True, 3))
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


REAL_PATTERNS = ("spmv", "bfs")
# Update together with the pattern's VERSION when output intentionally changes.
EXPECTED_REAL_TRACE_HASHES = {
    "spmv-tiny": "4c303e0585fa96c91c4a9449d4139608835dc10fec22b76919633df5f67d8205",
    "bfs-tiny": "e51d03c244c7da99405f1c3499104b0dd655a267a8226975bd97e3c15c989e8d",
}
DATA_PRESENT = all((realdata.DATA_DIR / d["file"]).exists() for d in realdata.DATASETS.values())
NEEDS_DATA = unittest.skipUnless(DATA_PRESENT, "input data not downloaded; run `make workload-fetch`")

MATRIX_MARKET = "%%MatrixMarket matrix coordinate real general\n% comment\n3 3 4\n"


def bits(x):
    return spmv.real_to_bits(x)


def rows_of(data):
    """(op, address, size, value) of each READ or WRITE record (HANDOFFs left out)."""
    return [(op, int(addr, 16), int(size), int(value, 16))
            for _, _, op, addr, size, value, _ in (r.split() for r in body(data)) if op != "HANDOFF"]


def parsed(b):
    """The same for a builder's records, with HANDOFFs left out."""
    return rows_of(b.render([]))


class RealDataParserTest(TempDir):
    def test_matrix_market_and_leading_block(self):
        rows, cols, entries = realdata.parse_matrix_market(
            MATRIX_MARKET + "3 1 -1.0\n1 3 1.5\n1 1 2.0\n2 2 1e0\n")
        self.assertEqual((rows, cols), (3, 3))
        self.assertEqual(realdata.leading_block_csr(rows, cols, entries, 3),
                         ([0, 2, 3, 4], [0, 2, 1, 0], [2.0, 1.5, 1.0, -1.0]))
        self.assertEqual(realdata.leading_block_csr(rows, cols, entries, 2),
                         ([0, 1, 2], [0, 1], [2.0, 1.0]))
        for size in (0, 4):
            with self.assertRaises(GenerationError):
                realdata.leading_block_csr(rows, cols, entries, size)

    def test_matrix_market_rejects_bad_files(self):
        head = MATRIX_MARKET
        for text in ["", "%%MatrixMarket matrix coordinate pattern general\n3 3 0\n",
                     "%%MatrixMarket matrix coordinate real symmetric\n3 3 0\n",
                     head + "1 1 1.0\n1 1 2.0\n1 2 1.0\n1 3 1.0\n",    # duplicate
                     head + "1 1 1.0\n",                                 # count mismatch
                     head + "1 1 1.0\n1 2 1.0\n1 3 1.0\n4 1 1.0\n",      # row out of range
                     head + "0 1 1.0\n1 2 1.0\n1 3 1.0\n2 1 1.0\n",      # not 1-based
                     head + "1 1 nan\n1 2 1.0\n1 3 1.0\n2 1 1.0\n",
                     head + "1 1 1.0 junk\n1 2 1.0\n1 3 1.0\n2 1 1.0\n",
                     head.replace("3 3 4", "3 3") + "1 1 1.0\n"]:
            with self.subTest(text=text), self.assertRaises(GenerationError):
                realdata.parse_matrix_market(text)

    def test_edge_list_and_bfs_prefix(self):
        # Original ids 10..14: edges 10-11, 10-12, 11-13, a self-loop, a repeat, and an
        # edge listed in both directions; vertex 14 is isolated from the rest.
        edges = realdata.parse_edge_list(
            "# comment\n10\t11\n11\t10\n10\t12\n11\t13\n12\t12\n10\t11\n14\t14\n")
        ids, adjacency = realdata.undirected_adjacency(edges)
        self.assertEqual(ids, [10, 11, 12, 13, 14])
        self.assertEqual(adjacency, [[1, 2], [0, 3], [0], [1], []])
        # Highest degree (tie: lowest id) is vertex 0; BFS order 0, 1, 2, 3.
        self.assertEqual(realdata.bfs_prefix_csr(adjacency, 4),
                         ([0, 2, 4, 5, 6], [1, 2, 0, 3, 0, 1], [0, 1, 2, 3]))
        # A prefix of 3 keeps only edges inside it.
        self.assertEqual(realdata.bfs_prefix_csr(adjacency, 3)[:2], ([0, 2, 3, 4], [1, 2, 0, 0]))
        for size in (0, 6, 5):  # 5: the component has only 4 vertices
            with self.assertRaises(GenerationError):
                realdata.bfs_prefix_csr(adjacency, size)

    def test_edge_list_rejects_bad_lines(self):
        for text in ["1 2\n", "1\t2\t3\n", "a\tb\n", "-1\t2\n", "1\t2 # c\n", "1234567890\t1\n"]:
            with self.subTest(text=text), self.assertRaises(GenerationError):
                realdata.parse_edge_list(text)

    def test_missing_and_modified_input_files_fail_clearly(self):
        with self.assertRaisesRegex(GenerationError, "make workload-fetch"):
            realdata.read_text("west0479", self.temp)
        (self.temp / realdata.DATASETS["west0479"]["file"]).write_bytes(b"not the pinned file")
        with self.assertRaisesRegex(GenerationError, "not the pinned"):
            realdata.read_text("west0479", self.temp)


class SpmvTest(unittest.TestCase):
    A = ([0, 2, 2, 4], [0, 2, 0, 1], [2.0, 1.5, -1.0, 4.0])  # row 1 is empty

    def run_kernel(self, x0, iterations):
        b = builder()
        layout = Layout(MEMORY, 4096)
        spmv.run(b, layout, self.A, x0, iterations)
        return b, layout.buffers

    def test_hand_checked_one_iteration(self):
        b, buffers = self.run_kernel([1.0, 2.0, 4.0], 1)
        # CPU writes 4 row_ptr + 4 col_idx + 4 values + 3 x; the accelerator reads 4 row_ptr
        # and 3 reads for each of 4 nonzeros, writes 3 y; the CPU reads 3 y. Handoffs: 4 + y.
        self.assertEqual(b.counts, {"READ": 4 + 12 + 3, "WRITE": 15 + 3, "HANDOFF": 5})
        y = buffers["y"]["base"]
        # y = [2*1 + 1.5*4, 0 (empty row), -1*1 + 4*2]
        self.assertEqual(parsed(b)[-3:], [("READ", y + 8 * i, 8, bits(v))
                                          for i, v in enumerate([8.0, 0.0, 7.0])])

    def test_two_iterations_normalize_y_into_next_x(self):
        b, buffers = self.run_kernel([1.0, 2.0, 4.0], 2)
        x, y = buffers["x"]["base"], buffers["y"]["base"]
        x_writes = [(op, a, s, v) for op, a, s, v in parsed(b)
                    if op == "WRITE" and x <= a < x + 24]
        self.assertEqual(x_writes[3:], [("WRITE", x + 8 * i, 8, bits(v))  # y / 8.0
                                        for i, v in enumerate([1.0, 0.0, 0.875])])
        # Second y = [2*1 + 1.5*0.875, 0, -1*1 + 4*0]
        self.assertEqual(parsed(b)[-3:], [("READ", y + 8 * i, 8, bits(v))
                                          for i, v in enumerate([3.3125, 0.0, -1.0])])
        # The matrix is handed over once; x and y each iteration.
        self.assertEqual(b.counts["HANDOFF"], 4 + 1 + 1 + 1)

    def test_rejects_bad_inputs(self):
        with self.assertRaises(GenerationError):
            spmv.run(builder(), Layout(MEMORY, 4096), ([0, 0], [], []), [1.0], 1)
        with self.assertRaises(GenerationError):  # y is all zeros, cannot normalize
            spmv.run(builder(), Layout(MEMORY, 4096), ([0, 1], [0], [0.0]), [1.0], 2)
        with self.assertRaises(GenerationError):  # float64 overflow
            spmv.run(builder(), Layout(MEMORY, 4096), ([0, 1], [0], [1e308]), [1e308], 1)


class BfsTest(unittest.TestCase):
    # Edges 0-1, 0-2, 1-3: levels 0, 1, 1, 2.
    G = ([0, 2, 4, 5, 6], [1, 2, 0, 3, 0, 1])

    def test_hand_checked_levels_and_queues(self):
        b = builder()
        layout = Layout(MEMORY, 4096)
        self.assertEqual(bfs.run(b, layout, self.G), [0, 1, 1, 2])
        base = {name: layout.buffers[name]["base"] for name in layout.buffers}
        writes = [(a, v) for op, a, _, v in parsed(b) if op == "WRITE"]
        # Queue counts: each level finds 2, 1, then 0 vertices; the CPU seeds 1 and then
        # copies 2 and 1 into the frontier.
        self.assertEqual([v for a, v in writes if a == base["discovered"]], [2, 1, 0])
        self.assertEqual([v for a, v in writes if a == base["frontier"]], [1, 2, 1])
        # Levels are depth + 1: vertex 0 seeded by the CPU, then 1, 2 at depth 1 and 3 at depth 2.
        level = base["level"]
        self.assertEqual([(a - level, v) for a, v in writes if level <= a < level + 16],
                         [(0, 1), (4, 2), (8, 2), (12, 3)])
        # Handoffs: 4 setup, 3 discovered, 2 frontier, 1 level.
        self.assertEqual(b.counts["HANDOFF"], 4 + 3 + 2 + 1)
        # Reads: 3 levels x (1 count) + 4 frontier entries + 8 row_ptr + 6 col_idx + 6 levels
        # on the accelerator; 3 discovered counts + 3 entries + 4 levels on the CPU.
        self.assertEqual(b.counts["READ"], 3 + 4 + 8 + 6 + 6 + 3 + 3 + 4)

    def test_rejects_bad_inputs(self):
        with self.assertRaises(GenerationError):
            bfs.run(builder(), Layout(MEMORY, 4096), ([0, 0], []))


class RealPresetTest(TempDir):
    @NEEDS_DATA
    def test_tiny_traces_are_pinned_and_labeled_synthetic(self):
        for name, digest in EXPECTED_REAL_TRACE_HASHES.items():
            with self.subTest(name=name):
                data, fields = build(name)
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)
                self.assertIs(fields["synthetic"], True)
                dataset = fields["input_data"]
                self.assertEqual(dataset["sha256"], realdata.DATASETS[dataset["dataset"]]["sha256"])
                self.assertIn("selection", dataset)
                self.assertEqual(fields["generator_version"],
                                 generate.PATTERNS[fields["pattern"]].VERSION)

    @NEEDS_DATA
    def test_seed_changes_only_the_starting_vector(self):
        a, b_ = build("spmv-tiny", seed=1)[0], build("spmv-tiny", seed=2)[0]
        self.assertNotEqual(body(a), body(b_))
        self.assertEqual([r.split()[1:5] for r in body(a)], [r.split()[1:5] for r in body(b_)])
        # BFS has no seeded choice: every value is computed from the graph.
        self.assertEqual(body(build("bfs-tiny", seed=1)[0]), body(build("bfs-tiny", seed=2)[0]))

    @NEEDS_DATA
    def test_spmv_matches_a_direct_product_and_bfs_matches_a_queue_search(self):
        csr, _ = realdata.load_matrix("west0479", 48)
        row_ptr, col_idx, values = csr
        data, _ = build("spmv-tiny", iterations=1)
        stream = rng_stream(0, spmv.CHOICE_STREAM)
        x0 = [1.0 + stream.randrange(1 << 20) / (1 << 20) for _ in range(48)]
        y = []
        for i in range(48):
            total = 0.0
            for e in range(row_ptr[i], row_ptr[i + 1]):
                total += values[e] * x0[col_idx[e]]
            y.append(total)
        self.assertEqual([v for _, _, _, v in rows_of(data)[-48:]], [bits(v) for v in y])

        (g_ptr, g_col), _ = realdata.load_graph("ca-GrQc", 96)
        reference, queue = [-1] * 96, [0]
        reference[0] = 0
        for v in queue:
            for u in g_col[g_ptr[v]:g_ptr[v + 1]]:
                if reference[u] < 0:
                    reference[u] = reference[v] + 1
                    queue.append(u)
        levels = [v - 1 for _, _, _, v in rows_of(build("bfs-tiny")[0])[-96:]]
        self.assertEqual(levels, reference)

    @NEEDS_DATA
    def test_bad_sizes_are_rejected(self):
        for name, override in [("spmv-tiny", {"rows": 0}), ("spmv-tiny", {"rows": 480}),
                               ("spmv-tiny", {"iterations": 0}), ("bfs-tiny", {"vertices": 1}),
                               ("bfs-tiny", {"vertices": 6000})]:
            with self.subTest(name=name, override=override), self.assertRaises(GenerationError):
                build(name, **override)

    @NEEDS_DATA
    def test_small_presets_fit_small_config(self):
        for name in ("spmv-small", "bfs-small"):
            with self.subTest(name=name):
                build(name, cfg=SMALL_CONFIG)

    @NEEDS_DATA
    def test_tiny_presets_replay_in_line_mode(self):
        for name in ("spmv-tiny", "bfs-tiny"):
            with self.subTest(name=name):
                data, f = build(name)
                c = replay(self, TINY_CONFIG, data)
                self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                                 (f["record_counts"]["READ"], f["record_counts"]["WRITE"],
                                  f["record_counts"]["HANDOFF"]))


if __name__ == "__main__":
    unittest.main(verbosity=2)
