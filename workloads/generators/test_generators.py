#!/usr/bin/env python3
"""Tests for the synthetic trace generators (run by `make workload-test`).

Generated traces are validated by replaying them through model_runner
(DGC_MODEL_RUNNER), never by a Python trace reader. Only the tiny presets are
replayed: the model's per-record full-memory scoreboard makes the small ones
take minutes. Small presets are generated and count-checked.
"""

import gzip
import hashlib
import io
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
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import yaml  # noqa: E402

import bfs  # noqa: E402
import dlrm_indices  # noqa: E402
import generate  # noqa: E402
import realdata  # noqa: E402
import spmv  # noqa: E402
from dgtrace import (ROLES, GenerationError, Layout, TraceBuilder, block_owner,  # noqa: E402
                     block_range, rng_stream)

ROOT = HERE.parents[1]
RUNNER = ROOT / os.environ.get("DGC_MODEL_RUNNER", "build/model/model_runner")
TINY_CONFIG = ROOT / "configs/default.yml"
SOFTWARE_CONFIG = ROOT / "configs/software/software-default.yml"  # default.yml in software mode
SMALL_CONFIG = ROOT / "configs/workloads/workloads-small.yml"
PRESETS = HERE / "presets"
LINE = 64
MEMORY = 65536
PATTERNS = ("handoff", "bulk_shared", "gemm", "llm_decode", "sparse_gather", "flag_queue",
            "random", "read_shared")
# Patterns sized against directory reach and coherence: their headline presets fill
# part of each cache instead of overflowing it (REACH_HEADLINE).
REACH_PATTERNS = ("partitioned_reuse", "llm_serve_paged", "agentic_colocate", "taskq_steal",
                  "embed_zipf")
# phase_reclaim, and adversarial's three targets (presets adversarial-<target>-<size>).
TARGETS = ("region_false_sharing", "split_storm", "sparse_regions")
PHASE_ADVERSARIAL = ("phase_reclaim",) + tuple(f"adversarial-{t}" for t in TARGETS)
# nic_ring has tiny and headline presets but no small one.
NIC_RING_TINY = ["nic_ring-tiny", "nic_ring-inline-tiny"]
# copy_offload likewise; its tiny presets differ in read_result only.
COPY_OFFLOAD_TINY = ["copy_offload-tiny", "copy_offload-noread-tiny"]
# The Chai patterns with their own generators (BFS by frontier size is a bfs knob).
CHAI_TINY = ["histogram_merge-tiny", "inplace_pad-tiny"]
TINY = ([f"{p}-tiny" for p in PATTERNS + REACH_PATTERNS + PHASE_ADVERSARIAL] + NIC_RING_TINY
        + COPY_OFFLOAD_TINY + CHAI_TINY)
SMALL = [f"{p}-small" for p in PATTERNS + REACH_PATTERNS + PHASE_ADVERSARIAL]
# histogram_merge's bins come from the seeded pixel values.
SEED_CHOSEN_ADDRESSES = (("bulk_shared", "sparse_gather", "random", "read_shared") + REACH_PATTERNS
                         + ("phase_reclaim", "adversarial", "histogram_merge"))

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
    "partitioned_reuse-tiny": "5bb26d9b1d0a9ad5234150c1e10509903346426f10087f68d3a857103bb29ecc",
    "llm_serve_paged-tiny": "121699f8a11fdf0d6862a41d92995fd76e766dbbe7031011981a3124a7adb1c2",
    "agentic_colocate-tiny": "87c58c8b48bbe3659d32aa7ab0c9fc3a74c341e988f4952f30b1dc0c69f5c4cc",
    "taskq_steal-tiny": "8454be0d04421f7dfa5eebced6871317fd47b18adc8ce294cd85afcc1154b649",
    "embed_zipf-tiny": "fa736ca645e2a3fe278e0e7efcdc5b2a2eff79e8cfe8befaf7461d3aaedba7cd",
    "phase_reclaim-tiny": "b3cd760a7cef079718eda35023009e4f4d3632c05caec83f631dfd57bac7a8f0",
    "adversarial-region_false_sharing-tiny": "8cd4d03d0070bf343ed14f4bf2ac6ed9e7b2e11c1ef3413a9d1a9eef9deaa29c",
    "adversarial-split_storm-tiny": "d826a4e2ccf2950da5e52f63963e5e35781e58d4278dc3386e2d2a895cfd2122",
    "adversarial-sparse_regions-tiny": "9c4450015b5f93612c89ed3d58ec16d5fe60be06ef42dde45393b98c711d9113",
    "nic_ring-tiny": "e4b3f746b7c61df9000f629e69515548b1217cb2886da86a49838c68a2fe9c20",
    "nic_ring-inline-tiny": "dfdc7a2ff0005712f342b197c80b130d873da2793b8e6b0add1ace888d73b9d2",
    "copy_offload-tiny": "a315d8d958863fd83297ccb4794229fdc430785e06439c5f2459fd2400648e9e",
    "copy_offload-noread-tiny": "1b8911042f34a2a3f6edc7cd28231c301f796aa045a743aa50b264d6a6b6cb72",
    "histogram_merge-tiny": "b92c3167a6bf731df2f6d27067059e76262a4b88ea2d193fd7769d238e85798a",
    "inplace_pad-tiny": "d4b38cc89e79b8f55b8e20015128ef0a8ee839abb70c63ebae1efa86b7ebd24c",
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

    def test_packed_shift(self):
        # The first buffer takes the seeded shift; each later one starts in the
        # next aligned block at the offset where the previous one ended, so the
        # buffers' line offsets run on without a gap and no two share a block.
        layout = Layout(MEMORY, 4096)
        self.assertEqual(layout.packed_shift(192), 192)
        a = layout.alloc("a", 6400, layout.packed_shift(192))
        self.assertEqual(a, 192)
        end_a = a + 6400
        self.assertEqual(layout.packed_shift(192), end_a % 4096)
        b = layout.alloc("b", 64, layout.packed_shift(192))
        self.assertEqual(b % 4096, end_a % 4096)
        self.assertEqual(b // 4096, (end_a - 1) // 4096 + 1)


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


class StreamingTest(unittest.TestCase):
    """A builder given `out` writes, record by record, the bytes render() returns."""

    def test_every_tiny_preset_streams_the_same_records(self):
        cfg = config(TINY_CONFIG)
        geo = generate.geometry(cfg)
        for name in TINY:
            with self.subTest(name=name):
                p = preset(name)
                module = generate.check_preset(p)
                out = io.BytesIO()
                b = TraceBuilder(geo["line_bytes"], geo["memory_bytes"], p["max_records"],
                                 rng_stream(0, generate.VALUE_STREAM), *generate.agents_of(cfg),
                                 out=out)
                module.generate(b, Layout(geo["memory_bytes"], p["buffer_align"]),
                                {k: p[k] for k in module.PARAMS}, 0)
                data, fields = build(name)
                self.assertEqual(data.split(b"DGTRACE 1\n", 1)[1], out.getvalue())
                self.assertEqual((b.next_seq, b.counts, b.records),
                                 (fields["records"], fields["record_counts"], None))

    def test_checks_still_apply(self):
        b = TraceBuilder(LINE, MEMORY, 3, random.Random(0), out=io.BytesIO())
        b.write(0, 0, 8)
        with self.assertRaisesRegex(GenerationError, "^seq 1: .*without a covering HANDOFF"):
            b.read(1, 0, 8)
        b.handoff(0, 1, 0, 64)
        b.read(1, 0, 8)
        with self.assertRaisesRegex(GenerationError, "exceeds max_records 3"):
            b.read(1, 8, 8)
        with self.assertRaisesRegex(GenerationError, "render"):
            b.render([])
        self.assertEqual(len(b.out.getvalue().splitlines()), 3)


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

    def test_acquire_range_hands_the_whole_range_from_each_unseen_writer(self):
        b = TraceBuilder(LINE, MEMORY, 1000, random.Random(0), 3, 1)
        b.acquire_range(2, 0x000, 256)      # nothing written yet
        b.write(0, 0x000, 8)
        b.write(1, 0x0c0, 8)
        b.acquire_range(2, 0x000, 256)      # HANDOFF 0 -> 2, then 1 -> 2, each of all 4 lines
        b.acquire_range(2, 0x000, 256)      # already seen
        b.read(2, 0x000, 8)
        b.write(2, 0x040, 8)
        b.acquire_range(0, 0x000, 256)      # 1 and 2 wrote lines 0 has not seen
        b.acquire_range(0, 0x000, 256)      # already seen
        self.assertEqual(ops(b.render([])), [
            (0, "WRITE", 0x000, 8), (1, "WRITE", 0x0c0, 8), (0, "HANDOFF", 0, 256, 2),
            (1, "HANDOFF", 0, 256, 2), (2, "READ", 0x000, 8), (2, "WRITE", 0x040, 8),
            (1, "HANDOFF", 0, 256, 0), (2, "HANDOFF", 0, 256, 0)])

    def test_alloc_shift_moves_the_base_past_the_boundary(self):
        layout = Layout(MEMORY, 4096)
        self.assertEqual(layout.alloc("a", 64, shift=128), 128)
        self.assertEqual(layout.alloc("b", 64), 4096)
        self.assertEqual(layout.buffers["a"], {"base": 128, "bytes": 64})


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

    def test_reach_patterns_reject_bad_parameters(self):
        cases = [("partitioned_reuse-tiny", o) for o in (
            {"cpu_shard_bytes": 100}, {"accel_shard_bytes": 0}, {"passes": 0}, {"chunk_lines": 0}, {"shared_lines": 0},
            {"shared_updates": 3}, {"shared_with_shards": 2}, {"structure_handoffs": 2},
            {"access_bytes": 3})]
        cases += [("llm_serve_paged-tiny", o) for o in (
            {"block_lines": 0}, {"pool_blocks": 5}, {"min_tokens": 1}, {"max_tokens": 2},
            {"cpu_percent": 101}, {"weight_lines_per_step": 9}, {"structure_handoffs": 2})]
        cases += [("agentic_colocate-tiny", o) for o in (
            {"requests": 0}, {"tool_every": 0}, {"result_lines": 3},
            {"scan_lines_per_step": 9}, {"structure_handoffs": 2})]
        cases += [("taskq_steal-tiny", o) for o in (
            {"slots": 0}, {"max_payload_lines": 0}, {"accel_claim_percent": 101},
            {"separate_control": 2}, {"structure_handoffs": 2})]
        cases += [("embed_zipf-tiny", o) for o in (
            {"table_lines": 0}, {"gathers_per_step": 0}, {"out_bytes": 32},
            {"structure_handoffs": 2})]
        common = ({"region_lines": 3}, {"region_lines": 1}, {"region_lines": 128},
                  {"cpu_regions": 0}, {"accel_regions": 0}, {"passes": 0},
                  {"structure_handoffs": 2}, {"access_bytes": 3})
        cases += [("phase_reclaim-tiny", o) for o in common + (
            {"phases": 0}, {"split_lines": 0}, {"split_lines": 4})]
        cases += [("adversarial-split_storm-tiny", o) for o in common + ({"target": 3},)]
        for name, override in cases:
            with self.subTest(name=name, override=override), \
                    self.assertRaises(GenerationError):
                build(name, **override)

    def test_handoff_scope_changes_only_handoffs(self):
        # Hardware modes ignore HANDOFF, so both scopes must give them the same accesses;
        # the structure scope covers at least as many bytes.
        scoped = REACH_PATTERNS + PHASE_ADVERSARIAL
        for name in [f"{p}-tiny" for p in scoped] + [f"{p}-small" for p in scoped]:
            cfg = SMALL_CONFIG if name.endswith("-small") else TINY_CONFIG
            with self.subTest(name=name):
                exact, _ = build(name, seed=3, cfg=cfg, structure_handoffs=0)
                whole, _ = build(name, seed=3, cfg=cfg, structure_handoffs=1)
                self.assertEqual([r.split()[1:] for r in body(exact) if "HANDOFF" not in r],
                                 [r.split()[1:] for r in body(whole) if "HANDOFF" not in r])
                covered = [sum(r[3] for r in ops(d) if r[1] == "HANDOFF") for d in (exact, whole)]
                self.assertLessEqual(covered[0], covered[1])

    def test_small_new_presets_fit_small_config(self):
        for name in ("sparse_gather-small", "flag_queue-small", "random-small",
                     "read_shared-small", "partitioned_reuse-small-mixed",
                     *(f"{p}-small" for p in REACH_PATTERNS + PHASE_ADVERSARIAL)):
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

    def test_tiny_presets_replay_in_software_mode(self):
        # The two handoff rules give every trace the HANDOFFs software caches
        # need, so a stale copy would fail the model's read check.
        for name in TINY:
            with self.subTest(name=name):
                data, f = build(name)
                c = replay(self, SOFTWARE_CONFIG, data)
                self.assertEqual(c["handoff_ops"], f["record_counts"]["HANDOFF"])
                self.assertEqual(c["directory_demand_lookups"], 0)

    def test_both_handoff_scopes_replay_in_software_mode_at_several_seeds(self):
        # Seeds change the structure of these traces, so check several, in both scopes.
        for name in (f"{p}-tiny" for p in REACH_PATTERNS + PHASE_ADVERSARIAL):
            for seed in (1, 2, 3):
                for scope in (0, 1):
                    with self.subTest(name=name, seed=seed, scope=scope):
                        data, f = build(name, seed=seed, structure_handoffs=scope)
                        c = replay(self, SOFTWARE_CONFIG, data)
                        self.assertEqual(c["handoff_ops"], f["record_counts"]["HANDOFF"])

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
        expected = {
            "read_ops": 16, "write_ops": 16, "handoff_ops": 2, "cache_read_hits": 14,
            "cache_write_hits": 14, "cache_data_misses": 4, "cache_permission_misses": 0,
            "directory_demand_lookups": 4, "directory_release_lookups": 0,
            "memory_line_reads": 4, "memory_line_writes": 2, "downgraded_lines": 2,
            "invalidated_lines": {"coherence": 0, "cache_replacement": 0,
                                  "directory_replacement": 0, "split_replacement": 0,
                                  "software": 0},
            "dirty_writeback_lines": {"coherence": 2, "cache_replacement": 0,
                                      "directory_replacement": 0, "split_replacement": 0,
                                      "software": 0},
            "false_invalidated_lines": 0, "collateral_downgraded_lines": 0,
            "line_directory_evictions": 0, "region_directory_evictions": 0,
            "peak_line_entries_live": 2, "peak_region_entries_live": 0,
            "split_line_allocations": 0, "split_owner_transfers": 0,
        }
        # Result format v4 adds counters; the hand-counted v3 ones must not change.
        self.assertEqual({name: c[name] for name in expected}, expected)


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
    "bfs-frontier-tiny": "13ad8bf5a66258a2b1dd14de200fc8b986d1c59c94cbb9ee08332d6451965038",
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
        for name in ("spmv-tiny", "bfs-tiny", "bfs-frontier-tiny"):
            with self.subTest(name=name):
                data, f = build(name)
                c = replay(self, TINY_CONFIG, data)
                self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                                 (f["record_counts"]["READ"], f["record_counts"]["WRITE"],
                                  f["record_counts"]["HANDOFF"]))


