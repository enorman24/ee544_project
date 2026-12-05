#!/usr/bin/env python3
"""RTL regression: build every simv the cases need, run the cases in a pool of
at most 8 jobs, keep each case's logs, and report PASS or FAIL per case.

Cases:
- the flow and package checks: smoke, pkg_check on three configs, dpi_check;
- the hand-written line test traces (producer/consumer, eviction, boundaries),
  each with its config and several memory-timing seeds;
- the hand-written region test traces, and the line test traces replayed in
  region mode, each with its config and the same seeds;
- the hand-written dual test traces and the three line test traces on the
  dual configs, with the same seeds; these also check the result counters
  against the hand values below;
- the tiny synthetic workload presets, generated here with default.yml and
  seed 0, with the same memory-timing seeds. handoff, bulk_shared, gemm and
  llm_decode replay on default.yml, the small-capacity line-pressure.yml,
  region-default.yml and region-evict.yml, and dual-default.yml,
  dual-small-l.yml and dual-small-e.yml. sparse_gather, flag_queue and read_shared,
  and partitioned_reuse, llm_serve_paged, agentic_colocate, taskq_steal and
  embed_zipf, replay on default.yml, region-default.yml and dual-default.yml. The random stress
  test replays on line-evict.yml, region-evict.yml, region-one-slot.yml,
  dual-small-l.yml, dual-small-e.yml and dual-one-slot.yml, and on
  line-evict-exclusive.yml, region-evict-exclusive.yml and
  dual-small-l-exclusive.yml;
- the exclusive read grant (decision 0006): the exclusive-* test traces on
  line-exclusive.yml, region-exclusive.yml and dual-exclusive.yml, with the
  hand values below, then every other directed trace and tiny preset (except
  random) on the three exclusive configs at one seed;
- the miss-cause test traces exclusive-coherence (on the three exclusive
  configs and default.yml, region-default.yml and dual-default.yml),
  region-coherence (region-exclusive.yml, region-default.yml) and
  dual-line-sharer (dual-exclusive.yml, dual-default.yml), with seeds 1-3 and
  the hand values below for the shared counters;
- more agents (decision 0007 row 3), in cases named agents4/, agents3/ and
  agents16/: every directed trace and config pair above on its 4-agent twin
  (the same config with only agent_count changed, generated under
  build/rtl-test/configs/) at one seed, with the same hand values where they
  exist: with cpu_agents 1 and equal cache sizes the idle agents hold nothing
  and are never probed, so the 2-agent counts hold. Then the three-sharers
  test trace on line-a4.yml, region-a4.yml and dual-a4.yml with the hand
  values below; the handoff, bulk_shared and read_shared tiny presets,
  generated with line-a4.yml, on those three configs, and the random preset,
  generated with line-a4.yml, on line-evict-a4.yml, region-evict-a4.yml and
  dual-small-l-a4.yml, all with seeds 1-3; producer/consumer on 3- and
  16-agent twins of default.yml; and pkg_check on 16 agents;
- sets and replacement (decision 0007 rows 4 and 5), in cases named sets/:
  the conflict test trace of each mode on its 2-way round_robin and tree_plru
  configs with the hand values below; the random and bulk_shared tiny presets
  on those six configs; the random and read_shared presets, generated with
  line-a4.yml, on line-sets-a4.yml, region-sets-a4.yml and dual-sets-a4.yml
  (CPU and accelerator caches of different sizes, 4-way trees), all with
  seeds 1-3; the three-sharers test trace on those three configs and the
  cache-sizes test trace on line-cache-sizes.yml, seeds 1-3, with the hand
  values below; the 4-agent random preset at one seed on region-sets-a4-evict.yml
  and dual-sets-a4-evict.yml, whose 4-way region tables evict, and on
  line-deep-a4.yml, region-deep-a4.yml and dual-deep-a4.yml (8-way caches, 16-
  and 8-way tables, 7- and 15-node trees); and pkg_check
  on a config with distinct ways in every table;
- direct forwarding and Upgrades without data (decision 0007 rows 6 and 7),
  in cases named options/: the forwarding test traces on line-forward.yml,
  region-forward.yml and dual-forward.yml, and the Upgrade test traces on
  line-permission.yml, region-permission.yml and dual-permission.yml (and
  upgrade-touch on line-sets-plru-perm.yml), with the hand values below, seeds
  1-3, and dual-upgrade-touch on dual-sets-plru-perm.yml, whose dual Upgrade's
  region-entry touch decides the next region victim, seeds 1-3. Then cases on
  options twins: a config with
  only read_grant changed to exclusive, dirty_transfer to forward and
  upgrade_grant to permission, generated under build/rtl-test/configs/ as
  <config>-options.yml. forward-scope on default.yml's twin has hand values;
  every other directed trace above, the exclusive traces and the option traces
  replay on the twins of default.yml, region-default.yml and dual-default.yml,
  and the tiny presets (except random) on those twins and on the three forward
  and three permission configs, at one seed; random on the twins of
  line-evict.yml, region-evict.yml, dual-small-l.yml and dual-small-e.yml, and
  the 4-agent random and read_shared presets on the twins of the three
  *-sets-a4.yml configs, seeds 1-3; the 4-agent random preset on the twins of
  the two *-sets-a4-evict.yml configs, three-sharers on the *-sets-a4 twins and
  forward, upgrade and upgrade-touch on the twins of the three tree_plru
  *-sets-plru.yml configs, and dual-upgrade-touch on dual-sets-plru.yml's twin,
  at one seed; forward, upgrade and bulk_shared on
  twins of the three default configs with two of the options (exclusive and
  forward, and forward and permission), at one seed; a forwarding trace
  written under build/rtl-test/traces/ on the 3- and 16-agent twins of the
  forward/permission twins, at one seed; the random preset, generated at 16 and
  5 agents from line-sets-a4.yml's forward/permission twin, on such twins of
  the three *-sets-a4.yml configs at 16 agents and of dual-sets-a4.yml at 5, at
  one seed; and pkg_check on default.yml's twin;
- sectored region entries (decision 0010), in cases named sectored/, on
  sectored twins (only region_entry changed to sectored, generated as
  <config>-sectored.yml), checked against the model alone: the eight sectored
  test traces that need no silent eviction on their ten configs, seeds 1-3
  (the two silent ones are in silent/);
  every region-mode directed pair above and region-sets-conflict on its two
  configs, at one seed; random on the twins of region-evict.yml,
  region-one-slot.yml, region-evict-exclusive.yml, region-r1-evict.yml and the
  options twin of region-evict.yml's, and the 4-agent random preset on the
  twins of region-evict-a4.yml and region-sets-a4-evict.yml, seeds 1-3; the
  sparse and coherence-sized tiny presets on region-default.yml's twin, at one
  seed; and pkg_check on that twin;
- dual mode's shared pool (decision 0009), in cases named pool/, on pool twins
  (only dual_pool_entries and dual_pool_ways changed, and replacement for
  -plru, generated as <config>-pool<P>w<W>[-plru].yml): the nine hand-counted
  pool test traces on their pools of dual-default.yml, with the hand values
  below, seeds 1-3; then, checked against the model alone, random on one-set
  4-way pools under both policies, 2-way pools of 4 and 3 sets, an 8-way pool
  of 2 sets, and 2-way pools on the options twins of dual-small-l.yml and
  dual-sets-plru.yml, and the 4-agent random preset on pools of
  dual-sets-a4.yml, dual-sets-a4-evict.yml and dual-deep-a4.yml, seeds 1-3 (one
  seed for the 8-way and 16-way pools), and the 5-agent one on dual-sets-a4's
  forward/permission twin; every dual directed pair above replayed on a one-set
  4-way pool of its own config, and four coherence-sized tiny presets on
  dual-default.yml's, at one seed; and pkg_check on a 2-way pool;
- silent clean evictions, in cases named silent/: the seven hand-counted silent
  test traces on their *-silent*.yml configs, with the hand values below, seeds
  1-3; then, checked against the model alone, the exclusive-grant and sectored
  silent traces on twins of line-silent.yml and region-silent.yml, seeds 1-3;
  the hand-counted region and dual pairs replayed on sectored and one-set 4-way
  pool twins, at one seed; random on silent twins (only clean_eviction changed,
  generated as <config>-silent.yml) of line-evict.yml, region-evict.yml,
  dual-small-l.yml and dual-small-e.yml, their options twins and the sectored
  twin of region-evict's, on dual-silent.yml and its 2-way pool, and the 4-agent
  random preset on silent twins of line-evict-a4.yml, region-evict-a4.yml,
  region-sets-a4-evict.yml and dual-sets-a4-evict.yml and the sectored twins of
  the region ones, seeds 1-3; and pkg_check on dual-small-l.yml's twin;
- lazy merge (decision 0009), in cases named merge/, on merge twins (dual_merge
  changed to lazy, and the sizes or options each trace needs, generated as
  <config>-merge[-<change>].yml): the thirteen hand-counted merge test traces
  that need no owner bypass, on twins of dual-small-l.yml, dual-silent.yml and
  dual-default.yml's one-set 4-way pool, with the hand values below, seeds 1-3;
  then, checked against the model alone, seeds 1-3, four merge-during-split
  traces on the pool twin and dual-small-l.yml's, random on merge twins of
  dual-small-l.yml (also with every option, with silent, with a 1-line accel
  cache and permission, and with a 2-line CPU cache), of 2- and 4-way pools
  (both policies, every option, permission, silent), and the 4-agent random
  preset on twins of dual-sets-a4-evict.yml, of dual-sets-a4.yml's 16-entry
  pool (also with every option) and of dual-sets-a4.yml with 2 line sets and 4
  region sets of 2 ways; and pkg_check on dual-small-l.yml's twin;
- the owner bypass (decision 0008), in cases named bypass/, on bypass twins
  (owner_bypass_entries and owner_bypass_ways changed to 4, plus the sizes,
  options or variant fields a trace needs, generated as <config>-<suffix>.yml):
  the eighteen hand-counted owner-bypass test traces and the five dual-variant
  ones that need the bypass, on their twins, with the hand values below, seeds
  1-3; random and read_shared on the twins of dual-small-l.yml,
  dual-small-e.yml, dual-default.yml's 4-way pool, dual-silent.yml,
  dual-forward.yml and dual-exclusive.yml, checked against the model alone, at
  one seed; also at one seed, the 4-agent random preset on twins of
  dual-sets-a4-evict.yml and of dual-sets-a4.yml's 8-entry pool with every
  option, silent and merge, and gemm on the 2-line-cache and one-tag twins;
  four model-checked owner-bypass test traces on their twins, seeds 1-3; and
  pkg_check on dual-default.yml's twin and on dual-small-e.yml's R = 16 twin;
- the region buffer (decision 0011), in cases named buffer/, on buffer twins of
  region configs (owner_bypass_entries and owner_bypass_ways changed to 4, or 4
  in 2 ways, or both 1 for the one-tag twins, generated as
  <config>-<suffix>.yml): the eleven hand-counted region-buffer test traces on
  twins of region-default.yml,
  region-exclusive.yml, region-permission.yml, region-evict.yml,
  region-one-entry.yml, region-silent.yml and region-forward.yml (twelve
  pairs), with the hand values below, seeds 1-3; s-read on the sectored twin of
  region-default.yml, where the table is inactive, checked against the model
  alone, at one seed; random and read_shared on the twins of region-evict.yml
  (also with every option and with silent) and region-one-entry.yml, checked
  against the model alone, seeds 1-3, and at one seed random on the twins of
  region-evict-exclusive.yml, of region-evict.yml with one tag, of
  region-sets-plru.yml with two sets of two tags, and the 4-agent random preset
  on region-sets-a4-evict.yml's two-set twin; and pkg_check on
  region-default.yml's buffer and sectored twins, on default.yml's (line mode,
  also inactive) and on region-sets-plru.yml's twin;
- the owner bypass's probe filters A and C (decision 0012), in cases named
  filter/, on filter twins (FILTER_TWINS below, generated as
  <config>-<suffix>.yml): the five hand-counted resync test traces on the
  resync twins of dual-default.yml (also at R = 16), dual-forward.yml,
  dual-silent.yml, dual-exclusive.yml and the 2-line-cache twins (seven
  pairs), and the four split-filter test traces on dual-small-e.yml's split
  twins (seven pairs, one with a 64-bit filter), with the hand values below,
  seeds 1-3; two pool traces on
  the resync twin of dual-default.yml's 4-way pool, checked against the model
  alone, seeds 1-3; random and read_shared on the resync and split twins of the
  six bypass random twins, and seven more preset runs with the resync and the
  filter or one hash, checked against the model alone, at one seed; and
  pkg_check on four twins;
- the non-inclusive line directory (decision 0013), in cases named hidden/,
  on hidden twins (HIDDEN_TWINS below, generated as <config>-<suffix>.yml):
  the eight line-mode and eleven dual-mode test traces on their README configs,
  with the hand values below, seeds 1-3; random and read_shared on three
  line-evict.yml twins and four dual-small-l.yml or dual-default.yml twins, and
  random on two more line twins and four more dual twins, checked against the
  model alone, at one seed; and pkg_check on a line twin, a dual twin and an
  inactive twin.
  1674 cases in all.

Every result is diagnostics_v4. Hand values are checked by counter name: the 28
diagnostics_v3 counters of each tuple below, and for four directed traces, the
option traces, the region buffer traces, the probe filter traces and the
non-inclusive traces the hand-counted traffic (workloads/tests/README.md,
Traffic, Protocol options, Region buffer, Probe filters and Non-inclusive line
directory), with every traffic entry not listed 0.

Each case's simv output (make.log), sim.log and result.json go to
runs/rtl-test/<case>/, and runs/rtl-test/summary.json lists every case with its
outcome and, for model-linked runs, the recorded simulation seed, F and
watchdog. A failing case doesn't stop the others; the exit status is 1 if any
failed. A failure at a named seq also saves repro.trace (the trace through that
record) and prints the command that replays it. Every number is from a
synthetic workload or a hand-written test trace, on the RTL backend checked
against the model.

--tables sram runs the selection on the SRAM-table build (decision 0003
section 11; tb/sim/vcs.mk SIM_TABLES=sram) into runs/rtl-test-sram/ (a subset
into runs/rtl-test-sram-subset/), with case names under sram/: every case whose
configuration it takes, and twelve of them again as sram/stall/<name> with
+sram_write_stall=75, which holds the directory's writebacks off at random so
lookups wait for them (SRAM_STALL_CASES). The rest are counted per rejected
option, one build per option must stop at g_sram_check, and the flow checks
run only in the flip-flop build. The run ends with those counts, and the runs
and the SRAM-only counts from sim.log per kind, the stalled runs apart; a
complete run needs SRAM_COVERAGE's counts in their kinds and a lookup that
waited in each stalled run.

--tier, --mode, --seeds and --filter select a subset. A subset run writes to
runs/rtl-test-subset/ (or --out), never to runs/rtl-test/, and its summary says
"complete": false.

Jobs: phase 1 builds every distinct simv (make sim-build SIM_DEBUG=0), phase 2
runs simv directly in each case's directory. -j N (default auto, 8) is the most
jobs at once, and --case-jobs N (default 2) the most simulations at once; the
governor below starts fewer when other users load the machine or memory is
short, and the whole process tree is pinned to 8 CPUs. Decisions go to run.log
in the output directory.

Run through Make: `make rtl-test` (or `make rtl-test RTL_TEST_FILTER=evict`).
"""

from __future__ import annotations

import argparse
import contextlib
import ctypes
import fcntl
import hashlib
import json
import math
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from dataclasses import dataclass, field, replace
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "runs" / "rtl-test"
SUBSET_OUT = ROOT / "runs" / "rtl-test-subset"
TRACE_ROOT = ROOT / "build" / "rtl-test" / "traces"
# Presets for runs that don't write runs/rtl-test/, so the last full run's
# summary and repro commands keep pointing at its own traces.
SUBSET_TRACE_ROOT = ROOT / "build" / "rtl-test" / "subset-traces"
TWIN_ROOT = ROOT / "build" / "rtl-test" / "configs"
# Written into every output directory; only a directory holding it is cleared.
MARKER = ".rtl-test-output"
# Regression simvs: built with SIM_DEBUG=0 (tb/sim/vcs.mk), apart from make sim's.
BUILD_ROOT = ROOT / "build" / "vcs-nodebug"
# --tables sram: the directory's tables in one-port memories (decision 0003
# section 11, tb/sim/vcs.mk SIM_TABLES=sram), with their own simvs, outputs and
# presets, so a flip-flop run's results stay.
SRAM_BUILD_ROOT = ROOT / "build" / "vcs-nodebug-sram"
SRAM_OUT = ROOT / "runs" / "rtl-test-sram"
SRAM_SUBSET_OUT = ROOT / "runs" / "rtl-test-sram-subset"
SRAM_TRACE_ROOT = ROOT / "build" / "rtl-test" / "sram-traces"
# The SRAM build stops at dgc_line_dir's g_sram_check, with this message, for a
# configuration with any of these dgc_pkg flags. sram_rejection mirrors them, and
# a test pins both to the RTL.
SRAM_CHECK_FLAGS = ("SECTORED", "BYPASS_TABLE", "BYPASS_RESYNC", "SPLIT_FILTER", "NON_INCLUSIVE")
SRAM_CHECK_MESSAGE = "SRAM tables: no sectored entries, owner bypass, region buffer or filter"
# The rejected options as reported. A configuration with several counts once,
# under its filters before the owner bypass they need (sram_rejection).
SRAM_REJECTIONS = ("sectored", "owner bypass or region buffer", "filters", "non-inclusive")
# The configurations the SRAM build runs, as counted in its report.
SRAM_KINDS = ("line", "region", "dual", "dual + merge", "pool", "pool + merge")
# line_trace_tb's SRAM counts in sim.log, summed over the cases.
SRAM_COUNTS = ("lookup reads", "merge reads", "merge sets held", "pool lookups of one set",
               "pool lookups of two sets", "lookups that waited", "cycles waited")
SRAM_COUNTS_LINE = re.compile(
    r"^line_trace: SRAM tables: (\d+) lookup reads, (\d+) merge reads, (\d+) merge sets held; "
    r"pool lookups: (\d+) of one set, (\d+) of two; (\d+) lookups waited (\d+) cycles", re.MULTILINE)
# Paths only the SRAM build has, per kind; a complete run fails if one stays at 0
# in its kind. Summed over kinds, the pool's merge reads would hide two tables'.
SRAM_COVERAGE = {
    "dual + merge": ("merge reads", "merge sets held"),
    "pool": ("pool lookups of one set", "pool lookups of two sets"),
    "pool + merge": ("merge reads", "merge sets held", "pool lookups of one set", "pool lookups of two sets"),
}
# Lookups never wait for writeback on their own: the testbench's caches send
# their next request at least a cycle after the last writeback could finish (a
# release dirties one window, written in its ReleaseAck cycle, and the next
# record starts cycles after a pool Commit's three writebacks). So these cases
# run again as sram/stall/<name> with +sram_write_stall (dgc_line_dir's
# g_windows), which holds writebacks off at random; a complete run fails if one
# of them has no lookup that waited. Seed 1 random-tiny runs, two per kind, the
# first of each pair with several sets in each table.
SRAM_WRITE_STALL_PERCENT = 75
SRAM_STALL_CASES = (
    "sets/preset/random-tiny/line-sets-a4/seed1",
    "preset/random-tiny/line-evict/seed1",
    "sets/preset/random-tiny/region-sets-a4/seed1",
    "preset/random-tiny/region-evict/seed1",
    "sets/preset/random-tiny/dual-sets-a4/seed1",
    "preset/random-tiny/dual-small-l/seed1",
    "merge/preset/random-tiny/dual-sets-a4-line4w2-region8w2-merge/seed1",
    "merge/preset/random-tiny/dual-sets-a4-evict-merge/seed1",
    "pool/preset/random-tiny/dual-sets-a4-pool16w4/seed1",
    "pool/preset/random-tiny/dual-default-pool6w2/seed1",
    "merge/preset/random-tiny/dual-sets-a4-options-pool16w4-merge/seed1",
    "merge/preset/random-tiny/dual-silent-pool4w2-merge/seed1",
)
# vcs.mk's SIM_CONFIG and SIM_TRACE defaults, for model-linked cases that name neither.
SIM_DEFAULT_CONFIG = "configs/default.yml"
SIM_DEFAULT_TRACE = "workloads/tests/producer-consumer-v1.trace"

# VCS runs +ntb_random_seed=0 as seed 1, so the seeds start at 1.
SEEDS = (1, 2, 3)
PRESET_CONFIGS = ("configs/default.yml", "configs/line/line-pressure.yml",
                  "configs/region/region-default.yml", "configs/region/region-evict.yml")
# The three new comparison patterns run on one config per mode. The random stress
# test runs only on the small-capacity configs, where its 24-line pool forces
# cache, line-entry and region-entry replacements.
SPARSE_CONFIGS = ("configs/default.yml", "configs/region/region-default.yml", "configs/dual/dual-default.yml")
RANDOM_CONFIGS = ("configs/line/line-evict.yml", "configs/region/region-evict.yml",
                  "configs/region/region-one-slot.yml", "configs/dual/dual-small-l.yml",
                  "configs/dual/dual-small-e.yml", "configs/dual/dual-one-slot.yml",
                  "configs/line/line-evict-exclusive.yml", "configs/region/region-evict-exclusive.yml",
                  "configs/dual/dual-small-l-exclusive.yml")
GENERATION_CONFIG = "configs/default.yml"
TEST_TRACES = (
    ("producer-consumer-v1", "configs/default.yml"),
    ("line-evict-v1", "configs/line/line-evict.yml"),
    ("line-boundary-v1", "configs/default.yml"),
)
# Expected counters for these are in workloads/tests/README.md (Region mode).
REGION_TEST_TRACES = (
    ("region-read-sharing-v1", "configs/region/region-default.yml"),
    ("region-collateral-downgrade-v1", "configs/region/region-default.yml"),
    ("region-false-invalidation-v1", "configs/region/region-default.yml"),
    ("region-upgrade-promotion-v1", "configs/region/region-default.yml"),
    ("region-owner-miss-v1", "configs/region/region-default.yml"),
    ("region-release-v1", "configs/region/region-evict.yml"),
    ("region-table-evict-v1", "configs/region/region-evict.yml"),
    ("region-boundary-v1", "configs/region/region-default.yml"),
    ("region-last-dirty-release-v1", "configs/region/region-one-slot.yml"),
    ("region-write-miss-promotion-v1", "configs/region/region-default.yml"),
    ("region-reverse-dirty-v1", "configs/region/region-default.yml"),
    ("region-requester-victim-v1", "configs/region/region-one-entry.yml"),
    ("producer-consumer-v1", "configs/region/region-default.yml"),
    ("line-evict-v1", "configs/region/region-evict.yml"),
    ("line-boundary-v1", "configs/region/region-default.yml"),
    ("line-boundary-v1", "configs/region/region-r1-one-slot.yml"),
    ("line-evict-v1", "configs/region/region-r1-evict.yml"),
)
# The 28 diagnostics_v3 counters, in result-JSON order, that each hand-value
# tuple below lists.
CAUSES = ("coherence", "cache_replacement", "directory_replacement", "split_replacement")
V3_COUNTERS = (
    "read_ops", "write_ops", "handoff_ops", "cache_read_hits", "cache_write_hits",
    "cache_data_misses", "cache_permission_misses", "directory_demand_lookups",
    "directory_release_lookups", "memory_line_reads", "memory_line_writes", "downgraded_lines",
    *(f"invalidated_lines.{cause}" for cause in CAUSES),
    *(f"dirty_writeback_lines.{cause}" for cause in CAUSES),
    "false_invalidated_lines", "collateral_downgraded_lines", "line_directory_evictions",
    "region_directory_evictions", "peak_line_entries_live", "peak_region_entries_live",
    "split_line_allocations", "split_owner_transfers")
