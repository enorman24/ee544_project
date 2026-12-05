#!/usr/bin/env python3
"""Integration tests for model_runner, run_model.py and model_build_info.py.

Run through `make model-test` or `make model-runner-test`, which build
everything first and export DGC_MODEL_RUNNER / DGC_MODEL_BUILD_INFO. Tests use
temporary inputs and output roots; real sources and runs/ are never modified.
The Make-level tests re-run `make` in the repository: model-build must then be
a no-op, and model-run (with a temporary output root) only reuses that build.
"""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNNER = Path(os.environ.get("DGC_MODEL_RUNNER", ROOT / "build/model/model_runner"))
BUILD_INFO = Path(os.environ.get("DGC_MODEL_BUILD_INFO", str(RUNNER) + ".build.json"))
CONFIG = ROOT / "configs/default.yml"
TRACE = ROOT / "workloads/tests/producer-consumer-v1.trace"
OPCODES = ["GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM", "ReleaseAck", "ProbeS",
           "ProbeI", "ProbeData", "ProbeDone", "FwdData", "Commit", "CommitAck", "MemRead", "MemWrite",
           "MemData", "MemAck", "ReadNC", "WriteNC", "DataNC", "AckNC"]
TRAFFIC_CAUSES = ["coherence", "cache_replacement", "directory_replacement", "split_replacement",
                  "software", "prefetch"]
LINKS = ["cache_to_directory", "directory_to_cache", "cache_to_cache", "directory_to_memory",
         "memory_to_directory"]
TRAFFIC_COUNTS = ["messages", "control_bytes", "payload_bytes", "logical_bytes"]


def traffic(by_opcode, by_link):
    """Traffic objects that are 0 except the given (messages, control, payload, logical) counts."""
    def counts(values):
        return dict(zip(TRAFFIC_COUNTS, values))
    return {
        "traffic_by_opcode": {op: {cause: counts(by_opcode.get((op, cause), (0, 0, 0, 0)))
                                   for cause in TRAFFIC_CAUSES} for op in OPCODES},
        "traffic_by_link": {link: counts(by_link.get(link, (0, 0, 0, 0))) for link in LINKS},
    }


# Hand counts from workloads/tests/README.md (Traffic, producer/consumer).
HANDOFF_COUNTERS = {
    "read_ops": 3, "write_ops": 2, "handoff_ops": 2, "cache_read_hits": 1,
    "cache_write_hits": 0, "cache_data_misses": 3, "cache_permission_misses": 1,
    "directory_demand_lookups": 4, "directory_release_lookups": 0,
    "memory_line_reads": 4, "memory_line_writes": 2, "downgraded_lines": 2,
    "invalidated_lines": {"coherence": 1, "cache_replacement": 0, "directory_replacement": 0,
                          "split_replacement": 0, "software": 0},
    "dirty_writeback_lines": {"coherence": 2, "cache_replacement": 0, "directory_replacement": 0,
                              "split_replacement": 0, "software": 0},
    "false_invalidated_lines": 0, "collateral_downgraded_lines": 0,
    "line_directory_evictions": 0, "region_directory_evictions": 0,
    "peak_line_entries_live": 1, "peak_region_entries_live": 0,
    "split_line_allocations": 0, "split_owner_transfers": 0,
    "forwarded_lines": 0, "permission_only_grants": 0, "silent_evictions": 0, "empty_probe_targets": 0,
    **traffic({("GetS", "coherence"): (2, 20, 0, 20), ("GetM", "coherence"): (2, 20, 0, 20),
                ("GrantS", "coherence"): (2, 20, 128, 148), ("GrantM", "coherence"): (2, 20, 128, 148),
                ("ProbeS", "coherence"): (2, 20, 0, 20), ("ProbeI", "coherence"): (1, 10, 0, 10),
                ("ProbeData", "coherence"): (2, 20, 128, 148), ("ProbeDone", "coherence"): (3, 30, 0, 30),
                ("Commit", "coherence"): (4, 40, 0, 40), ("CommitAck", "coherence"): (4, 40, 0, 40),
                ("MemRead", "coherence"): (4, 40, 0, 40), ("MemWrite", "coherence"): (2, 20, 128, 148),
                ("MemData", "coherence"): (4, 40, 256, 296), ("MemAck", "coherence"): (2, 20, 0, 20)},
               {"cache_to_directory": (13, 130, 128, 258), "directory_to_cache": (11, 110, 256, 366),
                "directory_to_memory": (6, 60, 128, 188), "memory_to_directory": (6, 60, 256, 316)}),
}
# The same trace in region mode uses only the region table and sends the same
# messages: each probe's region holds only the target line.
REGION_COUNTERS = dict(HANDOFF_COUNTERS, peak_line_entries_live=0, peak_region_entries_live=1)
# Hand counts from workloads/tests/README.md (Miss causes, existing test
# traces); the same in line and region mode.
HANDOFF_MODEL_ONLY = {
    "data_miss_causes": {"cold": 2, "cache_replacement": 0, "coherence": 1, "false_invalidation": 0,
                         "directory_replacement": 0, "split_replacement": 0, "software": 0,
                         "self_invalidation": 0, "mode_switch": 0},
    "permission_miss_causes": {"shared_grant": 1, "coherence": 0, "collateral_downgrade": 0,
                               "sharer_present": 0, "region_sharer": 0},
    "bypass_eligible_lookups": 0, "owner_region_lookups": 0,
    "bypass": {"bypassed_misses": 0, "bypass_grants": 0, "bypass_grants_refused": 0,
               "bypass_revocations": {"split": 0, "region_replacement": 0}, "bypass_stale_probes": 0,
               "bypass_sweep_probes": 0, "bypass_unseen_releases": 0, "bypass_table_evictions": 0,
               "bypass_filter_skips": 0, "bypass_grants_filtered": 0, "bypass_filter_clears": 0},
    "dual_variant": {"line_entry_merges": 0, "unmerged_single_sharer_victims": 0, "merged_line_upgrades": 0,
                     "pool_peak_entries_live": 0, "region_entries_evicted_by_splits": 0,
                     "line_entries_evicted_by_region_allocations": 0},
    # One search per demand lookup (docs/metrics.md, Table searches).
    "directory_line_probes": {"demand": 4, "release": 0, "internal": 0},
    "directory_region_probes": {"demand": 0, "release": 0, "internal": 0},
    "unused_prefetched_lines": 0,
    "hidden_filter": {"hidden_victims": 0, "hidden_victim_copies": 0, "hidden_overflow_victims": 0,
                      "hidden_releases": 0, "hidden_searches": 0, "hidden_search_holders": 0,
                      "hidden_requester_copies": 0, "hidden_empty_searches": 0, "hidden_line_allocations": 0,
                      "peak_hidden_copies": 0},
    "uncached_reads": 0, "uncached_writes": 0, "self_invalidated_lines": 0,
    # Only seq 0's write misses with no copy in the other cache.
    "oracle_line_private_misses": 1,
    "oracle_region_private_misses": 1,
    # One line, cached and tracked by one entry after each of the 7 records.
    "line_entries_live_sum": 7, "region_entries_live_sum": 0, "cached_lines_live_sum": 7,
    "cached_regions_live_sum": 7, "line_entry_allocations": 1, "region_entry_allocations": 0,
    "directory_victims_empty": {"line": 0, "region": 0},
    "region_victim_cached_lines": {"zero": 0, "one": 0, "two": 0, "three_or_more": 0},
    # The CPU writes (cold), reads (hit) and rereads (coherence); the accel reads (cold) and writes.
    "demand_by_role": {
        "cpu": {"read_ops": 2, "write_ops": 1, "cache_data_misses": 2, "cache_permission_misses": 0,
                "directory_demand_lookups": 2,
                "data_miss_causes": {"cold": 1, "cache_replacement": 0, "coherence": 1, "false_invalidation": 0,
                                     "directory_replacement": 0, "split_replacement": 0, "software": 0,
                                     "self_invalidation": 0, "mode_switch": 0},
                "permission_miss_causes": {"shared_grant": 0, "coherence": 0, "collateral_downgrade": 0,
                                           "sharer_present": 0, "region_sharer": 0}},
        "accelerator": {"read_ops": 1, "write_ops": 1, "cache_data_misses": 1, "cache_permission_misses": 1,
                        "directory_demand_lookups": 2,
                        "data_miss_causes": {"cold": 1, "cache_replacement": 0, "coherence": 0,
                                             "false_invalidation": 0, "directory_replacement": 0,
                                             "split_replacement": 0, "software": 0, "self_invalidation": 0,
                                             "mode_switch": 0},
                        "permission_miss_causes": {"shared_grant": 1, "coherence": 0, "collateral_downgrade": 0,
                                                   "sharer_present": 0, "region_sharer": 0}}},
    # The accelerator's own GetS, GetM and Commits up and its grants and CommitAcks down; the
    # CPU's reread probes the accelerator: ProbeS down, ProbeData and ProbeDone up.
    "accelerator_link": {
        role: {link: dict(zip(("messages", "payload_bytes", "logical_bytes"), counts.get(link, (0, 0, 0))))
               for link in ("cache_to_directory", "directory_to_cache", "cache_to_cache", "directory_to_memory",
                            "memory_to_directory")}
        for role, counts in (("cpu", {"cache_to_directory": (2, 64, 84), "directory_to_cache": (1, 0, 10)}),
                             ("accelerator", {"cache_to_directory": (4, 0, 40),
                                              "directory_to_cache": (4, 128, 168)}))},
    "accelerator_back_invalidations": {"cpu": 0, "accelerator": 0},
    "region_entry_allocations_by_role": {"cpu": 0, "accelerator": 0},
    "splits_by_role": {role: {"cpu_owner": 0, "accelerator_owner": 0} for role in ("cpu", "accelerator")},
    "split_owner_transfers_by_role": {role: {"cpu_owner": 0, "accelerator_owner": 0}
                                      for role in ("cpu", "accelerator")},
    "region_victims_changed": 0,
    # A trace with no declarations puts every count under hardware (docs/metrics.md,
    # Range policy counters).
    "by_declared_policy": {
        "hardware": {"read_ops": 3, "write_ops": 2, "cache_data_misses": 3, "cache_permission_misses": 1,
                     "directory_demand_lookups": 4, "messages": 36, "logical_bytes": 1128,
                     "cached_lines_live_sum": 7},
        "software": dict.fromkeys(("read_ops", "write_ops", "cache_data_misses", "cache_permission_misses",
                                   "directory_demand_lookups", "messages", "logical_bytes",
                                   "cached_lines_live_sum"), 0),
        "uncached": dict.fromkeys(("read_ops", "write_ops", "cache_data_misses", "cache_permission_misses",
                                   "directory_demand_lookups", "messages", "logical_bytes",
                                   "cached_lines_live_sum"), 0),
        "software_handoff_ops": 0},
    "pool_walk": dict.fromkeys(("free_slot", "free_slot_after_move", "victim", "victim_after_move", "expansions"), 0),
    "mode_switch": {"switches": 0, "recalled_entries": {"line": 0, "region": 0}, "invalidated_lines": 0,
                    "dirty_writeback_lines": 0, "empty_probe_targets": 0,
                    "traffic_by_link": {link: dict.fromkeys(("messages", "payload_bytes", "logical_bytes"), 0)
                                        for link in ("cache_to_directory", "directory_to_cache", "cache_to_cache",
                                                     "directory_to_memory", "memory_to_directory")}},
}
# Region mode searches only its region table, and its one entry is a region entry.
REGION_MODEL_ONLY = dict(HANDOFF_MODEL_ONLY, directory_line_probes=HANDOFF_MODEL_ONLY["directory_region_probes"],
                         directory_region_probes=HANDOFF_MODEL_ONLY["directory_line_probes"],
                         line_entries_live_sum=0, region_entries_live_sum=7,
                         line_entry_allocations=0, region_entry_allocations=1)