# Trace hashes of two-agent presets that the tiny-preset hashes above do not
# cover (seed 0, configs/workloads/workloads-small.yml). They must not change when
# patterns gain agents.
EXPECTED_SMALL_TRACE_HASHES = {
    "bulk_shared-small-interleave0": "f6f5504ed0ec146d2bf37193deb1119362a7ee0c81503bdf9c42c38016330b6f",
    "bulk_shared-small": "f5d3838d770b54f24a384b2b1ad967c05e3a11871372b03eb348e9a07012b965",
    "flag_queue-small-separate": "ffacafde01d1bc9db3e0441cda9ce8ded92c9a6f00b4ec1ccb3f47a2c7b2390a",
    "flag_queue-small": "ec0a532065d016b51397e6bc7b8e0a8539eb06f1c5bc3c5d7ab75d30fde16584",
    "gemm-small": "269b48d5b5cca5afae725cb798b9619efa3e80fc770c10458acc2f55db3ac21f",
    "handoff-small": "966539d860a18c13365565cce6898fce47acd308a567eeb8a839d8e60176ab3c",
    "llm_decode-small": "2f3739db11972dbd6c05d6aaebf9da98a1e19f4d2c69517539d3b72c6224946f",
    "random-small": "8059bc7385ac2669624144042c05cc5b68e18d18ceedaa16606770c9cacb8c40",
    "read_shared-small": "38978d88b7a3e5c0fbfa022ec3d13e1f2072ddd045f57a5c1dbe4175cc740c92",
    "sparse_gather-small": "18de9432d7fc0743fae9906e75b881a4da2fba18563321b060082f55be04b616",
    "partitioned_reuse-small": "4f107f965dddf964a24ecc4af5716589d765599c03024d3589642874ac420cff",
    "partitioned_reuse-small-mixed": "1037332f6229db27ea592128aa893c7d81a30847d5854892c554602025baae0a",
    "llm_serve_paged-small": "c28d72ad8a9681b7975641b3805877937f45725303c8120e169d1f1ae5809e0e",
    "agentic_colocate-small": "1d29aa6ed8929f498b2b143fc7171944a43000371ca0c8bdcbe8cf4e1c852075",
    "taskq_steal-small": "9ba17ac2dbd0f41ca5845867104f6c78aabd6ace90b54abd99cc66c137a766bc",
    "embed_zipf-small": "bdcfe0735d50669dedc36d3ce8115385284a00a4ba0b3a64ab316c3c393b7027",
    "phase_reclaim-small": "ac447106051853f45aff2993697c3e836d28e253e70353630c83b238852528cf",
    "adversarial-region_false_sharing-small": "285ced9be78ad295225ab809a7236de81a3b3760f0b6c793b66d3f31cb29f8ff",
    "adversarial-split_storm-small": "6191cf993f134a88499e5681b5ee1bc95ac994a70a0e3e6aed09716718c9a9e6",
    "adversarial-sparse_regions-small": "73c9f23b28c3a801d09773a765c548aad1ea9feb761ce929353c11a92feee70c",
}
EXPECTED_REAL_SMALL_TRACE_HASHES = {
    "bfs-small": "504244e1181733da7602062f2170bd6e4dbd2abe4f9c5adf792e5edb1f2f0f18",
    "spmv-small": "79da2642688b0dfeff94bea8b2059a42656dc8882223e53675c2a33cb1ce2bc0",
}
# Four agents (CPUs 0 and 1, accelerators 2 and 3) with 64 KiB of memory, like the
# tiny presets' configuration; the tests change its agent count and role split.
FOUR_AGENT_CONFIG = ROOT / "configs/line/line-sets-a4.yml"
HEADLINE_CONFIG = ROOT / "configs/workloads/workloads-headline.yml"
HEADLINE = [f"{p}-headline" for p in PATTERNS]
REACH_HEADLINE = [f"{p}-headline" for p in REACH_PATTERNS]


def agents_config(agents, cpus, base=FOUR_AGENT_CONFIG):
    return config(base) | {"agent_count": agents, "cpu_agents": cpus}


def build_agents(name, agents, cpus, seed=0, **override):
    return generate.build(preset(name) | override, agents_config(agents, cpus), seed, name)


def agent_builder(agents, cpus):
    return TraceBuilder(LINE, MEMORY, 1000, random.Random(0), agents, cpus)


def accesses(data):
    """(agent, op, address, size) of each READ or WRITE record."""
    return [r for r in ops(data) if r[1] != "HANDOFF"]


def agents_of(data):
    return [r[0] for r in accesses(data)]


class AgentToolsTest(unittest.TestCase):
    def test_partition_gives_whole_lines_with_longer_slices_first(self):
        b = agent_builder(2, 1)
        # 10 lines over 4 parts: 3, 3, 2, 2.
        self.assertEqual(b.partition(0x1000, 10 * LINE, 4),
                         [(0x1000, 3 * LINE), (0x1000 + 3 * LINE, 3 * LINE),
                          (0x1000 + 6 * LINE, 2 * LINE), (0x1000 + 8 * LINE, 2 * LINE)])
        # 2 lines over 4 parts: the last two are empty.
        self.assertEqual(b.partition(0, 2 * LINE, 4),
                         [(0, LINE), (LINE, LINE), (2 * LINE, 0), (2 * LINE, 0)])
        self.assertEqual(b.partition(0x40, 5 * LINE, 1), [(0x40, 5 * LINE)])

    def test_block_owner_and_block_range_agree(self):
        # Element i of 10 goes to agent i * 4 // 10.
        self.assertEqual([block_owner(i, 10, 4) for i in range(10)],
                         [0, 0, 0, 1, 1, 2, 2, 2, 3, 3])
        self.assertEqual([list(block_range(part, 10, 4)) for part in range(4)],
                         [[0, 1, 2], [3, 4], [5, 6, 7], [8, 9]])
        self.assertEqual(list(block_range(1, 1, 2)), [])
        for count, parts in ((7, 3), (48, 5), (3, 4)):
            self.assertEqual([i for part in range(parts) for i in block_range(part, count, parts)],
                             list(range(count)))
            for part in range(parts):
                self.assertTrue(all(block_owner(i, count, parts) == part
                                    for i in block_range(part, count, parts)))

    def test_acquire_hands_over_only_what_is_not_already_visible(self):
        b = agent_builder(3, 1)
        b.acquire(1, 0x00)                  # nothing written yet
        b.write(0, 0x00, 8)
        b.acquire(1, 0x08)                  # same line: HANDOFF 0 -> 1
        b.acquire(1, 0x10)                  # already handed over
        b.read(1, 0x00, 8)
        b.write(1, 0x00, 8)
        b.acquire(1, 0x00)                  # its own write
        b.acquire(2, 0x20)                  # HANDOFF 1 -> 2
        b.acquire(0, 0x00)                  # HANDOFF 1 -> 0
        self.assertEqual(ops(b.render([])), [
            (0, "WRITE", 0, 8), (0, "HANDOFF", 0, 64, 1), (1, "READ", 0, 8), (1, "WRITE", 0, 8),
            (1, "HANDOFF", 0, 64, 2), (1, "HANDOFF", 0, 64, 0)])

    def test_roles_and_agent_range(self):
        b = agent_builder(5, 4)
        self.assertEqual((b.cpus, b.accels), ((0, 1, 2, 3), (4,)))
        b.write(4, 0, 8)
        with self.assertRaises(GenerationError):
            b.write(5, 0x40, 8)
        self.assertEqual(agent_builder(3, 3).accels, ())

    def test_three_agent_statistics(self):
        # 64-byte lines, regions of 4 lines (256 B). All reads, so no handoffs are needed.
        # Agent 0: 0x000, 0x040, 0x200. Agent 1: 0x040, 0x080, 0x2c0. Agent 2: 0x040, 0x400.
        b = agent_builder(3, 1)
        for agent, addrs in ((0, (0x000, 0x040, 0x200)), (1, (0x040, 0x080, 0x2C0)),
                             (2, (0x040, 0x400))):
            for addr in addrs:
                b.read(agent, addr, 8)
        # Region 0 holds 0x000, 0x040, 0x080 (all three agents; 0x040 is shared). Region 2
        # holds 0x200 and 0x2c0 (agents 0 and 1, no shared line). Region 4 holds 0x400.
        self.assertEqual(b.statistics(4), {
            "region_lines": 4, "lines_touched": 6, "lines_touched_by_agent": [3, 3, 2],
            "lines_touched_by_both": 1, "regions_touched": 3, "regions_touched_by_both": 2,
            "regions_touched_by_both_without_shared_line": 1,
            "mean_lines_per_region": 2.0, "max_lines_per_region": 3})
        self.assertEqual(b.agent_statistics(4), {
            "agent_count": 3, "cpu_agents": 1, "regions_touched_by_agent": [2, 2, 2],
            "lines_touched_by_agent_count": [5, 0, 1], "regions_touched_by_agent_count": [1, 1, 1],
            "lines_touched_by_more_than_one_agent": 1, "regions_touched_by_more_than_one_agent": 2})

    def test_two_agent_statistics_by_agent_count(self):
        # CPU: lines 0x000, 0x040, 0x100. Accelerator: 0x080, 0x100, 0x400. Regions of 4 lines:
        # region 0 has both agents, region 1 has both (0x100 is shared), region 4 only agent 1.
        b = builder()
        for addr in (0x000, 0x040, 0x100):
            b.read(0, addr, 8)
        for addr in (0x080, 0x100, 0x400):
            b.read(1, addr, 8)
        s = b.agent_statistics(4)
        self.assertEqual((s["agent_count"], s["cpu_agents"]), (2, 1))
        self.assertEqual(s["lines_touched_by_agent_count"], [4, 1])
        self.assertEqual(s["regions_touched_by_agent_count"], [1, 2])
        self.assertEqual(s["regions_touched_by_more_than_one_agent"], 2)
        self.assertEqual(b.statistics(4)["regions_touched_by_both"], 2)

    def test_bad_agent_settings_are_rejected(self):
        good = config(TINY_CONFIG)
        for bad in (good | {"agent_count": 1}, good | {"agent_count": 17},
                    good | {"agent_count": True}, good | {"cpu_agents": 0},
                    good | {"cpu_agents": 3}, good | {"cpu_agents": 1.0},
                    {k: v for k, v in good.items() if k != "agent_count"},
                    {k: v for k, v in good.items() if k != "cpu_agents"}):
            with self.subTest(bad=bad), self.assertRaises(GenerationError):
                generate.build(preset("handoff-tiny"), bad, 0, "x")

    def test_patterns_that_need_an_accelerator_say_so(self):
        for name in ("handoff-tiny", "gemm-tiny", "llm_decode-tiny", "sparse_gather-tiny",
                     "flag_queue-tiny", "nic_ring-tiny", "copy_offload-tiny", *CHAI_TINY):
            with self.subTest(name=name), self.assertRaisesRegex(GenerationError, "needs an accel"):
                build_agents(name, 3, 3)
        for name in ("bulk_shared-tiny", "read_shared-tiny", "random-tiny"):
            with self.subTest(name=name):
                build_agents(name, 3, 3)  # every agent plays the same part