# Hand-calculated counters (workloads/tests/README.md, Dual mode), copied from
# the model's replay test, never from an RTL run. Each row is the 28
# V3_COUNTERS values: the 12 scalars through downgraded_lines, then
# invalidated_lines and dirty_writeback_lines by cause, then false
# invalidations through split_owner_transfers.
DUAL_TEST_TRACES = {
    ("dual-private-v1", "configs/dual/dual-default.yml"):
        (3, 2, 0, 1, 2, 2, 0, 2, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("dual-split-read-v1", "configs/dual/dual-default.yml"):
        (1, 3, 0, 0, 1, 3, 0, 3, 0, 3, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-split-write-v1", "configs/dual/dual-default.yml"):
        (1, 3, 0, 1, 0, 3, 0, 3, 0, 3, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-split-absent-v1", "configs/dual/dual-default.yml"):
        (2, 2, 0, 1, 0, 2, 1, 3, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0),
    ("dual-line-precedence-v1", "configs/dual/dual-default.yml"):
        (1, 3, 0, 0, 0, 4, 0, 4, 0, 4, 2, 1, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-release-v1", "configs/dual/dual-one-slot.yml"):
        (2, 1, 0, 0, 0, 3, 0, 3, 1, 3, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0),
    ("dual-split-empties-v1", "configs/dual/dual-default.yml"):
        (2, 2, 0, 0, 1, 3, 0, 3, 0, 3, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("dual-region-evict-v1", "configs/dual/dual-small-e.yml"):
        (4, 3, 0, 1, 0, 6, 0, 6, 0, 6, 3, 1, 0, 0, 3, 0, 1, 0, 2, 0, 0, 0, 0, 2, 1, 1, 1, 1),
    ("dual-split-victim-v1", "configs/dual/dual-small-l.yml"):
        (2, 3, 0, 0, 0, 5, 0, 5, 0, 5, 3, 1, 1, 0, 0, 1, 2, 0, 0, 1, 0, 0, 1, 0, 1, 1, 2, 2),
    ("producer-consumer-v1", "configs/dual/dual-default.yml"):
        (3, 2, 2, 1, 0, 3, 1, 4, 0, 4, 2, 2, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("line-evict-v1", "configs/dual/dual-default.yml"):
        (11, 4, 0, 5, 0, 9, 1, 10, 0, 10, 4, 4, 1, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 4, 1, 4, 3),
    ("line-boundary-v1", "configs/dual/dual-default.yml"):
        (9, 9, 2, 6, 6, 5, 1, 6, 0, 6, 3, 3, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 2),
}
# Hand-calculated counters (workloads/tests/README.md, Exclusive read grant),
# same 28-value row format as DUAL_TEST_TRACES. The four shared-scenario traces
# run on all three exclusive configs.
EXCLUSIVE_CONFIGS = ("configs/line/line-exclusive.yml", "configs/region/region-exclusive.yml",
                     "configs/dual/dual-exclusive.yml")
EXCLUSIVE_TEST_TRACES = {
    ("exclusive-private-v1", "configs/line/line-exclusive.yml"):
        (1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-private-v1", "configs/region/region-exclusive.yml"):
        (1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-private-v1", "configs/dual/dual-exclusive.yml"):
        (1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-read-v1", "configs/line/line-exclusive.yml"):
        (2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-read-read-v1", "configs/region/region-exclusive.yml"):
        (2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-read-v1", "configs/dual/dual-exclusive.yml"):
        (2, 0, 0, 0, 0, 2, 0, 2, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("exclusive-read-write-v1", "configs/line/line-exclusive.yml"):
        (1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-read-write-v1", "configs/region/region-exclusive.yml"):
        (1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-write-v1", "configs/dual/dual-exclusive.yml"):
        (1, 1, 0, 0, 0, 2, 0, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("exclusive-read-write-read-v1", "configs/line/line-exclusive.yml"):
        (2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("exclusive-read-write-read-v1", "configs/region/region-exclusive.yml"):
        (2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("exclusive-read-write-read-v1", "configs/dual/dual-exclusive.yml"):
        (2, 1, 0, 0, 1, 2, 0, 2, 0, 2, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("exclusive-region-collateral-v1", "configs/region/region-exclusive.yml"):
        (4, 0, 0, 1, 0, 3, 0, 3, 0, 3, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0),
    ("exclusive-dual-split-v1", "configs/dual/dual-exclusive.yml"):
        (2, 2, 0, 1, 1, 2, 0, 2, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0),
}
# Hand-calculated counters (workloads/tests/README.md, Miss causes with an
# exclusive read grant), as in the model's replay test, same 28-value row
# format as DUAL_TEST_TRACES. The RTL has no miss-cause counters, so only these
# shared counters are compared; the silent run is in the silent cases, and the
# sectored-entry runs of the model's test are left to the sectored cases below.
MISS_CAUSE_TEST_TRACES = {
    ("miss-causes-exclusive-coherence-v1", "configs/line/line-exclusive.yml"):
        (3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 1, 2, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("miss-causes-exclusive-coherence-v1", "configs/default.yml"):
        (3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("miss-causes-exclusive-coherence-v1", "configs/region/region-exclusive.yml"):
        (3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 1, 2, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("miss-causes-exclusive-coherence-v1", "configs/region/region-default.yml"):
        (3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("miss-causes-exclusive-coherence-v1", "configs/dual/dual-exclusive.yml"):
        (3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 1, 2, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("miss-causes-exclusive-coherence-v1", "configs/dual/dual-default.yml"):
        (3, 1, 0, 0, 0, 3, 1, 4, 0, 4, 1, 2, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("miss-causes-region-coherence-v1", "configs/region/region-exclusive.yml"):
        (5, 2, 0, 0, 0, 5, 2, 7, 0, 7, 2, 6, 2, 0, 0, 0, 2, 0, 0, 0, 1, 4, 0, 0, 0, 1, 0, 0),
    ("miss-causes-region-coherence-v1", "configs/region/region-default.yml"):
        (5, 2, 0, 0, 0, 5, 2, 7, 0, 7, 2, 4, 2, 0, 0, 0, 2, 0, 0, 0, 1, 2, 0, 0, 0, 1, 0, 0),
    ("miss-causes-dual-line-sharer-v1", "configs/dual/dual-exclusive.yml"):
        (1, 3, 0, 0, 0, 3, 1, 4, 0, 4, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0),
    ("miss-causes-dual-line-sharer-v1", "configs/dual/dual-default.yml"):
        (1, 3, 0, 0, 0, 3, 1, 4, 0, 4, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0),
}
# Every existing directed trace (hand counts exist only for the shared grant) and
# tiny preset (except random) replays on the three exclusive configs, checked
# against the model only. One seed keeps the regression's run time down.
EXCLUSIVE_REPLAY_SEEDS = (1,)
EXCLUSIVE_REPLAY_TRACES = tuple(dict.fromkeys(
    [trace for trace, _ in TEST_TRACES + REGION_TEST_TRACES + tuple(DUAL_TEST_TRACES)]))
# More agents. Hand-calculated counters for the three-sharers test trace
# (workloads/tests/README.md, "Three sharers invalidated in agent-ID order"),
# same 28-value row format as DUAL_TEST_TRACES. It was counted on the
# *-sets-a4 configs; the README notes that no cache or table fills, so sizes,
# ways and the policy change nothing, and the same counts hold on the fully
# associative *-a4 configs.
A4_TEST_TRACES = {
    ("three-sharers-v1", "configs/line/line-a4.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("three-sharers-v1", "configs/region/region-a4.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("three-sharers-v1", "configs/dual/dual-a4.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 2, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
}
TWIN_SEEDS = (1,)
A4_GENERATION_CONFIG = "configs/line/line-a4.yml"
A4_CONFIGS = ("configs/line/line-a4.yml", "configs/region/region-a4.yml", "configs/dual/dual-a4.yml")
A4_PRESET_RUNS = {
    "handoff-tiny": A4_CONFIGS,
    "bulk_shared-tiny": A4_CONFIGS,
    "read_shared-tiny": A4_CONFIGS,
    "random-tiny": ("configs/line/line-evict-a4.yml", "configs/region/region-evict-a4.yml",
                    "configs/dual/dual-small-l-a4.yml"),
}
# Sets and replacement. Hand-calculated counters for the conflict test traces
# (workloads/tests/README.md, "Conflict evictions in a 2-way set"), as in the
# model's replay test, same 28-value row format as DUAL_TEST_TRACES.
SETS_TEST_TRACES = {
    ("line-sets-conflict-v1", "configs/line/line-sets-rr.yml"):
        (9, 0, 0, 1, 0, 8, 0, 8, 2, 8, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0, 0, 1, 0, 4, 0, 0, 0),
    ("line-sets-conflict-v1", "configs/line/line-sets-plru.yml"):
        (9, 0, 0, 2, 0, 7, 0, 7, 1, 7, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 4, 0, 0, 0),
    ("region-sets-conflict-v1", "configs/region/region-sets-rr.yml"):
        (9, 0, 0, 1, 0, 8, 0, 8, 2, 8, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 4, 0, 0),
    ("region-sets-conflict-v1", "configs/region/region-sets-plru.yml"):
        (9, 0, 0, 2, 0, 7, 0, 7, 1, 7, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 4, 0, 0),
    ("dual-sets-conflict-v1", "configs/dual/dual-sets-rr.yml"):
        (13, 0, 0, 1, 0, 12, 0, 12, 2, 12, 0, 0, 0, 2, 2, 2, 0, 0, 0, 0, 0, 0, 1, 1, 2, 4, 3, 0),
    ("dual-sets-conflict-v1", "configs/dual/dual-sets-plru.yml"):
        (13, 0, 0, 2, 0, 11, 0, 11, 1, 11, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 2, 4, 3, 0),
}
# Hand-calculated counters for the three-sharers test trace on the configs it was
# counted on, and for the cache-sizes test trace (workloads/tests/README.md,
# "Agents, sets and replacement"), as in the model's replay test.
SETS_A4_TEST_TRACES = {
    ("three-sharers-v1", "configs/line/line-sets-a4.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
    ("three-sharers-v1", "configs/region/region-sets-a4.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
    ("three-sharers-v1", "configs/dual/dual-sets-a4.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 2, 3, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
    ("cache-sizes-v1", "configs/line/line-cache-sizes.yml"):
        (8, 0, 0, 1, 0, 7, 0, 7, 2, 7, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0),
}
# The *-sets-a4 values with 2-line regions: random-tiny's 12 regions overflow
# both sets of the 4-way region table, in region mode and in dual mode.
REGION_EVICT_CONFIGS = ("configs/region/region-sets-a4-evict.yml", "configs/dual/dual-sets-a4-evict.yml")
SETS_CONFIGS = tuple(config for _, config in SETS_TEST_TRACES)
SETS_PRESETS = ("random-tiny", "bulk_shared-tiny")
SETS_A4_CONFIGS = ("configs/line/line-sets-a4.yml", "configs/region/region-sets-a4.yml", "configs/dual/dual-sets-a4.yml")
SETS_A4_PRESETS = ("random-tiny", "read_shared-tiny")
# 8-way caches and 16- and 8-way tables, one set each but the accelerator caches:
# the 4-agent random preset at one seed.
DEEP_CONFIGS = ("configs/line/line-deep-a4.yml", "configs/region/region-deep-a4.yml", "configs/dual/dual-deep-a4.yml")
# Hand-calculated traffic (workloads/tests/README.md, Traffic), as in the model's
# replay test: messages, control, payload and logical bytes for each listed
# entry. Every traffic entry not listed is 0.
TRAFFIC_TEST_TRACES = {
    ("producer-consumer-v1", "configs/default.yml"): {
        "traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.GetM.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.GrantS.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.GrantM.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.ProbeS.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.ProbeI.coherence": (1, 10, 0, 10),
        "traffic_by_opcode.ProbeData.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.ProbeDone.coherence": (3, 30, 0, 30),
        "traffic_by_opcode.Commit.coherence": (4, 40, 0, 40),
        "traffic_by_opcode.CommitAck.coherence": (4, 40, 0, 40),
        "traffic_by_opcode.MemRead.coherence": (4, 40, 0, 40),
        "traffic_by_opcode.MemWrite.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.MemData.coherence": (4, 40, 256, 296),
        "traffic_by_opcode.MemAck.coherence": (2, 20, 0, 20),
        "traffic_by_link.cache_to_directory": (13, 130, 128, 258),
        "traffic_by_link.directory_to_cache": (11, 110, 256, 366),
        "traffic_by_link.directory_to_memory": (6, 60, 128, 188),
        "traffic_by_link.memory_to_directory": (6, 60, 256, 316)},
    ("region-table-evict-v1", "configs/region/region-evict.yml"): {
        "traffic_by_opcode.GetS.coherence": (4, 40, 0, 40),
        "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
        "traffic_by_opcode.GrantS.coherence": (3, 30, 192, 222),
        "traffic_by_opcode.GrantM.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.Commit.coherence": (5, 50, 0, 50),
        "traffic_by_opcode.CommitAck.coherence": (5, 50, 0, 50),
        "traffic_by_opcode.MemRead.coherence": (5, 50, 0, 50),
        "traffic_by_opcode.MemData.coherence": (5, 50, 320, 370),
        "traffic_by_opcode.ProbeI.directory_replacement": (2, 20, 0, 20),
        "traffic_by_opcode.ProbeData.directory_replacement": (1, 10, 64, 74),
        "traffic_by_opcode.ProbeDone.directory_replacement": (2, 20, 0, 20),
        "traffic_by_opcode.MemWrite.directory_replacement": (1, 10, 64, 74),
        "traffic_by_opcode.MemAck.directory_replacement": (1, 10, 0, 10),
        "traffic_by_link.cache_to_directory": (13, 130, 64, 194),
        "traffic_by_link.directory_to_cache": (12, 120, 320, 440),
        "traffic_by_link.directory_to_memory": (6, 60, 64, 124),
        "traffic_by_link.memory_to_directory": (6, 60, 320, 380)},
    ("dual-split-victim-v1", "configs/dual/dual-small-l.yml"): {
        "traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.GetM.coherence": (3, 30, 0, 30),
        "traffic_by_opcode.GrantS.coherence": (1, 10, 64, 74),
        "traffic_by_opcode.GrantM.coherence": (4, 40, 256, 296),
        "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
        "traffic_by_opcode.ProbeI.coherence": (1, 10, 0, 10),
        "traffic_by_opcode.ProbeData.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.ProbeDone.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.Commit.coherence": (5, 50, 0, 50),
        "traffic_by_opcode.CommitAck.coherence": (5, 50, 0, 50),
        "traffic_by_opcode.MemRead.coherence": (5, 50, 0, 50),
        "traffic_by_opcode.MemWrite.coherence": (2, 20, 128, 148),
        "traffic_by_opcode.MemData.coherence": (5, 50, 320, 370),
        "traffic_by_opcode.MemAck.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.ProbeI.split_replacement": (1, 10, 0, 10),
        "traffic_by_opcode.ProbeData.split_replacement": (1, 10, 64, 74),
        "traffic_by_opcode.ProbeDone.split_replacement": (1, 10, 0, 10),
        "traffic_by_opcode.MemWrite.split_replacement": (1, 10, 64, 74),
        "traffic_by_opcode.MemAck.split_replacement": (1, 10, 0, 10),
        "traffic_by_link.cache_to_directory": (16, 160, 192, 352),
        "traffic_by_link.directory_to_cache": (13, 130, 320, 450),
        "traffic_by_link.directory_to_memory": (8, 80, 192, 272),
        "traffic_by_link.memory_to_directory": (8, 80, 320, 400)},
    ("dual-release-v1", "configs/dual/dual-one-slot.yml"): {
        "traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
        "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
        "traffic_by_opcode.GrantM.coherence": (3, 30, 192, 222),
        "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
        "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
        "traffic_by_opcode.MemRead.coherence": (3, 30, 0, 30),
        "traffic_by_opcode.MemData.coherence": (3, 30, 192, 222),
        "traffic_by_opcode.PutM.cache_replacement": (1, 10, 64, 74),
        "traffic_by_opcode.ReleaseAck.cache_replacement": (1, 10, 0, 10),
        "traffic_by_opcode.MemWrite.cache_replacement": (1, 10, 64, 74),
        "traffic_by_opcode.MemAck.cache_replacement": (1, 10, 0, 10),
        "traffic_by_link.cache_to_directory": (7, 70, 64, 134),
        "traffic_by_link.directory_to_cache": (7, 70, 192, 262),
        "traffic_by_link.directory_to_memory": (4, 40, 64, 104),
        "traffic_by_link.memory_to_directory": (4, 40, 192, 232)},
}
TRAFFIC_COUNTS = ("messages", "control_bytes", "payload_bytes", "logical_bytes")


def option_traffic(forwarded: int, rows: dict, permission_only: int = 0) -> dict:
    """Hand-counted option traffic in TRAFFIC_TEST_TRACES form, plus forwarded_lines
    and permission_only_grants.

    rows gives messages and payload bytes per entry, as the README's Protocol
    options tables do; control bytes are 10 per message.
    """
    traffic = {"forwarded_lines": forwarded, "permission_only_grants": permission_only}
    for path, (messages, payload) in rows.items():
        traffic[path] = (messages, 10 * messages, payload, 10 * messages + payload)
    return traffic


# Direct forwarding. Hand-calculated counters and traffic
# (workloads/tests/README.md, Protocol options), as in the model's replay test:
# a 28-value row as in DUAL_TEST_TRACES, then forwarded_lines and the traffic rows.
FORWARD_TRAFFIC = option_traffic(2, {
    "traffic_by_opcode.GetS.coherence": (1, 0), "traffic_by_opcode.GetM.coherence": (2, 0),
    "traffic_by_opcode.GrantM.coherence": (1, 64), "traffic_by_opcode.ProbeS.coherence": (1, 0),
    "traffic_by_opcode.ProbeI.coherence": (1, 0), "traffic_by_opcode.ProbeData.coherence": (1, 64),
    "traffic_by_opcode.ProbeDone.coherence": (2, 0), "traffic_by_opcode.FwdData.coherence": (2, 128),
    "traffic_by_opcode.Commit.coherence": (3, 0), "traffic_by_opcode.CommitAck.coherence": (3, 0),
    "traffic_by_opcode.MemRead.coherence": (1, 0), "traffic_by_opcode.MemData.coherence": (1, 64),
    "traffic_by_opcode.MemWrite.coherence": (1, 64), "traffic_by_opcode.MemAck.coherence": (1, 0),
    "traffic_by_link.cache_to_directory": (9, 64), "traffic_by_link.directory_to_cache": (6, 64),
    "traffic_by_link.cache_to_cache": (2, 128), "traffic_by_link.directory_to_memory": (2, 64),
    "traffic_by_link.memory_to_directory": (2, 64)})
# forward-scope in line mode with read_grant exclusive, and in dual mode: D's
# clean M holder is probed but does not forward.
CLEAN_HOLDER_TRAFFIC = option_traffic(1, {
    "traffic_by_opcode.GetS.coherence": (3, 0), "traffic_by_opcode.GetM.coherence": (3, 0),
    "traffic_by_opcode.GrantS.coherence": (1, 64), "traffic_by_opcode.GrantM.coherence": (4, 256),
    "traffic_by_opcode.ProbeS.coherence": (2, 0), "traffic_by_opcode.ProbeData.coherence": (1, 64),
    "traffic_by_opcode.ProbeDone.coherence": (2, 0), "traffic_by_opcode.FwdData.coherence": (1, 64),
    "traffic_by_opcode.Commit.coherence": (6, 0), "traffic_by_opcode.CommitAck.coherence": (6, 0),
    "traffic_by_opcode.MemRead.coherence": (5, 0), "traffic_by_opcode.MemData.coherence": (5, 320),
    "traffic_by_opcode.MemWrite.coherence": (1, 64), "traffic_by_opcode.MemAck.coherence": (1, 0),
    "traffic_by_link.cache_to_directory": (15, 64), "traffic_by_link.directory_to_cache": (13, 320),
    "traffic_by_link.cache_to_cache": (1, 64), "traffic_by_link.directory_to_memory": (6, 64),
    "traffic_by_link.memory_to_directory": (6, 320)})
FORWARD_SCOPE_LINE_EXCLUSIVE = (
    (3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 1, 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0),
    CLEAN_HOLDER_TRAFFIC)
FORWARD_TEST_TRACES = {
    ("forward-v1", "configs/line/line-forward.yml"): (
        (1, 2, 0, 0, 0, 3, 0, 3, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0),
        FORWARD_TRAFFIC),
    ("forward-v1", "configs/region/region-forward.yml"): (
        (1, 2, 0, 0, 0, 3, 0, 3, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0),
        FORWARD_TRAFFIC),
    ("forward-v1", "configs/dual/dual-forward.yml"): (
        (1, 2, 0, 0, 0, 3, 0, 3, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
        FORWARD_TRAFFIC),
    ("forward-scope-v1", "configs/line/line-forward.yml"): (
        (3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0),
        option_traffic(1, {
            "traffic_by_opcode.GetS.coherence": (3, 0), "traffic_by_opcode.GetM.coherence": (3, 0),
            "traffic_by_opcode.GrantS.coherence": (2, 128), "traffic_by_opcode.GrantM.coherence": (3, 192),
            "traffic_by_opcode.ProbeS.coherence": (1, 0), "traffic_by_opcode.ProbeData.coherence": (1, 64),
            "traffic_by_opcode.ProbeDone.coherence": (1, 0), "traffic_by_opcode.FwdData.coherence": (1, 64),
            "traffic_by_opcode.Commit.coherence": (6, 0), "traffic_by_opcode.CommitAck.coherence": (6, 0),
            "traffic_by_opcode.MemRead.coherence": (5, 0), "traffic_by_opcode.MemData.coherence": (5, 320),
            "traffic_by_opcode.MemWrite.coherence": (1, 64), "traffic_by_opcode.MemAck.coherence": (1, 0),
            "traffic_by_link.cache_to_directory": (14, 64), "traffic_by_link.directory_to_cache": (12, 320),
            "traffic_by_link.cache_to_cache": (1, 64), "traffic_by_link.directory_to_memory": (6, 64),
            "traffic_by_link.memory_to_directory": (6, 320)})),
    ("forward-scope-v1", "configs/region/region-forward.yml"): (
        (3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 3, 6, 1, 0, 0, 0, 3, 0, 0, 0, 1, 4, 0, 0, 0, 1, 0, 0),
        option_traffic(1, {
            "traffic_by_opcode.GetS.coherence": (3, 0), "traffic_by_opcode.GetM.coherence": (3, 0),
            "traffic_by_opcode.GrantS.coherence": (2, 128), "traffic_by_opcode.GrantM.coherence": (3, 192),
            "traffic_by_opcode.ProbeS.coherence": (2, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
            "traffic_by_opcode.ProbeData.coherence": (3, 192), "traffic_by_opcode.ProbeDone.coherence": (3, 0),
            "traffic_by_opcode.FwdData.coherence": (1, 64),
            "traffic_by_opcode.Commit.coherence": (6, 0), "traffic_by_opcode.CommitAck.coherence": (6, 0),
            "traffic_by_opcode.MemRead.coherence": (5, 0), "traffic_by_opcode.MemData.coherence": (5, 320),
            "traffic_by_opcode.MemWrite.coherence": (3, 192), "traffic_by_opcode.MemAck.coherence": (3, 0),
            "traffic_by_link.cache_to_directory": (18, 192), "traffic_by_link.directory_to_cache": (14, 320),
            "traffic_by_link.cache_to_cache": (1, 64), "traffic_by_link.directory_to_memory": (8, 192),
            "traffic_by_link.memory_to_directory": (8, 320)})),
    ("forward-scope-v1", "configs/dual/dual-forward.yml"): (
        (3, 3, 0, 0, 0, 6, 0, 6, 0, 5, 1, 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 2),
        CLEAN_HOLDER_TRAFFIC),
    ("region-getm-fwd-v1", "configs/region/region-forward.yml"): (
        (2, 3, 0, 0, 0, 5, 0, 5, 0, 4, 2, 1, 2, 0, 0, 0, 2, 0, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0),
        option_traffic(1, {
            "traffic_by_opcode.GetS.coherence": (2, 0), "traffic_by_opcode.GetM.coherence": (3, 0),
            "traffic_by_opcode.GrantS.coherence": (2, 128), "traffic_by_opcode.GrantM.coherence": (2, 128),
            "traffic_by_opcode.ProbeS.coherence": (1, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
            "traffic_by_opcode.ProbeData.coherence": (2, 128), "traffic_by_opcode.ProbeDone.coherence": (2, 0),
            "traffic_by_opcode.FwdData.coherence": (1, 64),
            "traffic_by_opcode.Commit.coherence": (5, 0), "traffic_by_opcode.CommitAck.coherence": (5, 0),
            "traffic_by_opcode.MemRead.coherence": (4, 0), "traffic_by_opcode.MemData.coherence": (4, 256),
            "traffic_by_opcode.MemWrite.coherence": (2, 128), "traffic_by_opcode.MemAck.coherence": (2, 0),
            "traffic_by_link.cache_to_directory": (14, 128), "traffic_by_link.directory_to_cache": (11, 256),
            "traffic_by_link.cache_to_cache": (1, 64), "traffic_by_link.directory_to_memory": (6, 128),
            "traffic_by_link.memory_to_directory": (6, 256)})),
    ("region-fwd-above-v1", "configs/region/region-forward.yml"): (
        (3, 5, 0, 0, 1, 6, 1, 7, 0, 5, 4, 3, 3, 0, 0, 0, 4, 0, 0, 0, 2, 2, 0, 0, 0, 1, 0, 0),
        option_traffic(2, {
            "traffic_by_opcode.GetS.coherence": (3, 0), "traffic_by_opcode.GetM.coherence": (4, 0),
            "traffic_by_opcode.GrantS.coherence": (2, 128), "traffic_by_opcode.GrantM.coherence": (3, 192),
            "traffic_by_opcode.ProbeS.coherence": (2, 0), "traffic_by_opcode.ProbeI.coherence": (2, 0),
            "traffic_by_opcode.ProbeData.coherence": (4, 256), "traffic_by_opcode.ProbeDone.coherence": (4, 0),
            "traffic_by_opcode.FwdData.coherence": (2, 128),
            "traffic_by_opcode.Commit.coherence": (7, 0), "traffic_by_opcode.CommitAck.coherence": (7, 0),
            "traffic_by_opcode.MemRead.coherence": (5, 0), "traffic_by_opcode.MemData.coherence": (5, 320),
            "traffic_by_opcode.MemWrite.coherence": (4, 256), "traffic_by_opcode.MemAck.coherence": (4, 0),
            "traffic_by_link.cache_to_directory": (22, 256), "traffic_by_link.directory_to_cache": (16, 320),
            "traffic_by_link.cache_to_cache": (2, 128), "traffic_by_link.directory_to_memory": (9, 256),
            "traffic_by_link.memory_to_directory": (9, 320)})),
}
FORWARD_CONFIGS = ("configs/line/line-forward.yml", "configs/region/region-forward.yml", "configs/dual/dual-forward.yml")
# Upgrades without data. Hand-calculated counters and traffic
# (workloads/tests/README.md, Protocol options), as in the model's replay test.
UPGRADE_TEST_TRACES = {
    ("upgrade-v1", "configs/line/line-permission.yml"): (
        (4, 2, 0, 0, 0, 4, 2, 6, 0, 4, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0),
        option_traffic(0, {
            "traffic_by_opcode.GetS.coherence": (4, 0), "traffic_by_opcode.Upgrade.coherence": (2, 0),
            "traffic_by_opcode.GrantS.coherence": (4, 256), "traffic_by_opcode.GrantM.coherence": (2, 0),
            "traffic_by_opcode.ProbeS.coherence": (1, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
            "traffic_by_opcode.ProbeData.coherence": (1, 64), "traffic_by_opcode.ProbeDone.coherence": (2, 0),
            "traffic_by_opcode.Commit.coherence": (6, 0), "traffic_by_opcode.CommitAck.coherence": (6, 0),
            "traffic_by_opcode.MemRead.coherence": (4, 0), "traffic_by_opcode.MemData.coherence": (4, 256),
            "traffic_by_opcode.MemWrite.coherence": (1, 64), "traffic_by_opcode.MemAck.coherence": (1, 0),
            "traffic_by_link.cache_to_directory": (15, 64), "traffic_by_link.directory_to_cache": (14, 256),
            "traffic_by_link.directory_to_memory": (5, 64), "traffic_by_link.memory_to_directory": (5, 256)},
            permission_only=2)),
    ("upgrade-v1", "configs/region/region-permission.yml"): (
        (4, 2, 0, 0, 1, 4, 1, 5, 0, 4, 2, 2, 1, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0),
        option_traffic(0, {
            "traffic_by_opcode.GetS.coherence": (4, 0), "traffic_by_opcode.Upgrade.coherence": (1, 0),
            "traffic_by_opcode.GrantS.coherence": (4, 256), "traffic_by_opcode.GrantM.coherence": (1, 0),
            "traffic_by_opcode.ProbeS.coherence": (1, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
            "traffic_by_opcode.ProbeData.coherence": (2, 128), "traffic_by_opcode.ProbeDone.coherence": (2, 0),
            "traffic_by_opcode.Commit.coherence": (5, 0), "traffic_by_opcode.CommitAck.coherence": (5, 0),
            "traffic_by_opcode.MemRead.coherence": (4, 0), "traffic_by_opcode.MemData.coherence": (4, 256),
            "traffic_by_opcode.MemWrite.coherence": (2, 128), "traffic_by_opcode.MemAck.coherence": (2, 0),
            "traffic_by_link.cache_to_directory": (14, 128), "traffic_by_link.directory_to_cache": (12, 256),
            "traffic_by_link.directory_to_memory": (6, 128), "traffic_by_link.memory_to_directory": (6, 256)},
            permission_only=1)),
    ("upgrade-v1", "configs/dual/dual-permission.yml"): (
        (4, 2, 0, 0, 1, 4, 1, 5, 0, 4, 1, 2, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),
        option_traffic(0, {
            "traffic_by_opcode.GetS.coherence": (4, 0), "traffic_by_opcode.Upgrade.coherence": (1, 0),
            "traffic_by_opcode.GrantS.coherence": (2, 128), "traffic_by_opcode.GrantM.coherence": (3, 128),
            "traffic_by_opcode.ProbeS.coherence": (2, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
            "traffic_by_opcode.ProbeData.coherence": (1, 64), "traffic_by_opcode.ProbeDone.coherence": (3, 0),
            "traffic_by_opcode.Commit.coherence": (5, 0), "traffic_by_opcode.CommitAck.coherence": (5, 0),
            "traffic_by_opcode.MemRead.coherence": (4, 0), "traffic_by_opcode.MemData.coherence": (4, 256),
            "traffic_by_opcode.MemWrite.coherence": (1, 64), "traffic_by_opcode.MemAck.coherence": (1, 0),
            "traffic_by_link.cache_to_directory": (14, 64), "traffic_by_link.directory_to_cache": (13, 256),
            "traffic_by_link.directory_to_memory": (5, 64), "traffic_by_link.memory_to_directory": (5, 256)},
            permission_only=1)),
}
PERMISSION_CONFIGS = ("configs/line/line-permission.yml", "configs/region/region-permission.yml",
                      "configs/dual/dual-permission.yml")


def upgrade_touch_traffic(grant_s: int, grant_m: int, replaced: bool) -> dict:
    """upgrade-touch-v1's traffic: dual grants seq 5 as M; on the 2-way config seq 5
    also releases B from the CPU and replaces B's line entry."""
    r = int(replaced)
    rows = {
        "traffic_by_opcode.GetS.coherence": (4, 0), "traffic_by_opcode.GetM.coherence": (2, 0),
        "traffic_by_opcode.Upgrade.coherence": (1, 0),
        "traffic_by_opcode.GrantS.coherence": (grant_s, 64 * grant_s),
        "traffic_by_opcode.GrantM.coherence": (grant_m, 64 * (grant_m - 1)),
        "traffic_by_opcode.ProbeS.coherence": (3, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
        "traffic_by_opcode.ProbeData.coherence": (3, 192), "traffic_by_opcode.ProbeDone.coherence": (4, 0),
        "traffic_by_opcode.Commit.coherence": (7, 0), "traffic_by_opcode.CommitAck.coherence": (7, 0),
        "traffic_by_opcode.MemRead.coherence": (6, 0), "traffic_by_opcode.MemData.coherence": (6, 384),
        "traffic_by_opcode.MemWrite.coherence": (3, 192), "traffic_by_opcode.MemAck.coherence": (3, 0),
        "traffic_by_link.cache_to_directory": (21 + 2 * r, 192),
        "traffic_by_link.directory_to_cache": (18 + 2 * r, 384),
        "traffic_by_link.directory_to_memory": (9, 192), "traffic_by_link.memory_to_directory": (9, 384)}
    if replaced:
        rows |= {"traffic_by_opcode.PutS.cache_replacement": (1, 0),
                 "traffic_by_opcode.ReleaseAck.cache_replacement": (1, 0),
                 "traffic_by_opcode.ProbeI.directory_replacement": (1, 0),
                 "traffic_by_opcode.ProbeDone.directory_replacement": (1, 0)}
    return option_traffic(0, rows, permission_only=1)


# An Upgrade's replacement touch and kept bytes (README, Protocol options): on
# line-sets-plru-perm.yml the touch decides seq 5's victims.
UPGRADE_TEST_TRACES |= {
    ("upgrade-touch-v1", "configs/line/line-permission.yml"): (
        (4, 3, 0, 0, 0, 6, 1, 7, 0, 6, 3, 3, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0),
        upgrade_touch_traffic(4, 3, False)),
    ("upgrade-touch-v1", "configs/region/region-permission.yml"): (
        (4, 3, 0, 0, 0, 6, 1, 7, 0, 6, 3, 3, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0),
        upgrade_touch_traffic(4, 3, False)),
    ("upgrade-touch-v1", "configs/dual/dual-permission.yml"): (
        (4, 3, 0, 0, 0, 6, 1, 7, 0, 6, 3, 3, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 2),
        upgrade_touch_traffic(3, 4, False)),
    ("upgrade-touch-v1", "configs/line/line-sets-plru-perm.yml"): (
        (4, 3, 0, 0, 0, 6, 1, 7, 1, 6, 3, 3, 1, 1, 1, 0, 3, 0, 0, 0, 0, 0, 1, 0, 2, 0, 0, 0),
        upgrade_touch_traffic(4, 3, True)),
    # A dual Upgrade also touches the owner's region entry; on the 2-way region
    # sets that touch decides seq 6's region victim.
    ("dual-upgrade-touch-v1", "configs/dual/dual-sets-plru-perm.yml"): (
        (5, 3, 0, 0, 0, 7, 1, 8, 0, 7, 2, 1, 1, 0, 3, 0, 1, 0, 1, 0, 0, 0, 0, 2, 1, 2, 1, 1),
        option_traffic(0, {
            "traffic_by_opcode.GetS.coherence": (5, 0), "traffic_by_opcode.GetM.coherence": (2, 0),
            "traffic_by_opcode.Upgrade.coherence": (1, 0),
            "traffic_by_opcode.GrantS.coherence": (1, 64), "traffic_by_opcode.GrantM.coherence": (7, 384),
            "traffic_by_opcode.ProbeS.coherence": (1, 0), "traffic_by_opcode.ProbeI.coherence": (1, 0),
            "traffic_by_opcode.ProbeData.coherence": (1, 64), "traffic_by_opcode.ProbeDone.coherence": (2, 0),
            "traffic_by_opcode.Commit.coherence": (8, 0), "traffic_by_opcode.CommitAck.coherence": (8, 0),
            "traffic_by_opcode.MemRead.coherence": (7, 0), "traffic_by_opcode.MemData.coherence": (7, 448),
            "traffic_by_opcode.MemWrite.coherence": (1, 64), "traffic_by_opcode.MemAck.coherence": (1, 0),
            "traffic_by_opcode.ProbeI.directory_replacement": (3, 0),
            "traffic_by_opcode.ProbeData.directory_replacement": (1, 64),
            "traffic_by_opcode.ProbeDone.directory_replacement": (3, 0),
            "traffic_by_opcode.MemWrite.directory_replacement": (1, 64),
            "traffic_by_opcode.MemAck.directory_replacement": (1, 0),
            "traffic_by_link.cache_to_directory": (23, 128), "traffic_by_link.directory_to_cache": (21, 448),
            "traffic_by_link.directory_to_memory": (9, 128), "traffic_by_link.memory_to_directory": (9, 448)},
            permission_only=1)),
}
# What an options twin changes in its config.
OPTION_EDITS = (("read_grant: shared", "read_grant: exclusive"),
                ("dirty_transfer: memory", "dirty_transfer: forward"),
                ("upgrade_grant: data", "upgrade_grant: permission"))
# Twins with two of the three options, for the combinations the options twin
# skips: an exclusive read grant with forwarding but Upgrades with data, and a
# shared read grant with forwarding and Upgrades without data.
EXCLUSIVE_FORWARD_EDITS = OPTION_EDITS[:2]
FORWARD_PERMISSION_EDITS = OPTION_EDITS[1:]
PAIR_TWIN_PRESET = "bulk_shared-tiny"
# The option test traces replay on the twins like every other directed trace.
OPTION_REPLAY_TRACES = ("forward-v1", "forward-scope-v1", "region-getm-fwd-v1", "region-fwd-above-v1",
                        "upgrade-v1")
OPTION_RANDOM_CONFIGS = ("configs/line/line-evict.yml", "configs/region/region-evict.yml",
                         "configs/dual/dual-small-l.yml", "configs/dual/dual-small-e.yml")
# 2-way tree_plru sets: forward-v1's FwdData install is the first touch of its
# set. upgrade-v1's upgraded units are alone in their sets, so only
# upgrade-touch-v1's Upgrade changes a tree and decides the next victims.
OPTION_PLRU_CONFIGS = ("configs/line/line-sets-plru.yml", "configs/region/region-sets-plru.yml",
                       "configs/dual/dual-sets-plru.yml")
# FwdData between agent IDs above 1, at an agent count that is not a power of two
# and at 16, on shared/forward/permission twins with agent_count changed. Each
# tuple names the agents of the records below: seq 1 forwards p's dirty line to q,
# seq 2 q's to r, seq 4 is r's Upgrade, seq 5 forwards r's to s and seq 6 s's to t.
FORWARD_AGENT_IDS = {3: (2, 0, 1, 2, 0), 16: (15, 0, 7, 9, 15)}
# The random preset at 16 and 5 agents, generated from the 16- and 5-agent
# twins of line-sets-a4.yml's forward/permission twin, on such twins of the
# *-sets-a4.yml configs: agents 8 and up hit, miss, hold dirty lines and are
# probed, on set-associative tables with forwarding and Upgrades.
WIDE_AGENT_CONFIGS = {16: SETS_A4_CONFIGS, 5: ("configs/dual/dual-sets-a4.yml",)}
A4_SETS_GENERATION_CONFIG = "configs/line/line-sets-a4.yml"
FORWARD_AGENT_RECORDS = """\
0 {p} WRITE 0x1000 8 0x1111111111111111 -
1 {q} WRITE 0x1000 4 0x22222222 -
2 {r} READ 0x1000 8 0x1111111122222222 -
3 {p} READ 0x1000 8 0x1111111122222222 -
4 {r} WRITE 0x1000 8 0x3333333333333333 -
5 {s} WRITE 0x1000 4 0x44444444 -
6 {t} READ 0x1000 8 0x3333333344444444 -
"""
# Sectored region entries (docs/protocol.md, Sectored region entries), on
# sectored twins: the config with only region_entry: sectored, generated as
# build/rtl-test/configs/<config>-sectored.yml. All are checked against the
# model alone; the model's replay test holds the hand values. The two
# sectored-silent traces are in the silent cases.
SECTORED_EDITS = (("region_entry: coarse", "region_entry: sectored"),)
SECTORED_TEST_TRACES = (
    ("sectored-unused-line-v1", "configs/region/region-default.yml"),
    ("sectored-read-dirty-neighbor-v1", "configs/region/region-default.yml"),
    ("sectored-no-promotion-v1", "configs/region/region-default.yml"),
    ("sectored-no-promotion-v1", "configs/region/region-permission.yml"),
    ("sectored-unused-line-grant-v1", "configs/region/region-default.yml"),
    ("sectored-unused-line-grant-v1", "configs/region/region-exclusive.yml"),
    ("sectored-releases-v1", "configs/region/region-evict.yml"),
    ("sectored-entry-replacement-v1", "configs/region/region-one-entry.yml"),
    ("sectored-forward-v1", "configs/region/region-forward.yml"),
    ("sectored-three-sharers-v1", "configs/region/region-a4.yml"),
)
# Then every region-mode directed pair replayed sectored, at one seed (0010 test
# 10), and random stress where entries are replaced: the 2-agent preset on the
# small tables, with the exclusive grant, on the options twin of region-evict.yml
# and with one-line regions; the 4-agent preset on a one-set table and on 4-way
# tree_plru sets.
SECTORED_REPLAY_PAIRS = REGION_TEST_TRACES + (
    ("region-sets-conflict-v1", "configs/region/region-sets-rr.yml"),
    ("region-sets-conflict-v1", "configs/region/region-sets-plru.yml"))
SECTORED_RANDOM_CONFIGS = ("configs/region/region-evict.yml", "configs/region/region-one-slot.yml",
                           "configs/region/region-evict-exclusive.yml", "configs/region/region-r1-evict.yml")
SECTORED_A4_RANDOM_CONFIGS = ("configs/region/region-evict-a4.yml", "configs/region/region-sets-a4-evict.yml")
# The patterns sized so coherence causes the misses, and the sparse ones.
SECTORED_PRESETS = ("sparse_gather-tiny", "flag_queue-tiny", "read_shared-tiny", "partitioned_reuse-tiny",
                    "llm_serve_paged-tiny", "agentic_colocate-tiny", "taskq_steal-tiny", "embed_zipf-tiny")
# Dual mode's shared pool (decision 0009), in cases named pool/, on pool twins:
# a dual config with only dual_pool_entries and dual_pool_ways changed (and
# replacement, for -plru), generated as <config>-pool<P>w<W>[-plru].yml. First
# the hand-counted pool traces on their replay-test pools of dual-default.yml,
# keyed (trace, P, W, tree_plru), with hand values copied from the model's
# replay test (workloads/tests/README.md, Dual variant) in DUAL_TEST_TRACES'
# row format.
POOL_TEST_TRACES = {
    ("dual-variant-pool-regions-v1", 8, 8, False):
        (9, 0, 0, 1, 0, 8, 0, 8, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0, 0),
    ("dual-variant-pool-lines-v1", 8, 8, False):
        (6, 6, 0, 0, 0, 12, 0, 12, 0, 12, 6, 6, 0, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 6, 3, 6, 6),
    ("dual-variant-pool-skip-v1", 4, 4, False):
        (8, 0, 0, 0, 0, 8, 0, 8, 0, 8, 0, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 1, 1, 2, 3, 3, 1),
    ("dual-variant-pool-skip-v1", 4, 4, True):
        (8, 0, 0, 0, 0, 8, 0, 8, 0, 8, 0, 1, 0, 0, 2, 1, 0, 0, 0, 0, 0, 0, 1, 1, 2, 3, 2, 1),
    ("dual-variant-pool-cross-type-v1", 4, 4, False):
        (8, 2, 0, 0, 0, 10, 0, 10, 0, 10, 2, 1, 0, 0, 5, 1, 0, 0, 2, 0, 0, 0, 1, 3, 1, 4, 2, 1),
    ("dual-variant-pool-own-region-requester-v1", 4, 4, False):
        (8, 2, 0, 0, 0, 10, 0, 10, 0, 10, 2, 1, 0, 0, 3, 2, 0, 0, 0, 2, 0, 0, 1, 2, 1, 4, 2, 1),
    ("dual-variant-pool-own-region-dirty-v1", 4, 4, False):
        (8, 2, 0, 0, 0, 9, 1, 10, 0, 10, 2, 2, 1, 0, 2, 1, 0, 0, 1, 1, 0, 0, 1, 2, 1, 4, 2, 2),
    ("dual-variant-pool-sets-v1", 8, 2, False):
        (7, 5, 0, 0, 0, 11, 1, 12, 0, 12, 5, 5, 1, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0, 4, 1, 4, 4),
    ("dual-variant-pool-sets-plru-v1", 8, 2, True):
        (3, 4, 0, 1, 0, 5, 1, 6, 0, 6, 3, 1, 1, 0, 2, 0, 1, 0, 2, 0, 0, 0, 0, 1, 1, 1, 1, 1),
}
# Then, checked against the model alone, random stress where entries of either
# type evict each other, as (config, P, W, tree_plru, seeds): the 2-agent preset
# on one-set 4-way pools under both policies, 2-way pools of 4 and 3 sets, an
# 8-way pool of 2 sets, and 2-way pools on the options twins of dual-small-l.yml
# (round_robin) and dual-sets-plru.yml (every option); the 4-agent preset on
# tree_plru pools of 4 and 2 sets of 4 ways and one 16-way set; and the 5-agent
# preset on dual-sets-a4.yml's forward/permission twin.
POOL_RANDOM_RUNS = (
    ("configs/dual/dual-default.yml", 4, 4, False, SEEDS),
    ("configs/dual/dual-default.yml", 4, 4, True, SEEDS),
    ("configs/dual/dual-default.yml", 8, 2, False, SEEDS),
    ("configs/dual/dual-default.yml", 8, 2, True, SEEDS),
    ("configs/dual/dual-default.yml", 6, 2, False, SEEDS),
    ("configs/dual/dual-default.yml", 16, 8, False, TWIN_SEEDS),
)
POOL_OPTION_RANDOM_CONFIGS = ("configs/dual/dual-small-l.yml", "configs/dual/dual-sets-plru.yml")
POOL_A4_RANDOM_RUNS = (
    ("configs/dual/dual-sets-a4.yml", 16, 4, SEEDS),
    ("configs/dual/dual-sets-a4-evict.yml", 8, 4, SEEDS),
    ("configs/dual/dual-deep-a4.yml", 16, 16, TWIN_SEEDS),
)
# Every dual directed pair above, and the dual forwarding and Upgrade traces,
# replayed on a one-set 4-way pool twin of its own config, at one seed; and the
# coherence-sized tiny presets on dual-default.yml's.
POOL_PRESETS = ("bulk_shared-tiny", "flag_queue-tiny", "read_shared-tiny", "partitioned_reuse-tiny")
# Silent clean evictions (docs/protocol.md, Silent clean evictions), in cases
# named silent/. First the hand-counted silent traces on their configs, in
# DUAL_TEST_TRACES' row format, copied from the model's replay test
# (workloads/tests/README.md, Protocol options).
SILENT_TEST_TRACES = {
    ("silent-v1", "configs/line/line-silent.yml"):
        (4, 2, 0, 0, 0, 5, 1, 6, 1, 6, 1, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0),
    ("silent-v1", "configs/region/region-silent.yml"):
        (4, 2, 0, 0, 0, 5, 1, 6, 1, 6, 1, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0),
    ("silent-v1", "configs/dual/dual-silent.yml"):
        (4, 2, 0, 0, 1, 5, 0, 5, 1, 5, 1, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 3, 1, 1),
    ("silent-then-write-v1", "configs/line/line-silent-perm.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0),
    ("silent-then-write-v1", "configs/region/region-silent-perm.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0),
    ("silent-then-write-v1", "configs/dual/dual-silent-perm.yml"):
        (4, 1, 0, 0, 0, 5, 0, 5, 0, 5, 1, 1, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 3, 1, 1),
    ("dual-upgrade-stale-v1", "configs/dual/dual-silent-perm.yml"):
        (5, 1, 0, 0, 0, 5, 1, 6, 0, 5, 1, 2, 0, 2, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 2, 1, 1),
}
# Then, checked against the model alone, seeds 1-3: the exclusive-grant and
# sectored silent traces on twins of region-silent.yml and line-silent.yml;
# every hand-counted pair above replayed sectored (region) or on a one-set
# 4-way pool (dual); and random stress on silent twins (only clean_eviction
# changed, generated as <config>-silent.yml) of the small-capacity configs,
# sectored and with every option, on dual-silent.yml and its pool, and on the
# 4-agent evicting ones. The
# merge silent trace is in the merge cases, and the bypass one in the bypass
# cases.
SILENT_EDITS = (("clean_eviction: notify", "clean_eviction: silent"),)
EXCLUSIVE_EDITS = OPTION_EDITS[:1]
SILENT_RANDOM_CONFIGS = ("configs/line/line-evict.yml", "configs/region/region-evict.yml",
                         "configs/dual/dual-small-l.yml", "configs/dual/dual-small-e.yml")
SILENT_A4_RANDOM_CONFIGS = ("configs/line/line-evict-a4.yml", "configs/region/region-evict-a4.yml",
                            "configs/region/region-sets-a4-evict.yml", "configs/dual/dual-sets-a4-evict.yml")
# Lazy merge (docs/protocol.md, Lazy merge), in cases named merge/, on merge
# twins (dual_merge changed to lazy, then the sizes and options the model's
# replay test changes, generated as <config>-merge[-<change>].yml). First the
# hand-counted merge traces, in DUAL_TEST_TRACES' row format, copied from the
# model's replay test (workloads/tests/README.md, Dual variant); the
# dual_variant counters stay model only. The traces that need the owner bypass
# (merge-revoked, merged-mark-split) are in the bypass cases. Each row names its config as
# a key of MERGE_TWINS, or pool4w4: the merge twin of dual-default.yml's
# one-set 4-way pool.
MERGE_EDITS = (("dual_merge: none", "dual_merge: lazy"),)
ONE_LINE_ACCEL_EDITS = (("accel_cache_lines: 8", "accel_cache_lines: 1"), ("cache_ways: 8", "cache_ways: 1"))
TWO_LINE_CPU_EDITS = (("cpu_cache_lines: 8", "cpu_cache_lines: 2"), ("cache_ways: 8", "cache_ways: 2"))
MERGE_TWINS = {
    "small-l": ("configs/dual/dual-small-l.yml", MERGE_EDITS, "merge"),
    "accel1": ("configs/dual/dual-small-l.yml", MERGE_EDITS + ONE_LINE_ACCEL_EDITS, "merge-accel1"),
    "accel1-permission": ("configs/dual/dual-small-l.yml",
                          MERGE_EDITS + ONE_LINE_ACCEL_EDITS + OPTION_EDITS[2:], "merge-accel1-permission"),
    "forward": ("configs/dual/dual-small-l.yml", MERGE_EDITS + OPTION_EDITS[1:2], "merge-forward"),
    "cpu2": ("configs/dual/dual-small-l.yml", MERGE_EDITS + TWO_LINE_CPU_EDITS, "merge-cpu2"),
    "region1": ("configs/dual/dual-small-l.yml",
                MERGE_EDITS + (("directory_region_entries: 4", "directory_region_entries: 1"),
                               ("directory_region_ways: 4", "directory_region_ways: 1")), "merge-region1"),
    "silent-line1": ("configs/dual/dual-silent.yml",
                     MERGE_EDITS + (("directory_line_entries: 16", "directory_line_entries: 1"),
                                    ("directory_line_ways: 16", "directory_line_ways: 1")), "merge-line1"),
}
MERGE_TEST_TRACES = {
    ("dual-variant-merge-shared-v1", "accel1"):
        (3, 3, 0, 1, 0, 5, 0, 5, 1, 5, 2, 2, 0, 1, 0, 0, 2, 0, 0, 0, 0, 0, 1, 0, 1, 2, 2, 2),
    ("dual-variant-merged-s-probe-v1", "accel1"):
        (4, 3, 0, 1, 0, 6, 0, 6, 2, 6, 2, 2, 0, 2, 0, 1, 2, 0, 0, 0, 0, 0, 2, 0, 1, 2, 3, 3),
    ("dual-variant-merge-modified-v1", "small-l"):
        (3, 4, 0, 0, 0, 6, 1, 7, 0, 7, 3, 3, 1, 0, 0, 2, 3, 0, 0, 0, 0, 0, 2, 0, 1, 2, 3, 3),
    ("dual-variant-merge-modified-v1", "forward"):
        (3, 4, 0, 0, 0, 6, 1, 7, 0, 4, 3, 3, 1, 0, 0, 2, 3, 0, 0, 0, 0, 0, 2, 0, 1, 2, 3, 3),
    ("dual-variant-merged-write-v1", "accel1"):
        (4, 4, 0, 1, 0, 6, 1, 7, 2, 7, 3, 3, 0, 2, 0, 1, 3, 0, 0, 0, 0, 0, 2, 0, 1, 2, 3, 3),
    ("dual-variant-merged-write-v1", "accel1-permission"):
        (4, 4, 0, 1, 0, 6, 1, 7, 2, 6, 3, 3, 0, 2, 0, 1, 3, 0, 0, 0, 0, 0, 2, 0, 1, 2, 3, 3),
    ("dual-variant-no-merge-v1", "small-l"):
        (4, 7, 0, 0, 0, 11, 0, 11, 0, 11, 6, 2, 2, 0, 0, 6, 4, 0, 0, 2, 0, 0, 4, 0, 1, 2, 5, 4),
    ("dual-variant-merge-same-region-v1", "small-l"):
        (5, 3, 0, 1, 0, 6, 1, 7, 0, 7, 3, 3, 1, 0, 0, 2, 3, 0, 0, 0, 0, 0, 2, 0, 1, 1, 3, 3),
    ("dual-variant-merged-release-v1", "cpu2"):
        (5, 3, 0, 1, 0, 6, 1, 7, 1, 7, 3, 2, 1, 1, 0, 0, 2, 1, 0, 0, 0, 0, 1, 0, 1, 2, 2, 2),
    ("dual-variant-merged-replace-v1", "region1"):
        (6, 4, 0, 1, 0, 8, 1, 9, 0, 9, 4, 2, 1, 0, 3, 0, 2, 0, 2, 0, 0, 0, 1, 2, 1, 1, 2, 2),
    ("dual-variant-merge-silent-v1", "silent-line1"):
        (7, 1, 0, 0, 0, 8, 0, 8, 1, 8, 1, 1, 0, 4, 0, 2, 0, 1, 0, 0, 0, 0, 2, 0, 1, 4, 3, 2),
    ("dual-variant-pool-merge-v1", "pool4w4"):
        (3, 5, 0, 1, 0, 6, 1, 7, 0, 7, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 1, 4, 1, 1),
    ("dual-variant-pool-merge-unpublished-v1", "pool4w4"):
        (4, 4, 0, 0, 0, 7, 1, 8, 0, 8, 2, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 1, 4, 1, 1),
}
# Then, checked against the model alone, seeds 1-3: merges during a split that
# the hand-counted traces leave out (workloads/tests/README.md, Merges during a
# split, checked against the model), keyed as above.
MERGE_MODEL_TRACES = (
    ("dual-variant-pool-split-merge-keep-v1", "pool4w4"),
    ("dual-variant-pool-split-merge-same-v1", "pool4w4"),
    ("dual-variant-pool-split-merge-other-v1", "pool4w4"),
    ("dual-variant-merge-clear-target-same-region-v1", "small-l"),
)
# Then random stress, checked against the model alone, seeds 1-3, on merge
# twins where the model merges (each run merges 2 to 83 victims): two tables
# with one line entry, with every option and with silent, and with the owner's
# write to a merged S copy (a 1-line accel cache with permission, an Upgrade;
# a 2-line CPU cache, a GetM); pools of 2 and 4 ways under both policies, with
# every option, with permission (the owner's Upgrade of a merged line) and with
# silent; and at 4 agents, the evicting tables and 16-entry pools of
# dual-sets-a4.yml, and its two tables cut to 2 line sets and 4 region sets of
# 2 ways: two lines in one line set (an even number of lines apart) can be in
# different region sets (lines 0 and 4: regions 0 and 1), so with SRAM tables
# a merge reads the victim's region set
# into the region memory's second window, which no other two-table twin does.
# Entries: (base config, edits before the merge edit and their suffix, pool or
# None).
MERGE_RANDOM_RUNS = (
    ("configs/dual/dual-small-l.yml", (), None),
    ("configs/dual/dual-small-l.yml", (OPTION_EDITS, "options"), None),
    ("configs/dual/dual-small-l.yml", (SILENT_EDITS, "silent"), None),
    ("configs/dual/dual-small-l.yml", (ONE_LINE_ACCEL_EDITS + OPTION_EDITS[2:], "accel1-permission"), None),
    ("configs/dual/dual-small-l.yml", (TWO_LINE_CPU_EDITS, "cpu2"), None),
    ("configs/dual/dual-small-l.yml", (), (4, 2, False)),
    ("configs/dual/dual-small-l.yml", (OPTION_EDITS, "options"), (4, 2, False)),
    ("configs/dual/dual-default.yml", (), (4, 4, False)),
    ("configs/dual/dual-default.yml", (), (4, 4, True)),
    ("configs/dual/dual-default.yml", (OPTION_EDITS[2:], "permission"), (4, 4, False)),
    ("configs/dual/dual-silent.yml", (), (4, 2, False)),
)
MERGE_A4_RANDOM_RUNS = (
    ("configs/dual/dual-sets-a4-evict.yml", (), None),
    ("configs/dual/dual-sets-a4.yml", (), (16, 4, False)),
    ("configs/dual/dual-sets-a4.yml", (OPTION_EDITS, "options"), (16, 4, False)),
    ("configs/dual/dual-sets-a4.yml", ((("directory_line_entries: 16", "directory_line_entries: 4"),
                                        ("directory_line_ways: 4", "directory_line_ways: 2"),
                                        ("directory_region_ways: 4", "directory_region_ways: 2")),
                                       "line4w2-region8w2"), None),
)
# The owner bypass (docs/protocol.md, Owner bypass), in cases named bypass/, on
# bypass twins (owner_bypass_entries and owner_bypass_ways 4, plus the sizes,
# options or variant fields a trace needs, generated as <config>-<suffix>.yml).
# Each twin is a key of BYPASS_TWINS: (base config, edits, suffix).
BYPASS_EDITS = (("owner_bypass_entries: 0", "owner_bypass_entries: 4"),
                ("owner_bypass_ways: 1", "owner_bypass_ways: 4"))
TWO_LINE_CACHE_EDITS = (("cpu_cache_lines: 8", "cpu_cache_lines: 2"), ("accel_cache_lines: 8", "accel_cache_lines: 2"),
                        ("cache_ways: 8", "cache_ways: 2"))
TAG_REPLACEMENT_EDITS = (("owner_bypass_entries: 0", "owner_bypass_entries: 2"),
                         ("owner_bypass_ways: 1", "owner_bypass_ways: 2"),
                         ("directory_region_entries: 4", "directory_region_entries: 8"),
                         ("directory_region_ways: 4", "directory_region_ways: 8"),
                         ("cpu_cache_lines: 8", "cpu_cache_lines: 16"), ("accel_cache_lines: 8", "accel_cache_lines: 4"),
                         ("cache_ways: 8", "cache_ways: 4"))
PLRU_EDITS = (("replacement: round_robin", "replacement: tree_plru"),)
BYPASS_W2_EDITS = (("owner_bypass_entries: 0", "owner_bypass_entries: 4"),
                   ("owner_bypass_ways: 1", "owner_bypass_ways: 2"))
BYPASS_TWINS = {
    "default": ("configs/dual/dual-default.yml", BYPASS_EDITS, "bypass"),
    "forward": ("configs/dual/dual-forward.yml", BYPASS_EDITS, "bypass"),
    "exclusive": ("configs/dual/dual-exclusive.yml", BYPASS_EDITS, "bypass"),
    "permission": ("configs/dual/dual-permission.yml", BYPASS_EDITS, "bypass"),
    "silent": ("configs/dual/dual-silent.yml", BYPASS_EDITS, "bypass"),
    "small-e": ("configs/dual/dual-small-e.yml", BYPASS_EDITS, "bypass"),
    "small-e-r16": ("configs/dual/dual-small-e.yml", BYPASS_EDITS + (("region_lines: 4", "region_lines: 16"),),
                    "bypass-r16"),
    "small-l": ("configs/dual/dual-small-l.yml", BYPASS_EDITS, "bypass"),
    "caches2": ("configs/dual/dual-default.yml", BYPASS_EDITS + TWO_LINE_CACHE_EDITS, "bypass-caches2"),
    "tag1": ("configs/dual/dual-default.yml", (("owner_bypass_entries: 0", "owner_bypass_entries: 1"),),
             "bypass-tag1"),
    "tag2": ("configs/dual/dual-default.yml", TAG_REPLACEMENT_EDITS, "bypass-tag2"),
    "tag2-plru": ("configs/dual/dual-default.yml", TAG_REPLACEMENT_EDITS + PLRU_EDITS, "bypass-tag2-plru"),
    "accel2": ("configs/dual/dual-default.yml",
               BYPASS_EDITS + (("accel_cache_lines: 8", "accel_cache_lines: 2"), ("cache_ways: 8", "cache_ways: 2")),
               "bypass-accel2"),
    "cpu2": ("configs/dual/dual-default.yml", BYPASS_EDITS + TWO_LINE_CPU_EDITS, "bypass-cpu2"),
    "merge-region1": ("configs/dual/dual-small-l.yml",
                      MERGE_EDITS + (("directory_region_entries: 4", "directory_region_entries: 1"),
                                     ("directory_region_ways: 4", "directory_region_ways: 1")) + BYPASS_EDITS,
                      "merge-region1-bypass"),
    # dual-variant-merged-mark-split's config: an 8-slot 2-way pool, merge,
    # 8-byte lines, a 4-line CPU cache, a 1-line accelerator cache, 4 line
    # entries, tree_plru, permission and two sets of 4 tags.
    "mark-split": ("configs/dual/dual-small-l.yml",
                   MERGE_EDITS + PLRU_EDITS + (
                       ("dual_pool_entries: 0", "dual_pool_entries: 8"), ("dual_pool_ways: 1", "dual_pool_ways: 2"),
                       ("line_bytes: 64", "line_bytes: 8"), ("cpu_cache_lines: 8", "cpu_cache_lines: 4"),
                       ("accel_cache_lines: 8", "accel_cache_lines: 1"), ("cache_ways: 8", "cache_ways: 1"),
                       ("directory_line_entries: 1", "directory_line_entries: 4"),
                       ("directory_line_ways: 1", "directory_line_ways: 4"),
                       ("upgrade_grant: data", "upgrade_grant: permission"),
                       ("owner_bypass_entries: 0", "owner_bypass_entries: 8"),
                       ("owner_bypass_ways: 1", "owner_bypass_ways: 4")),
                   "bypass-mark-split"),
    # Four agents, with two sets of two tags: the tree_plru region tables of
    # dual-sets-a4-evict.yml; and dual-sets-a4.yml with every option, silent,
    # lazy merge, an 8-slot 4-way pool and 4-line 2-way accelerator caches.
    "a4-sets": ("configs/dual/dual-sets-a4-evict.yml", BYPASS_W2_EDITS, "bypass-w2"),
    "a4-pool-merge": ("configs/dual/dual-sets-a4.yml",
                      OPTION_EDITS + SILENT_EDITS + MERGE_EDITS + (
                          ("dual_pool_entries: 0", "dual_pool_entries: 8"), ("dual_pool_ways: 1", "dual_pool_ways: 4"),
                          ("accel_cache_lines: 16", "accel_cache_lines: 4"), ("cache_ways: 4", "cache_ways: 2")) +
                      BYPASS_W2_EDITS,
                      "bypass-w2-pool8w4-merge"),
}


def v3(counts: dict) -> tuple[int, ...]:
    """The V3_COUNTERS tuple for hand values listed by name, every other one 0."""
    unknown = set(counts) - set(V3_COUNTERS)
    if unknown:
        raise SystemExit(f"rtl-test: not V3 counters: {sorted(unknown)}")
    return tuple(counts.get(name, 0) for name in V3_COUNTERS)


# The hand-counted bypass traces, copied from the model's replay test
# (workloads/tests/README.md, Owner bypass and Dual variant): the 28 V3 counters
# by name, and for the grant trace its traffic. The bypass and variant counters
# stay model only. Keyed by trace and BYPASS_TWINS key, or pool4w4: the bypass
# twin of dual-default.yml's one-set 4-way pool.
BYPASS_TEST_TRACES = {
    ("owner-bypass-grant-v1", "default"): (
        v3({"read_ops": 4, "write_ops": 2, "cache_read_hits": 2, "cache_data_misses": 4,
            "directory_demand_lookups": 1, "memory_line_reads": 4, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.Commit.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.CommitAck.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.MemRead.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.MemData.coherence": (4, 40, 256, 296),
         "traffic_by_link.cache_to_directory": (2, 20, 0, 20),
         "traffic_by_link.directory_to_cache": (2, 20, 64, 84),
         "traffic_by_link.directory_to_memory": (4, 40, 0, 40),
         "traffic_by_link.memory_to_directory": (4, 40, 256, 296)}),
    ("owner-bypass-split-read-v1", "default"): (v3({
        "read_ops": 3, "write_ops": 2, "cache_read_hits": 2, "cache_data_misses": 3, "directory_demand_lookups": 2,
        "memory_line_reads": 3, "memory_line_writes": 1, "downgraded_lines": 1,
        "dirty_writeback_lines.coherence": 1, "split_line_allocations": 1, "peak_line_entries_live": 1,
        "peak_region_entries_live": 1}), None),
    ("owner-bypass-split-read-v1", "forward"): (v3({
        "read_ops": 3, "write_ops": 2, "cache_read_hits": 2, "cache_data_misses": 3, "directory_demand_lookups": 2,
        "memory_line_reads": 2, "memory_line_writes": 1, "downgraded_lines": 1,
        "dirty_writeback_lines.coherence": 1, "split_line_allocations": 1, "peak_line_entries_live": 1,
        "peak_region_entries_live": 1}), None),
}
SPLIT_WRITE = v3({"read_ops": 3, "write_ops": 3, "cache_read_hits": 2, "cache_data_misses": 3,
                  "cache_permission_misses": 1, "directory_demand_lookups": 4, "memory_line_reads": 4,
                  "split_line_allocations": 2, "peak_line_entries_live": 2, "peak_region_entries_live": 1})
SWEEP = v3({"read_ops": 8, "write_ops": 4, "cache_data_misses": 12, "directory_demand_lookups": 8,
            "memory_line_reads": 12, "memory_line_writes": 4, "downgraded_lines": 2,
            "dirty_writeback_lines.coherence": 1, "invalidated_lines.directory_replacement": 7,
            "dirty_writeback_lines.directory_replacement": 3, "region_directory_evictions": 5,
            "split_line_allocations": 2, "split_owner_transfers": 1, "peak_line_entries_live": 2,
            "peak_region_entries_live": 1})
TAG_REPLACEMENT = {"read_ops": 14, "write_ops": 3, "cache_read_hits": 3, "cache_data_misses": 14,
                   "memory_line_reads": 14, "invalidated_lines.cache_replacement": 1, "directory_release_lookups": 1,
                   "peak_region_entries_live": 6}
BYPASS_TEST_TRACES |= {
    ("owner-bypass-split-write-v1", "default"): (SPLIT_WRITE, None),
    ("owner-bypass-split-write-v1", "exclusive"): (SPLIT_WRITE, None),
    ("owner-bypass-revoked-miss-v1", "default"): (v3({
        "read_ops": 4, "write_ops": 2, "cache_read_hits": 1, "cache_data_misses": 5, "directory_demand_lookups": 5,
        "memory_line_reads": 5, "memory_line_writes": 1, "downgraded_lines": 1,
        "dirty_writeback_lines.coherence": 1, "split_line_allocations": 2, "split_owner_transfers": 1,
        "peak_line_entries_live": 2, "peak_region_entries_live": 1}), None),
    ("owner-bypass-releases-v1", "caches2"): (v3({
        "read_ops": 10, "write_ops": 4, "cache_data_misses": 14, "directory_demand_lookups": 11,
        "directory_release_lookups": 9, "memory_line_reads": 14, "memory_line_writes": 4,
        "invalidated_lines.cache_replacement": 9, "invalidated_lines.coherence": 2,
        "dirty_writeback_lines.cache_replacement": 4, "split_line_allocations": 4, "split_owner_transfers": 1,
        "peak_line_entries_live": 2, "peak_region_entries_live": 3}), None),
    ("owner-bypass-sweep-v1", "small-e"): (SWEEP, None),
    ("owner-bypass-sweep-v1", "small-e-r16"): (SWEEP, None),
    ("owner-bypass-grant-refused-v1", "small-e"): (v3({
        "read_ops": 4, "write_ops": 2, "cache_data_misses": 6, "directory_demand_lookups": 6,
        "memory_line_reads": 6, "memory_line_writes": 2, "downgraded_lines": 1,
        "dirty_writeback_lines.coherence": 1, "invalidated_lines.directory_replacement": 2,
        "dirty_writeback_lines.directory_replacement": 1, "region_directory_evictions": 2,
        "split_line_allocations": 1, "peak_line_entries_live": 1, "peak_region_entries_live": 1}), None),
    ("owner-bypass-table-capacity-v1", "tag1"): (v3({
        "read_ops": 2, "write_ops": 6, "cache_read_hits": 1, "cache_data_misses": 7, "directory_demand_lookups": 5,
        "memory_line_reads": 7, "memory_line_writes": 1, "downgraded_lines": 1,
        "dirty_writeback_lines.coherence": 1, "split_line_allocations": 1, "peak_line_entries_live": 1,
        "peak_region_entries_live": 2}), None),
    ("owner-bypass-upgrade-v1", "permission"): (v3({
        "read_ops": 3, "write_ops": 3, "cache_read_hits": 1, "cache_data_misses": 4, "cache_permission_misses": 1,
        "directory_demand_lookups": 4, "memory_line_reads": 4, "memory_line_writes": 2, "downgraded_lines": 2,
        "dirty_writeback_lines.coherence": 2, "invalidated_lines.coherence": 1, "split_line_allocations": 1,
        "peak_line_entries_live": 1, "peak_region_entries_live": 1}), None),
    ("owner-bypass-silent-v1", "silent"): (v3({
        "read_ops": 6, "cache_data_misses": 6, "directory_demand_lookups": 3, "memory_line_reads": 6,
        "invalidated_lines.cache_replacement": 2, "split_line_allocations": 2, "split_owner_transfers": 1,
        "peak_line_entries_live": 2, "peak_region_entries_live": 1}), None),
    ("owner-bypass-tag-replacement-v1", "tag2"): (v3(TAG_REPLACEMENT | {"directory_demand_lookups": 9}), None),
    ("owner-bypass-tag-replacement-v1", "tag2-plru"): (v3(TAG_REPLACEMENT | {"directory_demand_lookups": 8}), None),
    ("owner-bypass-revoked-regrant-v1", "accel2"): (v3({
        "read_ops": 6, "write_ops": 2, "cache_read_hits": 1, "cache_data_misses": 7, "directory_demand_lookups": 6,
        "memory_line_reads": 7, "memory_line_writes": 1, "invalidated_lines.cache_replacement": 1,
        "dirty_writeback_lines.cache_replacement": 1, "directory_release_lookups": 1, "split_line_allocations": 1,
        "peak_line_entries_live": 1, "peak_region_entries_live": 2}), None),
    ("owner-bypass-line-release-v1", "cpu2"): (v3({
        "read_ops": 4, "write_ops": 2, "cache_data_misses": 6, "directory_demand_lookups": 4,
        "directory_release_lookups": 2, "memory_line_reads": 6, "memory_line_writes": 2, "downgraded_lines": 1,
        "dirty_writeback_lines.coherence": 1, "dirty_writeback_lines.cache_replacement": 1,
        "invalidated_lines.cache_replacement": 2, "split_line_allocations": 2, "peak_line_entries_live": 2,
        "peak_region_entries_live": 2}), None),
    ("owner-bypass-stale-probe-v1", "default"): (v3({
        "read_ops": 1, "write_ops": 2, "cache_data_misses": 2, "cache_permission_misses": 1,
        "directory_demand_lookups": 3, "memory_line_reads": 3, "split_line_allocations": 1,
        "peak_line_entries_live": 1, "peak_region_entries_live": 1}), None),
    ("dual-variant-merge-revoked-v1", "merge-region1"): (v3({
        "read_ops": 6, "write_ops": 2, "cache_data_misses": 7, "cache_permission_misses": 1,
        "directory_demand_lookups": 7, "memory_line_reads": 8, "memory_line_writes": 2, "downgraded_lines": 2,
        "invalidated_lines.coherence": 1, "invalidated_lines.directory_replacement": 3,
        "dirty_writeback_lines.coherence": 1, "dirty_writeback_lines.directory_replacement": 1,
        "split_line_allocations": 2, "split_owner_transfers": 1, "line_directory_evictions": 1,
        "region_directory_evictions": 2, "peak_line_entries_live": 1, "peak_region_entries_live": 1}), None),
    ("dual-variant-pool-bypass-split-v1", "pool4w4"): (v3({
        "read_ops": 6, "write_ops": 1, "cache_data_misses": 7, "directory_demand_lookups": 6,
        "memory_line_reads": 7, "memory_line_writes": 1, "invalidated_lines.split_replacement": 2,
        "invalidated_lines.directory_replacement": 1, "dirty_writeback_lines.split_replacement": 1,
        "split_line_allocations": 1, "region_directory_evictions": 2, "peak_line_entries_live": 1,
        "peak_region_entries_live": 4}), None),
    ("dual-variant-pool-bypass-grant-v1", "pool4w4"): (v3({
        "read_ops": 8, "write_ops": 1, "cache_data_misses": 9, "directory_demand_lookups": 6,
        "memory_line_reads": 9, "memory_line_writes": 1, "downgraded_lines": 1,
        "invalidated_lines.directory_replacement": 3, "dirty_writeback_lines.directory_replacement": 1,
        "split_line_allocations": 1, "line_directory_evictions": 1, "region_directory_evictions": 1,
        "peak_line_entries_live": 1, "peak_region_entries_live": 4}), None),
    ("dual-variant-pool-bypass-refused-v1", "pool4w4"): (v3({
        "read_ops": 8, "write_ops": 1, "cache_data_misses": 9, "directory_demand_lookups": 7,
        "memory_line_reads": 9, "memory_line_writes": 1, "downgraded_lines": 2,
        "invalidated_lines.directory_replacement": 3, "dirty_writeback_lines.directory_replacement": 1,
        "split_line_allocations": 2, "line_directory_evictions": 1, "region_directory_evictions": 1,
        "peak_line_entries_live": 2, "peak_region_entries_live": 3}), None),
    ("dual-variant-merged-mark-split-v1", "mark-split"): (v3({
        "read_ops": 5, "write_ops": 3, "cache_data_misses": 8, "directory_demand_lookups": 8,
        "directory_release_lookups": 4, "memory_line_reads": 8, "memory_line_writes": 2, "downgraded_lines": 1,
        "invalidated_lines.cache_replacement": 4, "invalidated_lines.split_replacement": 1,
        "dirty_writeback_lines.coherence": 1, "dirty_writeback_lines.split_replacement": 1,
        "split_line_allocations": 5, "split_owner_transfers": 3, "line_directory_evictions": 3,
        "region_directory_evictions": 1, "peak_line_entries_live": 3, "peak_region_entries_live": 2}), None),
}
# Random stress, checked against the model alone, at seed 1: the random and
# read_shared tiny presets on the bypass twins of dual-small-l.yml,
# dual-small-e.yml, dual-default.yml's 4-way pool, dual-silent.yml,
# dual-forward.yml and dual-exclusive.yml, each of which grants, revokes and
# sweeps in the model.
BYPASS_RANDOM_TWINS = ("small-l", "small-e", "pool4w4", "silent", "forward", "exclusive")
BYPASS_RANDOM_PRESETS = ("random-tiny", "read_shared-tiny")
# Then, also at seed 1: the 4-agent random preset on the two 4-agent twins
# (in the model, a tag-table eviction on the sets twin and two unseen releases
# on the pool twin), and gemm on the 2-line caches (108 unseen releases) and
# the one-tag table (26 tag-table evictions).
# Entries: (preset, 4-agent, BYPASS_TWINS key).
BYPASS_EXTRA_RANDOM = (("random-tiny", True, "a4-sets"), ("random-tiny", True, "a4-pool-merge"),
                       ("gemm-tiny", False, "caches2"), ("gemm-tiny", False, "tag1"))
# And checked against the model alone, seeds 1-3, the owner-bypass traces
# with no hand counts (workloads/tests/README.md, Checked against the model),
# keyed as BYPASS_TEST_TRACES.
BYPASS_MODEL_TRACES = (
    ("owner-bypass-same-region-victim-v1", "caches2"),
    ("owner-bypass-pool-own-region-sweep-v1", "pool4w4"),
    ("owner-bypass-a4-high-agent-fill-v1", "a4-sets"),
    ("owner-bypass-a4-high-agent-fill-v1", "a4-pool-merge"),
)
# The region buffer (docs/protocol.md, Region buffer), in cases named buffer/,
# on buffer twins of region configs (the bypass table fields set, generated as
# <config>-<suffix>.yml), keyed as BUFFER_TWINS: (base config, edits, suffix).
# The sectored and line twins set the table where it is inactive.
BUFFER_TWINS = {
    "default": ("configs/region/region-default.yml", BYPASS_EDITS, "buffer"),
    "exclusive": ("configs/region/region-exclusive.yml", BYPASS_EDITS, "buffer"),
    "permission": ("configs/region/region-permission.yml", BYPASS_EDITS, "buffer"),
    "evict": ("configs/region/region-evict.yml", BYPASS_EDITS, "buffer"),
    "one-entry": ("configs/region/region-one-entry.yml", BYPASS_EDITS, "buffer"),
    "silent": ("configs/region/region-silent.yml", BYPASS_EDITS, "buffer"),
    "forward": ("configs/region/region-forward.yml", BYPASS_EDITS, "buffer"),
    "tag1": ("configs/region/region-default.yml", (("owner_bypass_entries: 0", "owner_bypass_entries: 1"),),
             "buffer-tag1"),
    "sectored": ("configs/region/region-default.yml", BYPASS_EDITS + SECTORED_EDITS, "sectored-buffer"),
    "line": ("configs/default.yml", BYPASS_EDITS, "buffer"),
    # Random stress: 2-line caches and two region entries, with every option
    # and with silent; exclusive; one tag; and two sets of two tags, of a 2-set
    # tree_plru region table and of the 4-agent region-sets-a4-evict.yml.
    "evict-options": ("configs/region/region-evict.yml", OPTION_EDITS + BYPASS_EDITS, "buffer-options"),
    "evict-silent": ("configs/region/region-evict.yml", SILENT_EDITS + BYPASS_EDITS, "buffer-silent"),
    "evict-exclusive": ("configs/region/region-evict-exclusive.yml", BYPASS_EDITS, "buffer"),
    "evict-tag1": ("configs/region/region-evict.yml", (("owner_bypass_entries: 0", "owner_bypass_entries: 1"),),
                   "buffer-tag1"),
    "sets-plru": ("configs/region/region-sets-plru.yml", BYPASS_W2_EDITS, "buffer-w2"),
    "a4-sets": ("configs/region/region-sets-a4-evict.yml", BYPASS_W2_EDITS, "buffer-w2"),
}
# The hand-counted buffer traces, copied from the model's replay test
# (workloads/tests/README.md, Region buffer): the 28 V3 counters by name and
# each trace's traffic, whose saving is the GetS or GetM, grant, Commit and
# CommitAck of each bypassed miss. The bypass counters, the miss causes and
# bypass_eligible_lookups stay model only. Keyed by trace and BUFFER_TWINS key.
BUFFER_TEST_TRACES = {
    ("region-buffer-s-read-v1", "default"): (
        v3({"read_ops": 4, "cache_read_hits": 1, "cache_data_misses": 3, "directory_demand_lookups": 1,
            "memory_line_reads": 3, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantS.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.Commit.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.CommitAck.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.MemRead.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemData.coherence": (3, 30, 192, 222),
         "traffic_by_link.cache_to_directory": (2, 20, 0, 20),
         "traffic_by_link.directory_to_cache": (2, 20, 64, 84),
         "traffic_by_link.directory_to_memory": (3, 30, 0, 30),
         "traffic_by_link.memory_to_directory": (3, 30, 192, 222)}),
    ("region-buffer-s-read-v1", "exclusive"): (
        v3({"read_ops": 4, "cache_read_hits": 1, "cache_data_misses": 3, "directory_demand_lookups": 1,
            "memory_line_reads": 3, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.Commit.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.CommitAck.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.MemRead.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemData.coherence": (3, 30, 192, 222),
         "traffic_by_link.cache_to_directory": (2, 20, 0, 20),
         "traffic_by_link.directory_to_cache": (2, 20, 64, 84),
         "traffic_by_link.directory_to_memory": (3, 30, 0, 30),
         "traffic_by_link.memory_to_directory": (3, 30, 192, 222)}),
    ("region-buffer-write-v1", "default"): (
        v3({"read_ops": 3, "write_ops": 2, "cache_data_misses": 5, "directory_demand_lookups": 3,
            "memory_line_reads": 5, "memory_line_writes": 2, "dirty_writeback_lines.coherence": 2,
            "downgraded_lines": 4, "collateral_downgraded_lines": 3, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantS.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeData.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeDone.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemRead.coherence": (5, 50, 0, 50),
         "traffic_by_opcode.MemWrite.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.MemData.coherence": (5, 50, 320, 370),
         "traffic_by_opcode.MemAck.coherence": (2, 20, 0, 20),
         "traffic_by_link.cache_to_directory": (9, 90, 128, 218),
         "traffic_by_link.directory_to_cache": (7, 70, 192, 262),
         "traffic_by_link.directory_to_memory": (7, 70, 128, 198),
         "traffic_by_link.memory_to_directory": (7, 70, 320, 390)}),
    ("region-buffer-upgrade-v1", "permission"): (
        v3({"read_ops": 2, "write_ops": 2, "cache_data_misses": 3, "cache_permission_misses": 1,
            "directory_demand_lookups": 3, "memory_line_reads": 3, "memory_line_writes": 2,
            "dirty_writeback_lines.coherence": 2, "downgraded_lines": 2, "collateral_downgraded_lines": 1,
            "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.Upgrade.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantS.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeData.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeDone.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemRead.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemWrite.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.MemData.coherence": (3, 30, 192, 222),
         "traffic_by_opcode.MemAck.coherence": (2, 20, 0, 20),
         "traffic_by_link.cache_to_directory": (9, 90, 128, 218),
         "traffic_by_link.directory_to_cache": (7, 70, 128, 198),
         "traffic_by_link.directory_to_memory": (5, 50, 128, 178),
         "traffic_by_link.memory_to_directory": (5, 50, 192, 242),
         "permission_only_grants": 1}),
    ("region-buffer-probe-s-v1", "default"): (
        v3({"read_ops": 5, "write_ops": 2, "cache_data_misses": 6, "cache_permission_misses": 1,
            "directory_demand_lookups": 4, "memory_line_reads": 7, "memory_line_writes": 2,
            "dirty_writeback_lines.coherence": 2, "downgraded_lines": 4, "collateral_downgraded_lines": 3,
            "invalidated_lines.coherence": 2, "false_invalidated_lines": 2, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GetM.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GrantS.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.GrantM.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.ProbeI.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeData.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeDone.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.Commit.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.CommitAck.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.MemRead.coherence": (7, 70, 0, 70),
         "traffic_by_opcode.MemWrite.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.MemData.coherence": (7, 70, 448, 518),
         "traffic_by_opcode.MemAck.coherence": (2, 20, 0, 20),
         "traffic_by_link.cache_to_directory": (13, 130, 128, 258),
         "traffic_by_link.directory_to_cache": (11, 110, 256, 366),
         "traffic_by_link.directory_to_memory": (9, 90, 128, 218),
         "traffic_by_link.memory_to_directory": (9, 90, 448, 538)}),
    ("region-buffer-probe-i-v1", "default"): (
        v3({"read_ops": 5, "write_ops": 1, "cache_data_misses": 6, "directory_demand_lookups": 3,
            "memory_line_reads": 6, "memory_line_writes": 1, "dirty_writeback_lines.coherence": 1,
            "downgraded_lines": 2, "collateral_downgraded_lines": 2, "invalidated_lines.coherence": 1,
            "false_invalidated_lines": 1, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantS.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeI.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeData.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeDone.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemRead.coherence": (6, 60, 0, 60),
         "traffic_by_opcode.MemWrite.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.MemData.coherence": (6, 60, 384, 444),
         "traffic_by_opcode.MemAck.coherence": (1, 10, 0, 10),
         "traffic_by_link.cache_to_directory": (9, 90, 64, 154),
         "traffic_by_link.directory_to_cache": (8, 80, 192, 272),
         "traffic_by_link.directory_to_memory": (7, 70, 64, 134),
         "traffic_by_link.memory_to_directory": (7, 70, 384, 454)}),
    ("region-buffer-last-line-v1", "evict"): (
        v3({"read_ops": 6, "write_ops": 1, "cache_data_misses": 7, "directory_demand_lookups": 5,
            "directory_release_lookups": 3, "memory_line_reads": 7, "memory_line_writes": 1, "downgraded_lines": 1,
            "dirty_writeback_lines.coherence": 1, "invalidated_lines.cache_replacement": 3,
            "invalidated_lines.coherence": 2, "false_invalidated_lines": 1, "peak_region_entries_live": 2}),
        {"traffic_by_opcode.GetS.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.PutS.cache_replacement": (3, 30, 0, 30),
         "traffic_by_opcode.GrantS.coherence": (4, 40, 256, 296),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ReleaseAck.cache_replacement": (3, 30, 0, 30),
         "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeI.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeData.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeDone.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.Commit.coherence": (5, 50, 0, 50),
         "traffic_by_opcode.CommitAck.coherence": (5, 50, 0, 50),
         "traffic_by_opcode.MemRead.coherence": (7, 70, 0, 70),
         "traffic_by_opcode.MemWrite.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.MemData.coherence": (7, 70, 448, 518),
         "traffic_by_opcode.MemAck.coherence": (1, 10, 0, 10),
         "traffic_by_link.cache_to_directory": (16, 160, 64, 224),
         "traffic_by_link.directory_to_cache": (15, 150, 320, 470),
         "traffic_by_link.directory_to_memory": (8, 80, 64, 144),
         "traffic_by_link.memory_to_directory": (8, 80, 448, 528)}),
    ("region-buffer-replacement-v1", "one-entry"): (
        v3({"read_ops": 4, "write_ops": 1, "cache_data_misses": 5, "directory_demand_lookups": 3,
            "memory_line_reads": 5, "memory_line_writes": 1, "dirty_writeback_lines.directory_replacement": 1,
            "invalidated_lines.directory_replacement": 3, "region_directory_evictions": 2,
            "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantS.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeI.directory_replacement": (2, 20, 0, 20),
         "traffic_by_opcode.ProbeData.directory_replacement": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeDone.directory_replacement": (2, 20, 0, 20),
         "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemRead.coherence": (5, 50, 0, 50),
         "traffic_by_opcode.MemWrite.directory_replacement": (1, 10, 64, 74),
         "traffic_by_opcode.MemData.coherence": (5, 50, 320, 370),
         "traffic_by_opcode.MemAck.directory_replacement": (1, 10, 0, 10),
         "traffic_by_link.cache_to_directory": (9, 90, 64, 154),
         "traffic_by_link.directory_to_cache": (8, 80, 192, 272),
         "traffic_by_link.directory_to_memory": (6, 60, 64, 124),
         "traffic_by_link.memory_to_directory": (6, 60, 320, 380)}),
    ("region-buffer-capacity-v1", "tag1"): (
        v3({"read_ops": 4, "cache_data_misses": 4, "directory_demand_lookups": 3, "memory_line_reads": 4,
            "peak_region_entries_live": 2}),
        {"traffic_by_opcode.GetS.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.GrantS.coherence": (3, 30, 192, 222),
         "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemRead.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.MemData.coherence": (4, 40, 256, 296),
         "traffic_by_link.cache_to_directory": (6, 60, 0, 60),
         "traffic_by_link.directory_to_cache": (6, 60, 192, 252),
         "traffic_by_link.directory_to_memory": (4, 40, 0, 40),
         "traffic_by_link.memory_to_directory": (4, 40, 256, 296)}),
    ("region-buffer-silent-v1", "silent"): (
        v3({"read_ops": 6, "write_ops": 2, "cache_data_misses": 8, "directory_demand_lookups": 7,
            "memory_line_reads": 8, "memory_line_writes": 2, "dirty_writeback_lines.coherence": 2,
            "downgraded_lines": 2, "invalidated_lines.cache_replacement": 3, "invalidated_lines.coherence": 1,
            "false_invalidated_lines": 1, "peak_region_entries_live": 3}),
        {"traffic_by_opcode.GetS.coherence": (5, 50, 0, 50),
         "traffic_by_opcode.GetM.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GrantS.coherence": (5, 50, 320, 370),
         "traffic_by_opcode.GrantM.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.ProbeI.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.ProbeData.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeDone.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.Commit.coherence": (7, 70, 0, 70),
         "traffic_by_opcode.CommitAck.coherence": (7, 70, 0, 70),
         "traffic_by_opcode.MemRead.coherence": (8, 80, 0, 80),
         "traffic_by_opcode.MemWrite.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.MemData.coherence": (8, 80, 512, 592),
         "traffic_by_opcode.MemAck.coherence": (2, 20, 0, 20),
         "traffic_by_link.cache_to_directory": (20, 200, 128, 328),
         "traffic_by_link.directory_to_cache": (18, 180, 448, 628),
         "traffic_by_link.directory_to_memory": (10, 100, 128, 228),
         "traffic_by_link.memory_to_directory": (10, 100, 512, 612),
         "silent_evictions": 3,
         "empty_probe_targets": 1}),
    ("region-buffer-forward-v1", "forward"): (
        v3({"read_ops": 3, "write_ops": 1, "cache_data_misses": 4, "directory_demand_lookups": 2,
            "memory_line_reads": 3, "memory_line_writes": 1, "dirty_writeback_lines.coherence": 1,
            "downgraded_lines": 1, "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantM.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeData.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.ProbeDone.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.FwdData.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.Commit.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.CommitAck.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.MemRead.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemWrite.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.MemData.coherence": (3, 30, 192, 222),
         "traffic_by_opcode.MemAck.coherence": (1, 10, 0, 10),
         "traffic_by_link.cache_to_directory": (6, 60, 64, 124),
         "traffic_by_link.directory_to_cache": (4, 40, 64, 104),
         "traffic_by_link.cache_to_cache": (1, 10, 64, 74),
         "traffic_by_link.directory_to_memory": (4, 40, 64, 104),
         "traffic_by_link.memory_to_directory": (4, 40, 192, 232),
         "forwarded_lines": 1}),
    ("region-buffer-sharer-cause-v1", "exclusive"): (
        v3({"read_ops": 3, "write_ops": 1, "cache_data_misses": 3, "cache_permission_misses": 1,
            "directory_demand_lookups": 3, "memory_line_reads": 4, "downgraded_lines": 1,
            "collateral_downgraded_lines": 1, "invalidated_lines.coherence": 1, "false_invalidated_lines": 1,
            "peak_region_entries_live": 1}),
        {"traffic_by_opcode.GetS.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.GetM.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.GrantS.coherence": (1, 10, 64, 74),
         "traffic_by_opcode.GrantM.coherence": (2, 20, 128, 148),
         "traffic_by_opcode.ProbeS.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeI.coherence": (1, 10, 0, 10),
         "traffic_by_opcode.ProbeDone.coherence": (2, 20, 0, 20),
         "traffic_by_opcode.Commit.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.CommitAck.coherence": (3, 30, 0, 30),
         "traffic_by_opcode.MemRead.coherence": (4, 40, 0, 40),
         "traffic_by_opcode.MemData.coherence": (4, 40, 256, 296),
         "traffic_by_link.cache_to_directory": (8, 80, 0, 80),
         "traffic_by_link.directory_to_cache": (8, 80, 192, 272),
         "traffic_by_link.directory_to_memory": (4, 40, 0, 40),
         "traffic_by_link.memory_to_directory": (4, 40, 256, 296)}),
}
# Random stress, checked against the model alone: the random and read_shared
# tiny presets on the buffer twins of region-evict.yml (also with every option
# and with silent) and region-one-entry.yml, seeds 1-3; then at seed 1 the
# random preset on the twins of region-evict-exclusive.yml, of region-evict.yml
# with one tag, of region-sets-plru.yml and, 4-agent, of
# region-sets-a4-evict.yml. In the model each twin bypasses, S and M fills both
# occur, and the one-tag and 4-agent twins evict tags. (region-one-slot.yml's
# twin never bypasses: each miss releases the cache's only line, whose last-line
# bit drops the tag first.) Entries: (preset, 4-agent, BUFFER_TWINS key).
BUFFER_RANDOM_TWINS = ("evict", "one-entry", "evict-options", "evict-silent")
BUFFER_RANDOM_PRESETS = ("random-tiny", "read_shared-tiny")
BUFFER_EXTRA_RANDOM = (("random-tiny", False, "evict-exclusive"), ("random-tiny", False, "evict-tag1"),
                       ("random-tiny", False, "sets-plru"), ("random-tiny", True, "a4-sets"))
# The owner bypass's probe filters A (the resync) and C (the recently-split
# filter) (docs/protocol.md, Owner bypass probe filters), in cases named
# filter/, on filter twins (generated as <config>-<suffix>.yml), keyed as
# FILTER_TWINS: (base config, edits, suffix). A resync twin is a bypass twin
# (BYPASS_TWINS, or pool4w4: dual-default.yml's one-set 4-way pool) with
# bypass_resync: held_mask and -resync added to its suffix. A split twin
# (split<p>) is dual-small-e.yml's bypass twin with a one-slot line table and
# an 8-bit filter of period p; split4-bits64 has a 64-bit filter, the only
# filter wider than one DPI report word. The random twins with the filter use
# period 16, alone, with the resync, or with one hash. The inactive twins set
# the options where they do nothing: line mode, and dual mode with the bypass
# off.
RESYNC_EDITS = (("bypass_resync: none", "bypass_resync: held_mask"),)


def split_edits(period: int, bits: int = 8) -> tuple:
    """A recently-split filter of bits bits and period period."""
    return (("split_filter_bits: 0", f"split_filter_bits: {bits}"),
            ("split_filter_period: 1", f"split_filter_period: {period}"))


LINE1_EDITS = (("directory_line_entries: 16", "directory_line_entries: 1"),
               ("directory_line_ways: 16", "directory_line_ways: 1"))
HASH1_EDITS = (("filter_hashes: 2", "filter_hashes: 1"),)


def bypass_twin_with(key: str, edits: tuple, suffix: str) -> tuple:
    """BYPASS_TWINS[key] (or pool4w4) with edits added and -suffix added to its suffix."""
    base, bypass_edits, bypass_suffix = (("pool4w4", BYPASS_EDITS, "bypass") if key == "pool4w4" else
                                         BYPASS_TWINS[key])
    return base, bypass_edits + edits, f"{bypass_suffix}-{suffix}"


FILTER_TWINS = {
    **{f"{key}-resync": bypass_twin_with(key, RESYNC_EDITS, "resync")
       for key in ("default", "forward", "silent", "exclusive", "cpu2", "caches2", "small-l", "small-e", "pool4w4",
                   "a4-sets", "a4-pool-merge")},
    "default-r16-resync": ("configs/dual/dual-default.yml",
                           BYPASS_EDITS + (("region_lines: 4", "region_lines: 16"),) + RESYNC_EDITS,
                           "bypass-r16-resync"),
    **{f"split{p}": ("configs/dual/dual-small-e.yml", BYPASS_EDITS + LINE1_EDITS + split_edits(p),
                     f"bypass-line1-split{p}") for p in (3, 4, 5, 6, 7, 100)},
    "split4-bits64": ("configs/dual/dual-small-e.yml", BYPASS_EDITS + LINE1_EDITS + split_edits(4, 64),
                      "bypass-line1-split4-bits64"),
    **{f"{key}-split16": bypass_twin_with(key, split_edits(16), "split16") for key in BYPASS_RANDOM_TWINS},
    **{f"{key}-resync-split16": bypass_twin_with(key, RESYNC_EDITS + split_edits(16), "resync-split16")
       for key in ("small-e", "a4-sets", "a4-pool-merge")},
    "small-e-split16-hash1": bypass_twin_with("small-e", split_edits(16) + HASH1_EDITS, "split16-hash1"),
    "line-filters": ("configs/default.yml", RESYNC_EDITS + split_edits(16), "filters"),
    "dual-filters": ("configs/dual/dual-default.yml", RESYNC_EDITS + split_edits(16), "filters"),
}


def filter_traffic(rows: dict, links: dict, **scalars: int) -> dict:
    """Hand-counted traffic in TRAFFIC_TEST_TRACES form, plus the scalars given.

    rows and links give messages and payload bytes, rows by opcode (cause
    coherence) or opcode.cause; control bytes are 10 per message, the header
    at A = 2 and R = 4.
    """
    traffic = dict(scalars)
    for name, (messages, payload) in rows.items():
        path = f"traffic_by_opcode.{name}" + ("" if "." in name else ".coherence")
        traffic[path] = (messages, 10 * messages, payload, 10 * messages + payload)
    for name, (messages, payload) in links.items():
        traffic[f"traffic_by_link.{name}"] = (messages, 10 * messages, payload, 10 * messages + payload)
    return traffic


# The hand-counted filter traces, copied from the model's replay test
# (workloads/tests/README.md, Probe filters): the 28 V3 counters by name and each
# trace's traffic. The replay test gives traffic per opcode over all causes,
# per cause and per link; each opcode's split by cause is counted from the
# README's walks (each probe's cause is in its row, a ProbeDone takes its
# probe's, and the prose names the cache_replacement messages), and a model
# run of each pair matched it. The bypass and filter counters stay model only.
# Keyed by trace and FILTER_TWINS key.
RESYNC_HELD = v3({"read_ops": 4, "write_ops": 4, "cache_read_hits": 1, "cache_data_misses": 7,
                  "directory_demand_lookups": 5, "memory_line_reads": 7, "memory_line_writes": 2,
                  "downgraded_lines": 2, "dirty_writeback_lines.coherence": 2, "invalidated_lines.coherence": 1,
                  "split_line_allocations": 4, "split_owner_transfers": 2, "peak_line_entries_live": 4,
                  "peak_region_entries_live": 1})
RESYNC_HELD_TRAFFIC = filter_traffic(
    {"GetS": (2, 0), "GetM": (3, 0), "GrantS": (2, 128), "GrantM": (3, 192), "ProbeS": (2, 0), "ProbeI": (1, 0),
     "ProbeData": (2, 128), "ProbeDone": (3, 0), "Commit": (5, 0), "CommitAck": (5, 0), "MemRead": (7, 0),
     "MemWrite": (2, 128), "MemData": (7, 448), "MemAck": (2, 0)},
    {"cache_to_directory": (15, 128), "directory_to_cache": (13, 320), "directory_to_memory": (9, 128),
     "memory_to_directory": (9, 448)})
FILTER_TEST_TRACES = {
    ("probe-filter-resync-held-v1", "default-resync"): (RESYNC_HELD, RESYNC_HELD_TRAFFIC),
    ("probe-filter-resync-held-v1", "forward-resync"): (
        v3({"read_ops": 4, "write_ops": 4, "cache_read_hits": 1, "cache_data_misses": 7,
            "directory_demand_lookups": 5, "memory_line_reads": 5, "memory_line_writes": 2, "downgraded_lines": 2,
            "dirty_writeback_lines.coherence": 2, "invalidated_lines.coherence": 1, "split_line_allocations": 4,
            "split_owner_transfers": 2, "peak_line_entries_live": 4, "peak_region_entries_live": 1}),
        filter_traffic({"GetS": (2, 0), "GetM": (3, 0), "GrantM": (3, 192), "ProbeS": (2, 0), "ProbeI": (1, 0),
                        "ProbeData": (2, 128), "ProbeDone": (3, 0), "FwdData": (2, 128), "Commit": (5, 0),
                        "CommitAck": (5, 0), "MemRead": (5, 0), "MemWrite": (2, 128), "MemData": (5, 320),
                        "MemAck": (2, 0)},
                       {"cache_to_directory": (15, 128), "directory_to_cache": (11, 192), "cache_to_cache": (2, 128),
                        "directory_to_memory": (7, 128), "memory_to_directory": (7, 320)}, forwarded_lines=2)),
    # At R = 16 the header of seq 3's ProbeDone, the one with the held mask, is
    # ceil((70 + 4 + 16) / 8) = 12 bytes.
    ("probe-filter-resync-held-v1", "default-r16-resync"): (
        RESYNC_HELD, RESYNC_HELD_TRAFFIC | {"traffic_by_opcode.ProbeDone.coherence": (3, 32, 0, 32),
                                            "traffic_by_link.cache_to_directory": (15, 152, 128, 280)}),
    ("probe-filter-resync-only-v1", "cpu2-resync"): (
        v3({"read_ops": 5, "write_ops": 4, "cache_data_misses": 9, "directory_demand_lookups": 8,
            "memory_line_reads": 9, "directory_release_lookups": 1, "memory_line_writes": 2, "downgraded_lines": 1,
            "invalidated_lines.coherence": 1, "invalidated_lines.cache_replacement": 1,
            "dirty_writeback_lines.coherence": 1, "dirty_writeback_lines.cache_replacement": 1,
            "split_line_allocations": 3, "split_owner_transfers": 1, "peak_line_entries_live": 3,
            "peak_region_entries_live": 2}),
        filter_traffic({"GetS": (5, 0), "GetM": (3, 0), "PutM.cache_replacement": (1, 64), "GrantS": (2, 128),
                        "GrantM": (6, 384), "ReleaseAck.cache_replacement": (1, 0), "ProbeS": (1, 0),
                        "ProbeI": (1, 0), "ProbeData": (1, 64), "ProbeDone": (2, 0), "Commit": (8, 0),
                        "CommitAck": (8, 0), "MemRead": (9, 0), "MemWrite": (1, 64),
                        "MemWrite.cache_replacement": (1, 64), "MemData": (9, 576), "MemAck": (1, 0),
                        "MemAck.cache_replacement": (1, 0)},
                       {"cache_to_directory": (20, 128), "directory_to_cache": (19, 512),
                        "directory_to_memory": (11, 128), "memory_to_directory": (11, 576)})),
    ("probe-filter-resync-silent-v1", "silent-resync"): (
        v3({"read_ops": 6, "write_ops": 2, "cache_data_misses": 7, "cache_permission_misses": 1,
            "directory_demand_lookups": 6, "memory_line_reads": 8, "memory_line_writes": 1, "downgraded_lines": 1,
            "dirty_writeback_lines.coherence": 1, "invalidated_lines.cache_replacement": 3,
            "split_line_allocations": 2, "split_owner_transfers": 1, "peak_line_entries_live": 2,
            "peak_region_entries_live": 2}),
        filter_traffic({"GetS": (4, 0), "GetM": (2, 0), "GrantS": (2, 128), "GrantM": (4, 256), "ProbeS": (2, 0),
                        "ProbeData": (1, 64), "ProbeDone": (2, 0), "Commit": (6, 0), "CommitAck": (6, 0),
                        "MemRead": (8, 0), "MemWrite": (1, 64), "MemData": (8, 512), "MemAck": (1, 0)},
                       {"cache_to_directory": (15, 64), "directory_to_cache": (14, 384),
                        "directory_to_memory": (9, 64), "memory_to_directory": (9, 512)},
                       silent_evictions=3, empty_probe_targets=1)),
    ("probe-filter-resync-exclusive-v1", "exclusive-resync"): (
        v3({"read_ops": 3, "write_ops": 3, "cache_read_hits": 1, "cache_write_hits": 1, "cache_data_misses": 3,
            "cache_permission_misses": 1, "directory_demand_lookups": 4, "memory_line_reads": 4,
            "split_line_allocations": 2, "peak_line_entries_live": 2, "peak_region_entries_live": 1}),
        filter_traffic({"GetS": (2, 0), "GetM": (2, 0), "GrantS": (1, 64), "GrantM": (3, 192), "ProbeS": (1, 0),
                        "ProbeDone": (1, 0), "Commit": (4, 0), "CommitAck": (4, 0), "MemRead": (4, 0),
                        "MemData": (4, 256)},
                       {"cache_to_directory": (9, 0), "directory_to_cache": (9, 256), "directory_to_memory": (4, 0),
                        "memory_to_directory": (4, 256)}, empty_probe_targets=1)),
    ("probe-filter-resync-stale-v1", "caches2-resync"): (
        v3({"read_ops": 9, "cache_data_misses": 9, "directory_demand_lookups": 6, "memory_line_reads": 9,
            "directory_release_lookups": 5, "invalidated_lines.cache_replacement": 5, "downgraded_lines": 1,
            "split_line_allocations": 2, "peak_line_entries_live": 1, "peak_region_entries_live": 3}),
        filter_traffic({"GetS": (6, 0), "PutS.cache_replacement": (5, 0), "GrantS": (2, 128), "GrantM": (4, 256),
                        "ReleaseAck.cache_replacement": (5, 0), "ProbeS": (2, 0), "ProbeDone": (2, 0),
                        "Commit": (6, 0), "CommitAck": (6, 0), "MemRead": (9, 0), "MemData": (9, 576)},
                       {"cache_to_directory": (19, 0), "directory_to_cache": (19, 384),
                        "directory_to_memory": (9, 0), "memory_to_directory": (9, 576)}, empty_probe_targets=1)),
}
# The split-filter trace at period 6; period 5 ends with the same counts.
SPLIT_FILTER6 = v3({"read_ops": 8, "write_ops": 3, "cache_read_hits": 1, "cache_data_misses": 10,
                    "directory_demand_lookups": 7, "memory_line_reads": 10, "memory_line_writes": 2,
                    "downgraded_lines": 2, "dirty_writeback_lines.coherence": 2,
                    "invalidated_lines.directory_replacement": 4, "invalidated_lines.split_replacement": 2,
                    "line_directory_evictions": 1, "region_directory_evictions": 4, "split_line_allocations": 2,
                    "peak_line_entries_live": 1, "peak_region_entries_live": 1})
SPLIT_FILTER6_TRAFFIC = filter_traffic(
    {"GetS": (7, 0), "GrantS": (2, 128), "GrantM": (5, 320), "ProbeS": (2, 0),
     "ProbeI.directory_replacement": (4, 0), "ProbeI.split_replacement": (2, 0), "ProbeData": (2, 128),
     "ProbeDone": (2, 0), "ProbeDone.directory_replacement": (4, 0), "ProbeDone.split_replacement": (2, 0),
     "Commit": (7, 0), "CommitAck": (7, 0), "MemRead": (10, 0), "MemWrite": (2, 128), "MemData": (10, 640),
     "MemAck": (2, 0)},
    {"cache_to_directory": (24, 128), "directory_to_cache": (22, 448), "directory_to_memory": (12, 128),
     "memory_to_directory": (12, 640)})
SPLIT_INSERT_ORDER = (
    v3({"read_ops": 7, "cache_data_misses": 7, "directory_demand_lookups": 7, "memory_line_reads": 7,
        "invalidated_lines.directory_replacement": 3, "invalidated_lines.split_replacement": 2,
        "line_directory_evictions": 2, "region_directory_evictions": 3, "split_line_allocations": 3,
        "peak_line_entries_live": 1, "peak_region_entries_live": 1}),
    filter_traffic({"GetS": (7, 0), "GrantS": (3, 192), "GrantM": (4, 256), "ProbeS": (3, 0),
                    "ProbeI.directory_replacement": (3, 0), "ProbeI.split_replacement": (4, 0),
                    "ProbeDone": (3, 0), "ProbeDone.directory_replacement": (3, 0),
                    "ProbeDone.split_replacement": (4, 0), "Commit": (7, 0), "CommitAck": (7, 0),
                    "MemRead": (7, 0), "MemData": (7, 448)},
                   {"cache_to_directory": (24, 0), "directory_to_cache": (24, 448),
                    "directory_to_memory": (7, 0), "memory_to_directory": (7, 448)}, empty_probe_targets=5))
FILTER_TEST_TRACES |= {
    ("probe-filter-split-filter-v1", "split6"): (SPLIT_FILTER6, SPLIT_FILTER6_TRAFFIC),
    ("probe-filter-split-filter-v1", "split7"): (
        v3({"read_ops": 8, "write_ops": 3, "cache_read_hits": 1, "cache_data_misses": 10,
            "directory_demand_lookups": 8, "memory_line_reads": 10, "memory_line_writes": 2, "downgraded_lines": 2,
            "dirty_writeback_lines.coherence": 2, "invalidated_lines.directory_replacement": 4,
            "invalidated_lines.split_replacement": 2, "line_directory_evictions": 1, "region_directory_evictions": 4,
            "split_line_allocations": 2, "peak_line_entries_live": 1, "peak_region_entries_live": 1}),
        filter_traffic({"GetS": (7, 0), "GetM": (1, 0), "GrantS": (2, 128), "GrantM": (6, 384), "ProbeS": (2, 0),
                        "ProbeI.directory_replacement": (4, 0), "ProbeI.split_replacement": (2, 0),
                        "ProbeData": (2, 128), "ProbeDone": (2, 0), "ProbeDone.directory_replacement": (4, 0),
                        "ProbeDone.split_replacement": (2, 0), "Commit": (8, 0), "CommitAck": (8, 0),
                        "MemRead": (10, 0), "MemWrite": (2, 128), "MemData": (10, 640), "MemAck": (2, 0)},
                       {"cache_to_directory": (26, 128), "directory_to_cache": (24, 512),
                        "directory_to_memory": (12, 128), "memory_to_directory": (12, 640)})),
    ("probe-filter-split-filter-v1", "split5"): (SPLIT_FILTER6, SPLIT_FILTER6_TRAFFIC),
    ("probe-filter-split-nonrevoking-v1", "split3"): (
        v3({"read_ops": 6, "cache_data_misses": 6, "directory_demand_lookups": 6, "memory_line_reads": 6,
            "invalidated_lines.directory_replacement": 2, "invalidated_lines.split_replacement": 2,
            "line_directory_evictions": 2, "region_directory_evictions": 2, "split_line_allocations": 3,
            "peak_line_entries_live": 1, "peak_region_entries_live": 1}),
        filter_traffic({"GetS": (6, 0), "GrantS": (3, 192), "GrantM": (3, 192), "ProbeS": (3, 0),
                        "ProbeI.directory_replacement": (2, 0), "ProbeI.split_replacement": (4, 0),
                        "ProbeDone": (3, 0), "ProbeDone.directory_replacement": (2, 0),
                        "ProbeDone.split_replacement": (4, 0), "Commit": (6, 0), "CommitAck": (6, 0),
                        "MemRead": (6, 0), "MemData": (6, 384)},
                       {"cache_to_directory": (21, 0), "directory_to_cache": (21, 384),
                        "directory_to_memory": (6, 0), "memory_to_directory": (6, 384)}, empty_probe_targets=5)),
    ("probe-filter-split-insert-order-v1", "split4"): SPLIT_INSERT_ORDER,
    # At 64 bits region 0 still takes bucket 0 under both hashes and region 2
    # takes 52 and 41 (each row's low six bits), so every test hits or misses
    # as at 8 bits, and seq 5's filter spans both report words.
    ("probe-filter-split-insert-order-v1", "split4-bits64"): SPLIT_INSERT_ORDER,
    ("probe-filter-split-sweep-v1", "split100"): (
        v3({"read_ops": 3, "cache_data_misses": 3, "directory_demand_lookups": 3, "memory_line_reads": 3,
            "invalidated_lines.directory_replacement": 2, "region_directory_evictions": 2,
            "peak_region_entries_live": 1}),
        filter_traffic({"GetS": (3, 0), "GrantM": (3, 192), "ProbeI.directory_replacement": (2, 0),
                        "ProbeDone.directory_replacement": (2, 0), "Commit": (3, 0), "CommitAck": (3, 0),
                        "MemRead": (3, 0), "MemData": (3, 192)},
                       {"cache_to_directory": (8, 0), "directory_to_cache": (8, 192), "directory_to_memory": (3, 0),
                        "memory_to_directory": (3, 192)})),
}
# Checked against the model alone, seeds 1-3: the pool traces that revoke, on
# the pool's resync twin, whose region body stores one bypass state bit. Both
# revoke, so their bypass hand values do not carry over.
FILTER_MODEL_TRACES = (("dual-variant-pool-bypass-split-v1", "pool4w4-resync"),
                       ("dual-variant-pool-bypass-grant-v1", "pool4w4-resync"))
# Random stress, checked against the model alone, at seed 1: the random and
# read_shared presets on the resync twins of the owner bypass's six random twins
# (in the model each revokes with a held line besides the target and frees an
# entry by the resync), and the 4-agent random preset on the two 4-agent twins;
# then both presets on the same six twins with an 8-bit filter of period 16 (in
# the model each filters grants and clears); with the resync and the filter,
# the 4-agent random preset on the 4-agent twins and both presets on
# dual-small-e.yml's twin; and random on that twin with one hash.
# Entries: (preset, 4-agent, FILTER_TWINS key).
FILTER_RANDOM = (tuple((name, False, f"{key}-resync") for name in BYPASS_RANDOM_PRESETS
                       for key in BYPASS_RANDOM_TWINS) +
                 (("random-tiny", True, "a4-sets-resync"), ("random-tiny", True, "a4-pool-merge-resync")) +
                 tuple((name, False, f"{key}-split16") for name in BYPASS_RANDOM_PRESETS
                       for key in BYPASS_RANDOM_TWINS) +
                 (("random-tiny", True, "a4-sets-resync-split16"),
                  ("random-tiny", True, "a4-pool-merge-resync-split16"),
                  ("random-tiny", False, "small-e-resync-split16"),
                  ("read_shared-tiny", False, "small-e-resync-split16"),
                  ("random-tiny", False, "small-e-split16-hash1")))
# pkg_check on the R = 16 resync twin (its ProbeDone carries a 16-bit mask), on
# a split twin, and where the options are inactive.
FILTER_PKG_CHECKS = ("default-r16-resync", "split6", "line-filters", "dual-filters")
# The non-inclusive line directory (docs/protocol.md, Non-inclusive line
# directory), in cases named hidden/, on hidden twins (generated as
# <config>-<suffix>.yml), keyed as HIDDEN_TWINS: (base config, edits, suffix).
# The directed twins are the configs of workloads/tests/README.md
# (Non-inclusive line directory), four 2-bit counters unless named otherwise.


def hidden_edits(buckets: int = 4, bits: int = 2) -> tuple:
    """The non-inclusive filter with buckets counters of bits bits."""
    return (("hidden_filter_buckets: 0", f"hidden_filter_buckets: {buckets}"),
            ("hidden_filter_counter_bits: 4", f"hidden_filter_counter_bits: {bits}"))


LINE1_OF_2_EDITS = (("directory_line_entries: 2", "directory_line_entries: 1"),
                    ("directory_line_ways: 2", "directory_line_ways: 1"))
POOL2W2_EDITS = (("dual_pool_entries: 0", "dual_pool_entries: 2"), ("dual_pool_ways: 1", "dual_pool_ways: 2"))
HIDDEN_TWINS = {
    "l1": ("configs/line/line-evict.yml", LINE1_OF_2_EDITS + hidden_edits(), "hidden-l1"),
    "l1-permission": ("configs/line/line-evict.yml", LINE1_OF_2_EDITS + OPTION_EDITS[2:] + hidden_edits(),
                      "hidden-l1-permission"),
    "l1-1bit": ("configs/line/line-evict.yml", LINE1_OF_2_EDITS + hidden_edits(4, 1), "hidden-l1-1bit"),
    "l4": ("configs/line/line-a4.yml", LINE1_EDITS + hidden_edits(), "hidden-l4"),
    "exclusive": ("configs/line/line-evict-exclusive.yml", LINE1_OF_2_EDITS + hidden_edits(), "hidden-l1"),
    # The random twins: line-evict.yml's two-entry table with one 1-bit
    # counter, L1 with every option and 4-bit counters, and two-set tree_plru
    # and 4-agent tables.
    "evict-1x1": ("configs/line/line-evict.yml", hidden_edits(1, 1), "hidden-1x1"),
    "l1-options": ("configs/line/line-evict.yml", LINE1_OF_2_EDITS + OPTION_EDITS + hidden_edits(4, 4),
                   "hidden-l1-options"),
    "sets-plru": ("configs/line/line-sets-plru.yml", hidden_edits(), "hidden"),
    "a4-evict": ("configs/line/line-evict-a4.yml", hidden_edits(), "hidden"),
    # Inactive: region mode reads neither field.
    "region": ("configs/region/region-default.yml", hidden_edits(), "hidden"),
    # Dual mode: DS is dual-small-l.yml (one line entry), DS-1e has one region
    # entry, and the release twin two-line caches and one counter. The merge
    # twins add lazy merge, with two-line or one-line accelerator caches. The
    # pool twins are dual-default.yml's 2-slot pool, alone, with lazy merge and
    # under tree_plru.
    "ds": ("configs/dual/dual-small-l.yml", hidden_edits(), "hidden"),
    "ds-permission": ("configs/dual/dual-small-l.yml", OPTION_EDITS[2:] + hidden_edits(), "hidden-permission"),
    "ds-1e": ("configs/dual/dual-small-l.yml",
              (("directory_region_entries: 4", "directory_region_entries: 1"),
               ("directory_region_ways: 4", "directory_region_ways: 1")) + hidden_edits(), "hidden-1e"),
    "ds-release": ("configs/dual/dual-small-l.yml",
                   (("cpu_cache_lines: 8", "cpu_cache_lines: 2"), ("accel_cache_lines: 8", "accel_cache_lines: 2"),
                    ("cache_ways: 8", "cache_ways: 2")) + hidden_edits(1, 2), "hidden-release"),
    "merge-hide": ("configs/dual/dual-small-l.yml",
                   MERGE_EDITS + (("accel_cache_lines: 8", "accel_cache_lines: 2"), ("cache_ways: 8", "cache_ways: 2")) +
                   hidden_edits(), "hidden-merge-accel2"),
    "merge": ("configs/dual/dual-small-l.yml", MERGE_EDITS + hidden_edits(), "hidden-merge"),
    "merge-accel1": ("configs/dual/dual-small-l.yml", MERGE_EDITS + ONE_LINE_ACCEL_EDITS + hidden_edits(),
                     "hidden-merge-accel1"),
    "pool": ("configs/dual/dual-default.yml", POOL2W2_EDITS + hidden_edits(), "hidden-pool2w2"),
    "pool-merge": ("configs/dual/dual-default.yml", POOL2W2_EDITS + MERGE_EDITS + hidden_edits(),
                   "hidden-pool2w2-merge"),
    "pool-plru": ("configs/dual/dual-default.yml", POOL2W2_EDITS + PLRU_EDITS + hidden_edits(),
                  "hidden-pool2w2-plru"),
    # The dual random twins: DS with every option, and two-set tree_plru and
    # 4-agent tables.
    "ds-options": ("configs/dual/dual-small-l.yml", OPTION_EDITS + hidden_edits(), "hidden-options"),
    "dual-sets-plru": ("configs/dual/dual-sets-plru.yml", hidden_edits(), "hidden"),
    "dual-a4-evict": ("configs/dual/dual-sets-a4-evict.yml", hidden_edits(), "hidden"),
}
# The hand-counted traces (workloads/tests/README.md, Non-inclusive line
# directory): the 28 V3 counters by name and each run's traffic, counted from
# the README's walks, never from a model or RTL run. Each opcode's split by
# cause follows the walk: a probe's cause is in its row (a victim's probes are
# directory_replacement in line mode and split_replacement for a dual
# line-entry allocation, a search's probes coherence), a ProbeDone and any
# ProbeData, MemWrite and MemAck take their probe's, and a release's PutS and
# ReleaseAck are cache_replacement. A hidden victim sends nothing. The header
# is 10 bytes at A = 2 and at A = 4. Keyed by trace and HIDDEN_TWINS key.
HIDE_SEARCH = v3({"read_ops": 6, "write_ops": 1, "cache_read_hits": 1, "cache_data_misses": 5,
                  "cache_permission_misses": 1, "directory_demand_lookups": 6, "directory_release_lookups": 1,
                  "memory_line_reads": 6, "memory_line_writes": 1, "invalidated_lines.coherence": 1,
                  "invalidated_lines.cache_replacement": 1, "invalidated_lines.directory_replacement": 1,
                  "dirty_writeback_lines.directory_replacement": 1, "line_directory_evictions": 4,
                  "peak_line_entries_live": 1})
HIDE_SEARCH_ROWS = {"GetS": (5, 0), "GetM": (1, 0), "PutS.cache_replacement": (1, 0), "GrantS": (5, 320),
                    "GrantM": (1, 64), "ReleaseAck.cache_replacement": (1, 0), "ProbeI": (1, 0),
                    "ProbeI.directory_replacement": (1, 0), "ProbeData.directory_replacement": (1, 64),
                    "ProbeDone": (1, 0), "ProbeDone.directory_replacement": (1, 0), "Commit": (6, 0),
                    "CommitAck": (6, 0), "MemRead": (6, 0), "MemWrite.directory_replacement": (1, 64),
                    "MemData": (6, 384), "MemAck.directory_replacement": (1, 0)}
WRITE_ALL = {"read_ops": 5, "write_ops": 1, "cache_data_misses": 6, "directory_demand_lookups": 6,
             "memory_line_reads": 6, "memory_line_writes": 1, "downgraded_lines": 1,
             "invalidated_lines.coherence": 3, "dirty_writeback_lines.coherence": 1, "line_directory_evictions": 2,
             "peak_line_entries_live": 1}
WRITE_ALL_ROWS = {"GetS": (5, 0), "GetM": (1, 0), "GrantS": (5, 320), "GrantM": (1, 64), "ProbeS": (1, 0),
                  "ProbeI": (3, 0), "ProbeData": (1, 64), "ProbeDone": (4, 0), "Commit": (6, 0),
                  "CommitAck": (6, 0), "MemRead": (6, 0), "MemWrite": (1, 64), "MemData": (6, 384),
                  "MemAck": (1, 0)}
HIDDEN_TEST_TRACES = {
    ("non-inclusive-hide-search-v1", "l1"): (
        HIDE_SEARCH,
        filter_traffic(HIDE_SEARCH_ROWS, {"cache_to_directory": (16, 64), "directory_to_cache": (15, 384),
                                          "directory_to_memory": (7, 64), "memory_to_directory": (7, 384)})),
    # Under permission seq 4 is an Upgrade: GrantM without data and no MemRead.
    ("non-inclusive-hide-search-v1", "l1-permission"): (
        v3(dict(zip(V3_COUNTERS, HIDE_SEARCH)) | {"memory_line_reads": 5}),
        filter_traffic({key: value for key, value in HIDE_SEARCH_ROWS.items() if key != "GetM"} |
                       {"Upgrade": (1, 0), "GrantM": (1, 0), "MemRead": (5, 0), "MemData": (5, 320)},
                       {"cache_to_directory": (16, 64), "directory_to_cache": (15, 320),
                        "directory_to_memory": (6, 64), "memory_to_directory": (6, 320)},
                       permission_only_grants=1)),
    ("non-inclusive-false-positive-v1", "l1"): (
        v3({"read_ops": 4, "write_ops": 1, "cache_data_misses": 4, "cache_permission_misses": 1,
            "directory_demand_lookups": 5, "memory_line_reads": 5, "line_directory_evictions": 3,
            "peak_line_entries_live": 1}),
        filter_traffic({"GetS": (4, 0), "GetM": (1, 0), "GrantS": (4, 256), "GrantM": (1, 64), "ProbeS": (1, 0),
                        "ProbeI": (1, 0), "ProbeDone": (2, 0), "Commit": (5, 0), "CommitAck": (5, 0),
                        "MemRead": (5, 0), "MemData": (5, 320)},
                       {"cache_to_directory": (12, 0), "directory_to_cache": (12, 320),
                        "directory_to_memory": (5, 0), "memory_to_directory": (5, 320)}, empty_probe_targets=2)),
    ("non-inclusive-overflow-v1", "l1-1bit"): (
        v3({"read_ops": 5, "cache_data_misses": 5, "directory_demand_lookups": 5, "memory_line_reads": 5,
            "invalidated_lines.directory_replacement": 2, "line_directory_evictions": 3,
            "peak_line_entries_live": 1}),
        filter_traffic({"GetS": (5, 0), "GrantS": (5, 320), "ProbeS": (1, 0), "ProbeI.directory_replacement": (2, 0),
                        "ProbeDone": (1, 0), "ProbeDone.directory_replacement": (2, 0), "Commit": (5, 0),
                        "CommitAck": (5, 0), "MemRead": (5, 0), "MemData": (5, 320)},
                       {"cache_to_directory": (13, 0), "directory_to_cache": (13, 320),
                        "directory_to_memory": (5, 0), "memory_to_directory": (5, 320)})),
    ("non-inclusive-write-all-v1", "l4"): (
        v3(WRITE_ALL),
        filter_traffic(WRITE_ALL_ROWS, {"cache_to_directory": (17, 64), "directory_to_cache": (16, 384),
                                        "directory_to_memory": (7, 64), "memory_to_directory": (7, 384)})),
    ("non-inclusive-write-all-empty-v1", "l4"): (
        v3({"read_ops": 4, "write_ops": 1, "cache_data_misses": 5, "directory_demand_lookups": 5,
            "memory_line_reads": 5, "memory_line_writes": 1, "downgraded_lines": 1,
            "invalidated_lines.coherence": 2, "dirty_writeback_lines.coherence": 1,
            "line_directory_evictions": 2, "peak_line_entries_live": 1}),
        filter_traffic({"GetS": (4, 0), "GetM": (1, 0), "GrantS": (4, 256), "GrantM": (1, 64), "ProbeS": (1, 0),
                        "ProbeI": (3, 0), "ProbeData": (1, 64), "ProbeDone": (4, 0), "Commit": (5, 0),
                        "CommitAck": (5, 0), "MemRead": (5, 0), "MemWrite": (1, 64), "MemData": (5, 320),
                        "MemAck": (1, 0)},
                       {"cache_to_directory": (15, 64), "directory_to_cache": (14, 320),
                        "directory_to_memory": (6, 64), "memory_to_directory": (6, 320)}, empty_probe_targets=1)),
    # Seq 4's victim Z overflows the counter it shares with X: one ProbeI and
    # ProbeDone of cause directory_replacement.
    ("non-inclusive-write-all-alias-v1", "l4"): (
        v3(WRITE_ALL | {"invalidated_lines.directory_replacement": 1}),
        filter_traffic(WRITE_ALL_ROWS | {"ProbeI.directory_replacement": (1, 0),
                                         "ProbeDone.directory_replacement": (1, 0)},
                       {"cache_to_directory": (18, 64), "directory_to_cache": (17, 384),
                        "directory_to_memory": (7, 64), "memory_to_directory": (7, 384)})),
    ("non-inclusive-exclusive-v1", "exclusive"): (
        v3({"read_ops": 7, "write_ops": 1, "cache_data_misses": 7, "cache_permission_misses": 1,
            "directory_demand_lookups": 8, "directory_release_lookups": 2, "memory_line_reads": 8,
            "downgraded_lines": 2, "invalidated_lines.coherence": 1, "invalidated_lines.cache_replacement": 2,
            "invalidated_lines.directory_replacement": 2, "line_directory_evictions": 4,
            "peak_line_entries_live": 1}),
        filter_traffic({"GetS": (7, 0), "GetM": (1, 0), "PutS.cache_replacement": (2, 0), "GrantS": (3, 192),
                        "GrantM": (5, 320), "ReleaseAck.cache_replacement": (2, 0), "ProbeS": (4, 0),
                        "ProbeI": (1, 0), "ProbeI.directory_replacement": (2, 0), "ProbeDone": (5, 0),
                        "ProbeDone.directory_replacement": (2, 0), "Commit": (8, 0), "CommitAck": (8, 0),
                        "MemRead": (8, 0), "MemData": (8, 512)},
                       {"cache_to_directory": (25, 0), "directory_to_cache": (25, 512),
                        "directory_to_memory": (8, 0), "memory_to_directory": (8, 512)}, empty_probe_targets=1)),
}
# Dual mode. dual-owner and dual-split share seq 0 to 3 and their traffic.
DUAL_HIDDEN_ROWS = {"GetS": (4, 0), "GetM": (2, 0), "GrantS": (4, 256), "GrantM": (2, 128), "ProbeS": (1, 0),
                    "ProbeI": (1, 0), "ProbeData": (1, 64), "ProbeDone": (2, 0), "Commit": (6, 0),
                    "CommitAck": (6, 0), "MemRead": (6, 0), "MemWrite": (1, 64), "MemData": (6, 384),
                    "MemAck": (1, 0)}
DUAL_HIDDEN_LINKS = {"cache_to_directory": (15, 64), "directory_to_cache": (14, 384),
                     "directory_to_memory": (7, 64), "memory_to_directory": (7, 384)}
DUAL_SPLIT_HIDDEN = {"read_ops": 4, "write_ops": 2, "cache_data_misses": 5, "cache_permission_misses": 1,
                     "directory_demand_lookups": 6, "memory_line_reads": 6, "memory_line_writes": 1,
                     "downgraded_lines": 1, "invalidated_lines.coherence": 1, "dirty_writeback_lines.coherence": 1,
                     "line_directory_evictions": 2, "peak_line_entries_live": 1, "peak_region_entries_live": 1,
                     "split_line_allocations": 3}
HIDDEN_TEST_TRACES |= {
    ("non-inclusive-dual-owner-v1", "ds"): (
        v3({"read_ops": 5, "write_ops": 2, "cache_read_hits": 1, "cache_data_misses": 5,
            "cache_permission_misses": 1, "directory_demand_lookups": 6, "memory_line_reads": 6,
            "memory_line_writes": 1, "downgraded_lines": 1, "invalidated_lines.coherence": 1,
            "dirty_writeback_lines.coherence": 1, "line_directory_evictions": 2, "peak_line_entries_live": 1,
            "peak_region_entries_live": 1, "split_line_allocations": 2}),
        filter_traffic(DUAL_HIDDEN_ROWS, DUAL_HIDDEN_LINKS)),
    ("non-inclusive-dual-split-v1", "ds"): (v3(DUAL_SPLIT_HIDDEN), filter_traffic(DUAL_HIDDEN_ROWS, DUAL_HIDDEN_LINKS)),
    # Seq 4 is an Upgrade that splits: GrantM without data and no MemRead.
    ("non-inclusive-dual-split-v1", "ds-permission"): (
        v3(DUAL_SPLIT_HIDDEN | {"memory_line_reads": 5}),
        filter_traffic(DUAL_HIDDEN_ROWS | {"GetM": (1, 0), "Upgrade": (1, 0), "GrantM": (2, 64), "MemRead": (5, 0),
                                           "MemData": (5, 320)},
                       {"cache_to_directory": (15, 64), "directory_to_cache": (14, 320),
                        "directory_to_memory": (6, 64), "memory_to_directory": (6, 320)},
                       permission_only_grants=1)),
    # Seq 4's "Neither" evicts region entry G: ProbeI of G0, its ProbeData,
    # MemWrite, MemAck and ProbeDone are directory_replacement.
    ("non-inclusive-dual-neither-v1", "ds-1e"): (
        v3({"read_ops": 4, "write_ops": 3, "cache_data_misses": 6, "cache_permission_misses": 1,
            "directory_demand_lookups": 7, "memory_line_reads": 7, "memory_line_writes": 2, "downgraded_lines": 1,
            "invalidated_lines.coherence": 1, "invalidated_lines.directory_replacement": 1,
            "dirty_writeback_lines.coherence": 1, "dirty_writeback_lines.directory_replacement": 1,
            "line_directory_evictions": 2, "region_directory_evictions": 1, "peak_line_entries_live": 1,
            "peak_region_entries_live": 1, "split_line_allocations": 2}),
        filter_traffic({"GetS": (4, 0), "GetM": (3, 0), "GrantS": (4, 256), "GrantM": (3, 192), "ProbeS": (1, 0),
                        "ProbeI": (1, 0), "ProbeI.directory_replacement": (1, 0), "ProbeData": (1, 64),
                        "ProbeData.directory_replacement": (1, 64), "ProbeDone": (2, 0),
                        "ProbeDone.directory_replacement": (1, 0), "Commit": (7, 0), "CommitAck": (7, 0),
                        "MemRead": (7, 0), "MemWrite": (1, 64), "MemWrite.directory_replacement": (1, 64),
                        "MemData": (7, 448), "MemAck": (1, 0), "MemAck.directory_replacement": (1, 0)},
                       {"cache_to_directory": (19, 128), "directory_to_cache": (17, 448),
                        "directory_to_memory": (9, 128), "memory_to_directory": (9, 448)})),
    ("non-inclusive-dual-release-v1", "ds-release"): (
        v3({"read_ops": 6, "cache_data_misses": 6, "directory_demand_lookups": 6, "memory_line_reads": 6,
            "directory_release_lookups": 2, "invalidated_lines.cache_replacement": 2,
            "line_directory_evictions": 3, "peak_line_entries_live": 1, "peak_region_entries_live": 1,
            "split_line_allocations": 2}),
        filter_traffic({"GetS": (6, 0), "PutS.cache_replacement": (2, 0), "GrantS": (5, 320), "GrantM": (1, 64),
                        "ReleaseAck.cache_replacement": (2, 0), "ProbeS": (2, 0), "ProbeDone": (2, 0),
                        "Commit": (6, 0), "CommitAck": (6, 0), "MemRead": (6, 0), "MemData": (6, 384)},
                       {"cache_to_directory": (16, 0), "directory_to_cache": (16, 384),
                        "directory_to_memory": (6, 0), "memory_to_directory": (6, 384)}, empty_probe_targets=2)),
    ("non-inclusive-merge-hide-v1", "merge-hide"): (
        v3({"read_ops": 4, "write_ops": 2, "cache_read_hits": 2, "cache_data_misses": 4,
            "directory_demand_lookups": 4, "memory_line_reads": 4, "memory_line_writes": 1, "downgraded_lines": 1,
            "dirty_writeback_lines.coherence": 1, "line_directory_evictions": 1, "peak_line_entries_live": 1,
            "peak_region_entries_live": 1, "split_line_allocations": 2, "split_owner_transfers": 1}),
        filter_traffic({"GetS": (2, 0), "GetM": (2, 0), "GrantS": (2, 128), "GrantM": (2, 128), "ProbeS": (1, 0),
                        "ProbeData": (1, 64), "ProbeDone": (1, 0), "Commit": (4, 0), "CommitAck": (4, 0),
                        "MemRead": (4, 0), "MemWrite": (1, 64), "MemData": (4, 256), "MemAck": (1, 0)},
                       {"cache_to_directory": (10, 64), "directory_to_cache": (9, 256),
                        "directory_to_memory": (5, 64), "memory_to_directory": (5, 256)})),
    ("non-inclusive-merge-unmerged-v1", "merge"): (
        v3({"read_ops": 4, "write_ops": 2, "cache_read_hits": 1, "cache_data_misses": 5,
            "directory_demand_lookups": 5, "memory_line_reads": 5, "memory_line_writes": 1, "downgraded_lines": 1,
            "dirty_writeback_lines.coherence": 1, "invalidated_lines.coherence": 1, "line_directory_evictions": 2,
            "peak_line_entries_live": 1, "peak_region_entries_live": 1, "split_line_allocations": 2}),
        filter_traffic({"GetS": (3, 0), "GetM": (2, 0), "GrantS": (3, 192), "GrantM": (2, 128), "ProbeS": (1, 0),
                        "ProbeI": (1, 0), "ProbeData": (1, 64), "ProbeDone": (2, 0), "Commit": (5, 0),
                        "CommitAck": (5, 0), "MemRead": (5, 0), "MemWrite": (1, 64), "MemData": (5, 320),
                        "MemAck": (1, 0)},
                       {"cache_to_directory": (13, 64), "directory_to_cache": (12, 320),
                        "directory_to_memory": (6, 64), "memory_to_directory": (6, 320)})),
    # The victim merges before the filter is asked, so every count equals
    # dual-variant-merge-shared's on the same config with the filter off
    # (workloads/tests/README.md, Merge before hide).
    ("non-inclusive-merge-first-v1", "merge-accel1"): (MERGE_TEST_TRACES[("dual-variant-merge-shared-v1", "accel1")],
                                                       None),
    # Seq 4's hidden-line allocation evicts C's own region entry (ProbeI of
    # G1) and seq 7's evicts G0's M line entry (ProbeI, ProbeData, MemWrite,
    # MemAck, ProbeDone): split_replacement; seq 8's "Neither" evicts region
    # entry H (ProbeI of H1, ProbeDone): directory_replacement.
    ("non-inclusive-pool-v1", "pool"): (
        v3({"read_ops": 8, "write_ops": 1, "cache_read_hits": 1, "cache_data_misses": 7,
            "cache_permission_misses": 1, "directory_demand_lookups": 8, "memory_line_reads": 8,
            "memory_line_writes": 1, "invalidated_lines.coherence": 1, "invalidated_lines.directory_replacement": 1,
            "invalidated_lines.split_replacement": 2, "dirty_writeback_lines.split_replacement": 1,
            "line_directory_evictions": 3, "region_directory_evictions": 2, "peak_line_entries_live": 2,
            "peak_region_entries_live": 1, "split_line_allocations": 2}),
        filter_traffic({"GetS": (7, 0), "GetM": (1, 0), "GrantS": (4, 256), "GrantM": (4, 256), "ProbeS": (1, 0),
                        "ProbeI": (1, 0), "ProbeI.split_replacement": (2, 0),
                        "ProbeI.directory_replacement": (1, 0), "ProbeData.split_replacement": (1, 64),
                        "ProbeDone": (2, 0), "ProbeDone.split_replacement": (2, 0),
                        "ProbeDone.directory_replacement": (1, 0), "Commit": (8, 0), "CommitAck": (8, 0),
                        "MemRead": (8, 0), "MemWrite.split_replacement": (1, 64), "MemData": (8, 512),
                        "MemAck.split_replacement": (1, 0)},
                       {"cache_to_directory": (22, 64), "directory_to_cache": (21, 512),
                        "directory_to_memory": (9, 64), "memory_to_directory": (9, 512)})),
    # Seq 3's region allocation hides its line victim G0 (nothing sent); seq
    # 4's hidden-line allocation evicts region entry H (ProbeI of H0,
    # ProbeDone): split_replacement.
    ("non-inclusive-pool-merge-v1", "pool-merge"): (
        v3({"read_ops": 5, "write_ops": 1, "cache_data_misses": 5, "cache_permission_misses": 1,
            "directory_demand_lookups": 6, "memory_line_reads": 6, "memory_line_writes": 1, "downgraded_lines": 2,
            "invalidated_lines.coherence": 1, "invalidated_lines.split_replacement": 1,
            "dirty_writeback_lines.coherence": 1, "line_directory_evictions": 1, "region_directory_evictions": 1,
            "peak_line_entries_live": 1, "peak_region_entries_live": 2, "split_line_allocations": 1,
            "split_owner_transfers": 1}),
        filter_traffic({"GetS": (5, 0), "GetM": (1, 0), "GrantS": (2, 128), "GrantM": (4, 256), "ProbeS": (2, 0),
                        "ProbeI": (1, 0), "ProbeI.split_replacement": (1, 0), "ProbeData": (1, 64),
                        "ProbeDone": (3, 0), "ProbeDone.split_replacement": (1, 0), "Commit": (6, 0),
                        "CommitAck": (6, 0), "MemRead": (6, 0), "MemWrite": (1, 64), "MemData": (6, 384),
                        "MemAck": (1, 0)},
                       {"cache_to_directory": (17, 64), "directory_to_cache": (16, 384),
                        "directory_to_memory": (7, 64), "memory_to_directory": (7, 384)})),
    # Both victims are hidden, so nothing has a replacement cause.
    ("non-inclusive-pool-plru-v1", "pool-plru"): (
        v3({"read_ops": 5, "write_ops": 1, "cache_data_misses": 5, "cache_permission_misses": 1,
            "directory_demand_lookups": 6, "memory_line_reads": 6, "memory_line_writes": 1, "downgraded_lines": 2,
            "invalidated_lines.coherence": 1, "dirty_writeback_lines.coherence": 1, "line_directory_evictions": 2,
            "peak_line_entries_live": 1, "peak_region_entries_live": 1, "split_line_allocations": 2,
            "split_owner_transfers": 1}),
        filter_traffic({"GetS": (5, 0), "GetM": (1, 0), "GrantS": (3, 192), "GrantM": (3, 192), "ProbeS": (2, 0),
                        "ProbeI": (1, 0), "ProbeData": (1, 64), "ProbeDone": (3, 0), "Commit": (6, 0),
                        "CommitAck": (6, 0), "MemRead": (6, 0), "MemWrite": (1, 64), "MemData": (6, 384),
                        "MemAck": (1, 0)},
                       {"cache_to_directory": (16, 64), "directory_to_cache": (15, 384),
                        "directory_to_memory": (7, 64), "memory_to_directory": (7, 384)})),
}
# Random stress, checked against the model alone, at seed 1: the random and
# read_shared presets on L1, on line-evict.yml with one 1-bit counter, and on
# L1 with every option and 4-bit counters; the random preset on the two-set
# tree_plru and 4-agent twins; then the same for dual mode: both presets on DS,
# on DS with lazy merge, on the pool trace's 2-slot pool and on DS with every
# option, and random on the two-set tree_plru and 4-agent dual twins and on the
# pool's lazy-merge and tree_plru twins.
# Entries: (preset, 4-agent, HIDDEN_TWINS key).
HIDDEN_RANDOM = (tuple((name, False, key) for name in ("random-tiny", "read_shared-tiny")
                       for key in ("l1", "evict-1x1", "l1-options")) +
                 (("random-tiny", False, "sets-plru"), ("random-tiny", True, "a4-evict")) +
                 tuple((name, False, key) for name in ("random-tiny", "read_shared-tiny")
                       for key in ("ds", "merge", "pool", "ds-options")) +
                 (("random-tiny", False, "dual-sets-plru"), ("random-tiny", True, "dual-a4-evict"),
                  ("random-tiny", False, "pool-merge"), ("random-tiny", False, "pool-plru")))
# pkg_check on L1 and DS, and on region-default.yml with the fields set, where
# they are inactive.
HIDDEN_PKG_CHECKS = ("l1", "ds", "region")
DUAL_PRESET_CONFIGS = ("configs/dual/dual-default.yml", "configs/dual/dual-small-l.yml", "configs/dual/dual-small-e.yml")
PRESET_RUNS = {
    "handoff-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "bulk_shared-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "gemm-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "llm_decode-tiny": PRESET_CONFIGS + DUAL_PRESET_CONFIGS,
    "sparse_gather-tiny": SPARSE_CONFIGS,
    "flag_queue-tiny": SPARSE_CONFIGS,
    "read_shared-tiny": SPARSE_CONFIGS,
    "random-tiny": RANDOM_CONFIGS,
    # Patterns sized so coherence, not cache capacity, causes the misses: one
    # config per mode, like the sparse ones.
    "partitioned_reuse-tiny": SPARSE_CONFIGS,
    "llm_serve_paged-tiny": SPARSE_CONFIGS,
    "agentic_colocate-tiny": SPARSE_CONFIGS,
    "taskq_steal-tiny": SPARSE_CONFIGS,
    "embed_zipf-tiny": SPARSE_CONFIGS,
}

# Tiers. full is every case above. core (about 195 cases) is for checking a change
# quickly; passing it is not passing full, whose other seeds and synthetic
# presets find timing and capacity bugs that core can miss. core keeps:
# - every flow and package check (smoke, dpi_check, pkg_check on each config
#   family): only they compare the C++ and SV encodings and widths;
# - every hand-counted (trace, config) pair at seed 1, because they check exact
#   counters and traffic. Between them they cover all three modes, both
#   replacement policies, 4 agents, set-associative tables and every protocol
#   option. The 4-agent twins of 2-agent pairs are left out: they repeat the
#   2-agent hand values, and three-sharers checks four agents by hand;
# - CORE_SEED2, one hand-counted case per mode at seed 2 (other memory timing);
# - CORE_EXTRA, model-checked cases for what the hand-counted traces don't reach.
TIERS = ("smoke", "core", "full")
CORE_SEED2 = ("directed/producer-consumer-v1/seed2", "directed/region-table-evict-v1/region-evict/seed2",
              "directed/dual-split-victim-v1/dual-small-l/seed2")
CORE_EXTRA = (
    # Constrained-random stress with cache, line-entry and region-entry
    # replacements, per mode, and with the exclusive read grant.
    "preset/random-tiny/line-evict/seed1",
    "preset/random-tiny/region-evict/seed1",
    "preset/random-tiny/dual-small-l/seed1",
    "preset/random-tiny/region-evict-exclusive/seed1",
    # 4-way tree_plru region tables that evict, and 8-way caches with 16- and
    # 8-way tables (7- and 15-node trees), at 4 agents.
    "sets/preset/random-tiny/dual-sets-a4-evict/seed1",
    "sets/preset/random-tiny/dual-deep-a4/seed1",
    # Options twins: all three options under random stress, with sets at 4
    # agents, and on a tree_plru config where an Upgrade decides the victims.
    "options/preset/random-tiny/dual-small-l-options/seed1",
    "options/preset/random-tiny/line-sets-a4-options/seed1",
    "options/directed/upgrade-touch-v1/dual-sets-plru-options/seed1",
    # The two-option twins.
    "options/directed/forward-v1/region-default-exclusive-forward/seed1",
    "options/directed/upgrade-v1/dual-default-forward-permission/seed1",
    # FwdData between agents above 1, at 3 and 16 agents, and random traffic at
    # 16 and 5 agents (agents 8 and up hit, miss and hold dirty lines).
    "options/agents3/forward-agents-a3/region-default-forward-permission-a3/seed1",
    "options/agents16/forward-agents-a16/dual-default-forward-permission-a16/seed1",
    "options/agents16/preset/random-tiny/line-sets-a4-forward-permission-a16/seed1",
    "options/agents5/preset/random-tiny/dual-sets-a4-forward-permission-a5/seed1",
    # Sectored entries: forwarding beside the requester's other lines of the
    # region, and random stress with region replacements at 2 agents with every
    # option and at 4 agents on tree_plru sets.
    "sectored/directed/sectored-forward-v1/region-forward-sectored/seed1",
    "sectored/preset/random-tiny/region-evict-sectored-options/seed1",
    "sectored/preset/random-tiny/region-sets-a4-evict-sectored/seed1",
    # The shared pool: random stress with victims of both types in one set, at
    # 2 agents with every option, and at 4 agents on tree_plru sets.
    "pool/preset/random-tiny/dual-small-l-options-pool4w2/seed1",
    "pool/preset/random-tiny/dual-sets-a4-pool16w4/seed1",
    # Silent clean evictions: random stress with stale presence bits and every
    # option.
    "silent/preset/random-tiny/dual-small-l-silent-options/seed1",
    # Lazy merge: random stress with merges at every option, in two tables and
    # in a 2-way pool.
    "merge/preset/random-tiny/dual-small-l-options-merge/seed1",
    "merge/preset/random-tiny/dual-small-l-options-pool4w2-merge/seed1",
)
# smoke: one hand-counted case per mode and the flow checks, a minute or so.
SMOKE_CASES = ("smoke", "pkg_check/default", "dpi_check", "directed/producer-consumer-v1/seed1",
               "directed/region-table-evict-v1/region-evict/seed1",
               "directed/dual-split-victim-v1/dual-small-l/seed1")


@dataclass
class Case:
    name: str
    test: str
    # "flow", "directed" (hand-written), "synthetic" (generated preset), or
    # "rejected": an SRAM build that must stop at g_sram_check, never run
    kind: str
    seed: int = 1
    config: str | None = None
    trace: str | None = None
    manifest: str | None = None
    expected: tuple[int, ...] | None = None  # hand-calculated V3_COUNTERS values
    traffic: dict | None = None  # hand-calculated traffic, as in TRAFFIC_TEST_TRACES, and scalars
    result: dict = field(default_factory=dict)
    tables: str = "flops"  # or "sram" (SIM_TABLES)
    write_stall: int = 0  # +sram_write_stall percent, SRAM tables only


def generate(presets, config: str, root: Path) -> dict[str, Path]:
    """Generate tiny presets with config into root; return name -> dir."""
    dirs = {}
    for preset in presets:
        out = subprocess.run(
            [sys.executable, "workloads/generators/generate.py",
             "--preset", f"workloads/generators/presets/{preset}.yml",
             "--config", config, "--seed", "0", "--out-root", str(root)],
            cwd=ROOT, check=True, capture_output=True, text=True)
        dirs[preset] = Path(out.stdout.strip().splitlines()[-1])
    return dirs


def wide_agent_twin(config: str, agents: int) -> str:
    """config's forward/permission twin with agent_count agents."""
    return twin(options_twin(config, FORWARD_PERMISSION_EDITS, "forward-permission"), agents)


def generate_presets(root: Path) -> tuple[dict[str, Path], dict[str, Path], dict[int, Path]]:
    """The 2-agent presets (from default.yml), the 4-agent ones (from line-a4.yml),
    and the random preset for each WIDE_AGENT_CONFIGS agent count, under root."""
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    wide = {agents: generate(("random-tiny",),
                             wide_agent_twin(A4_SETS_GENERATION_CONFIG, agents), root)["random-tiny"]
            for agents in WIDE_AGENT_CONFIGS}
    return (generate(PRESET_RUNS, GENERATION_CONFIG, root), generate(A4_PRESET_RUNS, A4_GENERATION_CONFIG, root),
            wide)


def twin(config: str, agents: int) -> str:
    """config with only agent_count changed, as build/rtl-test/configs/<stem>-a<agents>.yml."""
    text, count = re.subn(r"\nagent_count: \d+\n", f"\nagent_count: {agents}\n", (ROOT / config).read_text())
    if count != 1:
        raise SystemExit(f"rtl-test: {config} must have one agent_count line to make a twin")
    TWIN_ROOT.mkdir(parents=True, exist_ok=True)
    path = TWIN_ROOT / f"{Path(config).stem}-a{agents}.yml"
    header = f"# {config} with agent_count {agents}, generated by scripts/rtl_test.py.\n"
    path.write_text(header + text)
    return str(path.relative_to(ROOT))


def options_twin(config: str, edits=OPTION_EDITS, suffix: str = "options") -> str:
    """config with only edits applied, as build/rtl-test/configs/<stem>-<suffix>.yml."""
    text = (ROOT / config).read_text()
    for old, new in edits:
        if text.count(f"\n{old}\n") != 1:
            raise SystemExit(f"rtl-test: {config} must have {old} to make an options twin")
        text = text.replace(f"\n{old}\n", f"\n{new}\n")
    TWIN_ROOT.mkdir(parents=True, exist_ok=True)
    path = TWIN_ROOT / f"{Path(config).stem}-{suffix}.yml"
    changes = " and ".join(new for _, new in edits)
    path.write_text(f"# {config} with {changes}, generated by scripts/rtl_test.py.\n" + text)
    return str(path.relative_to(ROOT))


def forward_agents_trace(agents: int) -> str:
    """The FORWARD_AGENT_RECORDS trace for agent_count agents, written under TRACE_ROOT.

    Its text depends only on agents, so subset runs rewrite the same file.
    """
    p, q, r, s, t = FORWARD_AGENT_IDS[agents]
    TRACE_ROOT.mkdir(parents=True, exist_ok=True)
    path = TRACE_ROOT / f"forward-agents-a{agents}.trace"
    path.write_text(f"DGTRACE 1\n# Generated by scripts/rtl_test.py: FwdData {p} to {q}, {q} to {r}, "
                    f"{r} to {s} and {s} to {t}.\n" + FORWARD_AGENT_RECORDS.format(p=p, q=q, r=r, s=s, t=t))
    return str(path.relative_to(ROOT))


def option_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path],
                 wide_dirs: dict[int, Path]) -> list[Case]:
    """The protocol-option cases, after the set-associative ones."""
    result = []

    def directed(trace, config, seed, expected=None, traffic=None):
        result.append(Case(f"options/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                           "directed", seed, config, f"workloads/tests/{trace}.trace",
                           expected=expected, traffic=traffic))

    def preset(name, directory, config, seed):
        result.append(Case(f"options/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                           "synthetic", seed, config, str(directory / "trace"),
                           str(directory / "manifest.json")))

    twins = [options_twin(config) for config in SPARSE_CONFIGS]
    # README, Protocol options: forward-scope's "line, exclusive" column. No
    # write there finds an S line, so the twin's Upgrade setting changes nothing.
    hand = FORWARD_TEST_TRACES | UPGRADE_TEST_TRACES | {
        ("forward-scope-v1", twins[0]): FORWARD_SCOPE_LINE_EXCLUSIVE}
    for (trace, config), (expected, traffic) in hand.items():
        for seed in SEEDS:
            directed(trace, config, seed, expected, traffic)
    exclusive_traces = tuple(dict.fromkeys(trace for trace, _ in EXCLUSIVE_TEST_TRACES))
    for trace in EXCLUSIVE_REPLAY_TRACES + exclusive_traces + OPTION_REPLAY_TRACES:
        for config in twins:
            if (trace, config) not in hand:
                for seed in TWIN_SEEDS:
                    directed(trace, config, seed)
    for name, directory in preset_dirs.items():
        if name != "random-tiny":
            for config in twins + list(FORWARD_CONFIGS) + list(PERMISSION_CONFIGS):
                for seed in TWIN_SEEDS:
                    preset(name, directory, config, seed)
    for config in OPTION_RANDOM_CONFIGS:
        for seed in SEEDS:
            preset("random-tiny", preset_dirs["random-tiny"], options_twin(config), seed)
    for name in SETS_A4_PRESETS:
        for config in SETS_A4_CONFIGS:
            for seed in SEEDS:
                preset(name, a4_dirs[name], options_twin(config), seed)
    for config in REGION_EVICT_CONFIGS:
        for seed in TWIN_SEEDS:
            preset("random-tiny", a4_dirs["random-tiny"], options_twin(config), seed)
    # Four agents: seq 1 probes agent 3's clean M copy, which must not be
    # forwarded; seq 4 forwards agent 2's dirty line to agent 3.
    for config in SETS_A4_CONFIGS:
        for seed in TWIN_SEEDS:
            directed("three-sharers-v1", options_twin(config), seed)
    for trace in ("forward-v1", "upgrade-v1", "upgrade-touch-v1"):
        for config in OPTION_PLRU_CONFIGS:
            for seed in TWIN_SEEDS:
                directed(trace, options_twin(config), seed)
    # A dual Upgrade's region-entry touch, on the dual tree_plru twin only.
    for seed in TWIN_SEEDS:
        directed("dual-upgrade-touch-v1", options_twin("configs/dual/dual-sets-plru.yml"), seed)
    for edits, suffix in ((EXCLUSIVE_FORWARD_EDITS, "exclusive-forward"),
                          (FORWARD_PERMISSION_EDITS, "forward-permission")):
        for config in SPARSE_CONFIGS:
            pair_twin = options_twin(config, edits, suffix)
            for trace in ("forward-v1", "upgrade-v1"):
                for seed in TWIN_SEEDS:
                    directed(trace, pair_twin, seed)
            for seed in TWIN_SEEDS:
                preset(PAIR_TWIN_PRESET, preset_dirs[PAIR_TWIN_PRESET], pair_twin, seed)
    for agents in FORWARD_AGENT_IDS:
        trace = forward_agents_trace(agents)
        for config in SPARSE_CONFIGS:
            agents_twin = twin(options_twin(config, FORWARD_PERMISSION_EDITS, "forward-permission"), agents)
            for seed in TWIN_SEEDS:
                result.append(Case(f"options/agents{agents}/{Path(trace).stem}/{Path(agents_twin).stem}/"
                                   f"seed{seed}", "line_trace", "directed", seed, agents_twin, trace))
    for agents, configs in WIDE_AGENT_CONFIGS.items():
        directory = wide_dirs[agents]
        for config in configs:
            agents_twin = wide_agent_twin(config, agents)
            for seed in TWIN_SEEDS:
                result.append(Case(f"options/agents{agents}/preset/random-tiny/{Path(agents_twin).stem}/"
                                   f"seed{seed}", "line_trace", "synthetic", seed, agents_twin,
                                   str(directory / "trace"), str(directory / "manifest.json")))
    result.append(Case(f"options/pkg_check/{Path(twins[0]).stem}", "pkg_check", "flow", config=twins[0]))
    return result


def sectored_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The sectored region cases, after the option ones."""
    result = []

    def sectored(config):
        return options_twin(config, SECTORED_EDITS, "sectored")

    def directed(trace, config, seed):
        result.append(Case(f"sectored/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                           "directed", seed, config, f"workloads/tests/{trace}.trace"))

    def preset(name, directory, config, seed):
        result.append(Case(f"sectored/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                           "synthetic", seed, config, str(directory / "trace"),
                           str(directory / "manifest.json")))

    for trace, config in SECTORED_TEST_TRACES:
        for seed in SEEDS:
            directed(trace, sectored(config), seed)
    for trace, config in SECTORED_REPLAY_PAIRS:
        for seed in TWIN_SEEDS:
            directed(trace, sectored(config), seed)
    for config in SECTORED_RANDOM_CONFIGS:
        for seed in SEEDS:
            preset("random-tiny", preset_dirs["random-tiny"], sectored(config), seed)
    options = options_twin(sectored("configs/region/region-evict.yml"), suffix="options")
    for seed in SEEDS:
        preset("random-tiny", preset_dirs["random-tiny"], options, seed)
    for config in SECTORED_A4_RANDOM_CONFIGS:
        for seed in SEEDS:
            preset("random-tiny", a4_dirs["random-tiny"], sectored(config), seed)
    for name in SECTORED_PRESETS:
        for seed in TWIN_SEEDS:
            preset(name, preset_dirs[name], sectored("configs/region/region-default.yml"), seed)
    config = sectored("configs/region/region-default.yml")
    result.append(Case(f"sectored/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def pool_twin(config: str, entries: int, ways: int, plru: bool = False) -> str:
    """config with the shared pool on (and tree_plru if plru), as <stem>-pool<P>w<W>[-plru].yml."""
    edits = (("dual_pool_entries: 0", f"dual_pool_entries: {entries}"),
             ("dual_pool_ways: 1", f"dual_pool_ways: {ways}"))
    if plru:
        edits += (("replacement: round_robin", "replacement: tree_plru"),)
    return options_twin(config, edits, f"pool{entries}w{ways}" + ("-plru" if plru else ""))


def filter_twin(key: str) -> str:
    """The FILTER_TWINS[key] config, generated under TWIN_ROOT."""
    base, edits, suffix = FILTER_TWINS[key]
    if base == "pool4w4":
        base = pool_twin("configs/dual/dual-default.yml", 4, 4)
    return options_twin(base, edits, suffix)


def hidden_twin(key: str) -> str:
    """The HIDDEN_TWINS[key] config, generated under TWIN_ROOT."""
    base, edits, suffix = HIDDEN_TWINS[key]
    return options_twin(base, edits, suffix)


def pool_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path],
               wide_dirs: dict[int, Path]) -> list[Case]:
    """The shared pool cases, after the sectored ones."""
    result = []

    def directed(trace, config, seed, expected=None):
        result.append(Case(f"pool/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                           "directed", seed, config, f"workloads/tests/{trace}.trace", expected=expected))

    def preset(name, directory, config, seed):
        result.append(Case(f"pool/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                           "synthetic", seed, config, str(directory / "trace"),
                           str(directory / "manifest.json")))

    default = "configs/dual/dual-default.yml"
    for (trace, entries, ways, plru), expected in POOL_TEST_TRACES.items():
        for seed in SEEDS:
            directed(trace, pool_twin(default, entries, ways, plru), seed, expected)
    for config, entries, ways, plru, seeds in POOL_RANDOM_RUNS:
        for seed in seeds:
            preset("random-tiny", preset_dirs["random-tiny"], pool_twin(config, entries, ways, plru), seed)
    for config in POOL_OPTION_RANDOM_CONFIGS:
        for seed in SEEDS:
            preset("random-tiny", preset_dirs["random-tiny"], pool_twin(options_twin(config), 4, 2), seed)
    for config, entries, ways, seeds in POOL_A4_RANDOM_RUNS:
        for seed in seeds:
            preset("random-tiny", a4_dirs["random-tiny"], pool_twin(config, entries, ways), seed)
    for seed in TWIN_SEEDS:
        preset("random-tiny", wide_dirs[5],
               pool_twin(wide_agent_twin("configs/dual/dual-sets-a4.yml", 5), 8, 4), seed)
    hand = (DUAL_TEST_TRACES | EXCLUSIVE_TEST_TRACES | MISS_CAUSE_TEST_TRACES | SETS_TEST_TRACES |
            A4_TEST_TRACES | SETS_A4_TEST_TRACES | FORWARD_TEST_TRACES | UPGRADE_TEST_TRACES)
    for trace, config in hand:
        if config.startswith("configs/dual/"):
            for seed in TWIN_SEEDS:
                directed(trace, pool_twin(config, 4, 4), seed)
    for name in POOL_PRESETS:
        for seed in TWIN_SEEDS:
            preset(name, preset_dirs[name], pool_twin(default, 4, 4), seed)
    config = pool_twin(default, 8, 2)
    result.append(Case(f"pool/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def silent_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The silent clean eviction cases, after the pool ones."""
    result = []

    def silent(config):
        return options_twin(config, SILENT_EDITS, "silent")

    def sectored(config):
        return options_twin(config, SECTORED_EDITS, "sectored")

    def directed(trace, config, seed, expected=None):
        result.append(Case(f"silent/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                           "directed", seed, config, f"workloads/tests/{trace}.trace", expected=expected))

    def random(directory, config, seed):
        result.append(Case(f"silent/preset/random-tiny/{Path(config).stem}/seed{seed}", "line_trace",
                           "synthetic", seed, config, str(directory / "trace"),
                           str(directory / "manifest.json")))

    for (trace, config), expected in SILENT_TEST_TRACES.items():
        for seed in SEEDS:
            directed(trace, config, seed, expected)
    region_exclusive = options_twin("configs/region/region-silent.yml", EXCLUSIVE_EDITS, "exclusive")
    model_checked = (
        ("miss-causes-silent-exclusive-v1", region_exclusive),
        ("miss-causes-silent-exclusive-v1",
         options_twin("configs/line/line-silent.yml", EXCLUSIVE_EDITS, "exclusive")),
        ("sectored-silent-v1", sectored("configs/region/region-silent.yml")),
        ("sectored-silent-exclusive-v1", sectored(region_exclusive)))
    for trace, config in model_checked:
        for seed in SEEDS:
            directed(trace, config, seed)
    for trace, config in SILENT_TEST_TRACES:
        if config.startswith("configs/line/"):
            continue
        replay = sectored(config) if config.startswith("configs/region/") else pool_twin(config, 4, 4)
        for seed in TWIN_SEEDS:
            directed(trace, replay, seed)
    for config in SILENT_RANDOM_CONFIGS:
        twins = [silent(config), options_twin(silent(config))]
        if config.startswith("configs/region/"):
            twins.append(sectored(silent(config)))
        for config_twin in twins:
            for seed in SEEDS:
                random(preset_dirs["random-tiny"], config_twin, seed)
    # 2-line caches, so most victims are clean and dropped: stale presence bits
    # in both tables and in the pool (8-line caches with a pool rarely fill).
    for config in ("configs/dual/dual-silent.yml", pool_twin("configs/dual/dual-silent.yml", 4, 2)):
        for seed in SEEDS:
            random(preset_dirs["random-tiny"], config, seed)
    for config in SILENT_A4_RANDOM_CONFIGS:
        twins = [silent(config)]
        if config.startswith("configs/region/"):
            twins.append(sectored(silent(config)))
        for config_twin in twins:
            for seed in SEEDS:
                random(a4_dirs["random-tiny"], config_twin, seed)
    config = silent("configs/dual/dual-small-l.yml")
    result.append(Case(f"silent/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def merge_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The lazy merge cases, after the silent ones."""
    result = []

    def merge(config):
        return options_twin(config, MERGE_EDITS, "merge")

    def twin_of(key):
        if key == "pool4w4":
            return merge(pool_twin("configs/dual/dual-default.yml", 4, 4))
        return options_twin(*MERGE_TWINS[key])

    def random(directory, base, before, pool, seed):
        config = options_twin(base, *before) if before else base
        if pool:
            config = pool_twin(config, *pool)
        config = merge(config)
        result.append(Case(f"merge/preset/random-tiny/{Path(config).stem}/seed{seed}", "line_trace",
                           "synthetic", seed, config, str(directory / "trace"),
                           str(directory / "manifest.json")))

    def directed(trace, key, seed, expected=None):
        config = twin_of(key)
        result.append(Case(f"merge/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                           "directed", seed, config, f"workloads/tests/{trace}.trace", expected=expected))

    for (trace, key), expected in MERGE_TEST_TRACES.items():
        for seed in SEEDS:
            directed(trace, key, seed, expected)
    for trace, key in MERGE_MODEL_TRACES:
        for seed in SEEDS:
            directed(trace, key, seed)
    for runs, directory in ((MERGE_RANDOM_RUNS, preset_dirs["random-tiny"]),
                            (MERGE_A4_RANDOM_RUNS, a4_dirs["random-tiny"])):
        for base, before, pool in runs:
            for seed in SEEDS:
                random(directory, base, before, pool, seed)
    config = twin_of("small-l")
    result.append(Case(f"merge/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def bypass_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The owner bypass cases, after the merge ones."""
    result = []

    def twin_of(key):
        if key == "pool4w4":
            return options_twin(pool_twin("configs/dual/dual-default.yml", 4, 4), BYPASS_EDITS, "bypass")
        return options_twin(*BYPASS_TWINS[key])

    for (trace, key), (expected, traffic) in BYPASS_TEST_TRACES.items():
        config = twin_of(key)
        for seed in SEEDS:
            result.append(Case(f"bypass/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected, traffic=traffic))
    for name in BYPASS_RANDOM_PRESETS:
        directory = preset_dirs[name]
        for key in BYPASS_RANDOM_TWINS:
            config = twin_of(key)
            for seed in TWIN_SEEDS:
                result.append(Case(f"bypass/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "synthetic", seed, config, str(directory / "trace"),
                                   str(directory / "manifest.json")))
    for name, four_agents, key in BYPASS_EXTRA_RANDOM:
        directory = (a4_dirs if four_agents else preset_dirs)[name]
        config = twin_of(key)
        for seed in TWIN_SEEDS:
            result.append(Case(f"bypass/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                               "synthetic", seed, config, str(directory / "trace"),
                               str(directory / "manifest.json")))
    for trace, key in BYPASS_MODEL_TRACES:
        config = twin_of(key)
        for seed in SEEDS:
            result.append(Case(f"bypass/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace"))
    # The R = 16 twin's probe_t carries a 16-bit sweep mask.
    for key in ("default", "small-e-r16"):
        config = twin_of(key)
        result.append(Case(f"bypass/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def buffer_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The region buffer cases, after the owner bypass ones."""
    result = []

    def random(name, four_agents, key, seed):
        directory = (a4_dirs if four_agents else preset_dirs)[name]
        config = options_twin(*BUFFER_TWINS[key])
        result.append(Case(f"buffer/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                           "synthetic", seed, config, str(directory / "trace"),
                           str(directory / "manifest.json")))

    def directed(trace, key, seed, expected=None, traffic=None):
        config = options_twin(*BUFFER_TWINS[key])
        result.append(Case(f"buffer/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                           "directed", seed, config, f"workloads/tests/{trace}.trace",
                           expected=expected, traffic=traffic))

    for (trace, key), (expected, traffic) in BUFFER_TEST_TRACES.items():
        for seed in SEEDS:
            directed(trace, key, seed, expected, traffic)
    # With sectored entries the table is inactive, so the hand values (coarse)
    # do not apply: checked against the model alone.
    directed("region-buffer-s-read-v1", "sectored", 1)
    for name in BUFFER_RANDOM_PRESETS:
        for key in BUFFER_RANDOM_TWINS:
            for seed in SEEDS:
                random(name, False, key, seed)
    for name, four_agents, key in BUFFER_EXTRA_RANDOM:
        for seed in TWIN_SEEDS:
            random(name, four_agents, key, seed)
    # Also the 2-set tree_plru twin, whose tag tables have two sets.
    for key in ("default", "sectored", "line", "sets-plru"):
        config = options_twin(*BUFFER_TWINS[key])
        result.append(Case(f"buffer/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def filter_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The probe filter cases, after the region buffer ones."""
    result = []
    for (trace, key), (expected, traffic) in FILTER_TEST_TRACES.items():
        config = filter_twin(key)
        for seed in SEEDS:
            result.append(Case(f"filter/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected, traffic=traffic))
    for trace, key in FILTER_MODEL_TRACES:
        config = filter_twin(key)
        for seed in SEEDS:
            result.append(Case(f"filter/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace"))
    for name, four_agents, key in FILTER_RANDOM:
        directory = (a4_dirs if four_agents else preset_dirs)[name]
        config = filter_twin(key)
        for seed in TWIN_SEEDS:
            result.append(Case(f"filter/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                               "synthetic", seed, config, str(directory / "trace"),
                               str(directory / "manifest.json")))
    for key in FILTER_PKG_CHECKS:
        config = filter_twin(key)
        result.append(Case(f"filter/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def hidden_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The non-inclusive line directory cases, after the probe filter ones."""
    result = []
    for (trace, key), (expected, traffic) in HIDDEN_TEST_TRACES.items():
        config = hidden_twin(key)
        for seed in SEEDS:
            result.append(Case(f"hidden/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected, traffic=traffic))
    for name, four_agents, key in HIDDEN_RANDOM:
        directory = (a4_dirs if four_agents else preset_dirs)[name]
        config = hidden_twin(key)
        for seed in TWIN_SEEDS:
            result.append(Case(f"hidden/preset/{name}/{Path(config).stem}/seed{seed}", "line_trace",
                               "synthetic", seed, config, str(directory / "trace"),
                               str(directory / "manifest.json")))
    for key in HIDDEN_PKG_CHECKS:
        config = hidden_twin(key)
        result.append(Case(f"hidden/pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    return result


def agent_cases(a4_dirs: dict[str, Path]) -> list[Case]:
    """The cases with more than two agents, after the 2-agent ones."""
    result = []
    pairs = ([(trace, config, None) for trace, config in TEST_TRACES + REGION_TEST_TRACES] +
             [(trace, config, expected) for (trace, config), expected in DUAL_TEST_TRACES.items()] +
             [(trace, config, expected) for (trace, config), expected in EXCLUSIVE_TEST_TRACES.items()])
    for trace, config, expected in pairs:
        for seed in TWIN_SEEDS:
            result.append(Case(f"agents4/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, twin(config, 4), f"workloads/tests/{trace}.trace",
                               expected=expected))
    for (trace, config), expected in A4_TEST_TRACES.items():
        for seed in SEEDS:
            result.append(Case(f"agents4/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected))
    for preset, preset_configs in A4_PRESET_RUNS.items():
        directory = a4_dirs[preset]
        for config in preset_configs:
            for seed in SEEDS:
                result.append(Case(f"agents4/preset/{preset}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "synthetic", seed, config, str(directory / "trace"),
                                   str(directory / "manifest.json")))
    for agents in (3, 16):
        for seed in TWIN_SEEDS:
            result.append(Case(f"agents{agents}/directed/producer-consumer-v1/default/seed{seed}",
                               "line_trace", "directed", seed, twin("configs/default.yml", agents),
                               "workloads/tests/producer-consumer-v1.trace"))
    result.append(Case("agents16/pkg_check/agents16", "pkg_check", "flow",
                       config="tb/sim/pkg_check/agents16.yml"))
    return result


def sets_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path]) -> list[Case]:
    """The set-associative cases, after the agent-count ones."""
    result = []
    for (trace, config), expected in (SETS_TEST_TRACES | SETS_A4_TEST_TRACES).items():
        for seed in SEEDS:
            result.append(Case(f"sets/directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected))
    runs = ([(preset, preset_dirs[preset], SETS_CONFIGS) for preset in SETS_PRESETS] +
            [(preset, a4_dirs[preset], SETS_A4_CONFIGS) for preset in SETS_A4_PRESETS])
    for preset, directory, configs in runs:
        for config in configs:
            for seed in SEEDS:
                result.append(Case(f"sets/preset/{preset}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "synthetic", seed, config, str(directory / "trace"),
                                   str(directory / "manifest.json")))
    for config in REGION_EVICT_CONFIGS:
        for seed in TWIN_SEEDS:
            result.append(Case(f"sets/preset/random-tiny/{Path(config).stem}/seed{seed}", "line_trace",
                               "synthetic", seed, config, str(a4_dirs["random-tiny"] / "trace"),
                               str(a4_dirs["random-tiny"] / "manifest.json")))
    for config in DEEP_CONFIGS:
        for seed in TWIN_SEEDS:
            result.append(Case(f"sets/preset/random-tiny/{Path(config).stem}/seed{seed}", "line_trace",
                               "synthetic", seed, config, str(a4_dirs["random-tiny"] / "trace"),
                               str(a4_dirs["random-tiny"] / "manifest.json")))
    result.append(Case("sets/pkg_check/sets", "pkg_check", "flow", config="tb/sim/pkg_check/sets.yml"))
    return result


def cases(preset_dirs: dict[str, Path]) -> list[Case]:
    result = [Case("smoke", "smoke", "flow")]
    for config in ("configs/default.yml", "configs/workloads/workloads-small.yml",
                   "tb/sim/pkg_check/wide.yml"):
        result.append(Case(f"pkg_check/{Path(config).stem}", "pkg_check", "flow", config=config))
    result.append(Case("dpi_check", "dpi_check", "flow"))
    for trace, config in TEST_TRACES:
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/seed{seed}", "line_trace", "directed", seed, config,
                               f"workloads/tests/{trace}.trace",
                               traffic=TRAFFIC_TEST_TRACES.get((trace, config))))
    for trace, config in REGION_TEST_TRACES:
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               traffic=TRAFFIC_TEST_TRACES.get((trace, config))))
    for (trace, config), expected in DUAL_TEST_TRACES.items():
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected, traffic=TRAFFIC_TEST_TRACES.get((trace, config))))
    for (trace, config), expected in EXCLUSIVE_TEST_TRACES.items():
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected))
    for (trace, config), expected in MISS_CAUSE_TEST_TRACES.items():
        for seed in SEEDS:
            result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                               "directed", seed, config, f"workloads/tests/{trace}.trace",
                               expected=expected))
    for trace in EXCLUSIVE_REPLAY_TRACES:
        for config in EXCLUSIVE_CONFIGS:
            for seed in EXCLUSIVE_REPLAY_SEEDS:
                result.append(Case(f"directed/{trace}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "directed", seed, config, f"workloads/tests/{trace}.trace"))
    for preset, preset_configs in PRESET_RUNS.items():
        directory = preset_dirs[preset]
        # The random stress test runs only on the small-capacity configs.
        if preset != "random-tiny":
            preset_configs = preset_configs + EXCLUSIVE_CONFIGS
        for config in preset_configs:
            seeds = EXCLUSIVE_REPLAY_SEEDS if config in EXCLUSIVE_CONFIGS else SEEDS
            for seed in seeds:
                result.append(Case(f"preset/{preset}/{Path(config).stem}/seed{seed}", "line_trace",
                                   "synthetic", seed, config, str(directory / "trace"),
                                   str(directory / "manifest.json")))
    return result


def first_error(log: str) -> str:
    lines = log.splitlines()
    for i, line in enumerate(lines):
        if line.startswith("Fatal") or re.match(r"Error-\[", line):
            return " ".join(l.strip() for l in lines[i:i + 2])
    for line in reversed(lines):
        if "FAIL" in line or "rror" in line:
            return line.strip()
    return "no PASS token"


def model_linked(test: str) -> bool:
    return (ROOT / "tb" / "sim" / test / "uses-model").exists()


def build_dir(case: Case) -> Path:
    """The case's simv directory, as tb/sim/vcs.mk names it with SIM_DEBUG=0."""
    root = SRAM_BUILD_ROOT if case.tables == "sram" else BUILD_ROOT
    if not model_linked(case.test):
        return root / case.test
    config = ROOT / (case.config or SIM_DEFAULT_CONFIG)
    return root / case.test / f"{config.stem}-{hashlib.sha256(config.read_bytes()).hexdigest()[:8]}"


def build_command(case: Case) -> list[str]:
    command = ["make", "--no-print-directory", "sim-build", f"TEST={case.test}", "SIM_DEBUG=0"]
    if case.tables == "sram":
        command.append("SIM_TABLES=sram")
    if model_linked(case.test):
        command.append(f"SIM_CONFIG={case.config or SIM_DEFAULT_CONFIG}")
    return command


def config_fields(config: Path) -> dict[str, str]:
    """A flat-subset YAML configuration's fields, as text."""
    return dict(re.findall(r"^(\w+): *(\S+)", config.read_text(), re.MULTILINE))


def sram_rejection(fields: dict) -> str | None:
    """The SRAM_REJECTIONS option that stops a configuration at g_sram_check, or
    None if the SRAM build takes it. The flags are dgc_pkg's (SRAM_CHECK_FLAGS):
    an option counts only where the package turns it on."""
    mode = fields["mode"]
    sectored = mode == "region" and fields["region_entry"] == "sectored"
    owner_bypass = mode == "dual" and int(fields["owner_bypass_entries"]) != 0
    region_buffer = mode == "region" and not sectored and int(fields["owner_bypass_entries"]) != 0
    filters = owner_bypass and (fields["bypass_resync"] == "held_mask" or int(fields["split_filter_bits"]) != 0)
    non_inclusive = mode != "region" and int(fields["hidden_filter_buckets"]) != 0
    if sectored:
        return "sectored"
    if filters:
        return "filters"
    if owner_bypass or region_buffer:
        return "owner bypass or region buffer"
    return "non-inclusive" if non_inclusive else None


def sram_kind(fields: dict) -> str:
    """The SRAM_KINDS entry of a configuration the SRAM build takes."""
    if fields["mode"] != "dual":
        return fields["mode"]
    layout = "pool" if int(fields["dual_pool_entries"]) != 0 else "dual"
    return layout + (" + merge" if fields["dual_merge"] == "lazy" else "")


def sram_cases(selected: list[Case]) -> tuple[list[Case], dict[str, int], int]:
    """An SRAM run's cases: each selected case whose configuration the SRAM build
    takes, renamed sram/<name>, then for each rejected option one build of the
    first case that has it, which must stop at g_sram_check, then each selected
    SRAM_STALL_CASES case again with the write stall, as sram/stall/<name>. Also
    returns the cases not run per rejected option, and the flow checks, which
    run once, in the flip-flop build."""
    run, builds, stalled = [], [], []
    rejected = dict.fromkeys(SRAM_REJECTIONS, 0)
    flow = 0
    for case in selected:
        if case.kind == "flow":
            flow += 1
            continue
        option = sram_rejection(config_fields(ROOT / (case.config or SIM_DEFAULT_CONFIG)))
        case.tables = "sram"
        if option is None:
            if case.name in SRAM_STALL_CASES:
                stalled.append(replace(case, name=f"sram/stall/{case.name}", result={},
                                       write_stall=SRAM_WRITE_STALL_PERCENT))
            case.name = f"sram/{case.name}"
            run.append(case)
            continue
        if rejected[option] == 0:
            builds.append(Case(f"sram/rejected/{option.replace(' ', '-')}/{case.name}", case.test, "rejected",
                               case.seed, case.config, case.trace, tables="sram"))
        rejected[option] += 1
    return run + stalled + builds, rejected, flow


def sram_report(cases: list[Case], rejected: dict[str, int], flow: int, total: int, out: Path,
                complete: bool) -> tuple[dict, bool]:
    """An SRAM run's counts per kind, apart for the stalled runs, and whether it
    meets its bar: every case run passed, each rejected option's build stopped
    at g_sram_check, and in a complete run every SRAM_KINDS kind ran, every
    SRAM_COVERAGE count is above 0 in its kind, and every SRAM_STALL_CASES case
    ran stalled with a lookup that waited."""
    kinds = {stall: dict.fromkeys(SRAM_KINDS, 0) for stall in (False, True)}
    counts = {stall: {kind: dict.fromkeys(SRAM_COUNTS, 0) for kind in SRAM_KINDS} for stall in (False, True)}
    no_wait = []
    run = [case for case in cases if case.kind != "rejected"]
    for case in run:
        kind = sram_kind(config_fields(ROOT / case.config))
        stall = case.write_stall != 0
        kinds[stall][kind] += 1
        log = out / case.name / "sim.log"
        match = SRAM_COUNTS_LINE.search(log.read_text(errors="replace")) if log.exists() else None
        case_counts = dict(zip(SRAM_COUNTS, map(int, match.groups()))) if match else {}
        for name, value in case_counts.items():
            counts[stall][kind][name] += value
        if stall and not case_counts.get("lookups that waited"):
            no_wait.append(case.name)
    passed = all(case.result["_status"] == "PASS" for case in run)
    stopped = {case.name: case.result["_status"] == "PASS" for case in cases if case.kind == "rejected"}
    not_run = sum(rejected.values())
    stalled = sum(kinds[True].values())
    text = [f"SRAM build: {len(run) - stalled} of {total} make rtl-test cases run, and {stalled} again with "
            f"+sram_write_stall={SRAM_WRITE_STALL_PERCENT}, {'all PASS' if passed else 'not all PASS'}; "
            f"{not_run} not run, rejected by the parameter check ("
            + ", ".join(f"{option} {count}" for option, count in rejected.items()) + f"); {flow} flow checks "
            "(smoke, pkg_check, dpi_check) run once, in the flip-flop build"]
    for stall, label in ((False, ""), (True, ", stalled")):
        text.append(f"SRAM build: runs per kind{label}: "
                    + ", ".join(f"{kind} {count}" for kind, count in kinds[stall].items()))
        text += [f"SRAM build: counts, {kind}{label}: " + ", ".join(f"{name} {count}" for name, count in
                                                                   counts[stall][kind].items())
                 for kind in SRAM_KINDS]
    text.append("SRAM build: g_sram_check stopped " + ", ".join(
        f"{name} ({'yes' if ok else 'NO'})" for name, ok in stopped.items()))
    short = [kind for kind in SRAM_KINDS if kinds[False][kind] == 0]
    short += [f"{name} ({kind})" for kind, names in SRAM_COVERAGE.items() for name in names
              if counts[False][kind][name] == 0]
    if stalled != len(SRAM_STALL_CASES):
        short.append(f"stalled runs ({stalled} of {len(SRAM_STALL_CASES)})")
    short += [f"lookups that waited ({name})" for name in no_wait]
    if complete and short:
        text.append("SRAM build: none ran or counted: " + ", ".join(short))
    ok = passed and all(stopped.values()) and not (complete and short)
    return {"text": text, "run": len(run) - stalled, "of": total, "stalled": stalled, "not_run": rejected,
            "flow_checks": flow, "kinds": kinds[False], "stalled_kinds": kinds[True], "counts": counts[False],
            "stalled_counts": counts[True], "rejected_builds_stopped": stopped}, ok


def simv_command(case: Case) -> list[str]:
    """What make sim WAVES=0 runs, in the case's own directory."""
    command = [str(build_dir(case) / "simv"), f"+ntb_random_seed={case.seed}"]
    if case.write_stall:
        command.append(f"+sram_write_stall={case.write_stall}")
    if model_linked(case.test):
        command += [f"+config={ROOT / (case.config or SIM_DEFAULT_CONFIG)}",
                    f"+trace={ROOT / (case.trace or SIM_DEFAULT_TRACE)}"]
    return command + ["-l", "sim.log"]


def finish_case(case: Case, out: Path, returncode: int) -> bool:
    """Judge a finished simv run from the files it left in out."""
    if (out / "result.json").exists():
        case.result = json.loads((out / "result.json").read_text())
    sim_log = (out / "sim.log").read_text() if (out / "sim.log").exists() else ""
    passed = returncode == 0 and any(l.startswith("DGC_RESULT: PASS") for l in sim_log.splitlines())
    if passed and (case.expected or case.traffic):
        mismatch = counter_mismatch(case.result.get("counters", {}), case.expected, case.traffic)
        if mismatch:
            case.result["_status"] = "FAIL"
            case.result["_error"] = mismatch
            return False
    case.result["_status"] = "PASS" if passed else "FAIL"
    if not passed:
        case.result["_error"] = first_error(sim_log or (out / "make.log").read_text(errors="replace"))
        write_repro(case, out)
    return passed


# The pool's resource rules (AGENTS.md "Concurrent agents"): never more than
# MAX_JOBS cores, fewer jobs when other users load the machine or memory runs
# short, and no process left behind.
MAX_JOBS = 8
# Simulations at once. Phase 2 ran no faster above 2 jobs on the lab machine,
# while each simv holds a seat on the shared VCS license server. Elliot's to
# change: --case-jobs or RTL_TEST_CASE_JOBS.
CASE_JOBS = 2
NICE = 10
GIB = 1 << 30
# Peak RSS of one job's whole process tree, measured on the lab machine and
# doubled for margin: a VCS compile (vcs, cc1plus, ld) peaked at 0.28 GiB, the
# largest simulation (16 agents, 4348 records) at 0.12 GiB.
COMPILE_PEAK = GIB // 2
SIM_PEAK = GIB // 4
# A job whose license checkout failed is retried at most LICENSE_RETRIES times.
# Each failure that is not just one more of the jobs already running stops every
# launch for the next back-off, then one job at a time runs until a checkout
# succeeds. The third such failure in a row stops the run starting jobs.
LICENSE_RETRIES = 3
LICENSE_BACKOFF_SECONDS = (30, 60)
LICENSE_FAILURES_IN_A_ROW = len(LICENSE_BACKOFF_SECONDS) + 1
LICENSE_NOT_RUN = (f"not run: VCS license checkout failed {LICENSE_FAILURES_IN_A_ROW} times in a row, "
                   "so the run stopped starting jobs")
STOP_SECONDS = 5
# A pool that has started nothing for this long says why on stderr.
WAIT_NOTICE_SECONDS = 60
# A VCS or FlexNet license checkout failure, as opposed to a test failure.
LICENSE_FAILURE = re.compile(r"licen[cs]e.*\b(fail|unable|cannot|could not|not available|denied|exceeded|"
                             r"reached)|\b(fail(ed)?|unable|cannot|could not)\b.*licen[cs]e|"
                             r"flex(lm|net) licensing error", re.IGNORECASE)
# One regression or make sim at a time (tb/sim/vcs.mk takes the same two locks):
# per user on this machine, so two pools never add up to more than MAX_JOBS
# cores, and per checkout, which shares runs/ and build/ with other machines
# over NFS.
LOCKS = (Path(f"/tmp/dgc-rtl-test-{os.getuid()}.lock"), ROOT / "build" / ".rtl-test.lock")
LIBC = ctypes.CDLL(None, use_errno=True)
PR_SET_PDEATHSIG = 1
# Runs a command under a shell that, on SIGTERM, sends SIGTERM to the job's whole
# process group and waits for the command to exit (make removes a half-built
# simv). make on its own passes SIGTERM only to its recipe's shell, so VCS's
# compilers below it would outlive a killed pool.
GROUP_TERM = ["sh", "-c", "trap \"trap '' TERM; kill -TERM 0; wait; exit 143\" TERM; \"$@\" & wait $!", "sh"]


def parse_jobs(text: str) -> int:
    """-j's value: auto (MAX_JOBS, governed) or 1 to MAX_JOBS."""
    if text == "auto":
        return MAX_JOBS
    try:
        jobs = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError(f"takes auto or 1 to {MAX_JOBS}, not {text!r}") from None
    if jobs > MAX_JOBS:
        raise argparse.ArgumentTypeError(f"{jobs}: the pool never runs more than {MAX_JOBS} jobs")
    if jobs < 1:
        raise argparse.ArgumentTypeError(f"{jobs}: at least 1 job")
    return jobs


def parse_case_jobs(text: str) -> int:
    """--case-jobs's value: 1 to MAX_JOBS."""
    if text == "auto":
        raise argparse.ArgumentTypeError(f"takes 1 to {MAX_JOBS}, not 'auto'")
    return parse_jobs(text)


def parse_seeds(text: str) -> set[int]:
    try:
        return {int(seed) for seed in text.split(",")}
    except ValueError:
        raise argparse.ArgumentTypeError(f"takes seeds such as 1 or 1,2,3, not {text!r}") from None


def pinned_cpus(allowed: set[int]) -> set[int]:
    """The MAX_JOBS highest-numbered CPUs of allowed. On the lab machine (i9-14900)
    those are E-cores, one thread per core, which the scheduler gives other
    users' work last."""
    return set(sorted(allowed)[-MAX_JOBS:])


def pin_process() -> set[int] | None:
    """The hard CPU ceiling: pin this process to at most MAX_JOBS CPUs and make its
    niceness at least NICE. Children inherit both, so the whole process tree runs
    on these CPUs whatever it spawns. Returns the CPUs, or None if the pinning
    did not apply."""
    cpus = pinned_cpus(os.sched_getaffinity(0))
    os.sched_setaffinity(0, cpus)
    if os.sched_getaffinity(0) != cpus or len(cpus) > MAX_JOBS:
        return None
    os.nice(max(0, NICE - os.nice(0)))
    return cpus


class LockHeld(Exception):
    """Another regression or make sim holds this lock file."""


def take_locks(paths) -> list:
    """Hold every lock in paths without waiting; return the open lock files.

    Children get the files (Pool's keep_fds). A flock belongs to the open file,
    so it then lasts while any descendant lives, even if this process is killed.
    The NFS client passes the checkout's lock to the server as a whole-file lock
    (mounted with local_lock=none), so other machines see it too.
    """
    held = []
    for path in paths:
        path.parent.mkdir(parents=True, exist_ok=True)
        lock = open(path, "a")
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            lock.close()
            for other in held:
                other.close()
            raise LockHeld(path) from None
        held.append(lock)
    return held


def parse_loadavg(text: str) -> float:
    """The 1-minute load average from /proc/loadavg."""
    return float(text.split()[0])


def parse_meminfo(text: str) -> tuple[int, int]:
    """MemAvailable and MemTotal, in bytes, from /proc/meminfo."""
    fields = dict(line.split(":", 1) for line in text.splitlines() if ":" in line)
    return int(fields["MemAvailable"].split()[0]) * 1024, int(fields["MemTotal"].split()[0]) * 1024


def memory_reserve(mem_total: int) -> int:
    """MemAvailable that must remain after a new job's peak."""
    return max(8 * GIB, mem_total * 15 // 100)


def memory_floor(mem_total: int) -> int:
    """Below this MemAvailable nothing starts, not even a lone job."""
    return max(4 * GIB, mem_total * 8 // 100)


def load_limit(max_jobs: int, cpu_count: int, load1: float) -> int:
    """How many jobs the machine's load leaves room for, 1 to max_jobs.

    load1 includes our own jobs. Subtracting one per job would hide other users'
    load: our jobs mostly wait (8 of them added about 2 to the load while
    running cases, 4 to 7 while compiling). Counting all of it errs toward
    backing off, and on its own the pool (at most 8) never throttles itself on
    a machine of 32 CPUs. A quarter of the CPUs stays free for other users.
    """
    return min(max_jobs, max(1, int(cpu_count - load1 - cpu_count // 4)))


def wait_reason(max_jobs: int, running_peaks: list[int], job_peak: int, load1: float, cpu_count: int,
                mem_available: int, mem_total: int) -> str:
    """Why the next job must wait, or '' if it may start now.

    running_peaks are the estimated peaks of our running jobs. MemAvailable
    already counts their current use; subtracting their peaks as well leaves
    room for jobs that have not reached theirs yet. Above the memory floor one
    job may always run, so the pool never stops short of one at a time.
    Readings that are not finite and non-negative count as a busy machine.
    """
    if not all(math.isfinite(value) and value >= 0 for value in (load1, mem_available, mem_total)) \
            or not mem_total:
        return "machine readings not valid"
    running = len(running_peaks)
    if mem_available < memory_floor(mem_total):
        return "memory floor"
    if running >= max_jobs:
        return "pool full"
    limit = load_limit(max_jobs, cpu_count, load1)
    if running >= limit:
        return f"load limit {limit}"
    if running and mem_available - sum(running_peaks) - job_peak < memory_reserve(mem_total):
        return "memory reserve"
    return ""


@dataclass
class Job:
    name: str
    command: list[str]
    cwd: Path
    log: Path  # the command's stdout and stderr, after header
    peak: int  # estimated peak RSS
    header: str = ""
    remove: tuple[Path, ...] = ()  # files removed before each attempt
    # Sent to the job if this process dies first: SIGKILL for simv, which has no
    # children; SIGTERM for a build under GROUP_TERM, which passes it on.
    parent_death_signal: int = signal.SIGKILL
    attempts: int = 0
    started: float = 0.0
    proc: subprocess.Popen | None = None


class Stopped(Exception):
    """SIGTERM or SIGHUP arrived."""


def stop_on_signal(signum, frame):
    raise Stopped(signum)


def catch_signals(handler, signums=(signal.SIGINT, signal.SIGTERM, signal.SIGHUP)) -> dict:
    """Install handler for each of signums, except SIGHUP if it was ignored (as
    under nohup): return the replaced handlers."""
    return {signum: signal.signal(signum, handler) for signum in signums
            if signum != signal.SIGHUP or signal.getsignal(signum) != signal.SIG_IGN}


def die_with_parent(parent: int, signum: int):
    """A preexec_fn: the child gets signum when parent, its creator, dies. If
    parent died before the prctl, the child exits at once."""
    def preexec():
        if LIBC.prctl(PR_SET_PDEATHSIG, int(signum)) != 0:
            raise OSError(ctypes.get_errno(), "prctl(PR_SET_PDEATHSIG)")
        if os.getppid() != parent:
            os._exit(1)
    return preexec


def read_machine() -> tuple[float, int, int]:
    """The 1-minute load average, MemAvailable and MemTotal now."""
    mem_available, mem_total = parse_meminfo(Path("/proc/meminfo").read_text())
    return parse_loadavg(Path("/proc/loadavg").read_text()), mem_available, mem_total


class Pool:
    """Runs jobs, each in its own process group, as many at once as the governor allows.

    max_jobs is the current cap; the caller sets it per phase. readings and
    cpu_count are parameters so tests can fake a busy machine. keep_fds go to
    every child (the lock files).
    """

    def __init__(self, max_jobs: int, run_log, readings=read_machine, cpu_count: int | None = None,
                 keep_fds=()):
        self.max_jobs = max_jobs
        self.run_log = run_log
        self.readings = readings
        self.cpu_count = cpu_count or os.cpu_count()
        self.keep_fds = tuple(keep_fds)
        self.running: list[Job] = []
        self.throttle = ""
        self.waiting_since: float | None = None
        self.wait_shown = False
        self.not_before = 0.0  # no job starts before this: a license back-off
        self.backoff_started = -math.inf
        self.license_failures = 0  # counted license failures with no other finish between
        self.license_stopped = False  # LICENSE_FAILURES_IN_A_ROW reached: start nothing more

    def log(self, text: str) -> None:
        self.run_log.write(f"{time.strftime('%H:%M:%S')} {text}\n")
        self.run_log.flush()

    def run(self, jobs: list[Job], finished) -> None:
        """Run jobs in order; call finished(job) once each has ended for good. On
        any exception, Ctrl-C and SIGTERM included, stop every running job first.
        After a license stop, jobs not yet started stay unstarted (proc None) or
        unfinished.

        Signals only set a flag while jobs run, so one can't land between
        starting a job and recording it.
        """
        pending = list(jobs)
        caught = []
        saved = catch_signals(lambda signum, frame: caught.append(signum))
        try:
            while (pending and not self.license_stopped) or self.running:
                if caught:
                    raise KeyboardInterrupt if caught[0] == signal.SIGINT else Stopped(caught[0])
                for job in [job for job in self.running if job.proc.poll() is not None]:
                    self.running.remove(job)
                    if job.proc.returncode != 0 and license_failed(job.log.read_text(errors="replace")):
                        if self.license_retry(job):
                            pending.insert(0, job)
                            continue
                    else:
                        self.license_failures = 0
                    finished(job)
                self.launch(pending)
                time.sleep(0.05)
        except BaseException:
            self.stop()
            raise
        finally:
            for signum, handler in saved.items():
                signal.signal(signum, handler)

    def launch(self, pending: list[Job]) -> None:
        while pending and not self.license_stopped and len(self.running) < self.max_jobs:
            if time.monotonic() < self.not_before:
                reason, detail = "license back-off", ""
            elif self.license_failures and self.running:
                reason, detail = "one job at a time until a license checkout succeeds", ""
            else:
                try:
                    load1, mem_available, mem_total = self.readings()
                except (OSError, ValueError, LookupError) as error:
                    reason, detail = "machine readings not valid", f"{type(error).__name__}: {error}, "
                else:
                    reason = wait_reason(self.max_jobs, [job.peak for job in self.running], pending[0].peak,
                                         load1, self.cpu_count, mem_available, mem_total)
                    detail = f"load {load1:.2f}, MemAvailable {mem_available / GIB:.1f} GiB, "
            self.note_wait(reason, f"{detail}{len(self.running)} running")
            if reason:
                return
            self.start(pending.pop(0))

    def note_wait(self, reason: str, detail: str) -> None:
        """Log each change of throttle reason; say on stderr once if nothing has
        started for WAIT_NOTICE_SECONDS."""
        if reason != self.throttle:
            self.log(f"{'waiting: ' + reason if reason else 'not throttled'} ({detail})")
            self.throttle = reason
        now = time.monotonic()
        if not reason:
            self.waiting_since = None
        elif self.waiting_since is None:
            self.waiting_since, self.wait_shown = now, False
        elif not self.wait_shown and now - self.waiting_since > WAIT_NOTICE_SECONDS:
            print(f"rtl-test: no new job started for {WAIT_NOTICE_SECONDS} s: {reason} ({detail})",
                  file=sys.stderr, flush=True)
            self.wait_shown = True

    def start(self, job: Job) -> None:
        for path in job.remove:
            path.unlink(missing_ok=True)
        job.attempts += 1
        job.started = time.monotonic()
        with open(job.log, "w") as log:
            log.write(job.header)
            log.flush()
            job.proc = subprocess.Popen(job.command, cwd=job.cwd, stdin=subprocess.DEVNULL, stdout=log,
                                        stderr=subprocess.STDOUT, process_group=0, pass_fds=self.keep_fds,
                                        preexec_fn=die_with_parent(os.getpid(), job.parent_death_signal))
            self.running.append(job)

    def license_retry(self, job: Job) -> bool:
        """For a job whose license checkout failed: count the failure unless the
        job was already running at the last one, back off, and requeue the job.
        False if the job has had its retries."""
        if job.attempts > LICENSE_RETRIES:
            return False
        if job.started < self.backoff_started:
            self.log(f"license checkout failed: {job.name}, started before the last back-off; requeued")
            return True
        self.license_failures += 1
        if self.license_failures >= LICENSE_FAILURES_IN_A_ROW:
            self.license_stopped = True
            self.log(f"license checkout failed: {job.name}; {self.license_failures} failures in a row, "
                     "starting no more jobs")
            return True
        delay = LICENSE_BACKOFF_SECONDS[self.license_failures - 1]
        self.backoff_started = time.monotonic()
        self.not_before = self.backoff_started + delay
        self.max_jobs = max(1, self.max_jobs - 1)
        self.log(f"license checkout failed: {job.name}; no job starts for {delay} s, then one at a time "
                 f"until a checkout succeeds, at most {self.max_jobs} jobs this phase")
        return True

    def stop(self) -> None:
        """Terminate every running job's process group, then kill what is left."""
        for job in self.running:
            with contextlib.suppress(ProcessLookupError):
                os.killpg(job.proc.pid, signal.SIGTERM)
        deadline = time.monotonic() + STOP_SECONDS
        for job in self.running:
            with contextlib.suppress(subprocess.TimeoutExpired):
                job.proc.wait(max(0.0, deadline - time.monotonic()))
        for job in self.running:
            with contextlib.suppress(ProcessLookupError):
                os.killpg(job.proc.pid, signal.SIGKILL)
            job.proc.wait()
        if self.running:
            self.log(f"stopped {len(self.running)} running jobs")
        self.running = []


def license_failed(log: str) -> bool:
    return any(LICENSE_FAILURE.search(line) for line in log.splitlines())


def flatten(counters: dict, prefix: str = "") -> dict[str, int]:
    """Result counters by dotted name, such as traffic_by_link.cache_to_directory.messages."""
    flat = {}
    for name, value in counters.items():
        if isinstance(value, dict):
            flat.update(flatten(value, f"{prefix}{name}."))
        else:
            flat[f"{prefix}{name}"] = value
    return flat


def counter_mismatch(counters: dict, expected: tuple[int, ...] | None, traffic: dict | None) -> str:
    """Describe the first result counter that differs from its hand value, or ''."""
    actual = flatten(counters)
    want = dict(zip(V3_COUNTERS, expected)) if expected else {}
    if expected and len(expected) != len(V3_COUNTERS):
        return f"hand values: expected {len(V3_COUNTERS)}, got {len(expected)}"
    if traffic is not None:
        # The README's Traffic section lists these four scalars as 0 too.
        want.update({name: 0 for name in actual if name.startswith("traffic_by_") or name in (
            "forwarded_lines", "permission_only_grants", "silent_evictions", "empty_probe_targets")})
        for path, counts in traffic.items():
            if isinstance(counts, int):  # a scalar, such as forwarded_lines
                want[path] = counts
            else:
                want.update({f"{path}.{kind}": count for kind, count in zip(TRAFFIC_COUNTS, counts)})
    for name, value in want.items():
        if name not in actual:
            return f"counter {name}: hand value {value}, missing from the RTL result"
        if actual[name] != value:
            return f"counter {name}: hand value {value}, RTL run {actual[name]}"
    return ""


def write_repro(case: Case, out: Path) -> None:
    """For a failure at a named seq, save the trace prefix through that record.

    Records run one at a time and the memory timing comes from the seed, so
    the prefix with the same seed and config replays the same cycles up to
    the failure. This keeps all earlier records; it does not minimize the trace.
    """
    match = re.search(r"\bseq (\d+)\b", case.result.get("_error", ""))
    if not case.trace or not match:
        return
    last = int(match.group(1))
    kept = []
    for line in (ROOT / case.trace).read_text().splitlines():
        fields = line.split()
        if fields and fields[0].isdigit() and int(fields[0]) > last:
            break
        kept.append(line)
    repro = out / "repro.trace"
    repro.write_text("\n".join(kept) + "\n")
    case.result["_repro"] = (f"make sim TEST={case.test} SEED={case.seed} SIM_CONFIG={case.config} "
                             f"SIM_TRACE={repro.relative_to(ROOT) if ROOT in repro.parents else repro}"
                             + (" SIM_TABLES=sram" if case.tables == "sram" else "")
                             + (f" SIM_ARGS=+sram_write_stall={case.write_stall}" if case.write_stall else ""))


def all_cases(preset_dirs: dict[str, Path], a4_dirs: dict[str, Path],
              wide_dirs: dict[int, Path]) -> list[Case]:
    """Every case of the full regression, in run order."""
    return (cases(preset_dirs) + agent_cases(a4_dirs) + sets_cases(preset_dirs, a4_dirs) +
            option_cases(preset_dirs, a4_dirs, wide_dirs) + sectored_cases(preset_dirs, a4_dirs) +
            pool_cases(preset_dirs, a4_dirs, wide_dirs) + silent_cases(preset_dirs, a4_dirs) +
            merge_cases(preset_dirs, a4_dirs) + bypass_cases(preset_dirs, a4_dirs) +
            buffer_cases(preset_dirs, a4_dirs) + filter_cases(preset_dirs, a4_dirs) +
            hidden_cases(preset_dirs, a4_dirs))


def config_mode(case: Case) -> str | None:
    """The mode of the config simv reads, or None for a test without one."""
    if not model_linked(case.test):
        return None
    text = (ROOT / (case.config or SIM_DEFAULT_CONFIG)).read_text()
    match = re.search(r"^mode: (\w+)$", text, re.MULTILINE)
    return match.group(1) if match else None


def two_agent_twin(case: Case) -> bool:
    """A 4-agent twin of a 2-agent pair, which repeats the pair's hand values."""
    return case.name.startswith("agents4/") and (ROOT / case.config).parent == TWIN_ROOT


def in_core(case: Case) -> bool:
    """The core tier (see TIERS)."""
    if case.kind == "flow":
        return True
    if case.expected is None and case.traffic is None:
        return case.name in CORE_EXTRA
    if two_agent_twin(case):
        return False
    return case.seed == 1 or case.name in CORE_SEED2


def select(all_of: list[Case], tier: str = "full", mode: str | None = None, seeds: set[int] | None = None,
           text: str = "") -> list[Case]:
    """The cases of tier that match every other selector, in run order."""
    def in_tier(case):
        if tier == "smoke":
            return case.name in SMOKE_CASES
        return tier == "full" or in_core(case)
    return [case for case in all_of if in_tier(case) and (not mode or config_mode(case) == mode)
            and (not seeds or case.seed in seeds) and text in case.name]


def output_dir(complete: bool, out: Path | None, tables: str = "flops") -> Path:
    """Where a run writes: runs/rtl-test/ (runs/rtl-test-sram/ with SRAM tables)
    only for a complete run."""
    home, subset = (SRAM_OUT, SRAM_SUBSET_OUT) if tables == "sram" else (OUT, SUBSET_OUT)
    if out is None:
        return home if complete else subset
    out = out.resolve()
    if out in home.parents:
        raise ValueError(f"--out {out} would hold {home}")
    if out == home and not complete or home in out.parents:
        raise ValueError(f"only a complete run writes {home}; give a subset run another --out")
    return out


def check_replaceable(out: Path, home: Path | None = None) -> None:
    """Refuse to clear a directory rtl-test did not write, or a complete run
    anywhere but home: runs/rtl-test/ (the default), or runs/rtl-test-sram/ for
    an SRAM run (not a saved copy)."""
    home = home or OUT
    if not out.exists():
        return
    if not out.is_dir():
        raise ValueError(f"{out} is not a directory")
    if not any(out.iterdir()):
        return
    summary = out / "summary.json"
    try:
        complete = json.loads(summary.read_text()).get("complete") if summary.exists() else None
    except (ValueError, AttributeError):
        complete = None
    if complete is True and out != home:
        raise ValueError(f"{out} holds a complete run; only {home} is replaced by one. Not clearing it")
    if (out / MARKER).exists():
        return
    # The two default directories, as written before the marker existed.
    if out in (OUT, SUBSET_OUT) and (summary.exists() or (out / "run.log").exists()):
        return
    raise ValueError(f"{out} is not empty and has no {MARKER} from an earlier rtl-test; not clearing it")


def case_line(case: Case, out: Path) -> str:
    rtl = case.result.get("rtl", {})
    detail = (f"{case.result.get('completed_records', '?')} records, seed {rtl.get('simulation_seed')}"
              if rtl else "")
    line = f"{case.result['_status']}  {case.name}" + (f"  ({detail})" if detail else "")
    if case.result["_status"] != "PASS":
        line += f"\n      {case.result['_error']}\n      logs: {out / case.name}"
        if "_repro" in case.result:
            line += f"\n      repro: {case.result['_repro']}"
    return line


def run_cases(selected: list[Case], out: Path, max_jobs: int, case_jobs: int, run_log, keep_fds=()) -> int:
    """Build every simv the cases need, with up to max_jobs at once, then run the
    cases, with up to case_jobs; return the count of cases that did not pass."""
    pool = Pool(max_jobs, run_log, keep_fds=keep_fds)
    builds = {}  # simv directory -> the first case that needs it
    for case in selected:
        builds.setdefault(build_dir(case), case)
    build_jobs = {}
    for directory, case in builds.items():
        directory.mkdir(parents=True, exist_ok=True)
        build_jobs[directory] = Job(str(directory.relative_to(ROOT)), GROUP_TERM + build_command(case), ROOT,
                                    directory / "rtl-test-build.log", COMPILE_PEAK,
                                    parent_death_signal=signal.SIGTERM)
    start = time.monotonic()
    pool.log(f"phase 1: {len(build_jobs)} simv builds")
    finished_builds = set()
    # Every model-linked build first brings build/model/ (dgc_cfg_sv) up to date.
    # One such build alone first means parallel makes never build it at once, and
    # if it fails, every model-linked build would fail the same way.
    first = next((directory for directory, case in builds.items()
                  if model_linked(case.test) and case.kind != "rejected"), None)
    pool.run([build_jobs[first]] if first else [], lambda job: finished_builds.add(job.name))
    skipped = {}  # build directory -> why it was not built
    if first and build_jobs[first].name in finished_builds and not (
            build_jobs[first].proc.returncode == 0 and (first / "simv").exists()):
        reason = f"not built: the first model-linked build, {build_jobs[first].name}, failed:\n"
        skipped = {directory: reason + build_jobs[first].log.read_text(errors="replace")
                   for directory, case in builds.items() if model_linked(case.test) and directory != first}
    pool.run([job for directory, job in build_jobs.items() if directory != first and directory not in skipped],
             lambda job: finished_builds.add(job.name))
    built = {directory: job.name in finished_builds and job.proc.returncode == 0 and (directory / "simv").exists()
             for directory, job in build_jobs.items()}
    build_log = {directory: skipped.get(directory) or (job.log.read_text(errors="replace") if job.proc else "")
                 for directory, job in build_jobs.items()}
    print(f"rtl-test: {sum(built.values())} of {len(built)} simv builds ready in "
          f"{time.monotonic() - start:.0f} s", flush=True)
    pool.log(f"phase 1 done in {time.monotonic() - start:.1f} s; {len(built) - sum(built.values())} not built")

    start = time.monotonic()
    pool.max_jobs = case_jobs
    pool.log(f"phase 2: {len(selected)} cases, at most {case_jobs} at once")
    done = [False] * len(selected)
    index = {case.name: i for i, case in enumerate(selected)}
    shown = 0

    def show_ready():
        nonlocal shown
        while shown < len(selected) and done[shown]:
            print(case_line(selected[shown], out), flush=True)
            shown += 1

    def finished(job):
        i = index[job.name]
        case_out = out / selected[i].name
        (case_out / "ucli.key").unlink(missing_ok=True)
        passed = finish_case(selected[i], case_out, job.proc.returncode)
        if (not passed and job.attempts > LICENSE_RETRIES
                and license_failed(job.log.read_text(errors="replace"))):
            selected[i].result["_error"] = f"VCS license checkout failed {job.attempts} times"
        done[i] = True
        show_ready()

    jobs = []
    first_use = set()
    for i, case in enumerate(selected):
        directory = build_dir(case)
        case_out = out / case.name
        case_out.mkdir(parents=True)
        # The first case that uses a build shows its compile output, as with make sim.
        header = ""
        if directory not in first_use and "Nothing to be done" not in build_log[directory]:
            header = build_log[directory]
        first_use.add(directory)
        if case.kind == "rejected":
            if directory not in skipped and build_jobs[directory].name not in finished_builds:
                continue  # never built: the license stop below reports it
            # It passes only by stopping at g_sram_check.
            (case_out / "make.log").write_text(build_log[directory])
            stopped = not built[directory] and SRAM_CHECK_MESSAGE in build_log[directory]
            case.result = {"_status": "PASS" if stopped else "FAIL"}
            if not stopped:
                case.result["_error"] = "the SRAM build did not stop at g_sram_check"
            done[i] = True
            continue
        if not built[directory]:
            if directory not in skipped and build_jobs[directory].name not in finished_builds:
                continue  # never built: the license stop below reports it
            (case_out / "make.log").write_text(build_log[directory])
            error = first_error(build_log[directory])
            if license_failed(build_log[directory]):
                error = f"VCS license checkout failed {build_jobs[directory].attempts} times"
            case.result = {"_status": "FAIL", "_error": f"simv build failed: {error}"}
            done[i] = True
            continue
        command = simv_command(case)
        jobs.append(Job(case.name, command, case_out, case_out / "make.log", SIM_PEAK,
                        header=header + f"cd {case_out} && {' '.join(command)}\n",
                        remove=(case_out / "sim.log", case_out / "result.json")))
    show_ready()
    pool.run(jobs, finished)
    for i, case in enumerate(selected):
        if not done[i]:
            case.result = {"_status": "NOT RUN", "_error": LICENSE_NOT_RUN}
            done[i] = True
    show_ready()
    if pool.license_stopped:
        print(f"rtl-test: {LICENSE_NOT_RUN}", file=sys.stderr, flush=True)
    failures = sum(case.result["_status"] != "PASS" for case in selected)
    pool.log(f"phase 2 done in {time.monotonic() - start:.1f} s; {failures} did not pass")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--filter", default="", help="run only cases whose name contains this text")
    parser.add_argument("--tier", choices=TIERS, default="full", help="smoke, core or full (default)")
    parser.add_argument("--mode", choices=("line", "region", "dual"),
                        help="only cases whose config has this mode")
    parser.add_argument("--seeds", type=parse_seeds,
                        help="only these memory-timing seeds, such as 1 or 1,2,3")
    parser.add_argument("-j", "--jobs", type=parse_jobs, default="auto",
                        help=f"most jobs at once, auto (default, {MAX_JOBS}) or 1 to {MAX_JOBS}")
    parser.add_argument("--case-jobs", type=parse_case_jobs, default=CASE_JOBS,
                        help=f"most simulations at once, 1 to {MAX_JOBS} (default {CASE_JOBS}), at most -j")
    parser.add_argument("--out", type=Path, help=f"output directory (default {OUT.relative_to(ROOT)} for "
                        f"a complete run, else {SUBSET_OUT.relative_to(ROOT)}; with --tables sram "
                        f"{SRAM_OUT.relative_to(ROOT)} or {SRAM_SUBSET_OUT.relative_to(ROOT)})")
    parser.add_argument("--tables", choices=("flops", "sram"), default="flops",
                        help="the directory's tables: flops (default, the build of record) or sram, "
                        "which runs every case whose configuration the SRAM build takes")
    args = parser.parse_args()
    complete = args.tier == "full" and not (args.filter or args.mode or args.seeds)
    sram = args.tables == "sram"
    try:
        out = output_dir(complete, args.out, args.tables)
        check_replaceable(out, SRAM_OUT if sram else OUT)
    except (ValueError, OSError) as error:
        print(f"rtl-test: {error}", file=sys.stderr)
        return 2
    for name in ("VCS_HOME", "SNPSLMD_LICENSE_FILE"):
        if not os.environ.get(name):
            print(f"rtl-test: {name} is not set; run through make rtl-test", file=sys.stderr)
            return 2
    try:
        locks = take_locks(LOCKS)
    except LockHeld as held:
        print(f"rtl-test: {held.args[0]} is held: a regression or make sim is running, or a process left "
              "by one; not running", file=sys.stderr)
        return 2
    except OSError as error:
        print(f"rtl-test: cannot take a lock: {error}; not running", file=sys.stderr)
        return 2
    cpus = pin_process()
    if cpus is None:
        print(f"rtl-test: could not pin to {MAX_JOBS} CPUs; not running", file=sys.stderr)
        return 2
    # A caller's taskset may leave fewer CPUs than jobs.
    jobs = min(args.jobs, len(cpus))
    case_jobs = min(args.case_jobs, jobs)
    catch_signals(stop_on_signal, (signal.SIGTERM, signal.SIGHUP))

    try:
        trace_root = SRAM_TRACE_ROOT if sram else TRACE_ROOT if out == OUT else SUBSET_TRACE_ROOT
        preset_dirs, a4_dirs, wide_dirs = generate_presets(trace_root)
        selected = select(all_cases(preset_dirs, a4_dirs, wide_dirs), args.tier, args.mode, args.seeds,
                          args.filter)
        if not selected:
            print("rtl-test: no case matches the selection", file=sys.stderr)
            return 1
        total = len(selected)
        if sram:
            selected, rejected, flow = sram_cases(selected)
        shutil.rmtree(out, ignore_errors=True)
        out.mkdir(parents=True)
        (out / MARKER).write_text("Written by scripts/rtl_test.py, which clears this directory on its next run.\n")
        cpu_text = f"{min(cpus)}-{max(cpus)}" if len(cpus) == max(cpus) - min(cpus) + 1 else str(sorted(cpus))
        print(f"rtl-test: {len(selected)} cases, up to {jobs} jobs ({case_jobs} simulations) on CPUs {cpu_text} "
              f"at nice +{os.nice(0)}; log {out / 'run.log'}", flush=True)
        start = time.monotonic()
        try:
            mem_total = read_machine()[2]
            memory = (f"memory reserve {memory_reserve(mem_total) / GIB:.1f} GiB, "
                      f"floor {memory_floor(mem_total) / GIB:.1f} GiB")
        except (OSError, ValueError, LookupError) as error:
            memory = f"memory readings not valid ({error}); the pool waits until they are"
        with open(out / "run.log", "w") as run_log:
            run_log.write(f"rtl-test: {len(selected)} cases, {'complete' if complete else 'subset'}, "
                          f"-j {jobs}, --case-jobs {case_jobs}, CPUs {sorted(cpus)}, nice +{os.nice(0)}, "
                          f"{os.cpu_count()} CPUs online, {memory}\n")
            failures = run_cases(selected, out, jobs, case_jobs, run_log, [lock.fileno() for lock in locks])
            run_log.write(f"finished in {time.monotonic() - start:.1f} s\n")

        summary = {
            "schema_version": 1,
            "backend": "rtl",
            "note": "directed cases are hand-written traces; synthetic cases are generated workload presets",
            "complete": complete,
            "selection": {"tier": args.tier, "mode": args.mode,
                          "seeds": sorted(args.seeds) if args.seeds else None, "filter": args.filter},
            "cases": [{
                "name": c.name, "test": c.test, "kind": c.kind, "mode": c.result.get("mode"),
                "status": c.result["_status"],
                "seed_argument": c.seed, "config": c.config, "trace": c.trace, "trace_manifest": c.manifest,
                "simulation_seed": c.result.get("rtl", {}).get("simulation_seed"),
                "fairness_bound_cycles": c.result.get("rtl", {}).get("fairness_bound_cycles"),
                "watchdog_cycles": c.result.get("rtl", {}).get("watchdog_cycles"),
                "completed_records": c.result.get("completed_records"),
                "error": c.result.get("_error"),
                "repro": c.result.get("_repro"),
                "tables": c.tables,
                "write_stall_percent": c.write_stall,
            } for c in selected],
        }
        if sram:
            report, sram_ok = sram_report(selected, rejected, flow, total, out, complete)
            summary["tables"] = "sram"
            summary["sram"] = report
            with open(out / "run.log", "a") as run_log:
                run_log.write("".join(line + "\n" for line in report["text"]))
        (out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    except KeyboardInterrupt:
        print("rtl-test: interrupted; every job stopped", file=sys.stderr)
        return 130
    except Stopped as stop:
        print(f"rtl-test: stopped by signal {stop.args[0]}; every job stopped", file=sys.stderr)
        return 128 + stop.args[0]
    except Exception as error:
        print(f"rtl-test: stopped by an error, every job stopped: {type(error).__name__}: {error}",
              file=sys.stderr)
        return 1
    print(f"rtl-test: {len(selected) - failures} of {len(selected)} cases passed; "
          f"summary {out / 'summary.json'}")
    if not complete:
        print("rtl-test: a subset, not the full regression (complete: false)")
    if sram:
        for line in report["text"]:
            print(f"rtl-test: {line}")
        return 1 if failures or not sram_ok else 0
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