NO_WARMUP = {"records": 0, "read_ops": 0, "write_ops": 0, "handoff_ops": 0}
# The integer counts of each demand_by_role object, before its two cause objects.
ROLE_KEYS = ("read_ops", "write_ops", "cache_data_misses", "cache_permission_misses", "directory_demand_lookups")


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def python(script, *args, **kwargs):
    env = dict(os.environ, PYTHONPATH="")
    return subprocess.run([sys.executable, str(ROOT / "scripts" / script), *map(str, args)],
                          capture_output=True, text=True, env=env, **kwargs)


class RunnerTest(unittest.TestCase):
    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="dgc runner 'test' ")).resolve()
        self.addCleanup(shutil.rmtree, self.temp)
        self.out = self.temp / "out root"

    def write(self, name, data):
        path = self.temp / name
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
        return path

    def run_model(self, config=CONFIG, trace=TRACE, binary=RUNNER, build_info=BUILD_INFO,
                  manifest=None, full_check_every=None, extra=(), cxl_traffic=False):
        extra = tuple(extra) + (() if manifest is None else ("--trace-manifest", manifest))
        if full_check_every is not None:
            extra += ("--full-check-every", full_check_every)
        if cxl_traffic:
            extra += ("--cxl-traffic",)
        return python("run_model.py", "--binary", binary, "--build-info", build_info,
                      "--config", config, "--trace", trace, "--output-root", self.out, *extra)

    def generated(self):
        """A generated handoff-tiny trace and manifest in the temp directory."""
        env = dict(os.environ, PYTHONPATH="")
        process = subprocess.run(
            [sys.executable, str(ROOT / "workloads/generators/generate.py"), "--preset",
             str(ROOT / "workloads/generators/presets/handoff-tiny.yml"), "--config", str(CONFIG),
             "--seed", "4", "--out-root", str(self.temp / "gen")],
            capture_output=True, text=True, env=env)
        self.assertEqual(process.returncode, 0, process.stderr)
        run = Path(process.stdout.strip())
        return run / "trace", run / "manifest.json"

    def test_trace_manifest_recorded(self):
        trace, manifest = self.generated()
        path, result = self.succeed(trace=trace, manifest=manifest)
        provenance = result["provenance"]
        self.assertEqual(provenance["trace_generator"], json.loads(manifest.read_text()))
        self.assertEqual(provenance["trace_generator"]["seed"], 4)
        captured = provenance["inputs"]["trace_manifest"]
        self.assertEqual(captured["sha256"], sha256(manifest))
        self.assertEqual(sha256(path.parent / captured["captured_path"]), sha256(manifest))
        self.assertEqual(result["completed_records"], provenance["trace_generator"]["records"])

    def test_rejected_trace_manifest(self):
        trace, manifest = self.generated()
        _, failure = self.reject("does not match its manifest", manifest=manifest)
        self.assertEqual(failure["stage"], "trace_manifest")
        self.reject("unreadable trace manifest", trace=trace,
                    manifest=self.write("broken manifest.json", "{"))
        data = json.loads(manifest.read_text())
        changed = json.loads(json.dumps(data))
        changed["geometry"]["line_bytes"] = 128
        _, failure = self.reject("generated for line_bytes", trace=trace,
                                 manifest=self.write("line_bytes.json", json.dumps(changed)))
        self.assertEqual(failure["stage"], "trace_manifest")
        for field, other in (("agent_count", 3), ("cpu_agents", 2)):
            wrong = dict(data, agents=dict(data["agents"], **{field: other}))
            _, failure = self.reject(f"generated with {field}", trace=trace,
                                     manifest=self.write("agents.json", json.dumps(wrong)))
            self.assertEqual(failure["stage"], "trace_manifest")
        # range_policies is optional; a value it cannot have is rejected.
        _, failure = self.reject("range_policies must be", trace=trace, manifest=self.write(
            "ranges.json", json.dumps(dict(data, range_policies="hardware"))))
        self.assertEqual(failure["stage"], "trace_manifest")
        # Forged, incomplete or mistyped manifests never reach result.json.
        forged = [("schema_version", v) for v in (2, True, 1.0)]
        forged += [("synthetic", 1), ("synthetic", None), ("pattern", ""), ("seed", -1),
                   ("generator_version", "1"), ("parameters", []), ("config", {}),
                   ("record_counts", {"READ": 1}), ("generator_source", {}),
                   ("agents", {"agent_count": 2})]
        for key, value in forged:
            with self.subTest(key=key, value=value):
                _, failure = self.reject(f"missing or invalid {key}", trace=trace, manifest=self.write(
                    "forged.json", json.dumps(dict(data, **{key: value}))))
                self.assertEqual(failure["stage"], "trace_manifest")
        for key in ("pattern", "description", "trace"):
            missing = {k: v for k, v in data.items() if k != key}
            self.reject(f"missing or invalid {key}", trace=trace,
                        manifest=self.write("missing key.json", json.dumps(missing)))
        self.reject("expected a JSON object", trace=trace, manifest=self.write("list.json", "[]"))
        counts = dict(data, record_counts=dict(data["record_counts"], READ=0))
        run, failure = self.reject("record_counts differ", trace=trace,
                                   manifest=self.write("counts.json", json.dumps(counts)))
        self.assertEqual(failure["provenance"]["trace_generator"]["record_counts"]["READ"], 0)
        self.assertTrue((run / "model_runner").exists())  # every input still captured
        self.reject("capture", trace=trace, manifest=self.temp / "missing.json")

    def test_real_trace_manifest(self):
        # `synthetic: false` is accepted only with the program and tracer that
        # made the trace, so flipping a generator manifest's label is rejected.
        trace, manifest = self.generated()
        data = json.loads(manifest.read_text())
        flipped = dict(data, synthetic=False)
        _, failure = self.reject("missing or invalid program, tracer", trace=trace,
                                 manifest=self.write("flipped.json", json.dumps(flipped)))
        self.assertEqual(failure["stage"], "trace_manifest")
        real = dict(flipped, program={"name": "p", "source_sha256": "1" * 64, "binary_sha256": "2" * 64},
                    tracer={"tool": "valgrind --tool=lackey", "version": "valgrind-3.22.0"})
        _, result = self.succeed(trace=trace, manifest=self.write("real.json", json.dumps(real)))
        self.assertIs(result["provenance"]["trace_generator"]["synthetic"], False)
        for key, value in (("program", dict(real["program"], binary_sha256="")),
                           ("tracer", {"tool": "valgrind --tool=lackey"})):
            with self.subTest(key=key):
                self.reject(f"missing or invalid {key}", trace=trace,
                            manifest=self.write("bad real.json", json.dumps(dict(real, **{key: value}))))

    def succeed(self, **kwargs):
        process = self.run_model(**kwargs)
        self.assertEqual(process.returncode, 0, process.stderr)
        path = Path(process.stdout.strip())
        self.assertEqual(path.name, "result.json")
        self.assertEqual(path.parent.parent, self.out)
        return path, json.loads(path.read_text())

    def reject(self, context, **kwargs):
        before = sorted(self.out.glob("*")) if self.out.exists() else []
        process = self.run_model(**kwargs)
        self.assertNotEqual(process.returncode, 0)
        self.assertEqual(process.stdout, "")
        self.assertIn(context, process.stderr)
        runs = [run for run in sorted(self.out.glob("*")) if run not in before]
        self.assertEqual(len(runs), 1)
        self.assertFalse((runs[0] / "result.json").exists())
        failure = json.loads((runs[0] / "failure.json").read_text())
        self.assertEqual(failure["status"], "failure")
        return runs[0], failure

    def test_raw_cli_handoff(self):
        process = subprocess.run([str(RUNNER), "--config", str(CONFIG), "--trace", str(TRACE)],
                                 capture_output=True, text=True)
        self.assertEqual(process.returncode, 0, process.stderr)
        result = json.loads(process.stdout)
        self.assertEqual(result["counters"], HANDOFF_COUNTERS)
        self.assertNotIn("provenance", result)
        self.assertNotIn("cxl_traffic", result)
        for args in ([], ["--config", str(CONFIG)], ["--config", "a", "--config", "b", "--trace", "c"],
                     ["--config", str(CONFIG), "--trace", str(TRACE), "--extra"], ["--trace"]):
            process = subprocess.run([str(RUNNER), *args], capture_output=True, text=True)
            self.assertEqual(process.returncode, 2, args)
            self.assertEqual(process.stdout, "")

    def test_cxl_traffic_counts_both_directions(self):
        _, result = self.succeed(cxl_traffic=True)
        self.assertEqual(result["counters"], HANDOFF_COUNTERS)
        self.assertIn("--cxl-traffic", result["provenance"]["invocation"]["runner_argv"])
        link = result["cxl_traffic"]
        self.assertEqual(link["host_to_device_payload_bytes"], 128)
        self.assertEqual(link["device_to_host_payload_bytes"], 64)
        nonzero = {(op, cause): value for op, causes in link["events_by_opcode"].items()
                   for cause, value in causes.items() if value}
        self.assertEqual(nonzero, {(op, "coherence"): 1 for op in (
            "GetS", "GetM", "GrantS", "GrantM", "ProbeS", "ProbeDone", "ProbeData")})

    def test_cxl_home_device_mirrors_the_count(self):
        # Device-homed, the CPU's events cross: its GetM and GrantM (seq 0), the probe of it
        # at seq 3 (ProbeS, ProbeData, ProbeDone) and seq 4 (ProbeI, ProbeDone), and its GetS
        # and GrantS (seq 6). The accelerator's own requests and grants stay local.
        _, result = self.succeed(cxl_traffic=True, extra=("--cxl-home", "device"))
        self.assertEqual(result["counters"], HANDOFF_COUNTERS)
        self.assertEqual(result["provenance"]["invocation"]["runner_argv"][-3:],
                         ["--cxl-traffic", "--cxl-home", "device"])
        link = result["cxl_traffic"]
        self.assertEqual(list(link)[0], "home")
        self.assertEqual(link["home"], "device")
        self.assertEqual((link["host_to_device_payload_bytes"], link["device_to_host_payload_bytes"]), (64, 128))
        self.assertEqual({op: sum(causes.values()) for op, causes in link["events_by_opcode"].items()
                          if any(causes.values())},
                         {"GetS": 1, "GetM": 1, "GrantS": 1, "GrantM": 1, "ProbeS": 1, "ProbeI": 1,
                          "ProbeData": 1, "ProbeDone": 2})
        _, result = self.succeed(cxl_traffic=True, extra=("--cxl-home", "host"))
        self.assertEqual(result["cxl_traffic"]["home"], "host")
        self.assertEqual((result["cxl_traffic"]["host_to_device_payload_bytes"],
                          result["cxl_traffic"]["device_to_host_payload_bytes"]), (128, 64))

    def test_cxl_home_needs_the_cxl_count(self):
        for home in ("host", "device"):
            process = self.run_model(extra=("--cxl-home", home))
            self.assertEqual(process.returncode, 2)
            self.assertIn("--cxl-home needs --cxl-traffic", process.stderr)
        process = self.run_model(extra=("--cxl-home", "both"), cxl_traffic=True)
        self.assertEqual(process.returncode, 2)
        for args in (["--cxl-home", "device"], ["--cxl-traffic", "--cxl-home", "both"],
                     ["--cxl-traffic", "--cxl-home"]):
            process = subprocess.run([str(RUNNER), "--config", str(CONFIG), "--trace", str(TRACE), *args],
                                     capture_output=True, text=True)
            self.assertEqual(process.returncode, 2, args)
            self.assertEqual(process.stdout, "")
        region = self.write("region.yml", CONFIG.read_text().replace("mode: line", "mode: region"))
        run, _ = self.reject("runner exited", config=region, cxl_traffic=True, extra=("--cxl-home", "device"))
        self.assertIn("CXL traffic requires line or dual mode", (run / "stderr.log").read_text())

    def test_cxl_traffic_skips_the_warmup(self):
        # Records 0-4 are the warm-up; only record 6's snoop of the accelerator is counted.
        _, result = self.succeed(cxl_traffic=True, extra=("--warmup-records", 5))
        link = result["cxl_traffic"]
        self.assertEqual((link["host_to_device_payload_bytes"], link["device_to_host_payload_bytes"]), (0, 64))
        self.assertEqual({op: sum(causes.values()) for op, causes in link["events_by_opcode"].items()
                          if any(causes.values())}, {"ProbeS": 1, "ProbeData": 1, "ProbeDone": 1})

    def test_cxl_traffic_dual_split_and_cpu_only(self):
        config = ROOT / "configs/dual/dual-default.yml"
        trace = ROOT / "workloads/tests/dual-split-write-v1.trace"
        _, result = self.succeed(config=config, trace=trace, cxl_traffic=True)
        link = result["cxl_traffic"]
        self.assertEqual(result["counters"]["split_line_allocations"], 1)
        self.assertEqual(link["host_to_device_payload_bytes"], 64)
        self.assertEqual(link["device_to_host_payload_bytes"], 0)
        self.assertEqual({op: sum(causes.values()) for op, causes in link["events_by_opcode"].items()
                          if any(causes.values())}, {"GetM": 1, "GrantM": 1})
        local = self.write("local.trace", "\n".join(trace.read_text().splitlines()[:-2]) + "\n")
        _, result = self.succeed(config=config, trace=local, cxl_traffic=True)
        link = result["cxl_traffic"]
        self.assertEqual(link["host_to_device_payload_bytes"], 0)
        self.assertEqual(link["device_to_host_payload_bytes"], 0)
        self.assertFalse(any(value for causes in link["events_by_opcode"].values()
                             for value in causes.values()))

    def test_cxl_traffic_remote_directory_replacement(self):
        config = self.write("one-entry.yml", CONFIG.read_text()
                            .replace("directory_line_entries: 16", "directory_line_entries: 1")
                            .replace("directory_line_ways: 16", "directory_line_ways: 1"))
        trace = self.write("replacement.trace",
                           "DGTRACE 1\n0 1 WRITE 0x1000 8 0x1 -\n1 0 WRITE 0x1040 8 0x2 -\n")
        _, result = self.succeed(config=config, trace=trace, cxl_traffic=True)
        link = result["cxl_traffic"]
        self.assertEqual(link["device_to_host_payload_bytes"], 64)
        for op in ("ProbeI", "ProbeDone", "ProbeData"):
            self.assertEqual(link["events_by_opcode"][op]["directory_replacement"], 1)
            self.assertEqual(link["events_by_opcode"][op]["coherence"], 0)

    def test_cxl_traffic_rejects_unsupported_config(self):
        config = self.write("region.yml", CONFIG.read_text().replace("mode: line", "mode: region"))
        run, _ = self.reject("runner exited", config=config, cxl_traffic=True)
        self.assertIn("CXL traffic requires line or dual mode", (run / "stderr.log").read_text())
        bypass = self.write("bypass.yml", (ROOT / "configs/dual/dual-default.yml").read_text()
                            .replace("owner_bypass_entries: 0", "owner_bypass_entries: 4")
                            .replace("owner_bypass_ways: 1", "owner_bypass_ways: 4"))
        run, _ = self.reject("runner exited", config=bypass, cxl_traffic=True)
        self.assertIn("without the owner bypass", (run / "stderr.log").read_text())

    def test_handoff_result_and_provenance(self):
        path, result = self.succeed()
        self.assertEqual(result["schema_version"], 1)
        self.assertEqual((result["status"], result["backend"], result["mode"]), ("success", "model", "line"))
        self.assertEqual(result["measurement_scope"], "diagnostics_v4")
        self.assertEqual(result["completed_records"], 7)
        self.assertEqual(result["counters"], HANDOFF_COUNTERS)
        self.assertEqual(result["model_only_counters"], HANDOFF_MODEL_ONLY)
        self.assertEqual(result["warmup"], NO_WARMUP)
        self.assertEqual(list(result)[:7], ["schema_version", "status", "backend", "mode", "measurement_scope",
                                            "completed_records", "warmup"])
        self.assertEqual(len(result["configuration"]), 44)
        self.assertEqual(result["configuration"]["cpu_cache_lines"], 8)
        self.assertEqual(result["configuration"]["read_grant"], "shared")
        text = path.read_text()
        for word in ("latency", "cycle"):
            self.assertNotIn(word, text)
        provenance = result["provenance"]
        inputs = provenance["inputs"]
        run = path.parent
        self.assertEqual(inputs["config"]["sha256"], sha256(CONFIG))
        self.assertEqual(inputs["trace"]["sha256"], sha256(TRACE))
        self.assertEqual(inputs["trace"]["sha256"], sha256(run / inputs["trace"]["captured_path"]))
        self.assertEqual(inputs["config"]["original_path"], str(CONFIG))
        self.assertEqual(inputs["binary"]["sha256"], sha256(RUNNER))
        self.assertEqual(provenance["build"]["binary"]["sha256"], sha256(RUNNER))
        self.assertEqual(len(provenance["build"]["build_inputs"]["aggregate_sha256"]), 64)
        compiler = provenance["build"]["build_inputs"]["compiler"]
        self.assertIn("8.5", compiler["version"])
        self.assertTrue(Path(compiler["path"]).is_absolute())
        self.assertEqual(provenance["config_seed"], 0)
        self.assertEqual((provenance["timeseries_every"], provenance["event_log"]), (0, False))
        self.assertFalse((run / "timeseries.csv").exists() or (run / "events.jsonl").exists())
        self.assertEqual(provenance["trace_generator"], "unspecified")
        self.assertEqual(provenance["invocation"]["runner_argv"][0], str(run / "model_runner"))
        self.assertTrue((run / "stdout.log").exists() and (run / "stderr.log").exists())
        self.assertEqual(run.stat().st_mode & 0o777, 0o700)

    def test_shared_binary_is_run_in_place(self):
        shared = self.write("shared_runner", RUNNER.read_bytes())
        shared.chmod(0o700)
        process = python("run_model.py", "--binary", shared, "--shared-binary", "--build-info",
                         BUILD_INFO, "--config", CONFIG, "--trace", TRACE, "--output-root", self.out)
        self.assertEqual(process.returncode, 0, process.stderr)
        path = Path(process.stdout.strip())
        provenance = json.loads(path.read_text())["provenance"]
        self.assertFalse((path.parent / "model_runner").exists())
        self.assertEqual(provenance["inputs"]["binary"]["captured_path"], str(shared.resolve()))
        self.assertEqual(provenance["inputs"]["binary"]["sha256"], sha256(RUNNER))
        self.assertEqual(provenance["invocation"]["runner_argv"][0], str(shared.resolve()))
        # The manifest is still checked against the shared binary.
        shared.write_bytes(shared.read_bytes() + b"\0")
        process = python("run_model.py", "--binary", shared, "--shared-binary", "--build-info",
                         BUILD_INFO, "--config", CONFIG, "--trace", TRACE, "--output-root", self.out)
        self.assertNotEqual(process.returncode, 0)
        self.assertIn("does not match", process.stderr)

    def test_shared_trace_is_read_in_place(self):
        shared = self.write("shared.trace", TRACE.read_bytes())
        _, copied = self.succeed(trace=shared)
        path, result = self.succeed(trace=shared, extra=("--shared-trace",))
        trace = result["provenance"]["inputs"]["trace"]
        self.assertFalse((path.parent / "input.trace").exists())
        self.assertEqual(trace["captured_path"], str(shared.resolve()))
        self.assertEqual(trace["sha256"], sha256(TRACE))
        runner_argv = result["provenance"]["invocation"]["runner_argv"]
        self.assertEqual(runner_argv[runner_argv.index("--trace") + 1], str(shared.resolve()))
        self.assertEqual({k: v for k, v in result.items() if k != "provenance"},
                         {k: v for k, v in copied.items() if k != "provenance"})

    def test_full_check_interval(self):
        _, default = self.succeed()
        self.assertEqual(default["provenance"]["full_check_every"], 1)
        self.assertEqual(default["provenance"]["invocation"]["runner_argv"][-2:], ["--full-check-every", "1"])
        _, sparse = self.succeed(full_check_every="1000")
        self.assertEqual(sparse["provenance"]["full_check_every"], 1000)
        self.assertEqual(sparse["counters"], default["counters"])
        wrong = self.write("wrong.trace", "\n".join(TRACE.read_text().splitlines()[:-1] +
                                                    ["6 0 READ 0x1000 8 0x1 -"]) + "\n")
        _, failure = self.reject("read expectation", trace=wrong, full_check_every="1000")
        self.assertEqual(failure["provenance"]["full_check_every"], 1000)
        for bad in ("0", "-1", "x"):
            process = self.run_model(full_check_every=bad)
            self.assertEqual(process.returncode, 2, bad)
            raw = subprocess.run([str(RUNNER), "--config", str(CONFIG), "--trace", str(TRACE),
                                  "--full-check-every", bad], capture_output=True, text=True)
            self.assertEqual(raw.returncode, 2, bad)
            self.assertEqual(raw.stdout, "")

    def test_warmup_timeseries_and_event_log(self):
        trace, manifest = self.generated()
        _, full = self.succeed(trace=trace, manifest=manifest)
        process = python("run_model.py", "--binary", RUNNER, "--build-info", BUILD_INFO, "--config", CONFIG,
                         "--trace", trace, "--trace-manifest", manifest, "--output-root", self.out,
                         "--warmup-records", 3, "--timeseries-every", 4, "--event-log")
        self.assertEqual(process.returncode, 0, process.stderr)
        path = Path(process.stdout.strip())
        result = json.loads(path.read_text())
        provenance = result["provenance"]
        self.assertEqual((provenance["timeseries_every"], provenance["event_log"]), (4, True))
        self.assertEqual(provenance["invocation"]["runner_argv"][-8:-2],
                         ["--warmup-records", "3", "--timeseries-every", "4", "--timeseries",
                          str(path.parent / "timeseries.csv")])
        # The manifest's record counts are the counted and warm-up operations together.
        warmup = result["warmup"]
        self.assertEqual(warmup["records"], 3)
        self.assertEqual(warmup["read_ops"] + warmup["write_ops"] + warmup["handoff_ops"], 3)
        for op in ("read_ops", "write_ops", "handoff_ops"):
            self.assertEqual(result["counters"][op] + warmup[op], full["counters"][op])
        self.assertEqual(result["completed_records"], full["completed_records"])
        # Both files cover every record: the time series sums to the counters of
        # the run without warm-up, and the log's messages to its traffic.
        rows = (path.parent / "timeseries.csv").read_text().splitlines()
        header = rows[0].split(",")
        self.assertEqual(header[:3], ["window", "first_seq", "last_seq"])
        values = [dict(zip(header, map(int, row.split(",")))) for row in rows[1:]]
        self.assertEqual(len(values), (full["completed_records"] + 3) // 4)
        counters, model_only = full["counters"], full["model_only_counters"]
        for column in ("read_ops", "write_ops", "handoff_ops", "cache_data_misses", "directory_demand_lookups"):
            self.assertEqual(sum(v[column] for v in values), counters[column], column)
        self.assertEqual(sum(v["directory_line_probes"] for v in values),
                         sum(model_only["directory_line_probes"].values()))
        self.assertEqual(sum(v["messages"] for v in values),
                         sum(link["messages"] for link in counters["traffic_by_link"].values()))
        events = [json.loads(line) for line in (path.parent / "events.jsonl").read_text().splitlines()]
        self.assertEqual([e["seq"] for e in events], list(range(full["completed_records"])))
        self.assertEqual(list(events[0]), ["seq", "agent", "op", "address", "outcome", "miss_cause", "messages",
                                           "entries"])
        sent = {}
        for event in events:
            for message in event["messages"]:
                key = (message["opcode"], message["cause"])
                sent[key] = sent.get(key, 0) + 1
        for opcode, causes in counters["traffic_by_opcode"].items():
            for cause, traffic in causes.items():
                self.assertEqual(sent.get((opcode, cause), 0), traffic["messages"], (opcode, cause))
        # The runner refuses a warm-up as long as the trace, and the event log of
        # a trace over 50,000 records, before replay and before writing any file.
        run, _ = self.reject("warmup_records", trace=trace, manifest=None,
                             extra=("--warmup-records", 99999, "--timeseries-every", 4))
        self.assertFalse((run / "timeseries.csv").exists())
        long_trace = self.write("long.trace", "DGTRACE 1\n" + "".join(
            f"{seq} 0 READ 0x1000 8 - -\n" for seq in range(50001)))
        log = self.temp / "events.jsonl"
        raw = subprocess.run([str(RUNNER), "--config", str(CONFIG), "--trace", str(long_trace),
                              "--event-log", str(log)], capture_output=True, text=True)
        self.assertEqual(raw.returncode, 1)
        self.assertIn("event log", raw.stderr)
        self.assertFalse(log.exists())
        for bad in (["--timeseries-every", "4"], ["--timeseries", "x.csv"], ["--timeseries-every", "0",
                                                                            "--timeseries", "x.csv"],
                    ["--warmup-records", "-1"]):
            raw = subprocess.run([str(RUNNER), "--config", str(CONFIG), "--trace", str(TRACE), *bad],
                                 capture_output=True, text=True)
            self.assertEqual(raw.returncode, 2, bad)

    def test_trace_bytes_identify_runs(self):
        lf = TRACE.read_bytes()
        crlf = self.write("crlf.trace", lf.replace(b"\n", b"\r\n"))
        comment = self.write("comment.trace", lf + b"# trailing comment\n")
        hashes = {sha256(TRACE)}
        for trace in (crlf, comment):
            _, result = self.succeed(trace=trace)
            self.assertEqual(result["counters"], HANDOFF_COUNTERS)
            hashes.add(result["provenance"]["inputs"]["trace"]["sha256"])
        self.assertEqual(len(hashes), 3)

    def test_paths_with_spaces_and_quotes(self):
        folder = self.temp / "inputs with spaces 'single' \"double\" $HOME;"
        folder.mkdir()
        config = folder / "a b.yml"
        trace = folder / "c 'd'.trace"
        shutil.copy(CONFIG, config)
        shutil.copy(TRACE, trace)
        _, result = self.succeed(config=config, trace=trace)
        self.assertEqual(result["provenance"]["inputs"]["trace"]["original_path"], str(trace))

    def test_region_result(self):
        region = self.write("region.yml", CONFIG.read_text().replace("mode: line", "mode: region"))
        _, result = self.succeed(config=region)
        self.assertEqual(result["mode"], "region")
        self.assertEqual(result["configuration"]["mode"], "region")
        self.assertEqual(result["measurement_scope"], "diagnostics_v4")
        self.assertEqual(result["counters"], REGION_COUNTERS)
        self.assertEqual(result["model_only_counters"], REGION_MODEL_ONLY)
        sectored = self.write("sectored.yml", region.read_text().replace("region_entry: coarse",
                                                                         "region_entry: sectored"))
        _, result = self.succeed(config=sectored)
        self.assertEqual((result["mode"], result["configuration"]["region_entry"]), ("region", "sectored"))
        # The region fill's reads have their own traffic cause.
        fill = self.write("fill.yml", region.read_text().replace("region_fill: none", "region_fill: region"))
        _, result = self.succeed(config=fill)
        self.assertEqual(result["configuration"]["region_fill"], "region")
        self.assertGreater(result["counters"]["traffic_by_opcode"]["MemRead"]["prefetch"]["messages"], 0)

    def test_dual_result(self):
        dual = self.write("dual.yml", CONFIG.read_text().replace("mode: line", "mode: dual"))
        _, result = self.succeed(config=dual)
        self.assertEqual(result["mode"], "dual")
        self.assertEqual(result["configuration"]["mode"], "dual")
        variant = self.write("variant.yml", dual.read_text().replace("dual_merge: none", "dual_merge: lazy")
                             .replace("dual_pool_entries: 0", "dual_pool_entries: 8")
                             .replace("dual_pool_ways: 1", "dual_pool_ways: 8"))
        _, result = self.succeed(config=variant)
        self.assertEqual([result["configuration"][k] for k in ("dual_merge", "dual_pool_entries", "dual_pool_ways",
                                                               "dual_pool_index")],
                         ["lazy", 8, 8, "modulo"])
        self.assertGreater(result["model_only_counters"]["dual_variant"]["pool_peak_entries_live"], 0)
        # The hashed index follows dual_pool_ways in the echo (docs/metrics.md, Hashed pool index counters).
        hashed = self.write("hashed.yml", variant.read_text().replace("dual_pool_index: modulo", "dual_pool_index: hash"))
        _, result = self.succeed(config=hashed)
        keys = list(result["configuration"])
        self.assertEqual(keys[keys.index("dual_pool_ways") + 1], "dual_pool_index")
        self.assertEqual(result["configuration"]["dual_pool_index"], "hash")
        # The skewed pool is two more values (docs/metrics.md, Skewed pool counters); its walks
        # count every allocation, here a one-set pool of 8 ways under tree_plru.
        skewed = self.write("skewed.yml", hashed.read_text().replace("dual_pool_index: hash",
                                                                     "dual_pool_index: skew_relocate")
                            .replace("replacement: round_robin", "replacement: tree_plru"))
        _, result = self.succeed(config=skewed)
        self.assertEqual(result["configuration"]["dual_pool_index"], "skew_relocate")
        walk = result["model_only_counters"]["pool_walk"]
        model_only = result["model_only_counters"]
        self.assertEqual(walk["free_slot"] + walk["free_slot_after_move"] + walk["victim"] + walk["victim_after_move"],
                         model_only["line_entry_allocations"] + model_only["region_entry_allocations"])
        self.assertGreater(walk["free_slot"], 0)
        # The region victim probe follows dual_pool_index (docs/metrics.md, Region victim probe
        # counters) and leaves the bypass object 0.
        probe = self.write("probe.yml", variant.read_text().replace("region_victim_probe: per_line",
                                                                    "region_victim_probe: region"))
        _, result = self.succeed(config=probe)
        keys = list(result["configuration"])
        self.assertEqual(keys[keys.index("dual_region_owner") + 1], "region_victim_probe")
        self.assertEqual(result["configuration"]["region_victim_probe"], "region")
        self.assertEqual(result["model_only_counters"]["bypass"]["bypass_sweep_probes"], 0)
        # The region victim choice follows region_victim_probe (docs/metrics.md, Region victim
        # choice counters); region_victims_changed comes just before by_declared_policy, and
        # pool_walk is the last model-only key (docs/metrics.md, Skewed pool counters).
        choice = self.write("choice.yml", variant.read_text().replace("region_victim_choice: replacement",
                                                                      "region_victim_choice: fewest_lines"))
        _, result = self.succeed(config=choice)
        keys = list(result["configuration"])
        self.assertEqual(keys[keys.index("region_victim_probe") + 1], "region_victim_choice")
        self.assertEqual(result["configuration"]["region_victim_choice"], "fewest_lines")
        self.assertEqual(list(result["model_only_counters"])[-4:],
                         ["region_victims_changed", "by_declared_policy", "pool_walk", "mode_switch"])
        resync = self.write("resync.yml", dual.read_text().replace("owner_bypass_entries: 0", "owner_bypass_entries: 4")
                            .replace("owner_bypass_ways: 1", "owner_bypass_ways: 4")
                            .replace("bypass_resync: none", "bypass_resync: held_mask"))
        _, result = self.succeed(config=resync)
        self.assertEqual(result["configuration"]["bypass_resync"], "held_mask")
        self.assertEqual([result["configuration"][k] for k in ("bypass_filter_bits", "split_filter_bits",
                                                               "split_filter_period", "filter_hashes",
                                                               "hidden_filter_buckets", "hidden_filter_counter_bits")],
                         [0, 0, 1, 2, 0, 4])
        split = self.write("split.yml", resync.read_text().replace("split_filter_bits: 0", "split_filter_bits: 8")
                           .replace("split_filter_period: 1", "split_filter_period: 6"))
        _, result = self.succeed(config=split)
        self.assertEqual([result["configuration"][k] for k in ("split_filter_bits", "split_filter_period")], [8, 6])
        self.assertIn("bypass_grants_filtered", result["model_only_counters"]["bypass"])
        hidden = self.write("hidden.yml", dual.read_text().replace("hidden_filter_buckets: 0", "hidden_filter_buckets: 4")
                            .replace("hidden_filter_counter_bits: 4", "hidden_filter_counter_bits: 2"))
        _, result = self.succeed(config=hidden)
        self.assertEqual([result["configuration"][k] for k in ("hidden_filter_buckets", "hidden_filter_counter_bits")],
                         [4, 2])
        self.assertEqual(list(result["model_only_counters"])[-24:-1],
                         ["hidden_filter", "uncached_reads", "uncached_writes", "self_invalidated_lines",
                          "oracle_line_private_misses", "oracle_region_private_misses", "line_entries_live_sum",
                          "region_entries_live_sum", "cached_lines_live_sum", "cached_regions_live_sum",
                          "line_entry_allocations", "region_entry_allocations", "directory_victims_empty",
                          "region_victim_cached_lines", "demand_by_role", "accelerator_link",
                          "accelerator_back_invalidations", "region_entry_allocations_by_role", "splits_by_role",
                          "split_owner_transfers_by_role", "region_victims_changed", "by_declared_policy",
                          "pool_walk"])
        # The bypassed-line filter is model only; the bloom-skip hand count skips seq 3.
        bloom = self.write("bloom.yml", dual.read_text().replace("owner_bypass_entries: 0", "owner_bypass_entries: 4")
                           .replace("owner_bypass_ways: 1", "owner_bypass_ways: 4")
                           .replace("bypass_filter_bits: 0", "bypass_filter_bits: 8"))
        _, result = self.succeed(config=bloom, trace=ROOT / "workloads/tests/probe-filter-bloom-skip-v1.trace")
        self.assertEqual(result["configuration"]["bypass_filter_bits"], 8)
        bypass = result["model_only_counters"]["bypass"]
        self.assertEqual([bypass[k] for k in ("bypass_filter_skips", "bypass_filter_clears")], [1, 0])

    def test_occupancy_and_role_counters(self):
        # Hand counts from workloads/tests/README.md (Occupancy, allocation and requester-role
        # counters): victims of three, two and one cached lines, then an empty victim under silent.
        _, result = self.succeed(config=ROOT / "configs/region/region-one-entry.yml",
                                 trace=ROOT / "workloads/tests/counters-region-victims-v1.trace")
        model_only = result["model_only_counters"]
        self.assertEqual([model_only[k] for k in ("region_entries_live_sum", "cached_lines_live_sum",
                                                  "cached_regions_live_sum", "region_entry_allocations")],
                         [7, 11, 7, 4])
        self.assertEqual(model_only["directory_victims_empty"], {"line": 0, "region": 0})
        self.assertEqual(model_only["region_victim_cached_lines"],
                         {"zero": 0, "one": 1, "two": 1, "three_or_more": 1})
        cpu, accelerator = model_only["demand_by_role"]["cpu"], model_only["demand_by_role"]["accelerator"]
        self.assertEqual([cpu[k] for k in ROLE_KEYS], [3, 0, 3, 0, 3])
        self.assertEqual([cpu["data_miss_causes"][k] for k in ("cold", "directory_replacement")], [2, 1])
        self.assertEqual([accelerator[k] for k in ROLE_KEYS], [4, 0, 4, 0, 4])
        self.assertEqual(accelerator["data_miss_causes"]["cold"], 4)
        _, result = self.succeed(config=ROOT / "configs/region/region-silent.yml",
                                 trace=ROOT / "workloads/tests/counters-silent-victims-v1.trace")
        model_only = result["model_only_counters"]
        self.assertEqual(model_only["directory_victims_empty"], {"line": 0, "region": 1})
        self.assertEqual(model_only["region_victim_cached_lines"],
                         {"zero": 1, "one": 0, "two": 0, "three_or_more": 0})
        self.assertEqual([model_only["demand_by_role"]["accelerator"][k] for k in ROLE_KEYS], [0] * 5)

    def test_software_result(self):
        # Hand counts from workloads/tests/README.md (Software mode, producer/consumer).
        _, result = self.succeed(config=ROOT / "configs/software/software-default.yml")
        self.assertEqual(result["mode"], "software")
        counters = result["counters"]
        self.assertEqual(counters["invalidated_lines"]["software"], 1)
        self.assertEqual(counters["dirty_writeback_lines"]["software"], 2)
        self.assertEqual(counters["directory_demand_lookups"], 0)
        self.assertEqual(counters["traffic_by_link"]["directory_to_memory"]["messages"], 5)

    def test_broadcast_result(self):
        # Hand counts from workloads/tests/README.md (Broadcast mode, basic on config I).
        _, result = self.succeed(config=ROOT / "configs/broadcast/broadcast-default.yml",
                                 trace=ROOT / "workloads/tests/broadcast-basic-v1.trace")
        self.assertEqual((result["mode"], result["configuration"]["mode"]), ("broadcast", "broadcast"))
        counters = result["counters"]
        self.assertEqual([counters[k] for k in ("cache_data_misses", "directory_demand_lookups",
                                                "directory_release_lookups", "empty_probe_targets")], [5, 0, 0, 8])
        self.assertEqual(counters["traffic_by_opcode"]["ProbeS"]["coherence"]["messages"], 8)
        # workloads/tests/README.md, Broadcast mode settings, row 13.
        self.reject("CXL traffic requires line or dual mode", config=ROOT / "configs/broadcast/broadcast-default.yml",
                    trace=ROOT / "workloads/tests/broadcast-basic-v1.trace", cxl_traffic=True)

    def test_uncached_accelerator_result(self):
        # Hand counts from workloads/tests/README.md (Untracked accelerators, a WriteNC to a
        # CPU-dirty line, line mode) and its software DMA trace.
        _, result = self.succeed(config=ROOT / "configs/accel/accel-line.yml",
                                 trace=ROOT / "workloads/tests/accel-uncached-dirty-write-v1.trace")
        self.assertEqual(result["configuration"]["accel_coherence"], "uncached")
        model_only = result["model_only_counters"]
        self.assertEqual([model_only[k] for k in ("uncached_reads", "uncached_writes")], [1, 1])
        opcodes = result["counters"]["traffic_by_opcode"]
        self.assertEqual([opcodes[op]["coherence"]["messages"] for op in ("ReadNC", "WriteNC", "DataNC", "AckNC")],
                         [1, 1, 1, 1])
        self.assertEqual(opcodes["WriteNC"]["coherence"]["payload_bytes"], 4)
        _, result = self.succeed(config=ROOT / "configs/accel/accel-software.yml",
                                 trace=ROOT / "workloads/tests/accel-dma-flush-v1.trace")
        model_only = result["model_only_counters"]
        self.assertEqual([model_only[k] for k in ("uncached_reads", "uncached_writes")], [2, 1])
        # workloads/tests/README.md, Untracked accelerators settings, row 8.
        uncached = self.write("uncached.yml", CONFIG.read_text().replace("accel_coherence: tracked",
                                                                         "accel_coherence: uncached"))
        self.reject("accel_coherence: CXL traffic requires tracked", config=uncached, cxl_traffic=True)

    def test_mixed_accelerators_result(self):
        # Hand counts from workloads/tests/README.md (Tracked and untracked accelerators): g's
        # two ReadNCs probe the tracked h. The field reaches the result, and the CXL count's
        # shape check rejects the four-agent config (decision 0023 test 8).
        mixed = ROOT / "configs/accel/accel-mixed-line.yml"
        _, result = self.succeed(config=mixed, trace=ROOT / "workloads/tests/accel-mixed-read-v1.trace")
        self.assertEqual(result["configuration"]["tracked_accel_agents"], 1)
        model_only = result["model_only_counters"]
        self.assertEqual([model_only[k] for k in ("uncached_reads", "uncached_writes")], [2, 0])
        self.assertEqual(result["counters"]["cache_data_misses"], 2)
        self.reject("CXL traffic requires", config=mixed, cxl_traffic=True)
        tracked = self.write("tracked.yml", mixed.read_text().replace("accel_coherence: uncached",
                                                                      "accel_coherence: tracked"))
        self.reject("tracked_accel_agents: a positive value requires", config=tracked)

    def test_region_owner_result(self):
        # Hand counts from workloads/tests/README.md (Accelerator-owned regions, A CPU reads an
        # accelerator's line): the field follows dual_pool_index in the echo, the three objects
        # follow accelerator_back_invalidations, and the CXL count rejects the rule (decision
        # 0024 rows 7 and 9).
        role = ROOT / "configs/role/role-dual.yml"
        trace = ROOT / "workloads/tests/role-accel-then-cpu-v1.trace"
        _, result = self.succeed(config=role, trace=trace)
        keys = list(result["configuration"])
        self.assertEqual(keys[keys.index("dual_pool_index") + 1], "dual_region_owner")
        self.assertEqual(result["configuration"]["dual_region_owner"], "accelerator")
        model_only = result["model_only_counters"]
        keys = list(model_only)
        self.assertEqual(keys[keys.index("accelerator_back_invalidations") + 1:][:3],
                         ["region_entry_allocations_by_role", "splits_by_role", "split_owner_transfers_by_role"])
        self.assertEqual(model_only["region_entry_allocations_by_role"], {"cpu": 0, "accelerator": 1})
        moved = {"cpu": {"cpu_owner": 0, "accelerator_owner": 2}, "accelerator": {"cpu_owner": 0, "accelerator_owner": 0}}
        self.assertEqual(model_only["splits_by_role"], moved)
        self.assertEqual(model_only["split_owner_transfers_by_role"], moved)
        self.reject("dual_region_owner: CXL traffic is rejected", config=role, trace=trace, cxl_traffic=True)
        _, result = self.succeed(config=self.write("any.yml", role.read_text().replace(
            "dual_region_owner: accelerator", "dual_region_owner: any")), trace=trace)
        self.assertEqual(result["configuration"]["dual_region_owner"], "any")

    def test_range_policy_result(self):
        # Hand counts from workloads/tests/README.md (Range policies, Two disciplines in one
        # cache): the trace's declarations reach the model through the runner.
        ranges = ROOT / "configs/ranges/ranges-line.yml"
        mixed = ROOT / "workloads/tests/range-policy-mixed-v1.trace"
        _, result = self.succeed(config=ranges, trace=mixed)
        keys = list(result["configuration"])
        self.assertEqual(keys[keys.index("accel_coherence") + 1:keys.index("accel_coherence") + 3],
                         ["tracked_accel_agents", "range_policy"])
        self.assertEqual(result["configuration"]["range_policy"], "trace")
        declared = result["model_only_counters"]["by_declared_policy"]
        self.assertEqual(list(declared["software"].values()), [2, 2, 3, 0, 0, 10, 420, 9])
        self.assertEqual(list(declared["hardware"].values()), [1, 1, 2, 0, 2, 17, 554, 8])
        self.assertEqual(declared["software_handoff_ops"], 2)
        # Under none the same declarations split the counts the same way, with every line tracked.
        none = self.write("none.yml", ranges.read_text().replace("range_policy: trace", "range_policy: none"))
        _, result = self.succeed(config=none, trace=mixed)
        declared = result["model_only_counters"]["by_declared_policy"]
        self.assertEqual(list(declared["software"].values()), [2, 2, 3, 1, 4, 36, 1128, 9])
        # Region mode rejects a declaration off a region boundary; the runner's CXL count is
        # rejected with trace (decision 0021 rows 4 and 10).
        region = self.write("region.yml", ranges.read_text().replace("mode: line", "mode: region"))
        self.reject("region_lines 4", config=region, trace=ROOT / "workloads/tests/range-policy-straddle-v1.trace")
        two = self.write("two.yml", ranges.read_text().replace("agent_count: 3", "agent_count: 2")
                         .replace("cpu_agents: 2", "cpu_agents: 1"))
        self.reject("range_policy: CXL traffic", config=two, trace=TRACE, cxl_traffic=True)

    def test_exclusive_read_grant_result(self):
        exclusive = self.write("exclusive.yml",
                               CONFIG.read_text().replace("read_grant: shared", "read_grant: exclusive"))
        _, result = self.succeed(config=exclusive)
        self.assertEqual(result["configuration"]["read_grant"], "exclusive")
        self.assertEqual(len(result["configuration"]), 44)

    def test_mode_switch_result(self):
        # Hand counts from workloads/tests/README.md (Mode switching, test 1): the four fields
        # follow range_policy in the echo, the mode_switch object follows pool_walk, and the
        # runner rejects the CXL count and the event log (decision 0025 row 9).
        switch = ROOT / "configs/switch/switch-dirty.yml"
        trace = ROOT / "workloads/tests/switch-dirty-v1.trace"
        _, result = self.succeed(config=switch, trace=trace)
        config = result["configuration"]
        keys = list(config)
        self.assertEqual(keys[keys.index("range_policy") + 1:keys.index("seed")],
                         ["mode_switch_window", "mode_schedule", "switch_dual_line_entries",
                          "switch_dual_region_entries"])
        self.assertEqual((config["mode"], config["mode_switch_window"], config["mode_schedule"]), ("line", 2, "lr"))
        model_only = result["model_only_counters"]
        self.assertEqual(list(model_only)[-2:], ["pool_walk", "mode_switch"])
        switched = model_only["mode_switch"]
        self.assertEqual((switched["switches"], switched["recalled_entries"], switched["invalidated_lines"],
                          switched["dirty_writeback_lines"]), (1, {"line": 2, "region": 0}, 2, 1))
        self.assertEqual(switched["traffic_by_link"]["directory_to_cache"],
                         {"messages": 2, "payload_bytes": 0, "logical_bytes": 20})
        self.assertEqual(model_only["data_miss_causes"]["mode_switch"], 1)
        # A run whose mode is line has dual windows: its one dual region entry is the accelerator's,
        # beside the region window's coarse entry, which no dual owner holds.
        _, result = self.succeed(config=ROOT / "configs/switch/switch-pairs-lrdl.yml",
                                 trace=ROOT / "workloads/tests/switch-pairs-v1.trace")
        model_only = result["model_only_counters"]
        self.assertEqual((model_only["region_entry_allocations"], model_only["region_entry_allocations_by_role"]),
                         (2, {"cpu": 0, "accelerator": 1}))
        self.reject("mode_switch_window: CXL traffic is rejected", config=switch, trace=trace, cxl_traffic=True)
        self.reject("event log: rejected with mode_switch_window above 0", config=switch, trace=trace,
                    extra=("--event-log",))

    def test_rejected_runs_leave_no_result(self):
        rows = TRACE.read_text().splitlines()
        late = self.write("late.trace", "\n".join(rows[:-1] + ["6 0 READ 0x1001 8 - -"]) + "\n")
        self.reject("seq 6", trace=late)
        wrong = self.write("wrong.trace", "\n".join(rows[:-1] + ["6 0 READ 0x1000 8 0x1 -"]) + "\n")
        run, failure = self.reject("read expectation", trace=wrong)
        self.assertEqual(failure["stage"], "execute")
        self.assertIn("read expectation", (run / "stderr.log").read_text())
        self.assertEqual((run / "input.trace").read_bytes(), wrong.read_bytes())
        invalid = self.write("invalid.yml", CONFIG.read_text().replace("dirty_transfer: memory", "dirty_transfer: relay"))
        run, _ = self.reject("dirty_transfer: expected memory or forward", config=invalid)
        run, failure = self.reject("capture", config=self.temp / "missing.yml")
        self.assertEqual(failure["stage"], "capture")
        self.reject("capture", trace=self.temp / "missing.trace")

    def test_rejected_build_identity(self):
        tampered = self.write("model_runner", RUNNER.read_bytes() + b"\0")
        tampered.chmod(0o700)
        _, failure = self.reject("does not match", binary=tampered)
        self.assertEqual(failure["stage"], "build_info")
        manifest = json.loads(BUILD_INFO.read_text())
        manifest["binary"]["sha256"] = "0" * 64
        self.reject("does not match", build_info=self.write("bad.json", json.dumps(manifest)))
        self.reject("unreadable", build_info=self.write("broken.json", "{"))

    def fake_runner(self, script):
        binary = self.write("fake runner", "#!/bin/sh\n" + script)
        binary.chmod(0o700)
        manifest = json.loads(BUILD_INFO.read_text())
        manifest["binary"]["sha256"] = sha256(binary)
        return binary, self.write("fake.build.json", json.dumps(manifest))

    def test_rejected_runner_output(self):
        binary, info = self.fake_runner("echo partial; exit 3\n")
        _, failure = self.reject("status 3", binary=binary, build_info=info)
        self.assertEqual(failure["context"]["returncode"], 3)
        binary, info = self.fake_runner("echo '{\"status\": \"success\"'\n")
        self.reject("not JSON", binary=binary, build_info=info)
        good = subprocess.run([str(RUNNER), "--config", str(CONFIG), "--trace", str(TRACE)],
                              capture_output=True, text=True, check=True).stdout
        result = json.loads(good)
        result["counters"]["cache_read_hits_latency"] = 0
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("counters", binary=binary, build_info=info)
        result = json.loads(good)
        result["counters"]["read_ops"] = True
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("read_ops", binary=binary, build_info=info)
        result = json.loads(good)
        result["counters"]["traffic_by_link"]["cache_to_cache"]["logical_bytes"] = 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("traffic_by_link.cache_to_cache", binary=binary, build_info=info)
        result = json.loads(good)
        del result["counters"]["traffic_by_opcode"]["FwdData"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("traffic_by_opcode", binary=binary, build_info=info)
        result = json.loads(good)
        result["configuration"]["mode"] = "region"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("configuration.mode", binary=binary, build_info=info)
        result = json.loads(good)
        result["configuration"]["read_grant"] = "sometimes"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("configuration.read_grant", binary=binary, build_info=info)
        result = json.loads(good)
        result["configuration"]["region_entry"] = "fine"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("configuration.region_entry", binary=binary, build_info=info)
        result = json.loads(good)
        result["configuration"]["dual_merge"] = "eager"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("configuration.dual_merge", binary=binary, build_info=info)
        result = json.loads(good)
        result["mode"] = result["configuration"]["mode"] = "hybrid"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("mode", binary=binary, build_info=info)
        result = json.loads(good)
        del result["counters"]["invalidated_lines"]["software"]  # an RTL-style four-cause object
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("counters.invalidated_lines", binary=binary, build_info=info)
        result = json.loads(good)
        del result["model_only_counters"]  # an RTL-style result
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("unexpected result fields", binary=binary, build_info=info)
        result = json.loads(good)
        del result["warmup"]  # also an RTL-style result
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("unexpected result fields", binary=binary, build_info=info)
        result = json.loads(good)
        result["warmup"]["records"] = 2
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("warmup.records", binary=binary, build_info=info)
        result = json.loads(good)
        del result["model_only_counters"]["directory_region_probes"]["internal"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["data_miss_causes"]["cold"] += 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.data_miss_causes", binary=binary, build_info=info)
        result = json.loads(good)
        del result["model_only_counters"]["bypass"]["bypass_revocations"]["split"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.bypass", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["dual_variant"]["line_entry_merges"] = -1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.dual_variant", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["unused_prefetched_lines"] = -1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.unused_prefetched_lines", binary=binary, build_info=info)
        result = json.loads(good)
        del result["model_only_counters"]["hidden_filter"]["peak_hidden_copies"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.hidden_filter", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["oracle_region_private_misses"] = 2
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.oracle_region_private_misses", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["oracle_line_private_misses"] = 5
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.oracle_line_private_misses", binary=binary, build_info=info)
        # The occupancy and role identities (docs/metrics.md).
        result = json.loads(good)
        result["model_only_counters"]["region_victim_cached_lines"]["one"] = 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.region_victim_cached_lines", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["directory_victims_empty"]["line"] = 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.directory_victims_empty.line", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["demand_by_role"]["cpu"]["read_ops"] += 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.demand_by_role: read_ops", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["demand_by_role"]["accelerator"]["data_miss_causes"]["cold"] += 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.demand_by_role.accelerator.data_miss_causes", binary=binary,
                    build_info=info)
        result = json.loads(good)
        del result["model_only_counters"]["demand_by_role"]["cpu"]["write_ops"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.demand_by_role.cpu", binary=binary, build_info=info)
        # The accelerator link counters: their shape, and no more crossings than messages.
        result = json.loads(good)
        del result["model_only_counters"]["accelerator_link"]["accelerator"]["cache_to_cache"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.accelerator_link.accelerator", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["accelerator_link"]["cpu"]["directory_to_memory"]["messages"] = 1000
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.accelerator_link: directory_to_memory messages", binary=binary,
                    build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["accelerator_back_invalidations"]["accelerator"] = 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.accelerator_back_invalidations", binary=binary, build_info=info)
        # The region owner role counters: their shape, and their sums in dual mode.
        result = json.loads(good)
        del result["model_only_counters"]["splits_by_role"]["cpu"]["cpu_owner"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.splits_by_role: expected integer counts", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["split_owner_transfers_by_role"]["accelerator"]["cpu_owner"] = 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.split_owner_transfers_by_role: does not sum", binary=binary,
                    build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["region_entry_allocations_by_role"]["cpu"] = 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.region_entry_allocations_by_role: does not sum", binary=binary,
                    build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["region_victims_changed"] = result["counters"]["region_directory_evictions"] + 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.region_victims_changed", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["by_declared_policy"]["software"]["messages"] += 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.by_declared_policy: messages does not sum", binary=binary, build_info=info)
        result = json.loads(good)
        result["model_only_counters"]["by_declared_policy"]["software_handoff_ops"] = result["counters"]["handoff_ops"] + 1
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.by_declared_policy", binary=binary, build_info=info)
        # A skewed pool's walks are every allocation or none, and each move follows an expansion.
        result = json.loads(good)
        model_only = result["model_only_counters"]
        model_only["pool_walk"]["free_slot"] = (model_only["line_entry_allocations"]
                                                + model_only["region_entry_allocations"] + 1)
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.pool_walk: walks are neither 0 nor every allocation", binary=binary,
                    build_info=info)
        result = json.loads(good)
        model_only = result["model_only_counters"]
        model_only["pool_walk"]["free_slot_after_move"] = (model_only["line_entry_allocations"]
                                                           + model_only["region_entry_allocations"])
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.pool_walk: more moves than expansions", binary=binary, build_info=info)
        result = json.loads(good)
        del result["model_only_counters"]["pool_walk"]["expansions"]
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("model_only_counters.pool_walk: expected the skewed pool counters", binary=binary,
                    build_info=info)
        result = json.loads(good)
        result["configuration"]["region_fill"] = "line"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("configuration.region_fill", binary=binary, build_info=info)
        result = json.loads(good)
        result["configuration"]["bypass_resync"] = "sweep"
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("configuration.bypass_resync", binary=binary, build_info=info)
        result = json.loads(good)
        del result["counters"]["traffic_by_opcode"]["MemRead"]["prefetch"]  # traffic from before the fill
        binary, info = self.fake_runner(f"cat <<'EOF'\n{json.dumps(result)}\nEOF\n")
        self.reject("traffic_by_opcode.MemRead", binary=binary, build_info=info)

    def test_runs_never_overwrite(self):
        first, _ = self.succeed()
        saved = first.read_bytes()
        second, _ = self.succeed()
        self.assertNotEqual(first.parent, second.parent)
        self.reject("capture", trace=self.temp / "missing.trace")
        self.assertEqual(first.read_bytes(), saved)
        self.assertEqual(len(list(self.out.glob("*/result.json"))), 2)


class BuildInfoTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="dgc build ")).resolve()
        self.addCleanup(shutil.rmtree, self.root)
        (self.root / "src").mkdir()
        (self.root / "src/a.cc").write_text("int a;\n")
        (self.root / "src/b.hpp").write_text("#pragma once\n")
        self.stamp = self.root / "build/build-inputs.json"

    def inputs(self, flags="-O2"):
        process = python("model_build_info.py", "inputs", "--root", self.root, "--output", self.stamp,
                         "--cxx", "g++", f"--compile-flags={flags}", "--link-flags=", "src/b.hpp", "src/a.cc")
        self.assertEqual(process.returncode, 0, process.stderr)
        return json.loads(self.stamp.read_text())["aggregate_sha256"]

    def test_fingerprint_tracks_inputs(self):
        first = self.inputs()
        state = self.stamp.stat()
        self.assertEqual(self.inputs(), first)
        # Unchanged inputs leave the stamp untouched, so Make rebuilds nothing.
        self.assertEqual(self.stamp.stat().st_mtime_ns, state.st_mtime_ns)
        self.assertEqual(self.stamp.stat().st_ino, state.st_ino)
        self.assertNotEqual(self.inputs("-O0"), first)
        self.assertEqual(self.inputs(), first)
        (self.root / "src/b.hpp").write_text("#pragma once\n// edited untracked header\n")
        self.assertNotEqual(self.inputs(), first)
        manifest = json.loads(self.stamp.read_text())
        self.assertEqual([f["path"] for f in manifest["files"]], ["src/a.cc", "src/b.hpp"])
        self.assertEqual(manifest["flags"]["compile"], ["-O2"])

    def test_finalize_rejects_inputs_changed_during_build(self):
        self.inputs()
        binary = self.root / "build/runner"
        binary.write_bytes(b"binary")
        info = self.root / "build/runner.build.json"
        args = ["finalize", "--root", self.root, "--inputs", self.stamp, "--binary", binary, "--output", info]
        process = python("model_build_info.py", *args)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(json.loads(info.read_text())["binary"]["sha256"], sha256(binary))
        (self.root / "src/a.cc").write_text("int a = 1;\n")
        process = python("model_build_info.py", *args)
        self.assertNotEqual(process.returncode, 0)
        self.assertIn("src/a.cc", process.stderr)
        self.assertFalse(info.exists())

    def test_real_build_is_current(self):
        # The make that ran these tests just built everything; a second build
        # must not compile or link anything.
        process = subprocess.run(["make", "--no-print-directory", "model-build"], cwd=ROOT,
                                 capture_output=True, text=True)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertNotIn(" -o ", process.stdout)
        self.assertNotIn("changed", process.stderr)

    def test_make_run_quotes_paths(self):
        # Spaces and both quote kinds pass through Make to the wrapper intact.
        folder = self.root / "make 'single' \"double\" (dir)"
        folder.mkdir()
        trace = folder / "c 'd'.trace"
        shutil.copy(TRACE, trace)
        out = folder / "out; touch injected"
        process = subprocess.run(["make", "--no-print-directory", "model-run", f"MODEL_TRACE={trace}",
                                  f"MODEL_RUN_ROOT={out}"], cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertNotIn(" -o ", process.stdout)
        result = json.loads(Path(process.stdout.strip().splitlines()[-1]).read_text())
        self.assertEqual(result["provenance"]["inputs"]["trace"]["original_path"], str(trace))
        self.assertEqual(result["counters"], HANDOFF_COUNTERS)
        self.assertFalse((ROOT / "injected").exists() or (folder / "injected").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