class AgentPatternTest(TempDir):
    def replay_agents(self, name, agents, cpus, cfg=FOUR_AGENT_CONFIG, mode=None, **override):
        """Generate with the agent count and role split, replay (in `mode`, if given), and
        check the record counts."""
        settings = agents_config(agents, cpus, cfg) | ({"mode": mode} if mode else {})
        data, f = generate.build(preset(name) | override, settings, 0, name)
        path = self.temp / f"agents{agents}-cpus{cpus}.yml"
        path.write_text("".join(f"{k}: {v}\n" for k, v in settings.items()))
        c = replay(self, path, data)
        self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                         (f["record_counts"]["READ"], f["record_counts"]["WRITE"],
                          f["record_counts"]["HANDOFF"]))
        return data, f

    def test_every_tiny_pattern_replays_at_three_four_and_five_agents(self):
        for agents, cpus in ((4, 2), (5, 4), (3, 1)):
            for name in TINY:
                with self.subTest(name=name, agents=agents, cpus=cpus):
                    _, f = self.replay_agents(name, agents, cpus)
                    stats = f["trace_statistics"]
                    self.assertEqual(len(stats["lines_touched_by_agent"]), agents)
                    self.assertEqual(f["agents"], {"agent_count": agents, "cpu_agents": cpus})
                    if name != "llm_decode-tiny":  # its one-line KV entry has one shard
                        self.assertTrue(all(stats["lines_touched_by_agent"]), stats)
                    self.assertEqual(sum(stats["regions_touched_by_agent_count"]),
                                     stats["regions_touched"])
                    self.assertEqual(stats["regions_touched_by_more_than_one_agent"],
                                     stats["regions_touched_by_both"])

    @NEEDS_DATA
    def test_every_tiny_pattern_replays_in_software_mode_at_four_agents(self):
        for name in TINY:
            with self.subTest(name=name):
                self.replay_agents(name, 4, 2, mode="software")

    def test_real_data_patterns_replay_at_three_four_and_five_agents(self):
        for agents, cpus in ((4, 2), (5, 4), (3, 1)):
            for name in ("spmv-tiny", "bfs-tiny", "bfs-frontier-tiny"):
                with self.subTest(name=name, agents=agents, cpus=cpus):
                    self.replay_agents(name, agents, cpus)

    @NEEDS_DATA
    def test_real_data_results_do_not_depend_on_the_agent_count(self):
        # The final records read y (spmv) or the levels (bfs) back on CPU 0; the values
        # are computed from the data, so they match the two-agent trace.
        for name, count in (("spmv-tiny", 48), ("bfs-tiny", 96), ("bfs-frontier-tiny", 96)):
            with self.subTest(name=name):
                two =[v for _, _, _, v in rows_of(build(name)[0])[-count:]]
                for agents, cpus in ((4, 2), (5, 4), (3, 1)):
                    values = [v for _, _, _, v in rows_of(build_agents(name, agents, cpus)[0])[-count:]]
                    self.assertEqual(values, two)

    def test_two_agents_with_one_cpu_is_the_two_agent_trace(self):
        for name in TINY:
            with self.subTest(name=name):
                self.assertEqual(build_agents(name, 2, 1)[0], build(name)[0])

    def test_handoff_at_five_agents(self):
        # 4 CPUs, 1 accelerator, one iteration: in = 8 lines (2 per CPU), out = 2 lines.
        # CPU c writes in[c * 128, c * 128 + 128): 16 words each. The accelerator reads all 64
        # input words and writes 16 output words, which every CPU reads.
        # WRITE = 64 + 16, READ = 64 + 4 * 16, HANDOFF = 4 (CPU to accelerator) + 4 (back).
        data, f = self.replay_agents("handoff-tiny", 5, 4, in_bytes=512, out_bytes=128,
                                     iterations=1, buffers=1)
        self.assertEqual(f["record_counts"], {"READ": 128, "WRITE": 80, "HANDOFF": 8})
        inp = f["buffers"]["in0"]["base"]
        writes = [(a, addr) for a, op, addr, _ in accesses(data) if op == "WRITE" and addr < inp + 512]
        self.assertEqual([a for a, _ in writes], [0] * 16 + [1] * 16 + [2] * 16 + [3] * 16)
        self.assertEqual([addr for _, addr in writes], list(range(inp, inp + 512, 8)))
        self.assertEqual(set(f["buffers"]), {"in0", "out0"})

    def test_handoff_with_two_accelerators_gives_each_its_output(self):
        # 1 CPU, 2 accelerators: the CPU writes in (64 words); each accelerator reads all of
        # it and writes its own 16-word out buffer; the CPU reads both.
        # HANDOFF = 2 (in to each accelerator) + 2 (each out to the CPU).
        data, f = self.replay_agents("handoff-tiny", 3, 1, in_bytes=512, out_bytes=128,
                                     iterations=1, buffers=1)
        self.assertEqual(f["record_counts"], {"READ": 64 * 2 + 32, "WRITE": 64 + 32, "HANDOFF": 4})
        self.assertEqual(set(f["buffers"]), {"in0", "out0_acc0", "out0_acc1"})
        for acc in (1, 2):
            base = f["buffers"][f"out0_acc{acc - 1}"]["base"]
            written = [addr for a, op, addr, _ in accesses(data) if op == "WRITE" and a == acc]
            self.assertEqual(written, list(range(base, base + 128, 8)))

    def test_bulk_shared_gives_every_agent_its_own_blocks(self):
        for agents, cpus in ((4, 2), (5, 4), (3, 3)):
            with self.subTest(agents=agents):
                data, f = self.replay_agents("bulk_shared-tiny", agents, cpus)
                p = preset("bulk_shared-tiny")
                private = p["passes"] * p["private_bytes"] // p["access_bytes"]
                per_agent = private + private // p["shared_every"]
                self.assertEqual(f["record_counts"]["READ"], agents * per_agent)
                self.assertEqual(f["record_counts"]["WRITE"], agents * per_agent)
                base = f["buffers"]["private_interleaved"]["base"] // LINE
                shared = f["buffers"]["shared"]["base"] // LINE
                lines = {a: set() for a in range(agents)}
                for agent, op, addr, _ in accesses(data):
                    if op != "HANDOFF" and not shared <= addr // LINE < shared + p["shared_lines"]:
                        lines[agent].add(addr // LINE)
                # interleave_lines is 1, so agent a owns lines base + agents * j + a.
                for agent in range(agents):
                    self.assertEqual(lines[agent], {base + agents * j + agent for j in range(8)})
                self.assertEqual(f["buffers"]["private_interleaved"]["bytes"],
                                 agents * p["private_bytes"])

    def test_gemm_tiles_alternate_between_accelerators(self):
        # 8x8x8 doubles, 4x4x4 tiles: 4 C tiles, taken by accelerators 1 and 2 in turn
        # (tiles 0 and 2 by 1, tiles 1 and 3 by 2). A C row is one line, so tiles 0 and 1
        # (and 2 and 3) write the two halves of the same four lines.
        # HANDOFF over 2 iterations: B to each accelerator once (2); A to each, per iteration
        # (2 + 2); C back to the CPU, per iteration (2 + 2); and one-line hand-overs
        # between accelerators before a write. Iteration 1: tile 1 takes 4 lines from tile 0
        # and tile 3 takes 4 from tile 2 (8). Iteration 2: every tile takes its 4 lines from
        # the other accelerator (16).
        data, f = self.replay_agents("gemm-tiny", 3, 1)
        self.assertEqual(f["record_counts"]["HANDOFF"], 2 + 4 + 4 + 8 + 16)
        c = f["buffers"]["C"]["base"]
        for agent, op, addr, _ in accesses(data):
            if op == "WRITE" and c <= addr < c + 512:
                self.assertEqual(agent, 1 if addr % 64 < 32 else 2)

    def test_llm_decode_steps_rotate_over_the_cpus(self):
        # 4 CPUs, 1 accelerator: step t writes io_in on CPU t and the same CPU reads io_out.
        data, f = self.replay_agents("llm_decode-tiny", 5, 4)
        io_in, io_out = f["buffers"]["io_in"]["base"], f["buffers"]["io_out"]["base"]
        writers = [a for a, op, addr, _ in accesses(data) if op == "WRITE" and addr == io_in]
        readers = [a for a, op, addr, _ in accesses(data) if op == "READ" and addr == io_out]
        self.assertEqual((writers, readers), ([0, 1, 2, 3], [0, 1, 2, 3]))
        # The 16 weight lines are written by the CPUs in four 4-line slices.
        weights = f["buffers"]["weights"]["base"]
        for cpu in range(4):
            written = [addr for a, op, addr, _ in accesses(data)
                       if op == "WRITE" and a == cpu and weights <= addr < weights + 1024]
            self.assertEqual(written, list(range(weights + 256 * cpu, weights + 256 * (cpu + 1), 8)))

    def test_llm_decode_shards_weights_and_kv_over_accelerators(self):
        # 1 CPU, 2 accelerators (agents 1 and 2): 16 weight lines, 8 each. The one-line KV
        # entry belongs to the first accelerator, so the second has no KV region.
        data, f = self.replay_agents("llm_decode-tiny", 3, 1)
        weights = f["buffers"]["weights"]["base"]
        for acc, first in ((1, weights), (2, weights + 512)):
            read = {addr for a, op, addr, _ in accesses(data)
                    if op == "READ" and a == acc and weights <= addr < weights + 1024}
            self.assertEqual(read, set(range(first, first + 512, 8)))
        self.assertEqual(set(f["buffers"]), {"weights", "kv_cache0", "io_in", "io_out"})

    def test_sparse_gather_keeps_its_random_lookups_at_any_agent_count(self):
        # Lookups and updates draw from one seeded stream in the same order, so the table
        # addresses read and written match the two-agent trace.
        two, f2 = build("sparse_gather-tiny")
        five, f5 = build_agents("sparse_gather-tiny", 5, 4)
        table = f2["buffers"]["table"]
        in_table = lambda addr: table["base"] <= addr < table["base"] + table["bytes"]
        lookups = lambda data, reader: [addr for a, op, addr, _ in accesses(data)
                                        if op == "READ" and a == reader and in_table(addr)]
        self.assertEqual(lookups(five, 4), lookups(two, 1))
        # The first 512 table writes fill the table; the rest are updates (4 lines every 2nd step).
        updates = lambda data: [addr for _, op, addr, _ in accesses(data)
                                if op == "WRITE" and in_table(addr)][512:]
        self.assertEqual(updates(five), updates(two))
        self.assertEqual({k: f5["record_counts"][k] for k in ("READ", "WRITE")},
                         {k: f2["record_counts"][k] for k in ("READ", "WRITE")})
        # HANDOFF: 4 table slices + 4 steps * 4 updates + 8 outputs, plus a CPU-to-CPU
        # hand-over of the line before an update whenever another CPU wrote it last
        # (the initial slice owner, or an earlier update).
        records = ops(five)
        cpu_to_cpu = [i for i, r in enumerate(records) if r[1] == "HANDOFF" and r[0] < 4 and r[4] < 4]
        self.assertEqual(f5["record_counts"]["HANDOFF"], 4 + 16 + 8 + len(cpu_to_cpu))
        self.assertGreater(len(cpu_to_cpu), 0)
        for i in cpu_to_cpu:
            _, _, line, _, consumer = records[i]
            nxt = records[i + 1]
            self.assertEqual((nxt[0], nxt[1], nxt[2] - nxt[2] % LINE), (consumer, "WRITE", line))
        # Step s's output is read by CPU s mod 4.
        out = f5["buffers"]["out"]["base"]
        self.assertEqual([a for a, op, addr, _ in accesses(five) if op == "READ" and addr == out],
                         [0, 1, 2, 3, 0, 1, 2, 3])

    def test_sparse_gather_splits_lookups_over_accelerators(self):
        # 17 lookups per step over 3 accelerators: 6, 6 and 5 (8 steps).
        data, f = build_agents("sparse_gather-tiny", 4, 1, lookups_per_step=17)
        table = f["buffers"]["table"]
        readers = [a for a, op, addr, _ in accesses(data)
                   if op == "READ" and table["base"] <= addr < table["base"] + table["bytes"]]
        self.assertEqual([readers.count(a) for a in (1, 2, 3)], [6 * 8, 6 * 8, 5 * 8])

    def test_flag_queue_has_a_queue_per_cpu_and_accelerator_pair(self):
        _, two = build("flag_queue-tiny")
        for agents, cpus, queues in ((4, 2, 4), (5, 4, 4), (3, 1, 2)):
            with self.subTest(agents=agents):
                _, f = self.replay_agents("flag_queue-tiny", agents, cpus)
                self.assertEqual(f["record_counts"],
                                 {op: queues * n for op, n in two["record_counts"].items()})
                self.assertEqual(set(f["buffers"]),
                                 {f"control_and_ring{q}" for q in range(queues)})

    def test_read_shared_has_every_agent_read_every_pass(self):
        # 768 B = 12 lines = 96 words; 4 passes; 2 lines rewritten before pass 2 only.
        # 4 agents, 2 CPUs: READ = 4 agents * 4 passes * 96; WRITE = 96 + 2;
        # HANDOFF = 2 slices * 3 other agents + 2 updates * 3.
        data, f = self.replay_agents("read_shared-tiny", 4, 2)
        self.assertEqual(f["record_counts"], {"READ": 1536, "WRITE": 98, "HANDOFF": 12})
        writers = [a for a, op, _, _ in accesses(data) if op == "WRITE"]
        self.assertEqual(writers, [0] * 48 + [1] * 48 + [0, 1])

    def test_random_uses_every_agent(self):
        data, _ = build_agents("random-tiny", 5, 1)
        self.assertEqual(set(agents_of(data)), {0, 1, 2, 3, 4})

    def test_five_agent_traces_are_deterministic_and_seeded(self):
        for name in TINY:
            with self.subTest(name=name):
                a, _ = build_agents(name, 5, 4, seed=1)
                self.assertEqual(a, build_agents(name, 5, 4, seed=1)[0])
                self.assertNotEqual(body(a), body(build_agents(name, 5, 4, seed=2)[0]))

    @unittest.skipUnless(os.environ.get("DGC_WORKLOAD_SLOW") == "1",
                         "replays the small presets; set WORKLOAD_SLOW=1")
    def test_small_presets_replay_at_four_agents(self):
        for name in SMALL:
            with self.subTest(name=name):
                self.replay_agents(name, 4, 2, cfg=SMALL_CONFIG)


class SmallPresetIdentityTest(unittest.TestCase):
    def test_two_agent_small_traces_are_unchanged(self):
        for name, digest in EXPECTED_SMALL_TRACE_HASHES.items():
            with self.subTest(name=name):
                data, _ = build(name, cfg=SMALL_CONFIG)
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)

    @NEEDS_DATA
    def test_two_agent_real_data_small_traces_are_unchanged(self):
        for name, digest in EXPECTED_REAL_SMALL_TRACE_HASHES.items():
            with self.subTest(name=name):
                data, _ = build(name, cfg=SMALL_CONFIG)
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)


class HeadlinePresetTest(unittest.TestCase):
    def test_footprints_exceed_the_caches_they_are_meant_to_exercise(self):
        cfg = config(HEADLINE_CONFIG)
        self.assertEqual((cfg["agent_count"], cfg["cpu_agents"], cfg["cpu_cache_lines"],
                          cfg["accel_cache_lines"], cfg["region_lines"]), (5, 4, 4096, 16384, 16))
        # bulk_shared gives every agent the same array size, which fits the accelerator
        # cache; read_shared's data fits it by design.
        fits_accelerator = {"bulk_shared-headline", "read_shared-headline"}
        # The reach presets test reach within the caches, not overflow: their reused lines
        # fill 0.6-0.8 of a cache, so no per-agent overflow check applies to them.
        for name in HEADLINE + REACH_HEADLINE:
            with self.subTest(name=name):
                data, f = generate.build(preset(name), cfg, 0, name)
                stats = f["trace_statistics"]
                per_agent = stats["lines_touched_by_agent"]
                if name in HEADLINE:
                    self.assertTrue(all(n > cfg["cpu_cache_lines"] for n in per_agent[:4]),
                                    per_agent)
                    if name in fits_accelerator:
                        self.assertLessEqual(per_agent[4], cfg["accel_cache_lines"])
                    else:
                        self.assertGreater(per_agent[4], cfg["accel_cache_lines"], per_agent)
                if name == "llm_serve_paged-headline":  # more lines than x0.25's line entries
                    self.assertGreater(stats["lines_touched"], cfg["directory_line_entries"] // 4)
                self.assertLessEqual(f["records"], preset(name)["max_records"])
                self.assertLess(len(data), 64 << 20)
                self.assertGreater(stats["regions_touched_by_more_than_one_agent"], 0)


FOOTPRINT_FACTORS = {"half": 0.5, "1x": 1, "2x": 2, "4x": 4, "8x": 8, "16x": 16, "32x": 32}
# 16x and 32x need 64 MiB of memory; the rest fit workloads-headline.yml's 16 MiB.
HEADLINE_M64_CONFIG = ROOT / "configs/workloads/workloads-headline-m64.yml"


def accelerator_footprint_lines(p):
    """Lines the accelerator touches: handoff's input plus output, gemm's A + B + C."""
    if p["pattern"] == "handoff":
        return p["buffers"] * (p["in_bytes"] + p["out_bytes"]) // LINE
    return (p["m"] * p["k"] + p["k"] * p["n"] + p["m"] * p["n"]) * p["elem_bytes"] // LINE


class FootprintPresetTest(unittest.TestCase):
    def test_footprint_is_the_named_multiple_of_the_accelerator_cache(self):
        for pattern in ("handoff", "gemm"):
            for factor_name, factor in FOOTPRINT_FACTORS.items():
                name = f"{pattern}-footprint-{factor_name}-headline"
                cfg = config(HEADLINE_M64_CONFIG if factor >= 16 else HEADLINE_CONFIG)
                with self.subTest(name=name):
                    lines = accelerator_footprint_lines(preset(name))
                    self.assertEqual(lines, factor * cfg["accel_cache_lines"])
                    self.assertLessEqual(lines * LINE, cfg["memory_bytes"] // 2)

    def test_footprint_formula_matches_the_generated_trace(self):
        # Only the smallest of each series: the 32x traces take up to 59 million records.
        cfg = config(HEADLINE_CONFIG)
        for name in ("handoff-footprint-half-headline", "gemm-footprint-half-headline"):
            with self.subTest(name=name):
                _, f = generate.build(preset(name), cfg, 1, name)
                self.assertEqual(f["trace_statistics"]["lines_touched_by_agent"][4],
                                 accelerator_footprint_lines(preset(name)))
                self.assertLessEqual(f["records"], preset(name)["max_records"])


class HandoffReuseTest(TempDir):
    def replay_as(self, data, accel_coherence):
        settings = config(TINY_CONFIG) | {"accel_coherence": accel_coherence}
        path = self.temp / f"{accel_coherence}.yml"
        path.write_text("".join(f"{k}: {v}\n" for k, v in settings.items()))
        return replay(self, path, data)

    def test_reuse_passes_adds_rehandoffs_and_rereads(self):
        p = preset("handoff-reuse-tiny")
        _, f = build("handoff-reuse-tiny")
        it, r = p["iterations"], p["reuse_passes"]
        in_ops, out_ops = p["in_bytes"] // p["access_bytes"], p["out_bytes"] // p["access_bytes"]
        self.assertEqual(f["record_counts"], {"READ": it * ((1 + r) * in_ops + out_ops),
                                              "WRITE": it * (in_ops + out_ops),
                                              "HANDOFF": it * (2 + r)})

    def test_rereads_hit_when_tracked_and_miss_when_self_invalidated(self):
        # The 4-line input and 2-line output fit the accelerator's 8-line cache. Tracked,
        # the extra handoffs do nothing, so every re-read hits. Self-invalidating, each
        # extra handoff drops the input, so each re-read pass misses on every input line
        # and fetches it from memory with ReadNC.
        p = preset("handoff-reuse-tiny")
        extra_reads = p["iterations"] * p["reuse_passes"] * p["in_bytes"] // p["access_bytes"]
        extra_lines = p["iterations"] * p["reuse_passes"] * p["in_bytes"] // LINE
        without, _ = build("handoff-reuse-tiny", reuse_passes=0)
        with_reuse, _ = build("handoff-reuse-tiny")
        for coherence in ("tracked", "self_invalidate"):
            with self.subTest(accel_coherence=coherence):
                base = self.replay_as(without, coherence)
                reuse = self.replay_as(with_reuse, coherence)
                if coherence == "tracked":
                    self.assertEqual(reuse["memory_line_reads"], base["memory_line_reads"])
                    self.assertEqual(reuse["cache_read_hits"] - base["cache_read_hits"],
                                     extra_reads)
                else:
                    self.assertEqual(reuse["memory_line_reads"] - base["memory_line_reads"],
                                     extra_lines)
                    self.assertEqual(reuse["cache_read_hits"] - base["cache_read_hits"],
                                     extra_reads - extra_lines)

    def test_reuse_replays_in_software_mode(self):
        # Software mode checks both handoff rules on every HANDOFF, including the
        # re-handoffs of a range its producer did not rewrite.
        data, f = build("handoff-reuse-tiny")
        c = replay(self, SOFTWARE_CONFIG, data)
        self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                         (f["record_counts"]["READ"], f["record_counts"]["WRITE"],
                          f["record_counts"]["HANDOFF"]))

    def test_headline_reuse_input_fits_the_accelerator_cache(self):
        cfg = config(HEADLINE_CONFIG)
        name = "handoff-reuse-headline"
        _, f = generate.build(preset(name), cfg, 1, name)
        self.assertLessEqual(f["trace_statistics"]["lines_touched_by_agent"][4],
                             cfg["accel_cache_lines"])
        self.assertLessEqual(f["records"], preset(name)["max_records"])


class NicRingTest(TempDir):
    def replay_as(self, data, accel_coherence):
        settings = config(TINY_CONFIG) | {"accel_coherence": accel_coherence}
        path = self.temp / f"{accel_coherence}.yml"
        path.write_text("".join(f"{k}: {v}\n" for k, v in settings.items()))
        return replay(self, path, data)

    def test_rejects_bad_parameters(self):
        for override in ({"inline_flag": 2}, {"tx": 2}, {"descriptors": 0}, {"descriptors": 6},
                         {"descriptor_bytes": 4}, {"descriptor_bytes": 24}, {"buffers": 1},
                         {"buffer_bytes": 100}, {"packet_bytes": 257}, {"packets": 0},
                         {"batch": 0}, {"batch": 9}, {"access_bytes": 3}):
            with self.subTest(override=override), self.assertRaises(GenerationError):
                build("nic_ring-tiny", **override)

    def test_closed_form_counts(self):
        # Per packet each ring reads and writes its descriptor twice (D accesses each) and
        # the packet once each way (P accesses); per batch each ring reads and writes its
        # head and tail once; before the first batch the CPU posts the RX ring and its tail.
        for name, inline, tx in (("nic_ring-tiny", 0, 1), ("nic_ring-inline-tiny", 1, 1),
                                 ("nic_ring-tiny", 0, 0)):
            with self.subTest(name=name, tx=tx):
                p = preset(name)
                _, f = build(name, tx=tx)
                d = p["descriptor_bytes"] // p["access_bytes"]
                packet = -(-p["packet_bytes"] // p["access_bytes"])
                batches = -(-p["packets"] // p["batch"])
                rings = 1 + tx
                control = 0 if inline else 2 * rings * batches
                post = p["descriptors"] * d + (0 if inline else 1)
                per_ring = p["packets"] * (2 * d + packet)
                self.assertEqual(f["record_counts"]["READ"], rings * per_ring + control)
                self.assertEqual(f["record_counts"]["WRITE"], rings * per_ring + control + post)

    def test_four_descriptors_per_line_written_by_both_sides(self):
        data, f = build("nic_ring-tiny")
        ring = f["buffers"]["rx_ring"]
        ring_lines = range(ring["base"], ring["base"] + ring["bytes"], LINE)
        self.assertEqual(len(ring_lines), preset("nic_ring-tiny")["descriptors"] // 4)
        writers = {line: {a for a, op, addr, _ in accesses(data)
                          if op == "WRITE" and addr // LINE * LINE == line}
                   for line in ring_lines}
        self.assertTrue(all(w == {0, 1} for w in writers.values()), writers)

    def test_inline_flag_drops_the_control_lines(self):
        _, register = build("nic_ring-tiny")
        _, inline = build("nic_ring-inline-tiny")
        self.assertEqual(set(register["buffers"]) - set(inline["buffers"]), {"control"})
        self.assertEqual(set(build("nic_ring-tiny", tx=0)[1]["buffers"]),
                         {"control", "rx_ring", "rx_pool"})

    def test_half_the_writes_are_the_nics(self):
        for name in NIC_RING_TINY:
            with self.subTest(name=name):
                writes = [a for a, op, _, _ in accesses(build(name)[0]) if op == "WRITE"]
                self.assertAlmostEqual(writes.count(1) / len(writes), 0.5, delta=0.05)

    def test_replays_with_an_untracked_accelerator(self):
        # The handoffs must drop every stale NIC copy, or the byte scoreboard fails a read.
        for name, override in [(n, {}) for n in NIC_RING_TINY] + [("nic_ring-tiny", {"tx": 0})]:
            data, f = build(name, **override)
            for coherence in ("self_invalidate", "uncached"):
                with self.subTest(name=name, override=override, accel_coherence=coherence):
                    c = self.replay_as(data, coherence)
                    self.assertEqual(c["handoff_ops"], f["record_counts"]["HANDOFF"])
        data, f = build("nic_ring-tiny", tx=0)
        self.assertEqual(replay(self, SOFTWARE_CONFIG, data)["handoff_ops"],
                         f["record_counts"]["HANDOFF"])

    def test_queue_per_cpu_and_accelerator_pair(self):
        _, two = build("nic_ring-tiny")
        _, f = build_agents("nic_ring-tiny", 5, 4)
        self.assertEqual(f["record_counts"],
                         {op: 4 * n for op, n in two["record_counts"].items()})
        self.assertIn("rx_pool3", f["buffers"])

    def test_headline_footprints(self):
        # Standard and inline: each CPU's rings and pools fit its cache. Leaky: they are
        # about three times it, so each buffer has left the cache before it is reused.
        cfg = config(HEADLINE_CONFIG)
        for name, fits in (("nic_ring-headline", True), ("nic_ring-inline-headline", True),
                           ("nic_ring-leaky-headline", False)):
            with self.subTest(name=name):
                p = preset(name)
                self.assertGreaterEqual(p["packets"], 2 * max(p["descriptors"], p["buffers"]))
                _, f = generate.build(p, cfg, 1, name)
                per_cpu = f["trace_statistics"]["lines_touched_by_agent"][:4]
                if fits:
                    self.assertTrue(all(n < cfg["cpu_cache_lines"] for n in per_cpu), per_cpu)
                else:
                    self.assertTrue(all(n > 3 * cfg["cpu_cache_lines"] for n in per_cpu), per_cpu)
                self.assertLessEqual(f["records"], p["max_records"])


COPY_OFFLOAD_HEADLINE = ["copy_offload-4k-headline", "copy_offload-4k-noread-headline",
                         "copy_offload-64k-headline", "copy_offload-64k-noread-headline"]


class CopyOffloadTest(TempDir):
    def replay_as(self, data, accel_coherence):
        settings = config(TINY_CONFIG) | {"accel_coherence": accel_coherence}
        path = self.temp / f"{accel_coherence}.yml"
        path.write_text("".join(f"{k}: {v}\n" for k, v in settings.items()))
        return replay(self, path, data)

    def test_rejects_bad_parameters(self):
        for override in ({"read_result": 2}, {"copy_bytes": 0}, {"copy_bytes": 100},
                         {"buffers": 0}, {"copies": 0}, {"batch": 0}, {"batch": 5},
                         {"access_bytes": 3}):
            with self.subTest(override=override), self.assertRaises(GenerationError):
                build("copy_offload-tiny", **override)
        with self.assertRaises(GenerationError):  # a descriptor must fit one line
            generate.build(preset("copy_offload-tiny"), config(TINY_CONFIG) | {"line_bytes": 32},
                           0, "x")

    def test_closed_form_counts(self):
        # Per copy: the CPU writes the source (G accesses), the descriptor (D) and the zeroed
        # status (1) and reads the status (1) and, with read_result, the destination (G); the
        # engine reads the descriptor and source and writes the destination and record (C).
        # Per batch of n: n source HANDOFFs, one descriptor and one completion HANDOFF each
        # way (none to the engine before the first batch), and n destination HANDOFFs back
        # with read_result. 7 copies in batches of 2 end with a batch of one.
        for name, copies in ((n, c) for n in COPY_OFFLOAD_TINY for c in (8, 7)):
            with self.subTest(name=name, copies=copies):
                p = preset(name)
                _, f = build(name, copies=copies)
                s, read = p["access_bytes"], p["read_result"]
                g, d, c = p["copy_bytes"] // s, 64 // s, 32 // s
                batches = [min(p["batch"], copies - first)
                           for first in range(0, copies, p["batch"])]
                self.assertEqual(f["record_counts"], {
                    "READ": copies * (d + g + 1 + read * g),
                    "WRITE": copies * (g + d + 1 + g + c),
                    "HANDOFF": sum(n + 2 + read * n for n in batches) + len(batches) - 1})

    def test_completion_lines_change_hands_both_ways(self):
        data, f = build("copy_offload-tiny")
        handoffs = [(a, addr, n, peer) for a, op, addr, n, *peer in ops(data) if op == "HANDOFF"]
        comp, desc, dst = (f["buffers"][k]["base"] for k in ("completions", "descriptors",
                                                               "destinations"))
        batches = preset("copy_offload-tiny")["copies"] // preset("copy_offload-tiny")["batch"]
        to_engine = [h for h in handoffs if h[1] == comp and h[0] == 0]
        to_cpu = [h for h in handoffs if h[1] == comp and h[0] == 1]
        self.assertEqual((len(to_engine), len(to_cpu)), (batches - 1, batches))
        self.assertTrue(all(h[0] == 0 for h in handoffs if h[1] == desc))
        _, noread = build("copy_offload-noread-tiny")
        self.assertEqual(f["record_counts"]["HANDOFF"] - noread["record_counts"]["HANDOFF"],
                         preset("copy_offload-tiny")["copies"])
        self.assertTrue(any(h[1] == dst for h in handoffs))

    def test_cpu_zeroes_each_status_after_reading_it(self):
        data, f = build("copy_offload-tiny")
        comp = f["buffers"]["completions"]
        rows = [r.split() for r in body(data)]
        zeroed = [r for r in rows if r[1] == "0" and r[2] == "WRITE"
                  and comp["base"] <= int(r[3], 16) < comp["base"] + comp["bytes"]]
        self.assertEqual(len(zeroed), preset("copy_offload-tiny")["copies"])
        self.assertTrue(all(int(r[5], 16) == 0 for r in zeroed))

    def test_replays_with_an_untracked_accelerator(self):
        # The handoffs must drop every stale engine copy, or the byte scoreboard fails a read.
        for name in COPY_OFFLOAD_TINY:
            data, f = build(name)
            for coherence in ("self_invalidate", "uncached"):
                with self.subTest(name=name, accel_coherence=coherence):
                    c = self.replay_as(data, coherence)
                    self.assertEqual(c["handoff_ops"], f["record_counts"]["HANDOFF"])

    def test_queue_per_cpu_and_accelerator_pair(self):
        _, two = build("copy_offload-tiny")
        _, f = build_agents("copy_offload-tiny", 5, 4)
        self.assertEqual(f["record_counts"],
                         {op: 4 * n for op, n in two["record_counts"].items()})
        self.assertIn("sources3", f["buffers"])

    def test_headline_footprints(self):
        # 4 KB copies: each CPU's buffers are half its cache. 64 KB: four times it.
        cfg = config(HEADLINE_CONFIG)
        for name in COPY_OFFLOAD_HEADLINE:
            with self.subTest(name=name):
                p = preset(name)
                self.assertGreaterEqual(p["copies"], 2 * p["buffers"])
                self.assertTrue(4 <= p["batch"] <= 8)
                _, f = generate.build(p, cfg, 1, name)
                cpu_buffers = 2 * p["buffers"] * p["copy_bytes"] // LINE
                if name.startswith("copy_offload-4k"):
                    self.assertEqual(cpu_buffers, cfg["cpu_cache_lines"] // 2)
                else:
                    self.assertEqual(cpu_buffers, 4 * cfg["cpu_cache_lines"])
                self.assertEqual(f["trace_statistics"]["lines_touched_by_agent"][4],
                                 4 * (cpu_buffers + 2 * p["batch"]))
                self.assertLessEqual(f["records"], p["max_records"])


def final_memory(data):
    """Byte address -> value after every WRITE record of a trace."""
    memory = {}
    for op, addr, size, value in rows_of(data):
        if op == "WRITE":
            for i in range(size):
                memory[addr + i] = (value >> (8 * i)) & 0xFF
    return memory


class AgenticStreamTest(TempDir):
    """agentic_colocate's accel_stream_lines: a read-once stream through the accelerators."""

    NAME = "agentic_colocate-pollution-tiny"
    DEVICE_CONFIG = ROOT / "configs/workloads/workloads-headline-device.yml"

    def split_stream(self, data, fields, names):
        """(records inside the named stream buffers, all other records), without seq numbers."""
        spans = [(fields["buffers"][n]["base"], fields["buffers"][n]["base"] + fields["buffers"][n]["bytes"])
                 for n in names]
        inside, outside = [], []
        for r in body(data):
            f = r.split()
            (inside if any(lo <= int(f[3], 16) < hi for lo, hi in spans) else outside).append(f[1:])
        return inside, outside

    def test_off_is_the_trace_without_the_knob(self):
        off, fields = build(self.NAME, accel_stream_lines=0)
        self.assertNotIn("stream", fields["buffers"])
        plain, _ = build("agentic_colocate-tiny", index_lines=4)
        self.assertEqual(body(off), body(plain))

    def test_stream_lines_are_read_once_and_nothing_else_changes(self):
        for seed in (0, 3):
            with self.subTest(seed=seed):
                on, fields = build(self.NAME, seed=seed)
                off, _ = build(self.NAME, seed=seed, accel_stream_lines=0)
                stream, rest = self.split_stream(on, fields, ["stream"])
                lines = preset(self.NAME)["accel_stream_lines"]
                self.assertEqual(len(stream), lines)
                self.assertEqual({(f[0], f[1]) for f in stream}, {("1", "READ")})  # the accelerator
                addresses = [int(f[2], 16) for f in stream]
                self.assertEqual(addresses, [fields["buffers"]["stream"]["base"] + i * LINE
                                             for i in range(lines)])
                # Every other record, the CPU's included, is where it was without the stream.
                self.assertEqual(rest, [r.split()[1:] for r in body(off)])
                others = [b for n, b in fields["buffers"].items() if n != "stream"]
                self.assertGreaterEqual(fields["buffers"]["stream"]["base"],
                                        max(b["base"] + b["bytes"] for b in others))
                # Spread over the steps, not in one block.
                at = [i for i, r in enumerate(body(on)) if r.split()[1:] in stream]
                self.assertGreater(at[-1] - at[0] + 1, 2 * lines)

    def test_every_accelerator_streams_its_own_lines(self):
        on, fields = build_agents(self.NAME, 4, 2)
        off, _ = build_agents(self.NAME, 4, 2, accel_stream_lines=0)
        names = ["stream0", "stream1"]
        stream, rest = self.split_stream(on, fields, names)
        self.assertEqual(rest, [r.split()[1:] for r in body(off)])
        for agent, name in zip((2, 3), names):
            base = fields["buffers"][name]["base"]
            mine = [int(f[2], 16) for f in stream if f[0] == str(agent)]
            self.assertEqual(mine, [base + i * LINE for i in range(preset(self.NAME)["accel_stream_lines"])])
        self.assertEqual({f[1] for f in stream}, {"READ"})
        spans = [range(fields["buffers"][n]["base"], fields["buffers"][n]["base"] + fields["buffers"][n]["bytes"], LINE)
                 for n in names]
        self.assertFalse(set(spans[0]) & set(spans[1]))

    def test_rejects_a_stream_larger_than_memory(self):
        with self.assertRaises(GenerationError):
            build(self.NAME, accel_stream_lines=MEMORY // LINE)

    def test_replays_in_every_mode(self):
        # The stream is read-only, so it needs no handoff; software mode and the
        # self-invalidating cache run it as they run the trace without it.
        data, fields = build(self.NAME, seed=2)
        for settings in ({}, {"mode": "region"}, {"mode": "dual"}, {"mode": "software"},
                         {"accel_coherence": "uncached"}, {"accel_coherence": "self_invalidate"}):
            with self.subTest(settings=settings):
                path = self.temp / "config.yml"
                path.write_text("".join(f"{k}: {v}\n" for k, v in (config(TINY_CONFIG) | settings).items()))
                c = replay(self, path, data)
                self.assertEqual((c["read_ops"], c["write_ops"], c["handoff_ops"]),
                                 (fields["record_counts"]["READ"], fields["record_counts"]["WRITE"],
                                  fields["record_counts"]["HANDOFF"]))

    def test_headline_streams_are_multiples_of_the_line_entries(self):
        # The stream sizes follow the line table at the x1 budget (one entry per cached line)
        # of the configuration each preset is for; only the stream differs from the control.
        control = preset("agentic_colocate-pollution-off-headline")
        self.assertEqual(control["accel_stream_lines"], 0)
        for path, suffix in ((HEADLINE_CONFIG, "headline"), (self.DEVICE_CONFIG, "device")):
            cfg = config(path)
            entries = cfg["directory_line_entries"]
            self.assertEqual(entries, cfg["cpu_agents"] * cfg["cpu_cache_lines"]
                             + (cfg["agent_count"] - cfg["cpu_agents"]) * cfg["accel_cache_lines"])
            for factor in (1, 2, 4):
                with self.subTest(config=suffix, factor=factor):
                    p = preset(f"agentic_colocate-pollution-{factor}x-{suffix}")
                    self.assertEqual(p["accel_stream_lines"], factor * entries)
                    self.assertEqual(p | {"accel_stream_lines": 0}, control)
        self.assertEqual(control["index_lines"] * 2, config(HEADLINE_CONFIG)["cpu_cache_lines"])

    def test_largest_headline_preset_fits(self):
        name = "agentic_colocate-pollution-4x-headline"
        data, fields = generate.build(preset(name), config(HEADLINE_CONFIG), 1, name)
        stream = fields["buffers"]["stream"]
        self.assertEqual(stream["bytes"], preset(name)["accel_stream_lines"] * LINE)
        self.assertLessEqual(fields["records"], preset(name)["max_records"])
        self.assertLessEqual(stream["base"] + stream["bytes"], config(HEADLINE_CONFIG)["memory_bytes"])


class ChaiTest(TempDir):
    """histogram_merge, inplace_pad and bfs's cpu_frontier_max (Chai's patterns)."""

    def replay_as(self, data, accel_coherence):
        settings = config(TINY_CONFIG) | {"accel_coherence": accel_coherence}
        path = self.temp / f"{accel_coherence}.yml"
        path.write_text("".join(f"{k}: {v}\n" for k, v in settings.items()))
        return replay(self, path, data)

    def test_rejects_bad_parameters(self):
        cases = [("histogram_merge-tiny", o) for o in (
            {"chunk_bytes": 0}, {"chunk_bytes": 100}, {"image_bytes": 192}, {"bins": 0},
            {"accel_percent": 101}, {"frames": 0})]
        cases += [("inplace_pad-tiny", o) for o in (
            {"rows": 1}, {"row_bytes": 0}, {"row_bytes": 204}, {"padded_row_bytes": 260},
            {"padded_row_bytes": 200}, {"accel_percent": 101}, {"iterations": 0})]
        for name, override in cases:
            with self.subTest(name=name, override=override), self.assertRaises(GenerationError):
                build(name, **override)

    def test_histogram_counts_every_pixel_into_the_shared_bins(self):
        # The reader's bin values equal a histogram of the pixels written that frame,
        # and every agent writes the shared bins at the merge.
        p = preset("histogram_merge-tiny")
        data, f = build("histogram_merge-tiny", frames=1)
        image, bins = f["buffers"]["image"], f["buffers"]["bins"]
        pixels = final_memory(data)
        expected = [0] * p["bins"]
        for a in range(image["base"], image["base"] + image["bytes"], 4):
            expected[sum(pixels[a + i] << (8 * i) for i in range(4)) % p["bins"]] += 1
        records = accesses(data)
        reads = [r for r, (agent, op, addr, _) in zip(rows_of(data), records)
                 if agent == 0 and op == "READ" and bins["base"] <= addr < bins["base"] + 4 * p["bins"]]
        self.assertEqual([v for _, _, _, v in reads[-p["bins"]:]], expected)
        writers = {agent for agent, op, addr, _ in records
                   if op == "WRITE" and bins["base"] <= addr < bins["base"] + bins["bytes"]}
        self.assertEqual(writers, {0, 1})

    def test_padding_moves_every_row_to_its_new_place(self):
        # One iteration: the first rows * row_bytes / 8 writes are the unpadded matrix.
        # Moving a row before the later rows it overlaps have loaded would lose their data.
        p = preset("inplace_pad-tiny")
        data, f = build("inplace_pad-tiny", iterations=1)
        base = f["buffers"]["matrix"]["base"]
        old, new = p["row_bytes"], p["padded_row_bytes"]
        writes = [(addr, v) for op, addr, _, v in rows_of(data) if op == "WRITE"]
        original = dict(writes[:p["rows"] * old // 8])
        memory = final_memory(data)
        for r in range(p["rows"]):
            for i in range(0, old, 8):
                moved = sum(memory[base + r * new + i + j] << (8 * j) for j in range(8))
                self.assertEqual(moved, original[base + r * old + i], (r, i))

    def test_padding_shares_boundary_and_flag_lines(self):
        data, f = build("inplace_pad-tiny")
        self.assertGreater(f["trace_statistics"]["lines_touched_by_both"], 0)
        flags = f["buffers"]["flags"]["base"]
        flag_writers = {agent for agent, op, addr, _ in accesses(data)
                        if op == "WRITE" and flags <= addr < flags + LINE}
        self.assertEqual(flag_writers, {0, 1})

    @NEEDS_DATA
    def test_cpu_frontier_max_moves_small_frontiers_to_the_cpu(self):
        # The same search, so the same accesses and levels; only who does them and the
        # HANDOFFs change. 96 vertices have frontiers of 1, 81 and 14 vertices.
        off, f_off = build("bfs-tiny")
        on, f_on = build("bfs-frontier-tiny")
        for op in ("READ", "WRITE"):
            self.assertEqual(f_on["record_counts"][op], f_off["record_counts"][op])
        self.assertEqual([v for _, _, _, v in rows_of(on)[-96:]],
                         [v for _, _, _, v in rows_of(off)[-96:]])
        level = f_on["buffers"]["level"]
        level_writers = {agent for agent, op, addr, _ in accesses(on)
                         if op == "WRITE" and level["base"] <= addr < level["base"] + level["bytes"]}
        self.assertEqual(level_writers, {0, 1})
        self.assertIn("cpu_discovered", f_on["buffers"])
        self.assertNotIn("cpu_discovered", f_off["buffers"])
        # A threshold above every frontier leaves the accelerator only the start-up handoffs.
        all_cpu, _ = build("bfs-tiny", cpu_frontier_max=96)
        self.assertEqual({agent for agent, *_ in accesses(all_cpu)}, {0})

    def test_replays_with_an_untracked_accelerator_and_in_software_mode(self):
        # The handoffs must drop every stale accelerator copy, or the byte scoreboard fails
        # a read; software mode checks both handoff rules on every HANDOFF.
        names = CHAI_TINY + (["bfs-frontier-tiny"] if DATA_PRESENT else [])
        for name in names:
            data, f = build(name)
            for coherence in ("self_invalidate", "uncached"):
                with self.subTest(name=name, accel_coherence=coherence):
                    c = self.replay_as(data, coherence)
                    self.assertEqual(c["handoff_ops"], f["record_counts"]["HANDOFF"])
            with self.subTest(name=name, mode="software"):
                c = replay(self, SOFTWARE_CONFIG, data)
                self.assertEqual(c["handoff_ops"], f["record_counts"]["HANDOFF"])

    def test_headline_footprints(self):
        # Each CPU's lines fit its cache; the accelerator's fit the GPU cache (16384 lines,
        # workloads-headline.yml) and exceed the device cache (2048, -device).
        cfg = config(HEADLINE_CONFIG)
        device = config(ROOT / "configs/workloads/workloads-headline-device.yml")
        for name in ("histogram_merge-headline", "inplace_pad-headline"):
            with self.subTest(name=name):
                _, f = generate.build(preset(name), cfg, 1, name)
                per_agent = f["trace_statistics"]["lines_touched_by_agent"]
                self.assertTrue(all(n < cfg["cpu_cache_lines"] for n in per_agent[:4]), per_agent)
                self.assertTrue(device["accel_cache_lines"] < per_agent[4] < cfg["accel_cache_lines"],
                                per_agent)
                self.assertLessEqual(f["records"], preset(name)["max_records"])


class PhaseAdversarialTest(unittest.TestCase):
    """The structure that phase_reclaim and each adversarial target are sized around."""

    def test_labels(self):
        for name in [f"{p}-tiny" for p in PHASE_ADVERSARIAL]:
            with self.subTest(name=name):
                _, f = build(name)
                self.assertTrue(f["synthetic"])
                self.assertIn("synthetic", f["description"])
                if name.startswith("adversarial"):
                    self.assertEqual(f["pattern"], "adversarial")
                    self.assertIn("adversarial", f["description"])

    def test_phase_reclaim_counts_and_splits(self):
        # Tiny: 2 agents with one 4-line region each, 4 phases of 2 passes, 1 split line per
        # region and phase. Each phase the owner hands its region to the reader once.
        p = preset("phase_reclaim-tiny")
        _, f = build("phase_reclaim-tiny")
        regions, lines = 2, 2 * p["region_lines"]
        rmw = p["phases"] * (p["passes"] * lines + regions * p["split_lines"])
        self.assertEqual(f["record_counts"], {
            "READ": rmw + p["phases"] * regions * p["split_lines"], "WRITE": rmw,
            "HANDOFF": p["phases"] * regions})
        # Small: 12 phases rotate 1 line per phase through the 3 lines of each region that
        # can be split; the fourth is never read by the other agent.
        _, f = build("phase_reclaim-small", seed=1, cfg=SMALL_CONFIG)
        stats = f["trace_statistics"]
        self.assertEqual((stats["lines_touched"], stats["regions_touched"]), (96, 24))
        self.assertEqual(stats["lines_touched_by_more_than_one_agent"], 24 * 3)
        self.assertEqual(stats["regions_touched_by_more_than_one_agent"], 24)

    def test_region_false_sharing_shares_regions_but_no_line(self):
        p = preset("adversarial-region_false_sharing-small")
        _, f = build("adversarial-region_false_sharing-small", seed=1, cfg=SMALL_CONFIG)
        stats = f["trace_statistics"]
        self.assertEqual(stats["lines_touched_by_more_than_one_agent"], 0)
        self.assertEqual(stats["regions_touched_by_both_without_shared_line"], 24)
        self.assertEqual(stats["regions_touched"], 24)
        self.assertEqual(stats["lines_touched_by_agent"], [48, 48])
        self.assertEqual(f["record_counts"], {"READ": p["passes"] * 96, "WRITE": p["passes"] * 96,
                                              "HANDOFF": 0})

    def test_split_storm_reads_one_line_of_every_other_region(self):
        # Per pass: 96 owned lines read-modify-written, 24 regions read by the other agent in
        # one line each, after a handoff of the region. 4 passes rotate through all 4 lines.
        p = preset("adversarial-split_storm-small")
        _, f = build("adversarial-split_storm-small", seed=1, cfg=SMALL_CONFIG)
        stats = f["trace_statistics"]
        self.assertEqual(stats["lines_touched_by_more_than_one_agent"], 96)
        self.assertEqual(f["record_counts"], {"READ": p["passes"] * (96 + 24),
                                              "WRITE": p["passes"] * 96, "HANDOFF": p["passes"] * 24})

    def test_sparse_regions_use_one_line_per_region_spread_over_sets(self):
        data, f = build("adversarial-sparse_regions-small", seed=1, cfg=SMALL_CONFIG)
        stats = f["trace_statistics"]
        self.assertEqual((stats["lines_touched"], stats["regions_touched"], stats["max_lines_per_region"]),
                         (112, 112, 1))
        self.assertEqual(stats["lines_touched_by_more_than_one_agent"], 0)
        # The odd stride covers every power-of-two set count evenly: 112 lines over the
        # 32 sets of workloads-small-plru.yml's x1 line table are 3 or 4 per set.
        lines = {addr // LINE for _, _, addr, _ in accesses(data)}
        for sets in (8, 32, 64):
            per_set = [sum(1 for n in lines if n % sets == s) for s in range(sets)]
            self.assertLessEqual(max(per_set) - min(per_set), 1, (sets, per_set))

    def test_headline_presets_fit_line_mode_but_not_the_target(self):
        # Table sizes at x1 from compare_modes.py's budget rule (docs/metrics.md): line mode
        # 32768 line entries, dual 15072 line entries, region_sectored 6784 region entries.
        cfg = config(HEADLINE_CONFIG)
        for name in [f"{p}-headline" for p in PHASE_ADVERSARIAL]:
            with self.subTest(name=name):
                data, f = generate.build(preset(name), cfg, 0, name)
                stats = f["trace_statistics"]
                self.assertLessEqual(f["records"], preset(name)["max_records"])
                self.assertLess(len(data), 64 << 20)
                self.assertLessEqual(stats["lines_touched"], cfg["directory_line_entries"])
                if name.endswith(("region_false_sharing-headline", "sparse_regions-headline")):
                    per_agent = stats["lines_touched_by_agent"]
                    self.assertTrue(all(n <= cfg["cpu_cache_lines"] for n in per_agent[:4]), per_agent)
                    self.assertLessEqual(per_agent[4], cfg["accel_cache_lines"])
                if name.endswith("sparse_regions-headline"):
                    self.assertGreater(stats["regions_touched"], 6784)
                    self.assertEqual(stats["max_lines_per_region"], 1)
                elif name.endswith("region_false_sharing-headline"):
                    self.assertEqual(stats["lines_touched_by_more_than_one_agent"], 0)
                    self.assertEqual(stats["regions_touched_by_both_without_shared_line"],
                                     stats["regions_touched"])
                else:  # phase_reclaim and split_storm: split lines outnumber dual's line entries
                    self.assertGreater(stats["lines_touched_by_more_than_one_agent"], 15072)


class MixPresetTest(unittest.TestCase):
    """partitioned_reuse's present_lines, and the property the mix presets were set by."""

    MGD_CONFIG = ROOT / "configs/workloads/workloads-mgd16.yml"
    MGD_MIX = ("partitioned_reuse-mix4-mgd", "partitioned_reuse-mix8-mgd", "partitioned_reuse-mix12-mgd")

    def test_present_lines_per_region_and_half_private(self):
        p = preset("partitioned_reuse-mix2-tiny")
        region = p["region_lines"] * LINE
        for seed in range(4):
            with self.subTest(seed=seed):
                data, f = build("partitioned_reuse-mix2-tiny", seed)
                for buffer in f["buffers"].values():
                    self.assertEqual(buffer["base"] % region, 0)
                touched = {}
                for agent, op, addr, *_ in ops(data):
                    if op != "HANDOFF":
                        touched.setdefault(addr // LINE, set()).add(agent)
                per_region = {}
                for line in touched:
                    per_region[line * LINE // region] = per_region.get(line * LINE // region, 0) + 1
                self.assertEqual(set(per_region.values()), {p["present_lines"]})
                for agent in (0, 1):
                    own = [l for l, agents in touched.items() if agent in agents]
                    self.assertEqual(2 * sum(touched[l] == {agent} for l in own), len(own))

    def test_mgd_mix_presets_hold_the_stated_property(self):
        cfg = config(self.MGD_CONFIG)
        for name in self.MGD_MIX:
            with self.subTest(name=name):
                p = preset(name)
                shard_lines = p["cpu_shard_bytes"] // LINE
                self.assertEqual(p["region_lines"], cfg["region_lines"])
                self.assertEqual(shard_lines, p["shared_lines"])  # half private
                self.assertGreaterEqual(p["passes"], cfg["cpu_agents"])  # every CPU reduces once
                self.assertAlmostEqual((shard_lines + p["shared_lines"]) / cfg["cpu_cache_lines"], 0.69, places=2)
        self.assertEqual([preset(n)["present_lines"] for n in self.MGD_MIX], [4, 8, 12])

    def test_rejects_bad_present_lines(self):
        for override in ({"present_lines": 5}, {"region_lines": 3}, {"region_lines": 1}, {"region_lines": 128},
                         {"shared_with_shards": 1}, {"shared_lines": 3}, {"cpu_shard_bytes": 192},
                         {"present_lines": 0}):
            with self.subTest(override=override), self.assertRaises(GenerationError):
                build("partitioned_reuse-mix2-tiny", **override)


def declarations(data):
    """The trace's (address, size, policy) POLICY declarations."""
    return [(int(f[1], 16), int(f[2]), f[3]) for f in (l.split() for l in data.decode().splitlines())
            if f and f[0] == "POLICY"]


def records(data):
    """The record lines, declarations and comments left out."""
    return [l for l in body(data) if not l.startswith("POLICY")]


class RangePolicyTest(TempDir):
    """--range-policies (docs/decisions/0021-range-policy.md, Generator roles)."""

    # Every tiny preset, and the parameters that switch a pattern to its other allocations.
    # embed_zipf-dlrm-tiny needs the converted DLRM indices (README, Real DLRM indices).
    VARIANTS = ([(p.stem, {}) for p in sorted(PRESETS.glob("*-tiny.yml"))
                 if p.stem != "embed_zipf-dlrm-tiny"
                 or (dlrm_indices.DATA_DIR / dlrm_indices.DATA_FILE).exists()]
                + [("flag_queue-tiny", {"separate_control": 1}), ("taskq_steal-tiny", {"separate_control": 1}),
                   ("partitioned_reuse-tiny", {"shared_with_shards": 1}), ("bulk_shared-tiny", {"interleave_lines": 0})])

    def built(self, name, maps, **override):
        return generate.build(preset(name) | override, config(TINY_CONFIG), 3, name, maps)

    def test_every_allocation_has_a_role(self):
        for name, override in self.VARIANTS:
            with self.subTest(name=name, **override):
                data, fields = self.built(name, "software", **override)
                for buffer in fields["buffers"].values():
                    self.assertIn(buffer["role"], ROLES)
        layout = Layout(MEMORY, 4096)
        layout.alloc("a", 64)
        with self.assertRaisesRegex(GenerationError, "a role for every buffer"):
            generate.policy_ranges(layout, LINE, "software")
        with self.assertRaisesRegex(GenerationError, "role"):
            layout.alloc("b", 64, role="shared")

    def test_none_leaves_trace_and_manifest_unchanged(self):
        for name, override in self.VARIANTS:
            with self.subTest(name=name, **override):
                data, fields = self.built(name, "none", **override)
                self.assertEqual((data, fields), generate.build(preset(name) | override, config(TINY_CONFIG), 3, name))
                self.assertNotIn("range_policies", fields)
                self.assertEqual(declarations(data), [])
                for buffer in fields["buffers"].values():
                    self.assertEqual(sorted(buffer), ["base", "bytes"])

    def test_declarations_cover_whole_blocks_by_role(self):
        for name, override in self.VARIANTS:
            for maps in ("software", "uncached"):
                with self.subTest(name=name, maps=maps, **override):
                    data, fields = self.built(name, maps, **override)
                    none, _ = self.built(name, "none", **override)
                    self.assertEqual(records(data), records(none))
                    self.assertEqual(fields["range_policies"], maps)
                    align = preset(name)["buffer_align"]
                    declared = declarations(data)
                    self.assertEqual(declared, sorted(declared))
                    for (a, size, _), (b, _, _) in zip(declared, declared[1:]):
                        self.assertLessEqual(a + size, b)
                    for buffer in fields["buffers"].values():
                        want = {"private": "software", "data": maps, "control": "hardware"}[buffer["role"]]
                        self.assertEqual(buffer["policy"], want)
                        start = buffer["base"] // align * align
                        end = -(-(buffer["base"] + buffer["bytes"]) // align) * align
                        if want == "hardware":
                            self.assertFalse(any(a < end and start < a + size for a, size, _ in declared))
                        else:
                            self.assertIn((start, end - start, want), declared)

    def test_allocation_after_the_first_record(self):
        b = builder()
        layout = Layout(MEMORY, 4096, b)
        layout.alloc("a", 64, role="data")
        b.write(0, 0, 8)
        with self.assertRaisesRegex(GenerationError, "after the first record"):
            layout.alloc("b", 64, role="data")

    def test_cli_and_replay(self):
        out = self.temp / "out"
        run = subprocess.run([sys.executable, str(HERE / "generate.py"), "--preset", str(PRESETS / "bfs-tiny.yml"),
                              "--config", str(TINY_CONFIG), "--seed", "1", "--out-root", str(out),
                              "--range-policies", "uncached"],
                             capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=""), cwd=ROOT)
        self.assertEqual(run.returncode, 0, run.stderr)
        directory = Path(run.stdout.strip())
        manifest = json.loads((directory / "manifest.json").read_text())
        self.assertEqual(manifest["range_policies"], "uncached")
        self.assertEqual(manifest["buffers"]["frontier"]["policy"], "hardware")
        data = (directory / "trace").read_bytes()
        # Each mode with the declarations applied, at the default R = 4, which divides buffer_align.
        for mode in ("line", "region", "dual"):
            with self.subTest(mode=mode):
                text = TINY_CONFIG.read_text().replace("mode: line", f"mode: {mode}")
                path = self.temp / f"{mode}.yml"
                path.write_text(text.replace("range_policy: none", "range_policy: trace"))
                counters = replay(self, path, data)
                self.assertEqual(counters["read_ops"] + counters["write_ops"] + counters["handoff_ops"],
                                 manifest["records"])


DLRM_PRESENT = (dlrm_indices.DATA_DIR / dlrm_indices.DATA_FILE).exists()
NEEDS_DLRM = unittest.skipUnless(DLRM_PRESENT, "converted DLRM indices not present; see "
                                 "workloads/generators/README.md, Real DLRM indices")
# Lookups per sample of three tables: table 1 has the most (5); tables 0 and 2 tie at 4,
# so the lower number, 0, comes second.
SMALL_DLRM = [[[5, 1], [1], [], [9]], [[2], [2, 3], [7], [2]], [[4, 4], [4], [0], []]]


class DlrmIndicesTest(TempDir):
    """dlrm_indices.py and embed_zipf's `dlrm_tables` and `row_bytes`, on a made-up input."""

    def convert(self, tables=SMALL_DLRM, kept_tables=2, kept_samples=3):
        import numpy as np
        lengths = np.array([[len(s) for s in t] for t in tables], dtype=np.int32)
        flat = [i for t in tables for s in t for i in s]
        offsets = np.concatenate([[0], np.cumsum(lengths.ravel())]).astype(np.int64)
        for name, array in (("indices", np.array(flat, dtype=np.float32)), ("offsets", offsets),
                            ("lengths", lengths)):
            np.save(self.temp / f"{name}.npy", array)
        with mock.patch.multiple(dlrm_indices, TABLES=kept_tables, SAMPLES=kept_samples):
            return dlrm_indices.convert(self.temp, self.temp / dlrm_indices.DATA_FILE)

    def text(self):
        with gzip.open(self.temp / dlrm_indices.DATA_FILE, "rt") as f:
            return f.read()

    def test_convert_keeps_the_tables_with_most_lookups_and_is_repeatable(self):
        digest = self.convert()
        self.assertEqual(self.convert(), digest)
        lines = self.text().splitlines()
        self.assertEqual(lines[2:], ["samples 3 of 4", lines[3],
                                     "table 1 lookups_all 5 lookups_kept 4", "2", "2 3", "7",
                                     "table 0 lookups_all 4 lookups_kept 3", "5 1", "1", ""])
        self.assertEqual(dlrm_indices.parse(self.text()),
                         [(1, [[2], [2, 3], [7]]), (0, [[5, 1], [1], []])])

    def test_convert_rejects_indices_that_are_not_whole(self):
        import numpy as np
        self.convert()
        np.save(self.temp / "indices.npy", np.array([5, 1.5, 1, 9, 2, 2, 3, 7, 2, 4, 4, 4, 0],
                                                    dtype=np.float32))
        with mock.patch.multiple(dlrm_indices, TABLES=2, SAMPLES=3), \
                self.assertRaisesRegex(GenerationError, "whole number"):
            dlrm_indices.convert(self.temp, self.temp / "out.gz")

    def test_parser_is_strict(self):
        self.convert()
        good = self.text()
        for bad in (good[:-1], good.replace("dlrm-indices 1", "dlrm-indices 2"),
                    good.replace("\n2 3\n", "\n2 x\n"), good.replace("\n2 3\n", "\n2  3\n"),
                    good.replace("lookups_kept 4", "lookups_kept 5"), good + "1\n"):
            with self.subTest(bad=bad[-40:]), self.assertRaises(GenerationError):
                dlrm_indices.parse(bad)

    def test_lookups_check_the_pin_and_keep_sample_order(self):
        with self.assertRaisesRegex(GenerationError, "missing"):
            dlrm_indices.lookups(1, 1, self.temp)
        digest = self.convert()
        with self.assertRaisesRegex(GenerationError, "not the pinned"):
            dlrm_indices.lookups(1, 1, self.temp)
        with mock.patch.object(dlrm_indices, "DATA_SHA256", digest):
            stream, details = dlrm_indices.lookups(2, 7, self.temp)
            self.assertEqual(stream, [(0, 2), (1, 5), (1, 1), (0, 2), (0, 3), (1, 1), (0, 7)])
            self.assertEqual(details["tables"], [1, 0])
            self.assertEqual(dlrm_indices.lookups(1, 3, self.temp)[0], [(0, 2), (0, 2), (0, 3)])
            for tables, count in ((3, 1), (0, 1), (2, 8)):
                with self.subTest(tables=tables, count=count), self.assertRaises(GenerationError):
                    dlrm_indices.lookups(tables, count, self.temp)

    def build_dlrm(self, **override):
        digest = self.convert()
        settings = dict(table_lines=0, zipf_exponent_percent=0, dlrm_tables=2, steps=2,
                        updates_per_step=1, gathers_per_step=2, row_bytes=96) | override
        with mock.patch.multiple(dlrm_indices, DATA_DIR=self.temp, DATA_SHA256=digest):
            return build("embed_zipf-tiny", **settings)

    def test_rows_follow_the_real_lookups(self):
        # The first 6 lookups map to rows 0 3 2 0 1 2 (table 1's indices 2, 3 are rows 0, 1;
        # table 0's 1, 5 are rows 2, 3). Each step: one update, then two gathers.
        data, fields = self.build_dlrm()
        table = fields["buffers"]["table"]
        self.assertEqual(table["bytes"], 384)  # 4 rows of 96 bytes
        self.assertEqual(fields["input_data"]["rows_per_table"], [2, 2])
        self.assertIs(fields["synthetic"], True)
        gathers = [a for agent, op, a, _ in accesses(data) if agent == 1 and op == "READ"]
        self.assertEqual(len(gathers), 4 * 12)
        self.assertEqual([(a - table["base"]) // 96 for a in gathers[::12]], [3, 2, 1, 2])
        self.assertEqual(gathers[:12], list(range(table["base"] + 288, table["base"] + 384, 8)))
        table_writes = [a for agent, op, a, _ in accesses(data) if agent == 0 and op == "WRITE"
                        and table["base"] <= a < table["base"] + table["bytes"]]
        # The table's first write, then one update of row 0 each step.
        self.assertEqual(len(table_writes), 384 // 8 + 2)
        self.assertTrue(all(a < table["base"] + 96 for a in table_writes[-2:]))
        counters = replay(self, TINY_CONFIG, data)
        self.assertEqual(counters["read_ops"] + counters["write_ops"] + counters["handoff_ops"],
                         fields["records"])

    def test_row_handoffs_cover_the_updated_line_only(self):
        data, fields = self.build_dlrm(structure_handoffs=0, row_bytes=128)
        table = fields["buffers"]["table"]["base"]
        handed = [(addr, n) for agent, op, addr, n, *_ in ops(data)
                  if op == "HANDOFF" and agent == 0 and n == LINE]
        self.assertTrue(handed)
        self.assertTrue(all(table <= addr < table + 2 * LINE for addr, _ in handed))
        replay(self, TINY_CONFIG, data)

    def test_one_line_rows_are_the_off_value(self):
        self.assertEqual(build("embed_zipf-tiny", row_bytes=LINE)[0], build("embed_zipf-tiny")[0])
        wide, fields = build("embed_zipf-tiny", row_bytes=96)
        self.assertEqual(fields["buffers"]["table"]["bytes"], 16 * 96)
        replay(self, TINY_CONFIG, wide)

    def test_rejects_bad_settings(self):
        for override in ({"row_bytes": 12}, {"table_lines": 16}, {"zipf_exponent_percent": 90}):
            with self.subTest(override=override), self.assertRaises(GenerationError):
                self.build_dlrm(**override)

    @NEEDS_DLRM
    def test_tiny_preset_uses_the_pinned_file_and_replays(self):
        data, fields = build("embed_zipf-dlrm-tiny")
        self.assertEqual(hashlib.sha256(data).hexdigest(),
                         "73aa33de14acd8581b9a18d4bb9d07042e7931d6eb0854cb22ef5ef6dca4b60e")
        self.assertEqual(fields["input_data"]["converted_sha256"], dlrm_indices.DATA_SHA256)
        self.assertEqual(fields["input_data"]["sha256"], dlrm_indices.SOURCE["sha256"])
        self.assertNotEqual(build("embed_zipf-dlrm-tiny", seed=1)[0], data)
        replay(self, TINY_CONFIG, data)
        replay(self, SOFTWARE_CONFIG, data)


if __name__ == "__main__":
    unittest.main(verbosity=2)
