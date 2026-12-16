#!/usr/bin/env python3
"""Compare line, region, dual, software and broadcast modes on synthetic and real traces (model only).

usage: compare_modes.py --experiment FILE.yml --binary RUNNER --build-info INFO.json
                        [--jobs N] [--work-root DIR] [--results-root DIR]
                        [--real-trace-root DIR]
       compare_modes.py --experiment FILE.yml --summarize-from RAW.csv [RAW.csv ...]
                        [--results-root DIR]

The experiment file (full YAML, read only here; see configs/experiments/) is
expanded into one flat run configuration per workload, seed, budget, read grant,
and directory mode, plus one software-mode run per workload and seed, which has
no directory and no active read grant, and one broadcast-mode run per workload,
seed and read grant, which has no directory either. Each (workload, seed) trace is generated
once and replayed in every configuration through scripts/run_model.py. Runs that
fail keep their failure.json under the work directory and stay out of every table.

The experiment's real_traces name real-program traces (workloads/real/README.md)
by their directory under --real-trace-root (default runs/real, where make
real-trace and make llama-trace write). They are never built here: a missing
trace, a manifest without synthetic: false, or one made for another line size,
agent count or memory size stops the experiment before any run. A real trace's
address stream is fixed, so it runs once per configuration, under its manifest's
write-value seed, not once per experiment seed.

Capacities follow docs/metrics.md (storage budgets): the budget B is the
tracking_bits of line mode with L = factor * (all agents' cached lines), rounded
down to whole sets. Region mode gets the largest whole number of sets within B.
Dual mode gets the largest whole number of sets for each table within B/2. A base
table whose ways equal its entries stays fully associative (one set, ways =
entries); any other table keeps its ways. Inactive capacity fields keep the base
value. A budget too small for one set of some table stops the experiment before
any run. The modes dual_bypass and dual_bypass_charged are dual mode with the
owner bypass tables the experiment names: g = 2 bits more per region entry, and
for the charged variant the agents' bypass tables come out of the budget too.
The modes dual_bypass_resync and dual_bypass_resync_charged are those two with
bypass_resync: held_mask, which needs g = 1 bit. The modes dual_bypass_split and
dual_bypass_resync_split, each with a _charged twin, add the recently-split
filter of the experiment's split_filter_bits and split_filter_period, whose bits
count in tracking_bits: the uncharged form exceeds the budget by them, and the
charged twin takes them out of it too. The experiment key bypass_filter_sizes
adds the modes dual_bypass_bloom<m> and dual_bypass_bloom<m>_charged for each m:
dual_bypass and dual_bypass_charged with the bypassed-line filter of m bits per
agent, whose A * m bits count the same way, and with the resync and the
recently-split filter off. The mode dual_pool_bypass_resync_charged is dual_pool
with those bypass tables and the resync: its slot has the g = 1 bit, and the pool
gets the most whole sets within the budget less the agents' bypass tables. Every
other mode runs with the probe filters off. The modes region_buffer and region_buffer_charged are coarse region mode with
region buffer tables of that size: region_buffer keeps them outside the budget,
and region_buffer_charged sizes its region table within the budget less them.
The mode region_sectored is region mode with sectored entries (region_entry:
sectored), sized like region mode with its larger entry; plain region is coarse.
The mode region_fill is coarse region mode with region_fill: region at region
mode's tables, and dual_fill is dual mode with it at dual's tables; every other
directory mode runs with region_fill: none.
The modes line_hidden and dual_hidden are line and dual mode with the non-inclusive
filter of the experiment's hidden_filter_buckets and hidden_filter_counter_bits, whose
F = buckets * bits count in tracking_bits: line_hidden gets the largest line table within
B - F, dual_hidden each table within (B - F) / 2. Every other mode runs with the filter
off, and line_hidden, like line, runs once with region_sizes. The modes dual_merge, dual_pool and dual_pool_merge are dual mode with lazy merge
on dual's tables, and with the shared pool, which takes the most whole sets of
the base line table's ways within all of B. The modes dual_pool_hash and
dual_pool_merge_hash are dual_pool and dual_pool_merge with dual_pool_index: hash
at the same pool; a budget at which that pool's set count is not a power of two
stops the experiment before any run. The modes dual_pool_merge_skew and
dual_pool_merge_skew_relocate are dual_pool_merge with dual_pool_index: skew or
skew_relocate at that pool, under the same rule, and need a tree_plru base
configuration, or the experiment stops before any run. The modes dual_region_probe, dual_pool_region_probe
and dual_pool_merge_region_probe are dual, dual_pool and dual_pool_merge with
region_victim_probe: region at the same tables; every other mode runs with per_line.
The modes dual_fewest_lines, dual_pool_fewest_lines and region_sectored_fewest_lines are
dual, dual_pool and region_sectored with region_victim_choice: fewest_lines at the same
tables; every other mode runs with replacement.
The modes line_ranges, region_ranges and dual_ranges are line, region and dual with
range_policy: trace at the same tables, replaying the experiment's traces, which the key
range_policies (software or uncached; they need one) has generate.py declare by buffer
role; every other mode runs the same traces with range_policy: none. They run only on
generated workloads with the handoffs software mode needs, and are rejected with
region_sizes, cxl_traffic, or a region that does not divide a preset's buffer_align.
The modes line_mixed, region_mixed and dual_mixed are line, region and dual at the same
tables with accel_coherence: uncached and the experiment key tracked_accel_agents K (the
first K accelerators keep tracked caches), and software_mixed is software mode with the
same two values; the key is required with them, valid for the base config, and rejected
without them. They run where the _uncached modes run.
The modes dual_role and dual_pool_role are dual and dual_pool with dual_region_owner:
accelerator (only accelerators own region entries) at the same tables; every other mode runs
with any. They need an accelerator in the base config and are rejected with cxl_traffic.
The modes switch_oracle and switch_profiled (decision 0025) need line, region and dual, the key
mode_switch_window N and timeseries_every N, and no warm-up. After the fixed runs, each runs line
mode's tables, region mode's E and dual's L and E for its dual windows (one set of ways, so the base
tables must be set associative), switching mode every N records under the oracle schedule of the
fixed runs' time series: its own for switch_oracle, and for switch_profiled the next seed's, or the
real trace the key profile_from names (no run without one, or when that source has the run's own
records). They are in no cell; summary.md gives them only in their Mode switching section.
The experiment key dual_line_shares
adds a mode dual_line<p> for each p: plain dual mode with the largest line table
within p% of B and the largest region table within the rest. The experiment key
region_sizes runs every mode with regions once per region size R at the same
budget, so their tables are resized at each R; line, software and broadcast modes
do not depend on R and run once, with a blank region_lines. The experiment key
warmup_records N leaves each trace's first N records out of every counter, and
timeseries_every N saves each run's timeseries.csv (docs/metrics.md, Warm-up and
Time series and event log).

Outputs: <work-root>/<name>/ holds traces, configurations, and every run's saved
inputs; <results-root>/<name>/ holds raw.csv (counters and run details per run),
summary.csv, deciders_by_cell.csv and deciders.csv (each mode against the best other
of line, region and dual mode, per cell and across workloads), summary.md,
run-details.json, and a copy of the experiment file. The summaries line results up
with prior work's (docs/metrics.md, comparison summaries), and their modeled cycles
come from latency_estimate.py's cost model on each raw.csv row.

--summarize-from rebuilds raw.csv, the summaries and summary.md in
<results-root>/<name>/ from saved raw.csv files, without running anything: the
files are concatenated, so an experiment split across result directories (say,
one seed for the workloads whose counters do not follow the seed and all seeds
for the rest) is summarized as one. A synthetic workload whose rows cover a
single seed of an experiment with several stands for every seed.
"""

import argparse
import concurrent.futures
import csv
import datetime
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import platform
import shlex
import shutil
import statistics
import subprocess
import sys
import time

import numpy
import yaml

import latency_estimate
from latency_estimate import flatten_counters, raw_value
import rtl_test

ROOT = Path(__file__).resolve().parents[1]
GENERATE = ROOT / "workloads/generators/generate.py"
PRESETS = ROOT / "workloads/generators/presets"
RUN_MODEL = ROOT / "scripts/run_model.py"

ADDRESS_BITS = 32
CONFIG_FIELDS = ("mode", "memory_bytes", "line_bytes", "region_lines", "agent_count", "cpu_agents",
                 "cpu_cache_lines", "accel_cache_lines", "cache_ways", "directory_line_entries",
                 "directory_line_ways", "directory_region_entries", "directory_region_ways",
                 "replacement", "read_grant", "dirty_transfer", "upgrade_grant", "clean_eviction",
                 "owner_bypass_entries", "owner_bypass_ways", "region_entry", "dual_merge",
                 "dual_pool_entries", "dual_pool_ways", "dual_pool_index", "dual_region_owner", "region_victim_probe",
                 "region_victim_choice", "region_fill",
                 "bypass_resync", "bypass_filter_bits", "split_filter_bits", "split_filter_period", "filter_hashes", "hidden_filter_buckets",
                 "hidden_filter_counter_bits", "accel_coherence", "tracked_accel_agents", "range_policy",
                 "mode_switch_window", "mode_schedule", "switch_dual_line_entries", "switch_dual_region_entries",
                 "seed")
EXPERIMENT_KEYS = {"base_config", "modes", "read_grants", "budgets", "full_check_every"}
# seeds is required only with workloads; a real-only experiment runs each trace once.
OPTIONAL_EXPERIMENT_KEYS = {"sufficient_threshold": 0.05, "owner_bypass_entries": 0, "owner_bypass_ways": 1,
                            "dual_line_shares": [], "workloads": [], "real_traces": [], "seeds": [],
                            "region_sizes": [], "warmup_records": 0, "timeseries_every": 0,
                            "split_filter_bits": 0, "split_filter_period": 1, "bypass_filter_sizes": [],
                            "hidden_filter_buckets": 0, "hidden_filter_counter_bits": 4,
                            "cxl_traffic": False, "cxl_home": "host", "range_policies": "none",
                            "tracked_accel_agents": 0, "mode_switch_window": 0, "profile_from": {}}
MODES = ("line", "region", "dual")  # the modes with a directory, so a storage budget
# Dual mode with the owner bypass (docs/metrics.md, Owner bypass storage), as the
# experiment's owner_bypass_entries and owner_bypass_ways. Both count g = 2 bits
# per region entry; each _charged variant also pays for the agents' bypass tables
# out of the budget. The probe filter modes (docs/metrics.md, Probe filter storage)
# are the same with the resync (bypass_resync: held_mask, g = 1), the
# recently-split filter (its bits charged in the _charged twins), or both. Their
# runs are dual-mode configurations.
RESYNC_MODES = ("dual_bypass_resync", "dual_bypass_resync_charged",
                "dual_bypass_resync_split", "dual_bypass_resync_split_charged")
SPLIT_MODES = ("dual_bypass_split", "dual_bypass_split_charged",
               "dual_bypass_resync_split", "dual_bypass_resync_split_charged")
BYPASS_MODES = ("dual_bypass", "dual_bypass_charged", "dual_bypass_resync", "dual_bypass_resync_charged",
                "dual_bypass_split", "dual_bypass_split_charged",
                "dual_bypass_resync_split", "dual_bypass_resync_split_charged")
# dual_bypass_bloom<m> and its _charged twin, one pair per m of the experiment's
# bypass_filter_sizes: dual_bypass with the bypassed-line filter alone (decision
# 0012, Compare modes), its A * m bits charged in the twin.
BLOOM = "dual_bypass_bloom"
# dual_pool with the owner bypass and the resync (docs/metrics.md, Probe filter storage): the
# slot carries the resync's one bypass-state bit, and the agents' bypass tables come out
# of the budget before the pool is sized.
POOL_BYPASS = "dual_pool_bypass_resync_charged"
# The probe filters' off values, for every mode but the probe filter modes.
PROBE_FILTERS_OFF = {"bypass_resync": "none", "bypass_filter_bits": 0, "split_filter_bits": 0,
                     "split_filter_period": 1, "filter_hashes": 2}
# Coarse region mode with the region buffer (docs/metrics.md, Region buffer storage), as
# the experiment's owner_bypass_entries and owner_bypass_ways. The directory is unchanged;
# the charged variant pays for the agents' tables out of the budget. Their runs are
# region-mode configurations.
REGION_BUFFER_MODES = ("region_buffer", "region_buffer_charged")
# The modes that take the experiment's table fields.
TABLE_MODES = BYPASS_MODES + REGION_BUFFER_MODES
# Region mode with sectored entries (docs/metrics.md, Sectored region storage); its runs
# are region-mode configurations.
SECTORED = "region_sectored"
# Coarse region mode with the region fill (docs/metrics.md, Region fill counters), at
# region mode's tables, since the fill adds no bits, and dual mode with it at dual's
# tables (decision 0020 row 14), a dual-mode configuration. Every other directory mode
# runs without it.
REGION_FILL = "region_fill"
DUAL_FILL = "dual_fill"
# Dual mode's MGD-style variant (docs/metrics.md, Dual variant storage): lazy merge on
# dual's two tables, and the shared pool, which gets the whole budget, without and with
# merge, and the same two pools with the hashed set index (decision 0015). The
# fixed-split control dual_line<p>, one mode per p of the experiment's
# dual_line_shares, is plain dual mode with p% of the budget for the line table. All
# their runs are dual-mode configurations.
# The region victim probe modes are dual, dual_pool and dual_pool_merge with
# region_victim_probe: region at the same tables, since the probe adds no bits
# (decision 0016).
REGION_PROBE_MODES = ("dual_region_probe", "dual_pool_region_probe", "dual_pool_merge_region_probe")
# The skewed pool modes (decision 0022 row 19): dual_pool_merge with each skewed
# dual_pool_index at the hashed pool's P. Like a hashed mode they need a power-of-two set
# count, and they need a tree_plru base, which the skewed pool reads as least-recent touch.
SKEW_MODES = {"dual_pool_merge_skew": "skew", "dual_pool_merge_skew_relocate": "skew_relocate"}
POOL_MODES = ("dual_pool", "dual_pool_merge", "dual_pool_hash", "dual_pool_merge_hash", "dual_pool_region_probe",
              "dual_pool_merge_region_probe", *SKEW_MODES)
HASH_MODES = ("dual_pool_hash", "dual_pool_merge_hash")
MERGE_MODES = ("dual_merge", "dual_pool_merge", "dual_pool_merge_hash", "dual_pool_merge_region_probe", *SKEW_MODES)
VARIANT_MODES = ("dual_merge",) + POOL_MODES + ("dual_region_probe",)
# The region victim choice modes (decision 0019 row 12): each base mode with
# region_victim_choice: fewest_lines at the base mode's tables, since the choice adds no
# bits. Every other mode runs with replacement.
FEWEST_LINES_MODES = {"dual_fewest_lines": "dual", "dual_pool_fewest_lines": "dual_pool",
                      "region_sectored_fewest_lines": SECTORED}
# Region entries for accelerators only (decision 0024 row 11): each base mode with
# dual_region_owner: accelerator at the base mode's tables, since the rule changes no bits.
# Every other mode runs with any.
ROLE_MODES = {"dual_role": "dual", "dual_pool_role": "dual_pool"}
# The label every role table carries (docs/metrics.md, Region owner role counters).
ROLE_LABEL = ("Model only; synthetic workloads. `dual_role` and `dual_pool_role` are `dual` and `dual_pool` with "
              "region entries owned by accelerators only, at the same tables and bits. Every CPU line takes a "
              "line entry, so a role row whose line table (or pool) has fewer entries than the CPUs' caches have "
              "lines cannot track the CPUs' caches when they are full; the capacity table lists those rows, and "
              "their directory evictions may come from that shortfall as well as from the rule. A line both roles "
              "use is still split into a line entry, as in `dual`. With one accelerator the role decides every "
              "region entry; with several, a region two accelerators use is still split.")
# Broadcast mode (decision 0018): no directory, so no budget; it runs once per workload,
# seed and read grant, with every directory option off.
BROADCAST = "broadcast"
# The modes whose runs are region, software or broadcast configurations, which the CXL
# traffic count does not support (docs/metrics.md, Modeled CXL.cache traffic).
NOT_LINE_OR_DUAL_MODES = ("region", SECTORED, "region_sectored_fewest_lines", REGION_FILL, "software",
                          BROADCAST) + REGION_BUFFER_MODES
LINE_SHARE = "dual_line"
VARIANT_OFF = {"dual_merge": "none", "dual_pool_entries": 0, "dual_pool_ways": 1, "dual_pool_index": "modulo"}
# Line and dual mode with the non-inclusive filter of the experiment's hidden_filter_buckets
# and hidden_filter_counter_bits (docs/metrics.md, Non-inclusive filter storage), its
# F = buckets * bits charged: the tables fit within B - F. Every other mode runs with
# the filter off. line_hidden, like line, has no regions.
HIDDEN_MODES = ("line_hidden", "dual_hidden")
HIDDEN_FILTER_OFF = {"hidden_filter_buckets": 0, "hidden_filter_counter_bits": 4}
SOFTWARE = "software"
# Untracked accelerators (docs/metrics.md, Untracked accelerator counters): each base mode's
# configuration at its tables with accel_coherence: uncached or self_invalidate, and
# software_uncached, software mode with uncached (non-coherent DMA), run once per workload and
# seed like software. They run only on workloads whose traces carry the handoffs software mode
# needs.
UNCACHED_MODES = {"line_uncached": "line", "region_uncached": "region", "dual_uncached": "dual"}
SELF_INVALIDATE_MODES = {"line_self_invalidate": "line", "region_self_invalidate": "region",
                         "dual_self_invalidate": "dual"}
ACCEL_MODES = UNCACHED_MODES | SELF_INVALIDATE_MODES
SOFTWARE_UNCACHED = "software_uncached"
# Tracked and untracked accelerators together (decision 0023): the _uncached modes with the
# experiment's tracked_accel_agents K, the first K accelerators tracked. Kept out of
# ACCEL_MODES, whose configs set one accel_coherence for every accelerator.
MIXED_MODES = {"line_mixed": "line", "region_mixed": "region", "dual_mixed": "dual"}
SOFTWARE_MIXED = "software_mixed"
# The label every _mixed table carries (decision 0023, Metrics); K and X fill in.
MIXED_LABEL = ("Model only; synthetic workloads. {k} of {x} accelerators tracked, the first {k} by agent "
               "number. Every generator gives all accelerators the same kind of job in equal or nearly equal "
               "shares (any remainder goes to the lower-numbered, tracked ones): this varies the policy across "
               "identical accelerators, not a GPU beside a DSA. Tables and bits are the all-tracked run's, sized "
               "for every agent's cache; the directory tracks `tracked_cache_lines`. One accelerator link factor "
               "for every accelerator.")
# Range policies (docs/metrics.md, Range policy counters): each base mode at its tables with
# range_policy: trace, replaying a trace generated with the experiment's range_policies map.
# Like software they run only on generated workloads with the handoffs software mode needs.
RANGE_MODES = {"line_ranges": "line", "region_ranges": "region", "dual_ranges": "dual"}
RANGE_MAPS = ("none", "software", "uncached")
DECLARED_POLICIES = ("hardware", "software", "uncached")
POLICY_PREFIX = "by_declared_policy."
POLICY_COUNTERS = ("read_ops", "write_ops", "cache_data_misses", "cache_permission_misses",
                   "directory_demand_lookups", "messages", "logical_bytes", "cached_lines_live_sum")
# Per 1,000 of each declared policy's own READ and WRITE records; blank in a file saved
# without the counters, like the role counters.
POLICY_PER_1K = tuple(f"{POLICY_PREFIX}{policy}.{key}" for policy in DECLARED_POLICIES
                      for key in ("cache_data_misses", "cache_permission_misses", "directory_demand_lookups",
                                  "messages", "logical_bytes"))
# The labels every range-policy table carries (decision 0021, Metrics).
RANGE_LABELS = ("Model only; synthetic workloads. Equal directory bits: the range map (page attributes, 2 bits "
                "for each of the N declared pages) is not in `tracking_bits`. Roles are assigned per buffer by "
                "the generators' rule, not measured. `live_entries_per_cached_line` divides by every cached "
                "line, tracked or not; read it with `tracked_line_share`.")
REGIONLESS = ("line", "line_hidden", "line_uncached", "line_self_invalidate", "line_mixed")
READ_GRANTS = ("shared", "exclusive")
# random is a stress test without the handoffs software mode needs (decision 0007 row 15).
NO_SOFTWARE_PATTERNS = ("random",)
CAUSES = ("coherence", "cache_replacement", "directory_replacement", "split_replacement",
          "software")
LINKS = ("cache_to_directory", "directory_to_cache", "cache_to_cache", "directory_to_memory",
         "memory_to_directory")
DATA_MISS_CAUSES = ("cold", "cache_replacement", "coherence", "false_invalidation",
                    "directory_replacement", "split_replacement", "software", "self_invalidation",
                    "mode_switch")
PERMISSION_MISS_CAUSES = ("shared_grant", "coherence", "collateral_downgrade", "sharer_present",
                          "region_sharer")
# Coherence-caused misses (docs/metrics.md, comparison summaries): every cause but
# cold, the agent's own replacement, and its own shared grant. A self-invalidation is a
# HANDOFF's maintenance, like software; a mode switch's recall is the directory's.
COHERENCE_CAUSED = (
    *(f"data_miss_causes.{c}" for c in ("coherence", "false_invalidation", "directory_replacement",
                                         "split_replacement", "software", "self_invalidation", "mode_switch")),
    *(f"permission_miss_causes.{c}" for c in ("coherence", "collateral_downgrade", "sharer_present",
                                               "region_sharer")),
)
# Modes with no directory, so no budget: never in a cell, never a cell's best other mode.
NO_DIRECTORY_MODES = (SOFTWARE, SOFTWARE_UNCACHED, SOFTWARE_MIXED, BROADCAST)
# Mode switching (decision 0025): line, region and dual mode in turn, one per window of
# mode_switch_window records, under the oracle schedule of the run's own fixed runs or of its
# profile source's. They run after the fixed runs, which give the schedules, and are in no
# cell (docs/metrics.md, Mode switch counters).
SWITCH_ORACLE = "switch_oracle"
SWITCH_PROFILED = "switch_profiled"
SWITCH_MODES = (SWITCH_ORACLE, SWITCH_PROFILED)
SWITCH_LETTERS = {"line": "l", "region": "r", "dual": "d"}
# raw.csv's columns of a switch row, blank on every other row.
SWITCH_COLUMNS = ("mode_schedule", "profile_source", "oracle_bound_misses", "switch_dual_line_entries",
                  "switch_dual_region_entries")
MODE_SWITCH_COUNTERS = ("mode_switch.switches", "mode_switch.recalled_entries.line",
                        "mode_switch.recalled_entries.region", "mode_switch.invalidated_lines",
                        "mode_switch.dirty_writeback_lines", "mode_switch.empty_probe_targets",
                        *(f"mode_switch.traffic_by_link.{link}.{count}"
                          for link in ("cache_to_directory", "directory_to_cache", "cache_to_cache",
                                       "directory_to_memory", "memory_to_directory")
                          for count in ("messages", "payload_bytes", "logical_bytes")))
SWITCH_LABELS = (
    "Oracle bound: per window, the best of line, region and dual, switching free; it uses the whole trace.",
    "`switch_oracle`: that bound's own schedule, run with each change paid by a full recall. It uses the "
    "future: not a policy, and not a bound on a paid switch (a schedule that changes less often can do better).",
    "`switch_profiled`: the oracle schedule of its profile source, another seed's or trace's fixed runs; no "
    "lookahead into this run, as Cohmeleon's profiled and trained policies use other runs. A synthetic "
    "preset's phases start at the same records in every seed, so the profile knows the phase structure.",
    "Switch cost is an assumption: every entry recalled, every cached copy invalidated. Modeled cycles are "
    "additive (the recall's probes serial); `_without_recall` drops the recall's messages, not the misses "
    "after it.",
    "Storage: each mode at its own equal-budget tables, one active at a time; tracking bits the largest of "
    "the three (one array reformatted, an assumption).",
    "Model only; synthetic workloads are labeled synthetic. No order between the bound and a switched row is "
    "claimed: a switched window starts empty, a fixed run's window warm. There is no winner rule.")
# raw.csv columns added after files were saved without them (read_saved_rows). An old run
# could only have counted the first group, and the ReadNC, WriteNC, DataNC and AckNC
# traffic, as 0 (an old run's victims were all the replacement policy's, it had no
# skewed pool, and no accelerator was tracked beside untracked ones); it had what the
# oracle counters measure but did not count it.
POOL_WALK = tuple(f"pool_walk.{k}" for k in ("free_slot", "free_slot_after_move", "victim", "victim_after_move",
                                               "expansions"))
ZERO_IF_MISSING = ("uncached_reads", "uncached_writes", "self_invalidated_lines",
                   "data_miss_causes.self_invalidation", "region_victims_changed", *POOL_WALK,
                   "tracked_accel_agents", "data_miss_causes.mode_switch", *MODE_SWITCH_COUNTERS)
NC_TRAFFIC = tuple(f"traffic_by_opcode.{op}." for op in ("ReadNC", "WriteNC", "DataNC", "AckNC"))
BLANK_IF_MISSING = ("oracle_line_private_misses", "oracle_region_private_misses")
# The occupancy, allocation and requester-role counters (docs/metrics.md): an old run had
# what they measure but did not count it, so in a file saved without them they read blank,
# and a group with such a run gets none of the cells computed from them.
VICTIM_BUCKETS = ("zero", "one", "two", "three_or_more")
OCCUPANCY_COUNTERS = (
    "line_entries_live_sum", "region_entries_live_sum", "cached_lines_live_sum", "cached_regions_live_sum",
    "line_entry_allocations", "region_entry_allocations", "directory_victims_empty.line",
    "directory_victims_empty.region", *(f"region_victim_cached_lines.{b}" for b in VICTIM_BUCKETS),
)
ROLE_PREFIX = "demand_by_role."
ROLES = ("cpu", "accelerator")
# Per 1,000 of the role's own READ and WRITE records; cache_misses.total sums its two misses.
ROLE_PER_1K = tuple(
    f"{ROLE_PREFIX}{role}.{key}" for role in ROLES
    for key in ("cache_data_misses", "cache_permission_misses", "cache_misses.total", "directory_demand_lookups",
                *(f"data_miss_causes.{c}" for c in DATA_MISS_CAUSES),
                *(f"permission_miss_causes.{c}" for c in PERMISSION_MISS_CAUSES)))
# The accelerator link counters (docs/metrics.md): like the role counters, blank in a file saved
# without them. Per 1,000 of the role's own READ and WRITE records: its crossings and crossing
# payload bytes summed over the links.
LINK_PREFIXES = ("accelerator_link.", "accelerator_back_invalidations.")
LINK_PER_1K = tuple(f"accelerator_link.{role}.{key}.total" for role in ROLES for key in ("messages", "payload_bytes"))
# The region owner role counters (docs/metrics.md): blank in a file saved without them, like
# the role counters, and per 1,000 READ and WRITE records in summary.csv.
OWNER_ROLE_PREFIXES = ("region_entry_allocations_by_role.", "splits_by_role.", "split_owner_transfers_by_role.")
OWNERS = ("cpu_owner", "accelerator_owner")
OWNER_ROLE_COUNTERS = (*(f"region_entry_allocations_by_role.{role}" for role in ROLES),
                       *(f"{key}.{role}.{owner}" for key in ("splits_by_role", "split_owner_transfers_by_role")
                         for role in ROLES for owner in OWNERS))
# Line entries allocated by no split: under dual_region_owner: accelerator, the CPUs' own
# allocations (docs/metrics.md, Region owner role counters).
UNSPLIT_LINE_ALLOCATIONS = "line_entry_allocations_not_split"
# The CPUs' misses on replaced entries per 1,000 of all READ and WRITE records, the direct sign
# of a short table under the rule; the demand_by_role columns divide by the CPUs' records.
CPU_REPLACEMENT_MISSES = {"cpu_directory_replacement_misses": f"{ROLE_PREFIX}cpu.data_miss_causes.directory_replacement",
                          "cpu_split_replacement_misses": f"{ROLE_PREFIX}cpu.data_miss_causes.split_replacement"}
# The decider of modeled cycles with the accelerator link cost at k = 4, s = 0 (its label is in
# summary.md's decider text).
LINK_DECIDER = f"modeled_cycles_per_op_link_k{latency_estimate.DECIDER_LINK_FACTOR}"
# Ratios of one run from the occupancy and allocation counters, with median, min and max
# over seeds in summary.csv.
OCCUPANCY_RATIOS = (
    "line_table_average_occupancy", "region_table_average_occupancy", "pool_average_occupancy",
    "live_entries_per_cached_line", "region_entry_share", "region_density", "line_invalidation_rate",
    "region_invalidation_rate", *(f"region_victim_cached_lines.{b}_share" for b in VICTIM_BUCKETS),
)

# The non-inclusive filter's counters that summary.csv gives per 1,000 records.
HIDDEN_PER_1K = tuple(f"hidden_filter.{c}" for c in ("hidden_victims", "hidden_searches", "hidden_empty_searches",
                                                     "hidden_releases"))
# Derived numbers per 1,000 READ and WRITE records (plan decision 11). A name
# ending in .total sums the counter's causes (or both tables' evictions, or every
# link's messages or logical bytes).
PER_1K = (
    "directory_demand_lookups",
    *(f"invalidated_lines.{c}" for c in CAUSES), "invalidated_lines.total",
    "false_invalidated_lines", "collateral_downgraded_lines", "downgraded_lines",
    *(f"dirty_writeback_lines.{c}" for c in CAUSES), "dirty_writeback_lines.total",
    "memory_line_reads", "memory_line_writes", "cache_permission_misses",
    "line_directory_evictions", "region_directory_evictions", "directory_evictions.total",
    "split_line_allocations", "split_owner_transfers",
    "handoff_ops", "cache_data_misses", "cache_misses.total",
    *(f"data_miss_causes.{c}" for c in DATA_MISS_CAUSES),
    *(f"permission_miss_causes.{c}" for c in PERMISSION_MISS_CAUSES),
    "coherence_caused_misses", "bypass_eligible_lookups", "owner_region_lookups",
    "empty_probe_targets", "coherence_probes", "bypass.bypassed_misses", "bypass.bypass_grants", "bypass.bypass_grants_filtered",
    "bypass.bypass_stale_probes",
    "bypass.bypass_sweep_probes", "bypass.bypass_unseen_releases", "bypass.bypass_filter_skips",
    "bypass.bypass_filter_clears", "messages.total", "logical_bytes.total",
    "traffic_by_opcode.MemRead.prefetch.messages", "unused_prefetched_lines",
    *(f"dual_variant.{c}" for c in ("line_entry_merges", "unmerged_single_sharer_victims", "merged_line_upgrades",
                                    "region_entries_evicted_by_splits",
                                    "line_entries_evicted_by_region_allocations")),
    *HIDDEN_PER_1K,
    "directory_lookups.total", "cache_misses.non_cold", *BLANK_IF_MISSING,
    "line_entry_allocations", "region_entry_allocations", "directory_victims_empty.line",
    "directory_victims_empty.region", "region_victims_changed",
    "directory_line_probes.internal", "directory_region_probes.internal", *POOL_WALK,
    *OWNER_ROLE_COUNTERS, UNSPLIT_LINE_ALLOCATIONS, *CPU_REPLACEMENT_MISSES,
    *(f"accelerator_back_invalidations.{role}" for role in ROLES),
)
# Per-1,000 metrics with a bootstrap 95% interval of the median over seeds in summary.csv
# (_ci95_low, _ci95_high): percentile bootstrap, a fixed number of resamples from a fixed
# RNG seed, so a rerun gives the same interval.
INTERVAL_METRICS = ("coherence_caused_misses", "cache_misses.total")
BOOTSTRAP_RESAMPLES = 10_000
BOOTSTRAP_SEED = 548
# Workloads built to defeat a directory mode: never in a cross-workload number.
ADVERSARIAL_PATTERN = "adversarial"
# Ratios of one run, not per 1,000 records; bypass_eligible_share and
# owner_region_share are those lookups over directory_demand_lookups.
PEAKS = ("peak_line_over_capacity", "peak_region_over_capacity", "peak_pool_over_capacity")
SHARES = ("bypass_eligible_share", "owner_region_share")
# The oracle counters over all misses (docs/metrics.md, Oracle counters).
ORACLE_SHARES = ("oracle_line_private_share", "oracle_region_private_share")
# Broadcast mode's unnecessary probe share: empty_probe_targets over its coherence probes
# (docs/metrics.md, Broadcast mode counters); blank in every other mode, whose probes do not
# all go to every agent.
PROBE_SHARE = "unnecessary_probe_share"
# Decider table (docs/metrics.md, comparison summaries): decider, and the summary.csv median
# it reads.
DECIDERS = (*((name, f"{name}_per_1k_median") for name in (
    "cache_misses.total", "cache_misses.non_cold", "logical_bytes.total", "messages.total",
    "directory_lookups.total")), ("modeled_cycles_per_op", "modeled_cycles_per_op_median"),
    (LINK_DECIDER, f"{LINK_DECIDER}_median"))
# Paired per-seed ratio intervals: the misses, against line mode and the conflict-free line.
PAIRED_METRICS = ("cache_misses.total", "cache_misses.non_cold")
# Headline columns of summary.md: (heading, per-1,000 metric)
HEADLINE = (
    ("demand lookups", "directory_demand_lookups"), ("invalidated", "invalidated_lines.total"),
    ("false inval.", "false_invalidated_lines"), ("downgrades", "downgraded_lines"),
    ("dirty writebacks", "dirty_writeback_lines.total"), ("mem reads", "memory_line_reads"),
    ("mem writes", "memory_line_writes"), ("dir. evictions", "directory_evictions.total"),
    ("misses", "cache_misses.total"), ("coherence-caused misses", "coherence_caused_misses"),
    ("bypass-eligible (upper bound)", "bypass_eligible_lookups"),
    ("owner-region (dual)", "owner_region_lookups"),
)
# Dual mode against its owner bypass variants in summary.md: (heading, per-1,000 metric).
# Messages, bytes and lookups sit beside the empty and stale probes, which the
# probe filters trade for lookups (decision 0012 row 10).
BYPASS_HEADLINE = (
    ("demand lookups", "directory_demand_lookups"), ("bypassed misses", "bypass.bypassed_misses"),
    ("data misses", "cache_data_misses"), ("stale probes", "bypass.bypass_stale_probes"),
    ("sweeps", "bypass.bypass_sweep_probes"), ("empty probes", "empty_probe_targets"),
    ("messages", "messages.total"), ("logical bytes", "logical_bytes.total"),
    ("filter skips", "bypass.bypass_filter_skips"), ("filtered grants", "bypass.bypass_grants_filtered"),
)
# Region mode against its region buffer variants in summary.md: (heading, per-1,000 metric)
REGION_BUFFER_HEADLINE = (
    ("demand lookups", "directory_demand_lookups"), ("bypassed misses", "bypass.bypassed_misses"),
    ("bypass-eligible", "bypass_eligible_lookups"), ("data misses", "cache_data_misses"),
    ("false inval.", "false_invalidated_lines"), ("dir. evictions", "directory_evictions.total"),
)
# Region mode against its region fill mode in summary.md: (heading, per-1,000 metric)
REGION_FILL_HEADLINE = (
    ("demand lookups", "directory_demand_lookups"), ("misses", "cache_misses.total"),
    ("mem reads", "memory_line_reads"), ("prefetch reads", "traffic_by_opcode.MemRead.prefetch.messages"),
    ("unused prefetches", "unused_prefetched_lines"), ("false inval.", "false_invalidated_lines"),
)
# Dual mode against its variant and fixed-split modes in summary.md: (heading, per-1,000 metric)
VARIANT_HEADLINE = (
    ("coherence-caused misses", "coherence_caused_misses"),
    ("split-repl. misses", "data_miss_causes.split_replacement"),
    ("dir.-repl. misses", "data_miss_causes.directory_replacement"), ("dir. evictions", "directory_evictions.total"),
    ("merges", "dual_variant.line_entry_merges"),
    ("unmerged single sharers", "dual_variant.unmerged_single_sharer_victims"),
    ("merged upgrades", "dual_variant.merged_line_upgrades"),
    ("region victims of splits", "dual_variant.region_entries_evicted_by_splits"),
    ("line victims of region allocations", "dual_variant.line_entries_evicted_by_region_allocations"),
)
# Dual modes against their region victim probe modes in summary.md: (heading, per-1,000
# metric). The probe changes no miss, so it shows in messages and bytes (docs/metrics.md,
# Region victim probe counters).
REGION_PROBE_HEADLINE = (
    ("misses", "cache_misses.total"), ("dir. evictions", "directory_evictions.total"),
    ("messages", "messages.total"), ("logical bytes", "logical_bytes.total"),
    ("empty probes", "empty_probe_targets"),
)
# Each base mode against its region victim choice mode in summary.md: (heading, summary.csv
# median). The choice moves inclusion invalidations between region entries, so misses can
# rise or fall; no column decides alone (docs/metrics.md, Region victim choice counters).
FEWEST_LINES_HEADLINE = (
    ("misses", "cache_misses.total_per_1k_median"),
    ("dir.-repl. misses", "data_miss_causes.directory_replacement_per_1k_median"),
    ("split-repl. misses", "data_miss_causes.split_replacement_per_1k_median"),
    ("region evictions", "region_directory_evictions_per_1k_median"),
    ("dir.-repl. invalidated", "invalidated_lines.directory_replacement_per_1k_median"),
    ("split-repl. invalidated", "invalidated_lines.split_replacement_per_1k_median"),
    *((f"{label}-line victims", f"region_victim_cached_lines.{b}_share_median")
      for label, b in zip(("0", "1", "2", "3+"), VICTIM_BUCKETS)),
    ("victims changed", "region_victims_changed_per_1k_median"),
    ("messages", "messages.total_per_1k_median"), ("logical bytes", "logical_bytes.total_per_1k_median"),
)
# The skewed pool modes beside dual_pool_merge_hash in summary.md: (heading, summary.csv
# median). No column decides alone (docs/metrics.md, Skewed pool counters).
SKEW_HEADLINE = (
    ("misses", "cache_misses.total_per_1k_median"),
    ("line evictions", "line_directory_evictions_per_1k_median"),
    ("region evictions", "region_directory_evictions_per_1k_median"),
    *((name.removeprefix("pool_walk.").replace("_", " "), f"{name}_per_1k_median") for name in POOL_WALK),
    ("line internal searches", "directory_line_probes.internal_per_1k_median"),
    ("region internal searches", "directory_region_probes.internal_per_1k_median"),
    ("messages", "messages.total_per_1k_median"),
)
# The labels every skewed-pool table carries (decision 0022 row 18).
SKEW_LABELS = ("Model only; synthetic workloads. The model is untimed, so relocation is free: MGD's 16-entry "
               "insertion queue and the walk's latency are not modeled (the walk's reads count as internal "
               "searches). The skewed pool replaces by exact least-recent touch where the set-associative pools "
               "use tree_plru, so a comparison with them changes policy and structure together; no arm isolates "
               "the policy at W ways, so a hash-to-skew difference is not attributed to skew alone. Its "
               "replacement state is not counted: exact least-recent order needs at least log2(P) bits per slot "
               "(44% of the pool's tracking bits at DgD8way); MGD's 4-bit timestamp (11.8%) is a coarser policy "
               "this model idealizes; tree_plru state is 2.6%. MGD's per-region way split is left out, so each "
               "entry type may use all W ways, which favors the pool; the energy estimate still charges two pool "
               "reads per demand. Line mode keeps a set-associative modulo table with tree_plru, so a skewed "
               "mode's ratio to line changes grain, structure and policy together; its ratio to "
               "dual_pool_merge_hash is the structure and policy step.")
# Line and dual mode against their non-inclusive modes in summary.md: (heading, per-1,000 metric)
HIDDEN_HEADLINE = (
    ("demand lookups", "directory_demand_lookups"), ("misses", "cache_misses.total"),
    ("coherence-caused misses", "coherence_caused_misses"), ("invalidated", "invalidated_lines.total"),
    ("messages", "messages.total"), ("hidden victims", "hidden_filter.hidden_victims"),
    ("searches", "hidden_filter.hidden_searches"), ("empty searches", "hidden_filter.hidden_empty_searches"),
    ("hidden releases", "hidden_filter.hidden_releases"),
)
# Software mode against line mode in summary.md: (heading, per-1,000 metric)
SOFTWARE_VERSUS_LINE = (
    ("data misses only", "cache_data_misses"), ("coherence-caused misses", "coherence_caused_misses"),
    ("invalidated", "invalidated_lines.total"), ("dirty writebacks", "dirty_writeback_lines.total"),
    ("mem reads", "memory_line_reads"), ("mem writes", "memory_line_writes"),
)
# Broadcast mode against line mode in summary.md: (heading, per-1,000 metric)
BROADCAST_VERSUS_LINE = (
    ("misses", "cache_misses.total"), ("coherence-caused misses", "coherence_caused_misses"),
    ("messages", "messages.total"), ("logical bytes", "logical_bytes.total"),
    ("mem reads", "memory_line_reads"), ("mem writes", "memory_line_writes"),
)
CXL_HEADLINE = (
    ("remote requests", "cxl_traffic.requests"),
    ("remote snoops", "cxl_traffic.snoops"),
    ("replacement snoops", "cxl_traffic.replacement_snoops"),
    ("host → device bytes", "cxl_traffic.host_to_device_payload_bytes"),
    ("device → host bytes", "cxl_traffic.device_to_host_payload_bytes"),
)
TRACE_STAT_HEADLINE = (
    "lines_touched", "lines_touched_by_both", "regions_touched", "regions_touched_by_both",
    "regions_touched_by_both_without_shared_line", "mean_lines_per_region", "max_lines_per_region",
)


# -- storage budget (docs/metrics.md, Configured metadata storage) ------------

def pointer_bits(n):
    """p(n) = ceil(log2(n)), with p(1) = 0."""
    return (n - 1).bit_length()


def log2_exact(n):
    return n.bit_length() - 1


def unit_tag_bits(config, kind):
    """T_L or T_R: address bits above the line or region offset."""
    unit_bytes = config["line_bytes"] * (config["region_lines"] if kind == "region" else 1)
    return ADDRESS_BITS - log2_exact(unit_bytes)


def owner_bypass(config):
    return config["mode"] == "dual" and config["owner_bypass_entries"] > 0


def region_buffer(config):
    return config["mode"] == "region" and config["region_entry"] == "coarse" and config["owner_bypass_entries"] > 0


def sectored(config):
    return config["mode"] == "region" and config["region_entry"] == "sectored"


def pool(config):
    return config["mode"] == "dual" and config["dual_pool_entries"] > 0


def pool_slot_bits(config, sets):
    """A pool slot: a type bit and the larger of a line entry and a dual region entry (each with
    its valid bit), both tags short of the pool's set index; the smaller type's padding counts."""
    return 1 + max(stored_tag_bits(unit_tag_bits(config, kind), sets) + other_bits(config, entry)
                   for kind, entry in (("line", "line"), ("region", "dual_region")))


def other_bits(config, kind):
    """Bits of one entry besides its tag: valid, then state and permissions or owner, presence and,
    with the owner bypass, g bypass-state bits (2, or 1 with the resync, which never revokes); a
    sectored entry has a sharer mask and an M bit per line instead. A saved result without
    bypass_resync predates the resync, so it ran without it."""
    agents = config["agent_count"]
    if kind == "dual_region":
        g = (1 if config.get("bypass_resync") == "held_mask" else 2) if owner_bypass(config) else 0
        return 1 + pointer_bits(agents) + config["region_lines"] + g
    if kind == "sectored_region":
        return 1 + config["region_lines"] * (agents + 1)
    return 1 + 2 + agents


def bypass_table_bits(config):
    """All agents' owner bypass tables or region buffers: a valid bit and a region tag per entry,
    set index removed, and in a region buffer a permission bit.

    Cache-side state, so reported apart from tracking_bits; 0 with both off.
    """
    if not (owner_bypass(config) or region_buffer(config)):
        return 0
    entries, ways = config["owner_bypass_entries"], config["owner_bypass_ways"]
    return config["agent_count"] * entries * (
        (2 if region_buffer(config) else 1) + stored_tag_bits(unit_tag_bits(config, "region"), entries // ways))


def filter_bits(config):
    """The probe filters' bits, A * bypass_filter_bits + split_filter_bits, counted in tracking_bits;
    0 with the owner bypass off, where the filters are inactive. A saved result without the fields
    predates the filters, so it ran without them."""
    if not owner_bypass(config):
        return 0
    return config["agent_count"] * config.get("bypass_filter_bits", 0) + config.get("split_filter_bits", 0)


def hidden_filter_bits(config):
    """F, the non-inclusive filter's bits, hidden_filter_buckets * hidden_filter_counter_bits, counted
    in tracking_bits; 0 outside line and dual mode, where the filter is inactive. A saved result
    without the fields predates the filter, so it ran without it."""
    if config["mode"] not in ("line", "dual"):
        return 0
    return config.get("hidden_filter_buckets", 0) * config.get("hidden_filter_counter_bits", 0)


def stored_tag_bits(unit_tag, sets):
    """T' = T - floor(log2 S): the set index supplies the low bits of the unit number."""
    tag = unit_tag - log2_exact(sets)
    if tag < 0:
        raise ValueError(f"{sets} sets leave no tag bits of a {unit_tag}-bit unit number")
    return tag


def directory_tables(config):
    """The active directory tables of a flat configuration, with their storage layout.

    The dual pool is one table whose tag is the line tag and whose other bits are the rest
    of the slot (docs/metrics.md, Dual variant storage).
    """
    mode = config["mode"]
    kinds = {"line": (("line", "line"),), "region": (("region", "region"),),
             "dual": (("line", "line"), ("region", "dual_region"))}
    if mode not in kinds:
        raise ValueError(f"no tracking_bits formula for mode {mode}")
    if pool(config):
        entries, ways = config["dual_pool_entries"], config["dual_pool_ways"]
        if ways < 2 or entries % ways:
            raise ValueError(f"dual_pool_entries {entries} is not a multiple of ways {ways} of at least 2")
        sets = entries // ways
        tag = stored_tag_bits(unit_tag_bits(config, "line"), sets)
        return [{"name": "pool", "entries": entries, "ways": ways, "sets": sets, "tag_bits": tag,
                 "other_bits": pool_slot_bits(config, sets) - tag}]
    if sectored(config):
        kinds["region"] = (("region", "sectored_region"),)
    tables = []
    for table, kind in kinds[mode]:
        entries, ways = config[f"directory_{table}_entries"], config[f"directory_{table}_ways"]
        if ways < 1 or entries % ways:
            raise ValueError(f"directory_{table}_entries {entries} is not a multiple of ways {ways}")
        sets = entries // ways
        unit = unit_tag_bits(config, table)
        tables.append({"name": table, "entries": entries, "ways": ways, "sets": sets,
                       "tag_bits": stored_tag_bits(unit, sets),
                       "other_bits": other_bits(config, kind)})
    return tables


def tracking_bits(config):
    """Provisioned tracking bits of the active tables, entries times entry bits, plus the probe
    filters' and the non-inclusive filter's bits.

    Software and broadcast mode have no directory, so they have none.
    """
    if config["mode"] in ("software", "broadcast"):
        return 0
    return (sum(t["entries"] * (t["tag_bits"] + t["other_bits"]) for t in directory_tables(config))
            + filter_bits(config) + hidden_filter_bits(config))


def largest_table(unit_tag, other, ways, budget):
    """Return (entries, ways) of the largest table whose bits fit in `budget`.

    ways None means fully associative: one set, so the full tag, and any entry count.
    Otherwise the table has the given ways and the most whole sets that fit. Cost is not
    monotonic in sets (the tag shrinks by a bit at each power of two), so the search
    runs down from the largest conceivable count rather than bisecting.
    """
    if ways is None:
        entries = budget // (unit_tag + other)
        if entries < 1:
            raise ValueError(f"budget {budget} bits is too small for one entry")
        return entries, entries
    for sets in range(budget // (ways * other), 0, -1):
        if unit_tag - log2_exact(sets) >= 0 and sets * ways * (
                other + unit_tag - log2_exact(sets)) <= budget:
            return sets * ways, ways
    raise ValueError(f"budget {budget} bits is too small for one set of {ways} entries")


def largest_pool(config, ways, budget):
    """Return (entries, ways) of the largest dual pool whose bits fit in `budget`, as
    largest_table does, with the slot of pool_slot_bits; a pool needs two ways."""
    if ways is None:
        entries = budget // pool_slot_bits(config, 1)
        if entries < 2:
            raise ValueError(f"budget {budget} bits is too small for a pool of two slots")
        return entries, entries
    if ways < 2:
        raise ValueError("a pool needs at least 2 ways; the base line table has 1")
    region_tag = unit_tag_bits(config, "region")  # the smaller tag, so the first to run out
    for sets in range(budget // (ways * 2), 0, -1):
        if region_tag - log2_exact(sets) >= 0 and sets * ways * pool_slot_bits(config, sets) <= budget:
            return sets * ways, ways
    raise ValueError(f"budget {budget} bits is too small for one pool set of {ways} slots")


def line_share(mode):
    """p of a fixed-split mode dual_line<p>, or None for any other mode."""
    suffix = mode[len(LINE_SHARE):] if mode.startswith(LINE_SHARE) else ""
    return int(suffix) if suffix.isdigit() and str(int(suffix)) == suffix and 1 <= int(suffix) <= 99 else None


def bloom_bits(mode):
    """m of dual_bypass_bloom<m> or its _charged twin, or None for any other mode."""
    suffix = mode[len(BLOOM):].removesuffix("_charged") if mode.startswith(BLOOM) else ""
    m = int(suffix) if suffix.isdigit() and str(int(suffix)) == suffix else 0
    return m if valid_filter_bits(m) and m > 0 else None


def valid_filter_bits(bits):
    """A probe filter size: 0 (off) or a power of two up to 2^24."""
    return type(bits) is int and 0 <= bits <= 1 << 24 and bits & (bits - 1) == 0


def bypass_mode(mode):
    """Whether a mode is dual mode with the experiment's owner bypass tables."""
    return mode in BYPASS_MODES or mode == POOL_BYPASS or bloom_bits(mode) is not None


def cached_lines(config):
    """Lines in all agents' caches together: what a line table must track to cover them."""
    accelerators = config["agent_count"] - config["cpu_agents"]
    return config["cpu_agents"] * config["cpu_cache_lines"] + accelerators * config["accel_cache_lines"]


def tracked_cache_lines(config):
    """Lines of the caches the directory tracks: every agent's with tracked accelerators, the
    CPUs' and the first tracked_accel_agents accelerators' otherwise, and none without a
    directory (docs/metrics.md, Untracked accelerator counters)."""
    if config["mode"] in (SOFTWARE, BROADCAST):
        return 0
    if config["accel_coherence"] == "tracked":
        return cached_lines(config)
    return (config["cpu_agents"] * config["cpu_cache_lines"]
            + config["tracked_accel_agents"] * config["accel_cache_lines"])


def budget_line_entries(base, factor):
    """L for a budget factor: factor * cached lines, rounded down to whole sets of the line table.

    The factor goes through its decimal text, so 0.29 * 100 is 29, not 28.999999999999996.
    """
    exact = Fraction(str(factor)) * cached_lines(base)
    ways = base["directory_line_ways"]
    if ways == base["directory_line_entries"]:  # fully associative: any whole number of entries
        ways = 1
    sets = int(exact / ways)
    if sets < 1:
        raise ValueError(f"budget factor {factor} gives {float(exact):g} line entries, "
                         f"less than one set of {ways}")
    return sets * ways


def budget_capacities(base, mode, line_entries):
    """Return (budget bits, config) for `mode` within line mode's tracking_bits at L = line_entries.

    Selection rules (fully associative tables, whole sets): docs/metrics.md, storage budgets.
    A bypass or region buffer mode needs the base's owner bypass fields set; its config is a
    dual or coarse region one. The sectored mode's config is a region one; the variant and
    fixed-split modes' are dual ones.
    """
    if mode in ACCEL_MODES:
        # The tracked base mode's tables, though the directory tracks the CPUs' caches only.
        budget, config = budget_capacities(base, ACCEL_MODES[mode], line_entries)
        return budget, dict(config, accel_coherence="uncached" if mode in UNCACHED_MODES else "self_invalidate")
    if mode in MIXED_MODES:
        # The base carries the experiment's K; the tables are the tracked base mode's.
        budget, config = budget_capacities(base, MIXED_MODES[mode], line_entries)
        return budget, dict(config, accel_coherence="uncached", tracked_accel_agents=base["tracked_accel_agents"])
    if mode in FEWEST_LINES_MODES:
        budget, config = budget_capacities(base, FEWEST_LINES_MODES[mode], line_entries)
        return budget, dict(config, region_victim_choice="fewest_lines")
    if mode in ROLE_MODES:
        budget, config = budget_capacities(base, ROLE_MODES[mode], line_entries)
        return budget, dict(config, dual_region_owner="accelerator")
    if mode in RANGE_MODES:
        # The base mode's tables: software and uncached ranges free capacity at equal bits.
        budget, config = budget_capacities(base, RANGE_MODES[mode], line_entries)
        return budget, dict(config, range_policy="trace")
    if mode == POOL_BYPASS:
        budget, config = budget_capacities(base, "dual_pool", line_entries)
        if base["owner_bypass_entries"] == 0:
            raise ValueError(f"{mode} needs owner_bypass_entries")
        # The bypass fields go in first: the slot's width and the agents' tables depend on them.
        config.update(owner_bypass_entries=base["owner_bypass_entries"],
                      owner_bypass_ways=base["owner_bypass_ways"], bypass_resync="held_mask")
        pool_ways = (None if base["directory_line_ways"] == base["directory_line_entries"]
                     else base["directory_line_ways"])
        config["dual_pool_entries"], config["dual_pool_ways"] = largest_pool(
            config, pool_ways, budget - bypass_table_bits(config))
        return budget, config
    share, bloom = line_share(mode), bloom_bits(mode)
    if (mode not in MODES + TABLE_MODES + VARIANT_MODES + HIDDEN_MODES + (SECTORED, REGION_FILL, DUAL_FILL)
            and share is None and bloom is None):
        raise ValueError(f"mode {mode} is not compared")
    ways = {t: None if base[f"directory_{t}_ways"] == base[f"directory_{t}_entries"]
            else base[f"directory_{t}_ways"] for t in ("line", "region")}
    if ways["line"] is not None and line_entries % ways["line"]:
        raise ValueError(f"{line_entries} line entries is not a multiple of {ways['line']} ways")
    line_sets = 1 if ways["line"] is None else line_entries // ways["line"]
    budget = line_entries * (other_bits(base, "line") + stored_tag_bits(
        unit_tag_bits(base, "line"), line_sets))
    no_bypass = {"owner_bypass_entries": 0, "owner_bypass_ways": 1}
    if mode in TABLE_MODES or bloom:
        config = dict(base, mode="dual" if bypass_mode(mode) else "region", region_entry="coarse",
                      **VARIANT_OFF)
        if config["owner_bypass_entries"] == 0:
            raise ValueError(f"{mode} needs owner_bypass_entries")
    elif mode == SECTORED:
        config = dict(base, mode="region", region_entry="sectored", **no_bypass, **VARIANT_OFF)
    elif mode in VARIANT_MODES:
        config = dict(base, mode="dual", region_entry="coarse", **no_bypass,
                      **dict(VARIANT_OFF, dual_merge="lazy" if mode in MERGE_MODES else "none",
                             dual_pool_index="hash" if mode in HASH_MODES else SKEW_MODES.get(mode, "modulo")))
        if mode in SKEW_MODES and base["replacement"] != "tree_plru":
            raise ValueError(f"{mode} needs a tree_plru base configuration (the skewed pool's least-recent touch)")
    elif mode == REGION_FILL:
        config = dict(base, mode="region", region_entry="coarse", **no_bypass, **VARIANT_OFF)
    elif mode == DUAL_FILL:
        config = dict(base, mode="dual", region_entry="coarse", **no_bypass, **VARIANT_OFF)
    elif mode in HIDDEN_MODES:
        config = dict(base, mode=mode.removesuffix("_hidden"), region_entry="coarse", **no_bypass, **VARIANT_OFF)
    else:
        config = dict(base, mode="dual" if share else mode, region_entry="coarse", **no_bypass, **VARIANT_OFF)
    config["region_fill"] = "region" if mode in (REGION_FILL, DUAL_FILL) else "none"
    config["region_victim_probe"] = "region" if mode in REGION_PROBE_MODES else "per_line"
    config["region_victim_choice"] = "replacement"
    config["accel_coherence"] = "tracked"
    config["tracked_accel_agents"] = 0
    config["range_policy"] = "none"
    config["dual_region_owner"] = "any"
    config.update(PROBE_FILTERS_OFF, bypass_resync="held_mask" if mode in RESYNC_MODES else "none")
    if mode in SPLIT_MODES:
        if base["split_filter_bits"] == 0:
            raise ValueError(f"{mode} needs split_filter_bits")
        config.update(split_filter_bits=base["split_filter_bits"], split_filter_period=base["split_filter_period"])
    if bloom:
        config["bypass_filter_bits"] = bloom
    if mode in HIDDEN_MODES:
        if config["hidden_filter_buckets"] == 0:
            raise ValueError(f"{mode} needs hidden_filter_buckets")
        if config["clean_eviction"] != "notify":
            raise ValueError(f"{mode} needs clean_eviction: notify")
    else:
        config.update(HIDDEN_FILTER_OFF)
    if mode == "line":
        config["directory_line_entries"] = line_entries
        config["directory_line_ways"] = ways["line"] or line_entries
    elif mode == "line_hidden":
        config["directory_line_entries"], config["directory_line_ways"] = largest_table(
            unit_tag_bits(base, "line"), other_bits(config, "line"), ways["line"], budget - hidden_filter_bits(config))
    elif mode in POOL_MODES:
        # The pool gets whole sets within all of the budget, with the base line table's ways.
        config["dual_pool_entries"], config["dual_pool_ways"] = largest_pool(config, ways["line"], budget)
        sets = config["dual_pool_entries"] // config["dual_pool_ways"]
        # Rounding down to a power of two would break equal storage (decision 0015 row 3).
        if (mode in HASH_MODES or mode in SKEW_MODES) and sets & (sets - 1):
            raise ValueError(f"the pool's {sets} sets are not a power of two, which dual_pool_index: "
                             f"{config['dual_pool_index']} needs")
    else:
        # Dual mode gives each table half of the budget; a charged bypass variant
        # first takes the agents' bypass tables and the probe filters out of it,
        # dual_hidden the non-inclusive filter (0 in every other mode), and
        # dual_line<p> gives the line table p% and the region table the rest.
        charged = bypass_mode(mode) and mode.endswith("_charged")
        outside = (bypass_table_bits(config) + filter_bits(config) if charged else 0) + hidden_filter_bits(config)
        half = (budget - outside) // 2
        if half < 1:
            raise ValueError(f"the bypass tables' and filters' {outside} bits leave nothing of {budget}")
        # region_buffer_charged's one region table gets what the agents' tables
        # leave; too little for one set stops the experiment, as for any table.
        region_budget = budget - (bypass_table_bits(config) if mode == "region_buffer_charged" else 0)
        tables = ((("region", "region", region_budget),) if mode in ("region", REGION_FILL) + REGION_BUFFER_MODES else
                  (("region", "sectored_region", budget),) if mode == SECTORED else
                  (("line", "line", share * budget // 100), ("region", "dual_region", (100 - share) * budget // 100))
                  if share else
                  (("line", "line", half), ("region", "dual_region", half)))
        for table, kind, table_budget in tables:
            entries, table_ways = largest_table(
                unit_tag_bits(base, table), other_bits(config, kind), ways[table], table_budget)
            config[f"directory_{table}_entries"] = entries
            config[f"directory_{table}_ways"] = table_ways
    return budget, config


# -- experiment expansion ----------------------------------------------------

def read_flat_config(path):
    config = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    if not isinstance(config, dict) or set(config) != set(CONFIG_FIELDS):
        raise ValueError(f"{path}: expected exactly the fields {CONFIG_FIELDS}")
    return config


def load_experiment(path):
    experiment = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    if not isinstance(experiment, dict) or not EXPERIMENT_KEYS <= set(experiment) <= (
            EXPERIMENT_KEYS | set(OPTIONAL_EXPERIMENT_KEYS)):
        raise ValueError(f"{path}: keys must be {sorted(EXPERIMENT_KEYS)}, optionally "
                         f"{sorted(OPTIONAL_EXPERIMENT_KEYS)}")
    experiment_keys = set(experiment)
    experiment = OPTIONAL_EXPERIMENT_KEYS | experiment
    if type(experiment["cxl_traffic"]) is not bool:
        raise ValueError(f"{path}: cxl_traffic must be a boolean")
    if experiment["cxl_home"] not in ("host", "device"):
        raise ValueError(f"{path}: cxl_home must be host or device")
    if "cxl_home" in experiment_keys and not experiment["cxl_traffic"]:
        raise ValueError(f"{path}: cxl_home needs cxl_traffic: true")

    def positive_number(value):
        return type(value) in (int, float) and value > 0

    def integers(key):
        values = experiment[key]
        if not isinstance(values, list) or not values or not all(
                type(v) is int and v >= 0 for v in values):
            raise ValueError(f"{path}: {key} must be a nonempty list of nonnegative integers")
        no_duplicates(key)

    def no_duplicates(key):
        if len(set(experiment[key])) != len(experiment[key]):
            raise ValueError(f"{path}: {key} lists a value twice")

    def choices(key, allowed):
        values = experiment[key]
        if not isinstance(values, list) or not values or any(v not in allowed for v in values):
            raise ValueError(f"{path}: {key} must be a nonempty list from {allowed}")
        no_duplicates(key)

    if experiment["workloads"] or "seeds" in experiment_keys:
        integers("seeds")
    choices("modes", MODES + TABLE_MODES + VARIANT_MODES + HIDDEN_MODES + tuple(ACCEL_MODES)
            + tuple(FEWEST_LINES_MODES) + tuple(ROLE_MODES) + tuple(RANGE_MODES) + tuple(MIXED_MODES)
            + SWITCH_MODES
            + (POOL_BYPASS, SECTORED, REGION_FILL, DUAL_FILL, SOFTWARE, SOFTWARE_UNCACHED, SOFTWARE_MIXED,
               BROADCAST))
    # Decision 0025 row 12: the switch modes take their schedules from the fixed runs' time
    # series, which cover every record.
    switching = [m for m in experiment["modes"] if m in SWITCH_MODES]
    window = experiment["mode_switch_window"]
    if switching:
        if not set(MODES) <= set(experiment["modes"]):
            raise ValueError(f"{path}: {', '.join(switching)} need line, region and dual in modes")
        if type(window) is not int or not 1 <= window < 1 << 32:
            raise ValueError(f"{path}: {', '.join(switching)} need mode_switch_window, an integer from 1 to "
                             "2^32 - 1")
        if experiment["timeseries_every"] != window:
            raise ValueError(f"{path}: {', '.join(switching)} need timeseries_every equal to mode_switch_window")
        if experiment["warmup_records"]:
            raise ValueError(f"{path}: warmup_records is rejected with {', '.join(switching)}: the oracle bound "
                             "sums time-series windows, which cover every record")
        if experiment["cxl_traffic"]:
            raise ValueError(f"{path}: cxl_traffic is rejected with {', '.join(switching)}")
    elif "mode_switch_window" in experiment_keys:
        raise ValueError(f"{path}: mode_switch_window needs switch_oracle or switch_profiled")
    profiles = experiment["profile_from"]
    if not isinstance(profiles, dict) or not all(
            isinstance(k, str) and isinstance(v, str) and k != v and {k, v} <= set(experiment["real_traces"])
            for k, v in profiles.items()):
        raise ValueError(f"{path}: profile_from must map real traces to other real traces of the experiment")
    if profiles and SWITCH_PROFILED not in experiment["modes"]:
        raise ValueError(f"{path}: profile_from needs {SWITCH_PROFILED}")
    # Decision 0023 row 11: one K per experiment, required with the _mixed modes; expand checks
    # it against the base config.
    mixed = [m for m in experiment["modes"] if m in MIXED_MODES or m == SOFTWARE_MIXED]
    k = experiment["tracked_accel_agents"]
    if mixed and not ("tracked_accel_agents" in experiment_keys and type(k) is int and k >= 1):
        raise ValueError(f"{path}: {', '.join(mixed)} need tracked_accel_agents, a positive integer")
    if not mixed and "tracked_accel_agents" in experiment_keys:
        raise ValueError(f"{path}: tracked_accel_agents needs a _mixed mode")
    # Decision 0021 row 15: the range-policy modes replay traces generated with a map, at one R.
    ranges = [m for m in experiment["modes"] if m in RANGE_MODES]
    if experiment["range_policies"] not in RANGE_MAPS:
        raise ValueError(f"{path}: range_policies must be one of {RANGE_MAPS}")
    if ranges and experiment["range_policies"] == "none":
        raise ValueError(f"{path}: {', '.join(ranges)} need range_policies software or uncached")
    if ranges and "region_sizes" in experiment_keys:
        raise ValueError(f"{path}: {', '.join(ranges)} are rejected with region_sizes")
    if ranges and experiment["cxl_traffic"]:
        raise ValueError(f"{path}: cxl_traffic is rejected with {', '.join(ranges)}")
    shares = experiment["dual_line_shares"]
    if not isinstance(shares, list) or not all(type(p) is int and 1 <= p <= 99 for p in shares):
        raise ValueError(f"{path}: dual_line_shares must be a list of whole percentages from 1 to 99")
    no_duplicates("dual_line_shares")
    sizes = experiment["region_sizes"]
    if "region_sizes" in experiment_keys and not (isinstance(sizes, list) and sizes and all(
            type(r) is int and r > 0 and r & (r - 1) == 0 for r in sizes)):
        raise ValueError(f"{path}: region_sizes must be a nonempty list of powers of two")
    no_duplicates("region_sizes")
    entries, ways = experiment["owner_bypass_entries"], experiment["owner_bypass_ways"]
    if type(entries) is not int or type(ways) is not int or ways < 1 or entries < 0 or entries % ways:
        raise ValueError(f"{path}: owner_bypass_entries must be a nonnegative multiple of the positive "
                         "owner_bypass_ways")
    if set(TABLE_MODES + (POOL_BYPASS,)) & set(experiment["modes"]) and entries == 0:
        raise ValueError(f"{path}: {', '.join(TABLE_MODES + (POOL_BYPASS,))} need owner_bypass_entries")
    sizes = experiment["bypass_filter_sizes"]
    if not (isinstance(sizes, list) and all(valid_filter_bits(m) and m > 0 for m in sizes)):
        raise ValueError(f"{path}: bypass_filter_sizes must be a list of powers of two up to 2^24")
    no_duplicates("bypass_filter_sizes")
    if sizes and entries == 0:
        raise ValueError(f"{path}: the {BLOOM}<m> modes of bypass_filter_sizes need owner_bypass_entries")
    bits, period = experiment["split_filter_bits"], experiment["split_filter_period"]
    if not valid_filter_bits(bits):
        raise ValueError(f"{path}: split_filter_bits must be 0 or a power of two up to 2^24")
    if type(period) is not int or not 1 <= period < 1 << 32:
        raise ValueError(f"{path}: split_filter_period must be an integer from 1 to 2^32 - 1")
    if set(SPLIT_MODES) & set(experiment["modes"]) and not (
            {"split_filter_bits", "split_filter_period"} <= experiment_keys and bits > 0):
        raise ValueError(f"{path}: {', '.join(SPLIT_MODES)} need a nonzero split_filter_bits and a "
                         "split_filter_period")
    buckets, counter_bits = experiment["hidden_filter_buckets"], experiment["hidden_filter_counter_bits"]
    if type(buckets) is not int or not 0 <= buckets <= 1 << 16 or buckets & (buckets - 1):
        raise ValueError(f"{path}: hidden_filter_buckets must be 0 or a power of two up to 65,536")
    if type(counter_bits) is not int or not 1 <= counter_bits <= 8:
        raise ValueError(f"{path}: hidden_filter_counter_bits must be an integer from 1 to 8")
    if set(HIDDEN_MODES) & set(experiment["modes"]) and not (
            {"hidden_filter_buckets", "hidden_filter_counter_bits"} <= experiment_keys and buckets > 0):
        raise ValueError(f"{path}: {', '.join(HIDDEN_MODES)} need a nonzero hidden_filter_buckets and a "
                         "hidden_filter_counter_bits")
    if experiment["cxl_traffic"] and (set(NOT_LINE_OR_DUAL_MODES) & set(experiment["modes"])
                                      or any(bypass_mode(m) for m in experiment["modes"])):
        # A bypassed miss reads memory without the directory, so the link count would miss it.
        raise ValueError(f"{path}: cxl_traffic supports only modes that run as line or dual configurations "
                         "without the owner bypass")
    if experiment["cxl_traffic"] and (set(ACCEL_MODES) | set(MIXED_MODES) | {SOFTWARE_UNCACHED, SOFTWARE_MIXED}
                                      ) & set(experiment["modes"]):
        raise ValueError(f"{path}: cxl_traffic is rejected with the untracked accelerator modes")
    if experiment["cxl_traffic"] and DUAL_FILL in experiment["modes"]:
        # A fill line's read, like a bypassed miss, skips the directory (decision 0020 row 9).
        raise ValueError(f"{path}: cxl_traffic is rejected with {DUAL_FILL}")
    roles = [m for m in experiment["modes"] if m in ROLE_MODES]
    if experiment["cxl_traffic"] and roles:
        # The model rejects dual_region_owner: accelerator with the CXL count (decision 0024 row 7).
        raise ValueError(f"{path}: cxl_traffic is rejected with {', '.join(roles)}")
    choices("read_grants", READ_GRANTS)
    workloads, real = experiment["workloads"], experiment["real_traces"]
    if not isinstance(workloads, list) or not all(
            isinstance(w, str) and (PRESETS / f"{w}.yml").is_file() for w in workloads):
        raise ValueError(f"{path}: workloads must be preset names under {PRESETS}")
    if not isinstance(real, list) or not all(isinstance(r, str) and r and Path(r).name == r
                                             and r not in (".", "..") for r in real):
        raise ValueError(f"{path}: real_traces must be directory names under the real trace root")
    names = workloads + real
    if not names or len(set(names)) != len(names):
        raise ValueError(f"{path}: needs workloads or real_traces, each name once")
    budgets = experiment["budgets"]
    if not isinstance(budgets, dict) or not budgets or not all(
            isinstance(k, str) and positive_number(v) for k, v in budgets.items()):
        raise ValueError(f"{path}: budgets must map labels to positive factors")
    if type(experiment["full_check_every"]) is not int or experiment["full_check_every"] < 1:
        raise ValueError(f"{path}: full_check_every must be a positive integer")
    for key in ("warmup_records", "timeseries_every"):
        if type(experiment[key]) is not int or experiment[key] < 0:
            raise ValueError(f"{path}: {key} must be a nonnegative integer")
    threshold = experiment["sufficient_threshold"]
    if type(threshold) not in (int, float) or threshold < 0:
        raise ValueError(f"{path}: sufficient_threshold must be a nonnegative number")
    return experiment


def has_software_trace(workload):
    """Whether the preset's traces carry the handoffs software mode needs to stay correct."""
    preset = yaml.safe_load((PRESETS / f"{workload}.yml").read_text(encoding="utf-8"))
    return preset["pattern"] not in NO_SOFTWARE_PATTERNS


def load_real_traces(names, root, base):
    """Each named real trace as {name: {trace, manifest_path, manifest}}, checked against the
    base config so that a mismatch stops the experiment before any run (run_model.py checks
    each run again)."""
    traces = {}
    for name in names:
        directory = root / name
        trace, manifest_path = directory / "trace", directory / "manifest.json"
        if not (trace.is_file() and manifest_path.is_file()):
            raise ValueError(
                f"real trace {name}: {directory} lacks trace or manifest.json. compare does not build "
                "real traces; make one with `make real-trace REAL_SCALESIM=1 REAL_TRACE_DIR=...` or `make "
                "llama-trace LLAMA_DIR=... LLAMA_CONFIG=... LLAMA_TRACE_DIR=...` (workloads/real/README.md)")
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if manifest.get("synthetic") is not False:
            raise ValueError(f"real trace {name}: {manifest_path} does not say synthetic: false")
        made_for = {"line_bytes": manifest["geometry"]["line_bytes"],
                    "agent_count": manifest["agents"]["agent_count"],
                    "cpu_agents": manifest["agents"]["cpu_agents"]}
        for field, value in made_for.items():
            if value != base[field]:
                raise ValueError(f"real trace {name} was made for {field} {value}; the base config has "
                                 f"{base[field]}")
        # Every record lies in a buffer (a HANDOFF in its whole lines), and the model
        # needs each record to fit memory_bytes.
        end = max(b["base"] + b["bytes"] for b in manifest["buffers"])
        if end > base["memory_bytes"]:
            raise ValueError(f"real trace {name} reaches byte {end}, beyond the base config's memory_bytes "
                             f"{base['memory_bytes']}")
        if hashlib.sha256(trace.read_bytes()).hexdigest() != manifest["trace"]["sha256"]:
            raise ValueError(f"real trace {name}: {trace} does not match its manifest's SHA-256")
        traces[name] = {"trace": trace, "manifest_path": manifest_path, "manifest": manifest}
    return traces


def expand(experiment, base, real=None):
    """One entry per run, in the order workload, seed, budget, read grant, mode.

    Each (workload, seed) ends with its broadcast runs, one per read grant, if the
    experiment has broadcast mode, and then its software, software_uncached and software_mixed runs, if
    the experiment has those modes and the workload a software trace. No budget applies
    to them, so those fields are blank, as is software's read grant. Their inactive fields
    keep the base values; broadcast's directory options, which it rejects, are off. The
    untracked accelerator modes, like software, run only on workloads with a software
    trace, and the range-policy modes only on those of them that are generated. real is
    load_real_traces' result; the real traces come after the synthetic workloads.

    With region_sizes, line, line_hidden, line_uncached, line_self_invalidate and line_mixed run
    once per grant and then every other mode once per region size, smallest first. Each run then
    has region_lines, blank for those five, broadcast and the software modes: their storage
    (T_L, the line entry, or none) and their protocol have no regions. The budget is line
    mode's, so it is the same at every R.
    """
    experiment = OPTIONAL_EXPERIMENT_KEYS | experiment
    # A fully associative base table's ways follow its entries, which differ by mode, while a
    # switched run's windows share one set of ways (decision 0025 row 8).
    if set(SWITCH_MODES) & set(experiment["modes"]) and (
            base["directory_line_ways"] == base["directory_line_entries"]
            or base["directory_region_ways"] == base["directory_region_entries"]):
        raise ValueError(f"{SWITCH_ORACLE} and {SWITCH_PROFILED} need a base config whose line and region tables "
                         "are not fully associative: every window keeps the base's ways")
    # Every declared range is whole buffer_align blocks, so a region must divide that block,
    # or the model rejects the trace in region and dual mode (decision 0021 row 4).
    region_bytes = base["region_lines"] * base["line_bytes"]
    if {"region_ranges", "dual_ranges"} & set(experiment["modes"]):
        for workload in experiment["workloads"]:
            align = yaml.safe_load((PRESETS / f"{workload}.yml").read_text(encoding="utf-8"))["buffer_align"]
            if align % region_bytes:
                raise ValueError(f"{workload}: its buffer_align {align} is not a multiple of the "
                                 f"{region_bytes}-byte region, which region_ranges and dual_ranges need")
    untracked = [m for m in experiment["modes"] if m in ACCEL_MODES or m == SOFTWARE_UNCACHED]
    if untracked and base["cpu_agents"] == base["agent_count"]:
        raise ValueError(f"{', '.join(untracked)} need an accelerator: the base config's cpu_agents is its "
                         "agent_count")
    roles = [m for m in experiment["modes"] if m in ROLE_MODES]
    if roles and base["cpu_agents"] == base["agent_count"]:
        # With no accelerator the region table could never hold an entry (decision 0024 row 6).
        raise ValueError(f"{', '.join(roles)} need an accelerator: the base config's cpu_agents is its "
                         "agent_count")
    mixed = [m for m in experiment["modes"] if m in MIXED_MODES or m == SOFTWARE_MIXED]
    k = experiment["tracked_accel_agents"]
    if mixed and not 1 <= k < base["agent_count"] - base["cpu_agents"]:
        raise ValueError(f"{', '.join(mixed)}: tracked_accel_agents {k} must be at least 1 and below the base "
                         f"config's {base['agent_count'] - base['cpu_agents']} accelerators, leaving one untracked")
    # The switch modes' runs follow from these runs' time series (switch_runs).
    hardware_modes = ([m for m in experiment["modes"]
                       if m not in (SOFTWARE, SOFTWARE_UNCACHED, SOFTWARE_MIXED, BROADCAST) + SWITCH_MODES]
                      + [f"{BLOOM}{m}{charged}" for m in experiment["bypass_filter_sizes"] for charged in ("", "_charged")]
                      + [f"{LINE_SHARE}{p}" for p in experiment["dual_line_shares"]])
    sizes = experiment["region_sizes"]
    sized_modes = ([(m, None) for m in hardware_modes] if not sizes else
                   [(m, "") for m in hardware_modes if m in REGIONLESS]
                   + [(m, r) for r in sizes for m in hardware_modes if m not in REGIONLESS])
    bypass_base = dict(base, owner_bypass_entries=experiment["owner_bypass_entries"],
                       owner_bypass_ways=experiment["owner_bypass_ways"],
                       split_filter_bits=experiment["split_filter_bits"],
                       split_filter_period=experiment["split_filter_period"])
    hidden_base = dict(base, hidden_filter_buckets=experiment["hidden_filter_buckets"],
                       hidden_filter_counter_bits=experiment["hidden_filter_counter_bits"])
    sources = [(w, experiment["seeds"], has_software_trace(w)) for w in experiment["workloads"]]
    # A real trace runs once, under its write-value seed (the model only records the
    # config seed). Its HANDOFFs are built in (workloads/real/README.md, HANDOFFs): the
    # converter refuses a trace that breaks either handoff rule, so software mode and the
    # untracked accelerator modes stay correct on it.
    sources += [(name, [trace["manifest"]["seed"]], True) for name, trace in (real or {}).items()]
    runs = []
    for workload, seeds, handoffs in sources:
        # Software mode and the untracked accelerator modes rely on the handoffs.
        software_modes = [m for m in (SOFTWARE, SOFTWARE_UNCACHED, SOFTWARE_MIXED)
                          if m in experiment["modes"] and handoffs]
        for seed in seeds:
            for label, factor in experiment["budgets"].items():
                line_entries = budget_line_entries(base, factor)
                for grant in experiment["read_grants"]:
                    for mode, region_lines in sized_modes:
                        if (mode in ACCEL_MODES or mode in MIXED_MODES) and not handoffs:
                            continue
                        # A real trace declares no ranges, so a range-policy run would be its base run.
                        if mode in RANGE_MODES and (not handoffs or workload in (real or {})):
                            continue
                        mode_base = (bypass_base if mode in TABLE_MODES or bypass_mode(mode) else
                                     hidden_base if mode in HIDDEN_MODES else base)
                        if region_lines:
                            mode_base = dict(mode_base, region_lines=region_lines)
                        if mode in MIXED_MODES:
                            mode_base = dict(mode_base, tracked_accel_agents=k)
                        try:
                            budget, config = budget_capacities(mode_base, mode, line_entries)
                        except ValueError as error:
                            where = f" with {region_lines}-line regions" if region_lines else ""
                            raise ValueError(f"budget {label} in {mode} mode{where}: {error}") from None
                        config.update(read_grant=grant, seed=seed)
                        size_id = f".r{region_lines}" if region_lines else ""
                        runs.append({
                            "run_id": f"{workload}.s{seed}.{label}{size_id}.{grant}.{mode}",
                            "workload": workload, "seed": seed, "mode": mode,
                            "read_grant": grant, "budget": label, "budget_factor": factor,
                            "budget_bits": budget,
                            **({} if region_lines is None else {"region_lines": region_lines}),
                            "config": {field: config[field] for field in CONFIG_FIELDS},
                        })
            broadcast_grants = experiment["read_grants"] if BROADCAST in experiment["modes"] else []
            for grant in broadcast_grants:
                config = dict(base, mode=BROADCAST, read_grant=grant, seed=seed, owner_bypass_entries=0,
                              owner_bypass_ways=1, region_entry="coarse", region_victim_probe="per_line",
                              region_victim_choice="replacement", region_fill="none", accel_coherence="tracked",
                              tracked_accel_agents=0, range_policy="none", dual_region_owner="any",
                              **VARIANT_OFF, **PROBE_FILTERS_OFF,
                              **HIDDEN_FILTER_OFF)
                runs.append({
                    "run_id": f"{workload}.s{seed}.{grant}.{BROADCAST}", "workload": workload,
                    "seed": seed, "mode": BROADCAST, "read_grant": grant, "budget": "",
                    "budget_factor": "", "budget_bits": 0, **({"region_lines": ""} if sizes else {}),
                    "config": {field: config[field] for field in CONFIG_FIELDS},
                })
            for mode in software_modes:
                config = dict(base, mode=SOFTWARE, seed=seed, range_policy="none", dual_region_owner="any",
                              accel_coherence="tracked" if mode == SOFTWARE else "uncached",
                              tracked_accel_agents=k if mode == SOFTWARE_MIXED else 0)
                runs.append({
                    "run_id": f"{workload}.s{seed}.{mode}", "workload": workload,
                    "seed": seed, "mode": mode, "read_grant": "", "budget": "",
                    "budget_factor": "", "budget_bits": 0, **({"region_lines": ""} if sizes else {}),
                    "config": {field: config[field] for field in CONFIG_FIELDS},
                })
    return runs


def window_misses(outcome):
    """A fixed run's total misses (data and permission) in each time-series window."""
    with open(Path(outcome["result_path"]).parent / "timeseries.csv", newline="", encoding="utf-8") as handle:
        return [int(r["cache_data_misses"]) + int(r["cache_permission_misses"]) for r in csv.DictReader(handle)]


def oracle_schedule(misses):
    """The oracle schedule and the free oracle bound of {mode: misses per window} for line, region
    and dual (decision 0025 row 12): letter i names the base mode with the fewest window-i misses,
    the previous window's mode on a tie if it is tied, else the first of line, region and dual.
    The bound is the sum of the window minima."""
    counts = {len(misses[m]) for m in MODES}
    if len(counts) != 1:
        raise ValueError("the fixed runs' time series have different windows")
    word, bound, previous = "", 0, None
    for i in range(counts.pop()):
        fewest = min(misses[m][i] for m in MODES)
        tied = [m for m in MODES if misses[m][i] == fewest]
        previous = previous if previous in tied else tied[0]
        word += SWITCH_LETTERS[previous]
        bound += fewest
    return word, bound


def records_digest(trace_path):
    """A digest of a trace's lines with the value field left out (seq, agent, op, address, size,
    peer), to tell a profile source whose records are the run's own."""
    digest = hashlib.sha256()
    with open(trace_path, encoding="utf-8") as handle:
        for line in handle:
            fields = line.split()
            if fields and not fields[0].startswith("#"):
                digest.update(" ".join(fields[:5] + fields[6:]).encode() + b"\n")
    return digest.hexdigest()


def letter_agreement(profile, own):
    """The share of the run's own windows whose profile letter (its last letter past its end)
    equals the run's own oracle letter."""
    return sum(profile[min(i, len(profile) - 1)] == letter for i, letter in enumerate(own)) / len(own)


def switch_runs(experiment, outcomes, traces):
    """The switch_oracle and switch_profiled runs of the fixed runs' outcomes (decision 0025 row
    12), per workload, seed, grant, budget and R whose line, region and dual runs all passed.
    Each runs line mode's tables at the budget, region mode's E and dual's L and E at the R, its
    mode the schedule's first letter. Returns the runs and the workloads that get no
    switch_profiled run because their profile source's records equal their own."""
    wanted = [m for m in SWITCH_MODES if m in experiment["modes"]]
    fixed = {}
    for outcome in outcomes:
        run = outcome["run"]
        if run["mode"] in MODES and "result" in outcome:
            fixed[(run["workload"], run["seed"], run["read_grant"], run["budget"], run.get("region_lines"),
                   run["mode"])] = outcome
    schedules = {}
    for (workload, seed, grant, budget, size, mode), dual in fixed.items():
        line = fixed.get((workload, seed, grant, budget, "" if size is not None else None, "line"))
        region = fixed.get((workload, seed, grant, budget, size, "region"))
        if mode == "dual" and line and region:
            word, bound = oracle_schedule({"line": window_misses(line), "region": window_misses(region),
                                           "dual": window_misses(dual)})
            schedules[(workload, seed, grant, budget, size)] = word, bound, line["run"], region["run"], dual["run"]

    def source(workload, seed):
        if workload in experiment["profile_from"]:
            name = experiment["profile_from"][workload]
            return name, traces[next(k for k in traces if k[0] == name)]["manifest"]["seed"]
        seeds = experiment["seeds"]
        if workload not in experiment["workloads"] or len(seeds) < 2:
            return None
        return workload, seeds[(seeds.index(seed) + 1) % len(seeds)]

    runs, invariant, digests = [], [], {}
    for (workload, seed, grant, budget, size), (word, bound, line, region, dual) in schedules.items():
        for mode in wanted:
            schedule, profile = word, ""
            if mode == SWITCH_PROFILED:
                found = source(workload, seed)
                if found is None or (*found, grant, budget, size) not in schedules:
                    continue
                for key in (found, (workload, seed)):
                    digests.setdefault(key, records_digest(traces[key]["trace"]))
                if digests[found] == digests[(workload, seed)]:
                    invariant.append(workload)
                    continue
                schedule = schedules[(*found, grant, budget, size)][0]
                profile = found[0] if workload in experiment["profile_from"] else f"{found[0]}.s{found[1]}"
            config = dict(line["config"], mode={v: k for k, v in SWITCH_LETTERS.items()}[schedule[0]],
                          region_lines=region["config"]["region_lines"],
                          directory_region_entries=region["config"]["directory_region_entries"],
                          mode_switch_window=experiment["mode_switch_window"], mode_schedule=schedule,
                          switch_dual_line_entries=dual["config"]["directory_line_entries"],
                          switch_dual_region_entries=dual["config"]["directory_region_entries"])
            size_id = f".r{size}" if size else ""
            runs.append(dict(line, run_id=f"{workload}.s{seed}.{budget}{size_id}.{grant}.{mode}", mode=mode,
                             **({} if size is None else {"region_lines": size}), config=config,
                             tracking_bits=max(tracking_bits(r["config"]) for r in (line, region, dual)),
                             mode_schedule=schedule, profile_source=profile, oracle_bound_misses=bound))
    return runs, sorted(set(invariant))


def flat_config_text(run):
    if run["mode"] in NO_DIRECTORY_MODES:
        note = f"{run['mode']} mode, no directory: no budget, inactive fields from the base config."
    else:
        note = f"budget {run['budget']} = {run['budget_bits']} tracking bits (line mode)."
    lines = [f"# {run['run_id']}: expanded by scripts/compare_modes.py; {note}"]
    lines += [f"{field}: {run['config'][field]}" for field in CONFIG_FIELDS]
    return "\n".join(lines) + "\n"


# -- running -----------------------------------------------------------------

def generate_trace(workload, seed, base_config_path, work, range_policies="none"):
    # Without a map the command, and so the manifest's argv, is the same as before range policies.
    maps = [] if range_policies == "none" else ["--range-policies", range_policies]
    out = subprocess.run(
        [sys.executable, str(GENERATE), "--preset", str(PRESETS / f"{workload}.yml"),
         "--config", str(base_config_path), "--seed", str(seed), "--out-root", str(work / "traces"), *maps],
        capture_output=True, text=True)
    if out.returncode != 0:
        raise RuntimeError(f"generating {workload} seed {seed} failed: {out.stderr.strip()}")
    trace_dir = Path(out.stdout.strip())
    return {"trace": trace_dir / "trace",
            "manifest_path": trace_dir / "manifest.json",
            "manifest": json.loads((trace_dir / "manifest.json").read_text(encoding="utf-8"))}


def run_one(run, trace, args, experiment, work):
    config_path = work / "configs" / f"{run['run_id']}.yml"
    config_path.write_text(flat_config_text(run), encoding="utf-8")
    output_root = work / "model" / run["run_id"]
    # The warm-up, time series and CXL traffic count apply to every run of the experiment.
    outputs = [f"--{key.replace('_', '-')}={experiment[key]}" for key in ("warmup_records", "timeseries_every")
               if experiment[key]]
    if experiment["cxl_traffic"]:
        outputs.append("--cxl-traffic")
    if experiment["cxl_home"] == "device":
        outputs.append("--cxl-home=device")
    process = subprocess.run(
        [sys.executable, str(RUN_MODEL), "--binary", args.binary, "--shared-binary",
         "--build-info", args.build_info,
         "--config", str(config_path), "--trace", str(trace["trace"]), "--shared-trace",
         "--trace-manifest", str(trace["manifest_path"]), "--output-root", str(output_root),
         "--full-check-every", str(experiment["full_check_every"]), *outputs],
        capture_output=True, text=True)
    outcome = {"run": run, "trace": trace}
    results = sorted(output_root.glob("*/result.json"))
    if process.returncode == 0 and len(results) == 1:
        outcome["result_path"] = results[0]
        outcome["result"] = json.loads(results[0].read_text(encoding="utf-8"))
    else:
        failure_files = sorted(output_root.glob("*/failure.json"))
        failure = (json.loads(failure_files[0].read_text(encoding="utf-8")) if failure_files
                   else {"stage": "runner", "message": process.stderr.strip()})
        outcome["failure"] = {"run_id": run["run_id"], "stage": failure["stage"],
                              "message": failure["message"],
                              "path": str(failure_files[0]) if failure_files else str(output_root)}
    return outcome


def run_experiment(experiment, runs, base_config_path, args, work, real):
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        pairs = [(w, s) for w in experiment["workloads"] for s in experiment["seeds"]]
        maps = (OPTIONAL_EXPERIMENT_KEYS | experiment)["range_policies"]
        traces = dict(zip(pairs, pool.map(
            lambda pair: generate_trace(*pair, base_config_path, work, maps), pairs)))
        traces.update({(name, trace["manifest"]["seed"]): trace for name, trace in real.items()})
        print(f"generated {len(pairs)} traces, read {len(real)} real ones; running {len(runs)} "
              f"configurations with {args.jobs} jobs", flush=True)
        experiment = OPTIONAL_EXPERIMENT_KEYS | experiment
        outcomes = []
        # The switch modes' schedules come from the fixed runs' time series, so they run second.
        for stage in ("fixed", "switch"):
            if stage == "switch":
                if not set(SWITCH_MODES) & set(experiment["modes"]):
                    break
                runs, invariant = switch_runs(experiment, outcomes, traces)
                print(f"running {len(runs)} mode switch configurations"
                      + (f"; no {SWITCH_PROFILED} run for {', '.join(invariant)}, whose profile source has its own "
                         "records" if invariant else ""), flush=True)
            futures = [pool.submit(run_one, run, traces[(run["workload"], run["seed"])], args, experiment, work)
                       for run in runs]
            for done, future in enumerate(futures, 1):  # in run order, so tables are stable
                outcomes.append(future.result())
                outcome = outcomes[-1]
                print(f"[{done}/{len(runs)}] {outcome['run']['run_id']} "
                      f"{'FAILED' if 'failure' in outcome else 'ok'}", flush=True)
    return outcomes


# -- aggregation -------------------------------------------------------------

def display_path(path):
    path = Path(path).resolve()
    return str(path.relative_to(ROOT)) if ROOT in path.parents else str(path)


def raw_row(outcome):
    """One raw.csv row: run description, counters as the model reported them, trace statistics.

    Blank fields are inactive: L or E for a table the mode lacks, the budget of a
    broadcast run and the budget and read grant of a software run, and the preset hash
    of a real trace, which has none. With region_sizes, region_lines is the run's
    configured R, blank for line, broadcast and software runs; the trace's own
    trace_region_lines is the base config's.
    """
    run, result, manifest = outcome["run"], outcome["result"], outcome["trace"]["manifest"]
    config = result["configuration"]
    mode = config["mode"]
    row = {
        "workload": run["workload"], "synthetic": manifest["synthetic"], "pattern": manifest["pattern"],
        "preset_sha256": manifest["preset"]["sha256"] if manifest["synthetic"] else "", "seed": run["seed"],
        # The run's mode names a variant; its configuration says dual or region.
        "mode": run["mode"], "read_grant": run["read_grant"], "budget": run["budget"],
        "budget_factor": run["budget_factor"], "budget_bits": run["budget_bits"],
    }
    if "region_lines" in run:
        row["region_lines"] = config["region_lines"] if run["region_lines"] != "" else ""
    # A switch row's L is its line windows' table and E its region windows'; its dual windows'
    # tables are switch_dual_*.
    switched = run["mode"] in SWITCH_MODES
    row |= {
        "L": config["directory_line_entries"] if switched or mode == "line" or mode == "dual" and not pool(config)
        else "",
        "E": config["directory_region_entries"] if switched or mode == "region" or mode == "dual" and not pool(config)
        else "",
        "P": config["dual_pool_entries"] if pool(config) else "",
        # The most lines a sectored table can track, when every line of every entry is in use.
        "lines_covered": config["directory_region_entries"] * config["region_lines"] if sectored(config) else "",
        "tracking_bits": run["tracking_bits"] if switched else tracking_bits(config),
        "bypass_table_bits": bypass_table_bits(config),
        "hidden_filter_bits": hidden_filter_bits(config), "tracked_cache_lines": tracked_cache_lines(config),
        "tracked_accel_agents": config["tracked_accel_agents"],
        "dual_region_owner": config["dual_region_owner"],
        "completed_records": result["completed_records"],
        "backend": result["backend"], "full_check_every": result["provenance"]["full_check_every"],
        "warmup_records": result["warmup"]["records"],
        "trace_sha256": manifest["trace"]["sha256"],
        **{column: run[column] if switched else "" for column in SWITCH_COLUMNS[:3]},
        **{column: config[column] if switched else "" for column in SWITCH_COLUMNS[3:]},
    }
    row.update(flatten_counters(result["counters"]))
    row.update(flatten_counters(result["model_only_counters"]))
    if "cxl_traffic" in result:
        # The placement is text, so it stays out of the counters.
        traffic = dict(result["cxl_traffic"])
        row["cxl_home"] = traffic.pop("home")
        row.update(flatten_counters(traffic, "cxl_traffic."))
        events = traffic["events_by_opcode"]
        # Every cause, including prefetch, which CAUSES leaves out.
        row["cxl_traffic.requests"] = sum(sum(events[op].values()) for op in ("GetS", "GetM"))
        row["cxl_traffic.snoops"] = sum(sum(events[op].values()) for op in ("ProbeS", "ProbeI"))
        row["cxl_traffic.replacement_snoops"] = sum(
            events[op][cause] for op in ("ProbeS", "ProbeI")
            for cause in ("directory_replacement", "split_replacement"))
    for name, value in manifest["trace_statistics"].items():
        if isinstance(value, list):
            row.update({f"trace_{name}_agent{i}": v for i, v in enumerate(value)})
        else:
            row[f"trace_{name}"] = value
    row["result_path"] = display_path(outcome["result_path"])
    return row


def per_1k_metrics(row):
    """Every per-1,000 metric of a row; the role metrics divide by the role's own records."""
    return (PER_1K + tuple(metric for _, metric in CXL_HEADLINE if metric in row) + ROLE_PER_1K + LINK_PER_1K
            + POLICY_PER_1K)


def occupancy(row):
    """The occupancy and allocation ratios of one run (docs/metrics.md, Occupancy, allocation and
    requester-role counters); None where a denominator is 0 or blank, so for every ratio of a
    run saved before the counters."""
    def share(count, total):
        return count / total if total not in ("", 0) and count != "" else None

    if row["mode"] in SWITCH_MODES:
        return dict.fromkeys(OCCUPANCY_RATIOS)  # Its L and E change between windows.
    get = {name: row.get(name, "") for name in OCCUPANCY_COUNTERS}
    line_live, region_live = get["line_entries_live_sum"], get["region_entries_live_sum"]
    entries_live = line_live + region_live if line_live != "" else ""
    records = row["read_ops"] + row["write_ops"] + row["handoff_ops"]
    numbers = {
        "line_table_average_occupancy": share(line_live, records * row["L"] if row["L"] != "" else ""),
        "region_table_average_occupancy": share(region_live, records * row["E"] if row["E"] != "" else ""),
        "pool_average_occupancy": share(entries_live, records * row["P"] if row["P"] != "" else ""),
        "live_entries_per_cached_line": share(entries_live, get["cached_lines_live_sum"]),
        # Only dual mode has both entry types: two tables, or the pool.
        "region_entry_share": (share(region_live, entries_live)
                               if row["P"] != "" or (row["L"] != "" and row["E"] != "") else None),
        "region_density": share(get["cached_lines_live_sum"], get["cached_regions_live_sum"]),
    }
    for table in ("line", "region"):
        evictions, empty = row[f"{table}_directory_evictions"], get[f"directory_victims_empty.{table}"]
        numbers[f"{table}_invalidation_rate"] = share(evictions - empty if empty != "" else "",
                                                      get[f"{table}_entry_allocations"])
    for bucket in VICTIM_BUCKETS:
        numbers[f"region_victim_cached_lines.{bucket}_share"] = share(
            get[f"region_victim_cached_lines.{bucket}"], row["region_directory_evictions"])
    return numbers


def role_per_1k(row):
    """Each role metric per 1,000 of that role's own READ and WRITE records; None for a role
    with none, or a run saved before the role counters."""
    numbers = {}
    for role in ROLES:
        prefix = f"{ROLE_PREFIX}{role}."
        reads = row.get(prefix + "read_ops", "")
        operations = reads + row[prefix + "write_ops"] if reads != "" else 0
        for name in ROLE_PER_1K:
            if not name.startswith(prefix):
                continue
            key = name.removeprefix(prefix)
            count = (row[prefix + "cache_data_misses"] + row[prefix + "cache_permission_misses"]
                     if operations and key == "cache_misses.total" else row.get(name, ""))
            numbers[f"{name}_per_1k"] = 1000 * count / operations if operations and count != "" else None
        for key in ("messages", "payload_bytes"):
            crossed = [row.get(f"accelerator_link.{role}.{link}.{key}", "") for link in LINKS]
            count = "" if "" in crossed else sum(crossed)
            numbers[f"accelerator_link.{role}.{key}.total_per_1k"] = (1000 * count / operations
                                                                      if operations and count != "" else None)
    return numbers


def policy_numbers(row):
    """Each declared policy's counts per 1,000 of its own READ and WRITE records, and for a
    range-policy run the tracked share of cached lines: hardware plus uncached
    cached_lines_live_sum over the total (docs/metrics.md, Range policy counters). None where
    a denominator is 0 or blank (a run saved before the counters)."""
    numbers = {}
    for policy in DECLARED_POLICIES:
        prefix = f"{POLICY_PREFIX}{policy}."
        reads = row.get(prefix + "read_ops", "")
        operations = reads + row[prefix + "write_ops"] if reads != "" else 0
        for name in POLICY_PER_1K:
            if name.startswith(prefix):
                numbers[f"{name}_per_1k"] = 1000 * row[name] / operations if operations else None
    live = [row.get(f"{POLICY_PREFIX}{policy}.cached_lines_live_sum", "") for policy in DECLARED_POLICIES]
    numbers["tracked_line_share"] = ((live[0] + live[2]) / sum(live)
                                     if row["mode"] in RANGE_MODES and "" not in live and sum(live) else None)
    return numbers


def single_policy(rows):
    """The one declared policy with READ or WRITE records in every run of a range-policy group, or
    "" for a real mix (decision 0021, Generator roles): software alone equals the software run,
    uncached alone the <mode>_uncached run, hardware alone the base run."""
    used = set()
    for row in rows:
        for policy in DECLARED_POLICIES:
            prefix = f"{POLICY_PREFIX}{policy}."
            if row.get(prefix + "read_ops", "") == "":
                return ""
            if row[prefix + "read_ops"] + row[prefix + "write_ops"]:
                used.add(policy)
    return used.pop() if len(used) == 1 else ""


def derived(row):
    """Per-1,000-operation numbers and peak occupancy over capacity for one run."""
    operations = row["read_ops"] + row["write_ops"]
    totals = {
        "messages.total": sum(row[f"traffic_by_link.{link}.messages"] for link in LINKS),
        "logical_bytes.total": sum(row[f"traffic_by_link.{link}.logical_bytes"] for link in LINKS),
        "invalidated_lines.total": sum(row[f"invalidated_lines.{c}"] for c in CAUSES),
        "dirty_writeback_lines.total": sum(row[f"dirty_writeback_lines.{c}"] for c in CAUSES),
        "directory_evictions.total": row["line_directory_evictions"] + row["region_directory_evictions"],
        "coherence_caused_misses": sum(row.get(c, 0) for c in COHERENCE_CAUSED),
        "cache_misses.total": row["cache_data_misses"] + row["cache_permission_misses"],
        "cache_misses.non_cold": row["cache_data_misses"] + row["cache_permission_misses"]
                                 - row["data_miss_causes.cold"],
        "directory_lookups.total": row["directory_demand_lookups"] + row["directory_release_lookups"],
        "coherence_probes": sum(row[f"traffic_by_opcode.{op}.coherence.messages"] for op in ("ProbeS", "ProbeI")),
        UNSPLIT_LINE_ALLOCATIONS: (row["line_entry_allocations"] - row["split_line_allocations"]
                                   if row.get("line_entry_allocations", "") != "" else ""),
        **{name: row.get(counter, "") for name, counter in CPU_REPLACEMENT_MISSES.items()},
    }
    numbers = role_per_1k(row) | occupancy(row) | policy_numbers(row)
    for name in per_1k_metrics(row):
        if name in ROLE_PER_1K + LINK_PER_1K + POLICY_PER_1K:
            continue
        # A blank oracle, occupancy, owner role or back-invalidation counter (a run before the
        # counters) stays blank.
        count = (totals[name] if name in totals
                 else row.get(name, "") if name in BLANK_IF_MISSING + OCCUPANCY_COUNTERS + OWNER_ROLE_COUNTERS
                 or name.startswith(LINK_PREFIXES) else row[name])
        numbers[f"{name}_per_1k"] = 1000 * count / operations if operations and count != "" else None
    for share, counter in zip(ORACLE_SHARES, BLANK_IF_MISSING):
        misses = totals["cache_misses.total"]
        numbers[share] = row[counter] / misses if row.get(counter, "") != "" and misses else None
    probes = totals["coherence_probes"]
    numbers[PROBE_SHARE] = row["empty_probe_targets"] / probes if row["mode"] == BROADCAST and probes else None
    sized = row["mode"] not in SWITCH_MODES  # A switch row's L and E change between windows.
    numbers["peak_line_over_capacity"] = (
        row["peak_line_entries_live"] / row["L"] if row["L"] != "" and sized else None)
    numbers["peak_region_over_capacity"] = (
        row["peak_region_entries_live"] / row["E"] if row["E"] != "" and sized else None)
    numbers["peak_pool_over_capacity"] = (
        row["dual_variant.pool_peak_entries_live"] / row["P"] if row["P"] != "" else None)
    lookups = row["directory_demand_lookups"]
    numbers["bypass_eligible_share"] = row["bypass_eligible_lookups"] / lookups if lookups else None
    numbers["owner_region_share"] = row["owner_region_lookups"] / lookups if lookups else None
    return numbers


def spread(values):
    values = [v for v in values if v is not None]
    if not values:
        return {"median": None, "min": None, "max": None}
    return {"median": statistics.median(values), "min": min(values), "max": max(values)}


def median_interval(values):
    """Percentile bootstrap 95% interval of the median: (low, high), or (None, None) when the
    values are all the same (a seed-invariant workload, a real trace's one run)."""
    values = [v for v in values if v is not None]
    if len(set(values)) < 2:
        return None, None
    resamples = numpy.random.default_rng(BOOTSTRAP_SEED).choice(
        values, size=(BOOTSTRAP_RESAMPLES, len(values)))
    low, high = numpy.percentile(numpy.median(resamples, axis=1), [2.5, 97.5])
    return float(low), float(high)


def group_key(row):
    """A summary group: (workload, mode, grant, budget, region_lines), with region_lines blank
    without region_sizes and for line and software, which do not depend on R."""
    return row["workload"], row["mode"], row["read_grant"], row["budget"], row.get("region_lines", "")


def summarize(rows, threshold=OPTIONAL_EXPERIMENT_KEYS["sufficient_threshold"], budgets=None, seeds=None,
              seed_invariant=(), base=None, coefficients=None):
    """Median, min, and max over seeds per (workload, mode, grant, budget), and region size with
    region_sizes, plus ratios to line mode and the smallest sufficient budget. A real trace
    has one run per group, so its median, min and max are that run's.

    A software group has a blank grant and budget, so it has no line-mode counterpart and
    blank ratios; summary.md compares it with line mode at each budget. A broadcast group
    has a blank budget, likewise, and summary.md compares it with line mode at each budget
    of its grant. budgets (label to
    factor) and seeds (a count) are the experiment's, for mark_smallest_sufficient, as are the
    seed_invariant workloads, whose one seed stands for all of them. base, the experiment's
    base configuration, gives the cached lines behind the storage columns (blank without it);
    coefficients are the latency estimate's, by default its coefficient file.
    """
    settings = latency_estimate.sweep_settings(
        coefficients or latency_estimate.load_coefficients(latency_estimate.COEFFICIENTS_FILE))
    groups = {}
    for row in rows:
        groups.setdefault(group_key(row), []).append(row)
    summary, per_seed = {}, {}
    for key, members in groups.items():
        numbers = [derived(row) for row in members]
        per_seed[key] = {row["seed"]: n for row, n in zip(members, numbers)}
        entry = {"workload": key[0], "synthetic": members[0]["synthetic"], "pattern": members[0]["pattern"],
                 "mode": key[1], "read_grant": key[2], "budget": key[3]}
        if "region_lines" in members[0]:
            entry["region_lines"] = key[4]
        if "cxl_home" in members[0]:
            entry["cxl_home"] = members[0]["cxl_home"]
        entry |= {"budget_factor": members[0]["budget_factor"], "seeds": len(members),
                  "tracking_bits": members[0]["tracking_bits"],
                  "tracked_cache_lines": members[0]["tracked_cache_lines"],
                  "bypass_table_bits": members[0]["bypass_table_bits"],
                  "hidden_filter_bits": members[0]["hidden_filter_bits"]}
        # A group with a run from before the oracle counters, or before the occupancy and
        # role counters, gets none of their cells.
        no_oracle = any(row.get(c, "") == "" for row in members for c in BLANK_IF_MISSING)
        no_occupancy = any(row.get("line_entry_allocations", "") == "" for row in members)
        occupancy_cells = (*OCCUPANCY_RATIOS, *(f"{n}_per_1k" for n in OCCUPANCY_COUNTERS + ROLE_PER_1K
                                                + (UNSPLIT_LINE_ALLOCATIONS, *CPU_REPLACEMENT_MISSES)))
        no_link = any(row.get("accelerator_back_invalidations.cpu", "") == "" for row in members)
        no_owner = any(row.get(OWNER_ROLE_COUNTERS[0], "") == "" for row in members)
        entry["ranges_single_policy"] = single_policy(members) if key[1] in RANGE_MODES else ""
        for name in (PEAKS + SHARES + tuple(f"{n}_per_1k" for n in per_1k_metrics(members[0]))
                     + ORACLE_SHARES + (PROBE_SHARE,) + OCCUPANCY_RATIOS + ("tracked_line_share",)):
            values = [n[name] for n in numbers]
            if ((no_oracle and name.startswith("oracle_")) or (no_occupancy and name in occupancy_cells)
                    or (no_link and name.startswith(LINK_PREFIXES))
                    or (no_owner and name.startswith(OWNER_ROLE_PREFIXES))):
                values = []
            for stat, value in spread(values).items():
                entry[f"{name}_{stat}"] = value
            if name.removesuffix("_per_1k") in INTERVAL_METRICS:
                entry[f"{name}_ci95_low"], entry[f"{name}_ci95_high"] = median_interval(values)
        entry |= storage_columns(members[0], base)
        entry |= modeled_columns(members, settings)
        summary[key] = entry
    references = conflict_free_references(summary)
    for key, entry in summary.items():
        workload, _, grant, budget, size = key
        metrics = per_1k_metrics(groups[key][0])
        line_key = (workload, "line", grant, budget, "")
        line = summary.get(line_key)
        entry["tracking_bits_ratio_to_line"] = ratio(entry["tracking_bits"],
                                                     line["tracking_bits"] if line else None)
        for column in [f"{name}_per_1k" for name in metrics] + ["modeled_cycles_per_op"]:
            entry[f"{column}_ratio_to_line"] = ratio(
                entry[f"{column}_median"], line[f"{column}_median"] if line else None)
        # The switch modes are in no cell, so they have no conflict-free ratio.
        reference_key = references.get((workload, grant)) if key[1] not in SWITCH_MODES else None
        reference = summary.get(reference_key) if reference_key else None
        entry["conflict_free_budget"] = reference["budget"] if reference else ""
        for name in PAIRED_METRICS:
            column = f"{name}_per_1k"
            entry[f"{column}_ratio_to_conflict_free_line"] = ratio(
                entry[f"{column}_median"], reference[f"{column}_median"] if reference else None)
            for suffix, other in (("line", line_key), ("conflict_free_line", reference_key)):
                entry[f"{column}_ratio_to_{suffix}_ci95_low"], entry[f"{column}_ratio_to_{suffix}_ci95_high"] = (
                    paired_interval(per_seed[key], per_seed.get(other), column))
        # Modes without a directory have no budget, so no line or region run in their cell.
        region = summary.get((workload, "region", grant, budget, size))
        for suffix, metric in (("demand", "directory_demand_lookups"), ("demand_release", "directory_lookups.total")):
            column = f"{metric}_per_1k_median"
            for name, other in (("line", line), ("region", region)):
                share = ratio(entry[column], other[column] if other else None)
                entry[f"lookups_removed_vs_{name}_{suffix}"] = None if share is None else 1 - share
    mark_smallest_sufficient(summary.values(), threshold, budgets, seeds, seed_invariant)
    return list(summary.values())


def storage_columns(sample, base):
    """Storage in the papers' units (docs/metrics.md, comparison summaries) from one raw.csv row:
    entries (L, E, L + E or P; 0 without a directory), entries per cached line of the storage
    budget and tracking bits as a percentage of the cache data bits, both blank without the
    base configuration, and KiB of tracking bits."""
    entries = sum(sample[t] for t in ("L", "E", "P") if sample.get(t, "") != "")
    lines = cached_lines(base) if base else None
    switched = sample["mode"] in SWITCH_MODES  # Its L and E change between windows.
    return {"directory_entries": None if switched else entries,
            "entries_per_cached_line": entries / lines if lines and not switched else None,
            "tracking_kib": sample["tracking_bits"] / 8192,
            "tracking_percent_of_cache_data": (100 * sample["tracking_bits"] / (lines * base["line_bytes"] * 8)
                                               if lines else None)}


def without_recall(row):
    """A raw.csv row less its mode switches' recalls: their messages and payload on each link and
    their memory writes (docs/metrics.md, Latency). The misses after a switch stay."""
    less = dict(row)
    for link in LINKS:
        for count in ("messages", "payload_bytes"):
            less[f"traffic_by_link.{link}.{count}"] -= row.get(f"mode_switch.traffic_by_link.{link}.{count}", 0)
    less["memory_line_writes"] -= row.get("mode_switch.dirty_writeback_lines", 0)
    return less


def modeled_columns(members, settings):
    """Modeled cycles per READ/WRITE and directory busy share of one group (latency_estimate.py's
    cost model on each raw.csv row): spread and interval over seeds at the base coefficients,
    and the medians over seeds of each run's least and greatest value over the sweep; then the
    spread at the base coefficients with the accelerator link cost at the decider's k, blank for a
    group with a run saved before the accelerator link counters."""
    estimates = [latency_estimate.row_estimate(row, settings) for row in members]
    per_op = [e["per_op"][0] for e in estimates]
    linked = [latency_estimate.link_cycles_per_op(row, settings[0], latency_estimate.DECIDER_LINK_FACTOR, 0)
              for row in members]
    if any(row.get("accelerator_back_invalidations.cpu", "") == "" for row in members):
        linked = []
    swept = [[v for v in e["per_op"] if v is not None] for e in estimates]
    busy = [e["busy"] for e in estimates]
    recall_free = [[v for v in latency_estimate.row_estimate(without_recall(row), settings)["per_op"] if v is not None]
                   for row in members]

    def median(values):
        return spread(values)["median"]

    columns = {f"modeled_cycles_per_op_{stat}": value for stat, value in spread(per_op).items()}
    columns |= {"modeled_cycles_per_op_without_recall_median": median([v[0] for v in recall_free if v]),
                "modeled_cycles_per_op_without_recall_sweep_min": median([min(v) for v in recall_free if v]),
                "modeled_cycles_per_op_without_recall_sweep_max": median([max(v) for v in recall_free if v])}
    columns["modeled_cycles_per_op_ci95_low"], columns["modeled_cycles_per_op_ci95_high"] = median_interval(per_op)
    return columns | {"modeled_cycles_per_op_sweep_min": median([min(v) for v in swept if v]),
                      "modeled_cycles_per_op_sweep_max": median([max(v) for v in swept if v]),
                      "directory_busy_share_median": median([b[0] for b in busy]),
                      "directory_busy_share_sweep_min": median([min(b) for b in busy]),
                      "directory_busy_share_sweep_max": median([max(b) for b in busy])} | {
        f"{LINK_DECIDER}_{stat}": value for stat, value in spread(linked).items()}


def conflict_free_references(summary):
    """Per (workload, read grant), the summary key of line mode at its conflict-free budget: the
    smallest budget at which line_directory_evictions is 0 in every seed and stays 0 at every
    larger budget. None qualifies when the largest budget still evicts."""
    sweeps = {}
    for key, entry in summary.items():
        if entry["mode"] == "line":
            sweeps.setdefault((entry["workload"], entry["read_grant"]), []).append(key)
    references = {}
    for cell, keys in sweeps.items():
        for key in sorted(keys, key=lambda k: summary[k]["budget_factor"], reverse=True):
            if summary[key]["line_directory_evictions_per_1k_max"] != 0:
                break
            references[cell] = key
    return references


def paired_interval(members, reference, column):
    """Bootstrap 95% interval of the median per-seed ratio of `column` to the reference's in the
    same seed, which replays the same trace. None with fewer than two seeds, one ratio for
    every seed, a seed the reference lacks, or a reference count of 0."""
    if reference is None or len(members) < 2:
        return None, None
    ratios = []
    for seed, numbers in members.items():
        other = reference.get(seed, {}).get(column)
        if not other or numbers[column] is None:
            return None, None
        ratios.append(numbers[column] / other)
    return median_interval(ratios)


def decider_ratio(value, best):
    """A decider's ratio to the best other base mode: blank where that median is 0, and 1 where
    the mode's is 0 too."""
    if value is None or best is None:
        return None
    if best == 0:
        return 1 if value == 0 else None
    return value / best


def decider_cells(summary):
    """{(workload, grant, budget, R): summary keys in the cell} (docs/metrics.md, Decider table).

    A mode without region sizes (line) stands at every R of its workload, grant and budget. A mode
    without a budget stands beside every cell of its workload: software at every grant,
    broadcast at its own.
    """
    sizes, cells = {}, {}
    for workload, _, grant, budget, size in summary:
        if budget != "":
            sizes.setdefault((workload, grant, budget), set()).update([size] if size != "" else [])
    for key in summary:
        workload, mode, grant, budget, size = key
        if budget != "" and mode not in SWITCH_MODES:  # The switch modes are in no cell.
            for r in [size] if size != "" else sorted(sizes[(workload, grant, budget)]) or [""]:
                cells.setdefault((workload, grant, budget, r), []).append(key)
    for key, entry in summary.items():
        if entry["budget"] == "":
            for cell, members in cells.items():
                if cell[0] == entry["workload"] and entry["read_grant"] in ("", cell[1]):
                    members.append(key)
    return cells


def decider_tables(summary, rows, settings):
    """The rows of deciders_by_cell.csv and deciders.csv (docs/metrics.md, Decider table and
    Decider aggregates). summary is summarize's list; settings latency_estimate.sweep_settings'."""
    keyed = {group_key(entry): entry for entry in summary}
    runs = {}
    for row in rows:
        runs.setdefault(group_key(row), []).append(latency_estimate.row_estimate(row, settings)["per_op"])
    # Each group's median per-operation modeled cycles at every coefficient setting.
    swept = {key: [spread(values)["median"] for values in zip(*per_op)] for key, per_op in runs.items()}
    by_cell = []
    for (workload, grant, budget, size), members in decider_cells(keyed).items():
        base_keys = [k for k in members if k[1] in MODES]
        for key in members:
            entry = keyed[key]
            for decider, column in DECIDERS:
                best = min((k for k in base_keys if k[1] != key[1] and keyed[k][column] is not None),
                           key=lambda k: keyed[k][column], default=None)
                best_median = keyed[best][column] if best else None
                row = {"workload": workload, "synthetic": entry["synthetic"], "mode": key[1], "read_grant": grant,
                       "budget": budget, "region_lines": size, "decider": decider, "median": entry[column],
                       "best_other_mode": best[1] if best else "", "best_other_median": best_median,
                       "ratio": decider_ratio(entry[column], best_median),
                       "ratio_sweep_min": None, "ratio_sweep_max": None}
                if decider == "modeled_cycles_per_op" and best:
                    ratios = [r for r in map(decider_ratio, swept[key], swept[best]) if r is not None]
                    row["ratio_sweep_min"], row["ratio_sweep_max"] = min(ratios, default=None), max(ratios, default=None)
                by_cell.append(row)
    adversarial = {e["workload"] for e in summary if e["pattern"] == ADVERSARIAL_PATTERN}
    # A range-policy cell with one declared policy equals another mode's run, so it stays out of
    # every number across workloads (decision 0021, Generator roles).
    single = {(e["workload"], e["mode"], e["read_grant"], e["budget"]) for e in summary
              if e.get("ranges_single_policy")}
    groups = {}
    for row in by_cell:
        if (row["workload"] not in adversarial
                and (row["workload"], row["mode"], row["read_grant"], row["budget"]) not in single):
            groups.setdefault(tuple(row[c] for c in ("mode", "read_grant", "budget", "region_lines", "decider",
                                                     "synthetic")), []).append(row)
    aggregates = []
    for (mode, grant, budget, size, decider, synthetic), members in groups.items():
        rated = [(r["ratio"], r["workload"]) for r in members if r["ratio"] is not None]
        ratios = [r for r, _ in rated]
        positive = bool(ratios) and min(ratios) > 0
        worst, best = max(rated, default=(None, "")), min(rated, default=(None, ""))
        aggregates.append({
            "mode": mode, "read_grant": grant, "budget": budget, "region_lines": size, "decider": decider,
            "synthetic": synthetic, "workloads": len(rated),
            "geometric_mean_ratio": statistics.geometric_mean(ratios) if positive else None,
            "arithmetic_mean_ratio": statistics.fmean(ratios) if ratios else None,
            "harmonic_mean_ratio": statistics.harmonic_mean(ratios) if positive else None,
            "worst_ratio": worst[0], "worst_workload": worst[1], "best_ratio": best[0], "best_workload": best[1],
            "wins_below_1": sum(r < 1 for r in ratios), "wins_below_0_95": sum(r < 0.95 for r in ratios)})
    return by_cell, aggregates


def mark_smallest_sufficient(entries, threshold, budgets=None, seeds=None, seed_invariant=()):
    """Set smallest_sufficient_budget on every entry of each (workload, mode, grant) sweep,
    one sweep per region size with region_sizes.

    Sufficient: the median coherence-caused misses per 1,000 records are at most
    (1 + threshold) times those at the sweep's largest budget, so a smaller budget with
    fewer misses passes too. The result is the smallest budget from which every larger
    budget is sufficient too, so one lucky small budget below an insufficient one does not
    count (docs/metrics.md, comparison summaries).
    A sweep that lacks a budget (all its runs failed) or has a budget with fewer than
    `seeds` seeds (one for a real trace or a seed_invariant workload) has no answer: a blank,
    with smallest_sufficient_incomplete naming those budgets. Without budgets, each sweep's
    own budgets are expected; seeds defaults to the most seeds of any synthetic entry.
    Software and broadcast entries have no budget and get a blank.
    """
    if seeds is None:
        seeds = max((e["seeds"] for e in entries if e["budget"] != "" and e["synthetic"]), default=0)
    sweeps = {}
    for entry in entries:
        entry["smallest_sufficient_budget"] = ""
        entry["smallest_sufficient_incomplete"] = ""
        if entry["budget"] != "" and entry["mode"] not in SWITCH_MODES:
            sweeps.setdefault((entry["workload"], entry["mode"], entry["read_grant"],
                               entry.get("region_lines", "")), []).append(entry)
    for sweep in sweeps.values():
        found = {e["budget"]: e["seeds"] for e in sweep}
        expected = budgets or {e["budget"]: e["budget_factor"] for e in sweep}
        wanted = seeds if sweep[0]["synthetic"] and sweep[0]["workload"] not in seed_invariant else 1
        incomplete = [f"{label} missing" if label not in found else f"{label}: {found[label]} of {wanted} seeds"
                      for label in sorted(expected, key=expected.get, reverse=True)
                      if found.get(label, 0) < wanted]
        if incomplete:
            for entry in sweep:
                entry["smallest_sufficient_incomplete"] = "; ".join(incomplete)
            continue
        sweep.sort(key=lambda e: e["budget_factor"], reverse=True)
        limit = (1 + threshold) * sweep[0]["coherence_caused_misses_per_1k_median"]
        smallest = sweep[0]
        for entry in sweep[1:]:
            if entry["coherence_caused_misses_per_1k_median"] > limit:
                break
            smallest = entry
        for entry in sweep:
            entry["smallest_sufficient_budget"] = smallest["budget"]


def ratio(value, line_value):
    if value is None or not line_value:
        return None
    return value / line_value


def fmt(value):
    if value is None:
        return ""
    if isinstance(value, float):
        return f"{value:.6g}"
    return str(value)


def write_csv(path, rows):
    columns = list(rows[0]) if rows else []
    with open(path, "w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(columns)
        for row in rows:
            writer.writerow([fmt(row[c]) for c in columns])


def table(heads, rows):
    return (["| " + " | ".join(heads) + " |", "|" + " --- |" * len(heads)]
            + ["| " + " | ".join(str(c) for c in cells) + " |" for cells in rows] + [""])


def real_trace_label(row):
    """A real trace's label in summary.md (docs/metrics.md, Comparison discipline)."""
    accelerator = ("SCALE-Sim's modeled DRAM traffic for the same GEMMs (a simulated accelerator, not a "
                   "traced one)" if row["pattern"].endswith("_scalesim") else
                   "the CPU running the kernel (not accelerator dataflow)")
    return (f"Real trace (`synthetic: false`): the CPU program `{row['pattern'].removesuffix('_scalesim')}` "
            f"traced with Valgrind Lackey, whose accelerator phases are {accelerator}. Write values are seeded "
            f"(seed {row['seed']}), and only accesses to the program's declared buffers are kept "
            "([real traces](../../workloads/real/README.md)). The trace is fixed, so each configuration runs "
            "once: no spread over seeds. Counters cover the whole trace, cold start included; the manifest's "
            "measurement windows are not used.")


def median_cell(entry, metric):
    """A per-1,000 median for summary.md, with its bootstrap interval in brackets if it has one."""
    cell = fmt(entry[f"{metric}_per_1k_median"])
    low = entry.get(f"{metric}_per_1k_ci95_low")
    return cell if low is None else f"{cell} [{fmt(low)}, {fmt(entry[f'{metric}_per_1k_ci95_high'])}]"


def run_cells(entry):
    """The grant, budget, region size (with region_sizes) and mode cells of a summary.md row."""
    cells = [entry["read_grant"] or "-", entry["budget"] or "-"]
    if "region_lines" in entry:
        cells.append(entry["region_lines"] or "-")
    return cells + [entry["mode"]]


def run_heads(entries):
    return ["grant", "budget"] + (["R"] if entries and "region_lines" in entries[0] else []) + ["mode"]


def summary_markdown(experiment_name, command, rows, summary, failures, threshold, no_software,
                     seed_invariant=(), seeds=None, aggregates=(), mixed_agents=(0, 0), capacities=(),
                     switch_profiled=False):
    synthetic = list(dict.fromkeys(r["workload"] for r in rows if r["synthetic"]))
    real = list(dict.fromkeys(r["workload"] for r in rows if not r["synthetic"]))
    if real:
        kinds = ([f"synthetic workloads ({', '.join(synthetic)}: generated traces, not application "
                  "executions; median over seeds)"] if synthetic else [])
        kinds.append(f"real-program traces ({', '.join(real)}: one run per configuration, labeled in their sections)")
        opening = (f"Model only (`backend: model`), on {' and '.join(kinds)}. Counts are per 1,000 READ+WRITE "
                   "records.")
    else:
        opening = ("Synthetic workloads, model only (`backend: model`); not application executions. "
                   "Counts are per 1,000 READ+WRITE records, median over seeds.")
    text = [
        f"# Mode comparison: {experiment_name}", "",
        opening + " Tracking bits are "
        "provisioned storage of the active tables "
        "([metrics](../../docs/metrics.md#configured-metadata-storage)). "
        "Min, max, and ratios to line mode are in summary.csv.", "",
        "Coherence-caused misses are every miss cause except cold, the agent's own cache "
        "replacement, and its own shared grant. Bypass-eligible lookups are an upper bound "
        "on the lookups a region permission buffer could skip, not lookups saved. Owner-region "
        "lookups are dual lookups that find the requester's own region entry, whatever its "
        "presence bit: what an owner bypass with conservative presence could skip. The "
        "smallest sufficient budget is the smallest budget from which every larger one keeps "
        f"coherence-caused misses within {threshold * 100:g}% of the mode's largest budget "
        "([comparison summaries](../../docs/metrics.md#comparison-summaries)). Misses are all data "
        "and permission misses. Brackets after a median: its bootstrap 95% interval over seeds "
        f"({BOOTSTRAP_RESAMPLES:,} resamples), absent where every seed gives the same value.", "",
        "Modeled cycles per READ/WRITE and the directory busy share in summary.csv are modeled, not "
        "measured: additive and serial, from each run's counters with the assumed coefficients of "
        f"`{display_path(latency_estimate.COEFFICIENTS_FILE)}` and their one-at-a-time sweep "
        "([latency](../../docs/metrics.md#latency-and-software-maintenance)). The busy share is the time "
        "spent in directory lookups, not contention: one operation runs at a time.", "",
    ]
    warmup = rows[0]["warmup_records"] if rows else 0
    text += [f"Warm-up: the first {warmup} records of each trace are replayed but not counted, so per-1,000 "
             "figures use the measured records ([warm-up](../../docs/metrics.md#warm-up))." if warmup
             else "No warm-up: every record is counted.", ""]
    if any(e["mode"] == SOFTWARE for e in summary) or no_software:
        text += ["Software mode has no directory, so it runs once per workload and seed, with no "
                 "budget and no read grant (`-` below)."
                 + (f" No software column for {', '.join(no_software)}: no software trace."
                    if no_software else ""), ""]
    if any(e["mode"] in UNCACHED_MODES or e["mode"] == SOFTWARE_UNCACHED for e in summary):
        text += ["The `_uncached` modes give the accelerators no cache: each of their READs and WRITEs is a "
                 "ReadNC or WriteNC (in `software_uncached`, a direct memory access), and the directory, at the "
                 "tracked mode's tables, tracks the CPUs' caches only (summary.csv `tracked_cache_lines`). These "
                 "accesses are not cache misses, so read these modes by messages, bytes, memory accesses and "
                 "modeled cycles, not misses ([untracked accelerators]"
                 "(../../docs/metrics.md#untracked-accelerator-counters)). They run only on workloads with the "
                 "handoffs software mode needs.", ""]
    if any(e["mode"] in MIXED_MODES or e["mode"] == SOFTWARE_MIXED for e in summary):
        text += ["The `_mixed` modes keep the first accelerators' caches tracked, like the CPUs', and give the "
                 "rest no cache, as the `_uncached` modes do (in `software_mixed`, software caches beside "
                 "non-coherent DMA), at the tracked mode's tables ([tracked and untracked accelerators together]"
                 "(../../docs/protocol.md#tracked-and-untracked-accelerators-together)). Read them by messages, "
                 "bytes, memory accesses, link crossings and modeled cycles, not misses. They run only on "
                 f"workloads with the handoffs software mode needs. {MIXED_LABEL.format(k=mixed_agents[0], x=mixed_agents[1])}",
                 ""]
    if any(e["mode"] in SELF_INVALIDATE_MODES for e in summary):
        text += ["The `_self_invalidate` modes give the accelerators write-through, no-write-allocate caches that "
                 "the directory, at the tracked mode's tables, does not track (summary.csv `tracked_cache_lines`): "
                 "a READ miss is a ReadNC, every WRITE a WriteNC, and a HANDOFF to an accelerator drops its lines "
                 "in the range. The write-throughs are not misses, so read these modes by messages, bytes, memory "
                 "accesses and modeled cycles, not misses ([untracked accelerators]"
                 "(../../docs/metrics.md#untracked-accelerator-counters)). With no timing every WRITE is its own "
                 "write-through, an upper bound against a cache that coalesces writes. They run only on workloads "
                 "with the handoffs software mode needs.", ""]
    if any(e["mode"] in RANGE_MODES for e in summary):
        text += ["The `_ranges` modes run their base mode at its tables with `range_policy: trace` on traces "
                 "generated with `--range-policies` (each buffer's role picks its range's policy): software "
                 "ranges have no directory entry and are kept correct by HANDOFF, uncached ranges are reached "
                 "by the accelerators with ReadNC and WriteNC, and the rest is tracked "
                 "([range policies](../../docs/metrics.md#range-policy-counters)). A `_ranges` row whose runs "
                 "use one declared policy alone equals another run and is marked so; it stays out of every "
                 f"number across workloads. They run only on generated workloads with the handoffs software "
                 f"mode needs. {RANGE_LABELS}", ""]
    if any(e["mode"] == BROADCAST for e in summary):
        text += ["Broadcast mode has no directory (0 tracking bits): every demand probes every other agent. "
                 "It runs once per workload, read grant and seed, with no budget (`-` below).", ""]
    if any(e["mode"] in (SECTORED, "region_sectored_fewest_lines") for e in summary):
        text += [f"`{SECTORED}` is region mode with sectored entries "
                 "([storage](../../docs/metrics.md#sectored-region-storage)); its lines covered, E * R, "
                 "are reached only when every line of every tracked region is in use.", ""]
    if summary and "region_lines" in summary[0]:
        text += ["R is the region size in lines. Every budget is line mode's, the same at each R, and "
                 "each mode gets the largest tables within it at each R. Line, software and broadcast modes "
                 "have no regions, so they run once (`-`); trace statistics use the base config's region "
                 "size.", ""]
    roles = [e for e in summary if e["mode"] in ROLE_MODES]
    if roles:
        grants = ", ".join(dict.fromkeys(e["read_grant"] for e in roles))
        text += ["`dual_role` and `dual_pool_role` run `dual` and `dual_pool` with `dual_region_owner: accelerator` "
                 "([region owner role counters](../../docs/metrics.md#region-owner-role-counters)). Read grant: "
                 f"{grants}. {ROLE_LABEL}", ""]
        if capacities:
            text += ["Capacity of the role modes' tables, computed from the configurations, not from runs: L / E "
                     "(two tables) or P (the pool), and the lines the CPUs' caches hold (`cpu_agents` × "
                     "`cpu_cache_lines`). Short: L or P is below that line count.", ""]
            text += table(["modes", "budget", "R", "L / E or P", "CPU cache lines", "short"], capacities)
    if seed_invariant:
        text += [f"{', '.join(seed_invariant)} choose no addresses by seed, so one seed stands for all "
                 f"{seeds} of the experiment: their min and max equal the median.", ""]
    headline_columns = HEADLINE
    if rows and "cxl_traffic.requests" in rows[0]:
        headline_columns += CXL_HEADLINE
        if rows[0].get("cxl_home") == "device":
            text += ["CXL columns count modeled CXL.cache/CXL.mem link events; device-homed (HDM-DB-like) "
                     "placement; logical events, no BIConflict race (the serial model cannot produce it); "
                     "model-only ([CXL.cache traffic](../../docs/metrics.md#modeled-cxlcache-traffic)). "
                     "Numbers set beside CtXnL's or C3's are cross-platform.", ""]
        else:
            text += ["CXL.cache columns count modeled coherence events and payload bytes "
                     "([CXL.cache traffic](../../docs/metrics.md#modeled-cxlcache-traffic)).", ""]
    text += [f"Command: `{command}`", ""]
    heads = run_heads(summary) + ["L / E", "tracking bits"] + [h for h, _ in headline_columns]
    cause_heads = (run_heads(summary) + [f"data: {c.replace('_', ' ')}" for c in DATA_MISS_CAUSES]
                   + [f"perm.: {c.replace('_', ' ')}" for c in PERMISSION_MISS_CAUSES])
    raw_by_key = {group_key(r): r for r in rows}
    workloads = list(dict.fromkeys(e["workload"] for e in summary))
    adversarial = [w for w in workloads if any(e["workload"] == w and e["pattern"] == ADVERSARIAL_PATTERN
                                               for e in summary)]
    for workload in [w for w in workloads if w not in adversarial] + adversarial:
        if workload == next(iter(adversarial), None):
            text += ["## Adversarial workloads", "",
                     "Built to defeat a directory mode, so they are in no geometric mean or other number "
                     "taken across workloads.", ""]
        # The switch modes are only in their own section, which prints their labels.
        entries = [e for e in summary if e["workload"] == workload and e["mode"] not in SWITCH_MODES]
        stats = {}
        for row in rows:
            if row["workload"] == workload:
                stats[row["seed"]] = row
        medians = ", ".join(
            f"{name.replace('_', ' ')} {fmt(statistics.median(r[f'trace_{name}'] for r in stats.values()))}"
            for name in TRACE_STAT_HEADLINE)
        first = next(iter(stats.values()))
        text += [f"{'###' if workload in adversarial else '##'} {workload}", ""]
        if not first["synthetic"]:
            text += [real_trace_label(first), ""]
        text += [f"Trace statistics ({'median over seeds, ' if first['synthetic'] else ''}"
                 f"{first['trace_region_lines']}-line regions): {medians}.", ""]
        headline, causes = [], []
        for entry in entries:
            sample = raw_by_key[group_key(entry)]
            run = run_cells(entry)
            covered = f" ({sample['lines_covered']} lines covered)" if sample["lines_covered"] != "" else ""
            headline.append(run + [table_sizes(sample) + covered, entry["tracking_bits"]]
                            + [median_cell(entry, metric) for _, metric in headline_columns])
            causes.append(run + [fmt(entry[f"{kind}_miss_causes.{c}_per_1k_median"])
                                 for kind, names in (("data", DATA_MISS_CAUSES),
                                                     ("permission", PERMISSION_MISS_CAUSES))
                                 for c in names])
        text += table(heads, headline)
        text += conflict_free_lines(entries)
        text += bypass_lines(entries, raw_by_key)
        text += region_buffer_lines(entries, raw_by_key)
        text += lookups_removed_lines(entries)
        text += region_fill_lines(entries)
        text += hidden_lines(entries, raw_by_key)
        text += variant_lines(entries, raw_by_key)
        text += region_probe_lines(entries)
        text += fewest_lines_lines(entries)
        text += role_lines(entries, raw_by_key)
        text += skew_lines(entries)
        text += range_policy_lines(entries)
        text += mixed_lines(entries, mixed_agents)
        text += smallest_sufficient_lines(entries)
        text += ["Miss causes:", ""] + table(cause_heads, causes)
        for software in (e for e in entries if e["mode"] in (SOFTWARE, SOFTWARE_UNCACHED, SOFTWARE_MIXED)):
            text += software_lines(software, [e for e in entries if e["mode"] == "line"])
        text += broadcast_lines(entries)
        text += switch_lines([e for e in summary if e["workload"] == workload],
                             [r for r in rows if r["workload"] == workload], switch_profiled)
    text += decider_lines(aggregates, "region_lines" in summary[0] if summary else False)
    if failures:
        text += ["## Failed runs (excluded from the tables)", ""]
        text += [f"- {f['run_id']}: {f['stage']}: {f['message']} ({f['path']})" for f in failures]
        text.append("")
    return "\n".join(text)


def conflict_free_lines(entries):
    """Per read grant, the conflict-free line reference and the misses over it of the modes
    without a directory: software's at every grant, broadcast's at its own."""
    line = [e for e in entries if e["mode"] == "line"]
    parts = []
    for grant in dict.fromkeys(e["read_grant"] for e in line):
        budget = next(e["conflict_free_budget"] for e in line if e["read_grant"] == grant)
        if not budget:
            parts.append(f"{grant}: no budget qualifies, since line mode still evicts directory entries at "
                         "its largest budget; the experiment needs a larger budget")
            continue
        reference = next(e for e in line if e["read_grant"] == grant and e["budget"] == budget)
        part = (f"{grant}: {budget} (misses {fmt(reference['cache_misses.total_per_1k_median'])}, "
                f"non-cold {fmt(reference['cache_misses.non_cold_per_1k_median'])} per 1,000 records)")
        for entry in (e for e in entries if e["mode"] in NO_DIRECTORY_MODES and e["read_grant"] in ("", grant)):
            part += (f"; {entry['mode']} over it "
                     + ", non-cold ".join(fmt(ratio(entry[f"{m}_per_1k_median"], reference[f"{m}_per_1k_median"]))
                                          or "-" for m in PAIRED_METRICS))
        parts.append(part)
    if not parts:
        return []
    return ["Conflict-free line reference (MGD's Sparse-infinity): the smallest budget from which line mode "
            "evicts no directory entry in any seed. summary.csv gives each row's misses over it. "
            + "; ".join(parts) + ".", ""]


def lookups_removed_lines(entries):
    """The owner bypass and region buffer modes' share of line and region mode's lookups removed
    (HSC Fig. 9), if the experiment has any."""
    rows = [e for e in entries if bypass_mode(e["mode"]) or e["mode"] in REGION_BUFFER_MODES]
    if not rows:
        return []
    columns = [f"lookups_removed_vs_{m}_{s}" for m in ("line", "region") for s in ("demand", "demand_release")]
    cells = [run_cells(e) + [fmt(e[c]) for c in columns] for e in rows]
    return (["Lookups removed: one minus the mode's median lookups over line or region mode's in the same cell, "
             "demand lookups alone and with releases; line mode is HSC's denominator.", ""]
            + table(run_heads(rows) + ["vs line, demand", "vs line, demand + release", "vs region, demand",
                                       "vs region, demand + release"], cells))


def decider_lines(aggregates, sized):
    """The decider aggregates per workload class: geometric mean beside the worst workload."""
    text = []
    for synthetic in dict.fromkeys(a["synthetic"] for a in aggregates):
        cells = {}
        for a in aggregates:
            if a["synthetic"] == synthetic:
                run = [a["read_grant"] or "-", a["budget"] or "-"] + ([a["region_lines"] or "-"] if sized else [])
                cell = (f"{fmt(a['geometric_mean_ratio']) or '-'} (worst {a['worst_workload']} "
                        f"{fmt(a['worst_ratio'])})" if a["workloads"] else "-")
                cells.setdefault(tuple(run + [a["mode"]]), {})[a["decider"]] = cell
        text += [f"Deciders, {'synthetic' if synthetic else 'real-trace'} workloads: each mode's median over the "
                 "best other base mode's (line, region, dual) in the same cell, geometric mean over the "
                 "non-adversarial workloads with the worst workload beside it. Conditions: equal budget bits; "
                 "misses with cold misses (`cache_misses.total`) and without (`cache_misses.non_cold`); modeled "
                 "cycles at the base coefficients, whose sweep range per cell is in deciders_by_cell.csv. The "
                 "other means, the best workload and wins are in deciders.csv. These are counts per decider, "
                 "not a winner rule.", "",
                 f"`{LINK_DECIDER}`: modeled; model-only; link factor k = "
                 f"{latency_estimate.DECIDER_LINK_FACTOR}, a cross-platform ratio, assumption"
                 + ("; synthetic" if synthetic else "") + " ([accelerator link cost]"
                 "(../../docs/metrics.md#latency-and-software-maintenance)).", ""]
        text += table(["grant", "budget"] + (["R"] if sized else []) + ["mode"] + [d for d, _ in DECIDERS],
                      [list(run) + [by_decider.get(d, "") for d, _ in DECIDERS] for run, by_decider in cells.items()])
    return (["## Deciders", ""] + text) if text else []


def bypass_lines(entries, raw_by_key):
    """Plain dual mode beside its owner bypass variants, if the experiment has any."""
    rows = [e for e in entries if e["mode"] == "dual" or bypass_mode(e["mode"])]
    if not any(bypass_mode(e["mode"]) for e in rows):
        return []
    cells = []
    for entry in rows:
        sample = raw_by_key[group_key(entry)]
        cells.append(run_cells(entry) + [f"{sample['L']} / {sample['E']}",
                                         entry["tracking_bits"], entry["bypass_table_bits"]]
                     + [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in BYPASS_HEADLINE])
    return (["Owner bypass: bypass table bits are all agents' tables, outside tracking bits, which include "
             "any probe filter's bits; the charged variants' directory tables share what the tables and "
             "filters leave of the budget.", ""]
            + table(run_heads(rows) + ["L / E", "tracking bits", "bypass table bits"]
                    + [h for h, _ in BYPASS_HEADLINE], cells))


def region_buffer_lines(entries, raw_by_key):
    """Plain region mode beside its region buffer variants, if the experiment has any."""
    rows = [e for e in entries if e["mode"] in ("region",) + REGION_BUFFER_MODES]
    if not any(e["mode"] in REGION_BUFFER_MODES for e in rows):
        return []
    cells = []
    for entry in rows:
        cells.append(run_cells(entry) + [raw_by_key[group_key(entry)]["E"], entry["tracking_bits"],
                                         entry["bypass_table_bits"]]
                     + [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in REGION_BUFFER_HEADLINE])
    return (["Region buffer: buffer table bits are all agents' tables, outside tracking bits. "
             "region_buffer_charged's region table fits within the budget less them, the equal-storage "
             "comparison; region_buffer keeps them outside the budget.", ""]
            + table(run_heads(rows) + ["E", "tracking bits", "buffer table bits"]
                    + [h for h, _ in REGION_BUFFER_HEADLINE], cells))


def region_fill_lines(entries):
    """Plain region and dual mode beside their region fill modes, if the experiment has either."""
    rows = [e for e in entries if e["mode"] in ("region", REGION_FILL, "dual", DUAL_FILL)]
    if not any(e["mode"] in (REGION_FILL, DUAL_FILL) for e in rows):
        return []
    cells = [run_cells(entry) + [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in REGION_FILL_HEADLINE]
             for entry in rows]
    return (["Region fill: each region grant also reads the region's other lines the requester lacks "
             "(prefetch reads, within mem reads), at the base mode's tables: region_fill is region with the "
             "fill and dual_fill is dual with it, neither with the owner bypass or the region buffer, so the "
             "pair is like for like. The dual owner bypass with the fill is not run (it is rejected). Unused "
             "prefetches left the cache before their first use.", ""]
            + table(run_heads(rows) + [h for h, _ in REGION_FILL_HEADLINE], cells))


def hidden_lines(entries, raw_by_key):
    """Line and dual mode beside their non-inclusive modes, if the experiment has any."""
    rows = [e for e in entries if e["mode"] in ("line", "dual") + HIDDEN_MODES]
    if not any(e["mode"] in HIDDEN_MODES for e in rows):
        return []
    cells = [run_cells(entry) + [table_sizes(raw_by_key[group_key(entry)]), entry["tracking_bits"],
                                 entry["hidden_filter_bits"]]
             + [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in HIDDEN_HEADLINE] for entry in rows]
    return (["Non-inclusive filter: F is the filter's counters times their bits, within tracking bits; "
             "line_hidden's line table and dual_hidden's two tables fit within the budget less F. A hidden "
             "victim's copies stay cached; a search asks every other agent, and an empty one found nobody.", ""]
            + table(run_heads(rows) + ["L / E", "tracking bits", "F"] + [h for h, _ in HIDDEN_HEADLINE], cells))


def table_sizes(sample):
    """L / E of a raw.csv row, or P for a dual pool."""
    return f"P {sample['P']}" if sample["P"] != "" else f"{sample['L'] or '-'} / {sample['E'] or '-'}"


def variant_lines(entries, raw_by_key):
    """Plain dual mode beside its variant and fixed-split modes, if the experiment has any."""
    rows = [e for e in entries if (e["mode"] == "dual" or e["mode"] in VARIANT_MODES or line_share(e["mode"]))
            and e["mode"] not in REGION_PROBE_MODES]
    if not any(e["mode"] != "dual" for e in rows):
        return []
    cells = []
    for entry in rows:
        sample = raw_by_key[group_key(entry)]
        cells.append(run_cells(entry) + [table_sizes(sample), entry["tracking_bits"]]
                     + [median_cell(entry, metric) for _, metric in VARIANT_HEADLINE])
    return (["Dual variant: lazy merge, the shared pool (P slots within the whole budget) and fixed splits "
             "(dual_line<p>: p% of the budget for the line table). Whole-set rounding leaves each a different "
             "number of tracking bits under the budget.", ""]
            + table(run_heads(rows) + ["L / E or P", "tracking bits"] + [h for h, _ in VARIANT_HEADLINE],
                    cells))


def region_probe_lines(entries):
    """Each base dual mode beside its region victim probe mode, if the experiment has one."""
    bases = ("dual", "dual_pool", "dual_pool_merge")
    rows = [e for e in entries if e["mode"] in bases + REGION_PROBE_MODES]
    if not any(e["mode"] in REGION_PROBE_MODES for e in rows):
        return []
    cells = [run_cells(entry) + [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in REGION_PROBE_HEADLINE]
             for entry in rows]
    return (["Region victim probe: a dual region victim gets one masked REGION ProbeI instead of one ProbeI "
             "per present line, at the base mode's tables; misses are unchanged.", ""]
            + table(run_heads(rows) + [h for h, _ in REGION_PROBE_HEADLINE], cells))


def fewest_lines_lines(entries):
    """Each base mode beside its region victim choice mode, if the experiment has one."""
    rows = [e for e in entries if e["mode"] in tuple(FEWEST_LINES_MODES.values()) + tuple(FEWEST_LINES_MODES)]
    if not any(e["mode"] in FEWEST_LINES_MODES for e in rows):
        return []
    cells = [run_cells(entry) + [fmt(entry.get(column)) for _, column in FEWEST_LINES_HEADLINE] for entry in rows]
    return (["Region victim choice: when replacement picks a region entry, the `_fewest_lines` modes evict the "
             "set's region entry with the fewest lines instead, at the base mode's tables. Victim columns are "
             "shares of region evictions by the victim's cached lines; misses can rise as well as fall.", ""]
            + table(run_heads(rows) + [h for h, _ in FEWEST_LINES_HEADLINE], cells))


def role_capacities(base, budgets, region_sizes, modes):
    """The role modes' capacity table cells, computed from the configs, not runs: per role mode,
    budget and R, its tables (L / E, or P and slot bits), the CPUs' cached lines, and "short"
    where L (two tables) or P (the pool) is below them, since every CPU line takes a line entry
    (decision 0024, Experiment)."""
    cpu_lines = base["cpu_agents"] * base["cpu_cache_lines"]
    cells = []
    for mode in modes:
        for label, factor in budgets.items():
            line_entries = budget_line_entries(base, factor)
            for size in region_sizes or [base["region_lines"]]:
                _, config = budget_capacities(dict(base, region_lines=size), mode, line_entries)
                if pool(config):
                    entries = config["dual_pool_entries"]
                    sets = entries // config["dual_pool_ways"]
                    tables = f"P {entries} ({pool_slot_bits(config, sets)}-bit slots)"
                else:
                    entries = config["directory_line_entries"]
                    tables = f"{entries} / {config['directory_region_entries']}"
                cells.append([f"{ROLE_MODES[mode]}, {mode}", label, size, tables, cpu_lines,
                              "short" if entries < cpu_lines else ""])
    return cells


def role_lines(entries, raw_by_key):
    """Each role mode beside its base mode at the same grant, budget and R (docs/metrics.md, Region
    owner role counters), with the label every such table carries."""
    roles = [e for e in entries if e["mode"] in ROLE_MODES]
    if not roles:
        return []

    def per_1k(entry, names):
        return " / ".join(fmt(entry[f"{name}_per_1k_median"]) or "-" for name in names)

    heads = run_heads(roles) + [
        "L / E or P", "misses", "coherence-caused misses", "line evictions", "region evictions", "messages",
        "link crossings (cpu / accelerator)", "mem reads", "mem writes", "modeled cycles / op",
        "region entries (cpu / accelerator owner)", "splits by cpu (cpu / accelerator owner)",
        "splits by accelerator (cpu / accelerator owner)", "transfers by cpu (cpu / accelerator owner)",
        "transfers by accelerator (cpu / accelerator owner)", "line allocations without a split",
        "CPU dir.-repl. misses", "CPU split-repl. misses",
        "accelerator back-invalidations (by cpu / accelerator)"]
    rows = []
    for entry in roles:
        beside = [e for e in entries if e["mode"] == ROLE_MODES[entry["mode"]]
                  and e["read_grant"] == entry["read_grant"] and e["budget"] == entry["budget"]
                  and e.get("region_lines", "") == entry.get("region_lines", "")]
        for e in beside + [entry]:
            rows.append(run_cells(e) + [table_sizes(raw_by_key[group_key(e)])]
                        + [fmt(e[f"{metric}_per_1k_median"]) for metric in (
                            "cache_misses.total", "coherence_caused_misses", "line_directory_evictions",
                            "region_directory_evictions", "messages.total")]
                        + [per_1k(e, [f"accelerator_link.{role}.messages.total" for role in ROLES])]
                        + [fmt(e[f"{metric}_per_1k_median"]) for metric in ("memory_line_reads", "memory_line_writes")]
                        + [fmt(e["modeled_cycles_per_op_median"]),
                           per_1k(e, [f"region_entry_allocations_by_role.{role}" for role in ROLES])]
                        + [per_1k(e, [f"{key}.{role}.{owner}" for owner in OWNERS])
                           for key in ("splits_by_role", "split_owner_transfers_by_role") for role in ROLES]
                        + [per_1k(e, [UNSPLIT_LINE_ALLOCATIONS])]
                        + [per_1k(e, [name]) for name in CPU_REPLACEMENT_MISSES]
                        + [per_1k(e, [f"accelerator_back_invalidations.{role}" for role in ROLES])])
    grants = ", ".join(dict.fromkeys(e["read_grant"] for e in roles))
    return (["Region entries for accelerators only, each role mode beside its base mode at the same grant, budget, "
             "R and tables (per 1,000 records; link crossings per 1,000 of each role's own records). Splits and transfers are by the requester's role, each cell split by the region owner's "
             "role; a transfer is a split whose line moved from the owner's region entry. Read the short rows of "
             "the capacity table above with the CPU misses on replaced entries. No column decides alone. "
             f"Read grant: {grants}. {ROLE_LABEL}", ""] + table(heads, rows))


def skew_lines(entries):
    """dual_pool_merge_hash beside the skewed pool modes, if the experiment has one."""
    rows = [e for e in entries if e["mode"] in ("dual_pool_merge_hash", *SKEW_MODES)]
    if not any(e["mode"] in SKEW_MODES for e in rows):
        return []
    cells = [run_cells(entry) + [fmt(entry.get(column)) for _, column in SKEW_HEADLINE] for entry in rows]
    return ([f"Skewed pool: dual_pool_merge with a different hashed row in each way, at the hashed pool's P "
             f"(`_relocate`: a one-move relocation walk). Walk columns are per 1,000 records. {SKEW_LABELS}", ""]
            + table(run_heads(rows) + [h for h, _ in SKEW_HEADLINE], cells))


def smallest_sufficient_lines(entries):
    """One row per read grant (and region size, with region_sizes): each mode's smallest
    sufficient budget, with both medians and, for the other modes, line mode's median at its
    largest budget. Line mode has no region size, so it repeats on every R's row."""
    sweeps = {}
    for entry in entries:
        if entry["budget"] != "":
            sweeps.setdefault(entry["read_grant"], {}).setdefault(
                (entry["mode"], entry.get("region_lines", "")), []).append(entry)
    if not sweeps:
        return []
    modes = list(dict.fromkeys(e["mode"] for e in entries if e["budget"] != ""))
    sized = "region_lines" in entries[0]
    sizes = sorted({e["region_lines"] for e in entries if sized and e["region_lines"] != ""}) or [""]
    cells = []
    for grant, by_mode in sweeps.items():
        largest = {key: max(sweep, key=lambda e: e["budget_factor"]) for key, sweep in by_mode.items()}
        for size in sizes:
            cells.append([grant] + ([size] if sized else [])
                         + [smallest_sufficient_cell(by_mode, largest, mode, "" if mode in REGIONLESS else size)
                            for mode in modes])
    return (["Smallest sufficient budget (coherence-caused misses there; at the mode's largest budget, "
             "and line mode's there). A mode's sufficient budget says where its own misses stop "
             "falling, not that it beats line mode: compare the misses.", ""]
            + table(["grant"] + (["R"] if sized else []) + modes, cells))


def smallest_sufficient_cell(by_mode, largest, mode, size):
    key = (mode, size)
    if key not in by_mode:
        return "no answer (no runs)"
    sweep, top = by_mode[key], largest[key]
    line = largest.get(("line", ""))
    if sweep[0]["smallest_sufficient_incomplete"]:
        return f"no answer ({sweep[0]['smallest_sufficient_incomplete']})"
    chosen = next(e for e in sweep if e["budget"] == top["smallest_sufficient_budget"])
    cell = (f"{chosen['budget']} ({fmt(chosen['coherence_caused_misses_per_1k_median'])}; "
            f"{top['budget']}: {fmt(top['coherence_caused_misses_per_1k_median'])}")
    if mode != "line" and line and not line["smallest_sufficient_incomplete"]:
        cell += f" vs line {fmt(line['coherence_caused_misses_per_1k_median'])}"
    return cell + ")"


def software_lines(software, line_entries):
    """Software's own maintenance counts, then software over line mode at each grant and budget."""
    own = ", ".join(f"{name} {fmt(software[f'{metric}_per_1k_median'])}" for name, metric in (
        ("handoffs", "handoff_ops"), ("HANDOFF invalidations", "invalidated_lines.software"),
        ("HANDOFF flushes", "dirty_writeback_lines.software")))
    cells = [[line["read_grant"], line["budget"]]
             + [fmt(ratio(software[f"{metric}_per_1k_median"], line[f"{metric}_per_1k_median"]))
                for _, metric in SOFTWARE_VERSUS_LINE] for line in line_entries]
    name = ("Software" if software["mode"] == SOFTWARE else f"`{software['mode']}` (non-coherent DMA)"
            if software["mode"] == SOFTWARE_UNCACHED
            else f"`{software['mode']}` (non-coherent DMA beside the tracked accelerators' software caches)")
    return ([f"{name} per 1,000 records: {own}. {name} over line mode (blank where line "
             "mode's median is 0). Software has no permission misses, so the data-miss ratio "
             "leaves out line mode's permission misses:", ""]
            + table(["line grant", "line budget"] + [h for h, _ in SOFTWARE_VERSUS_LINE], cells))


def range_policy_lines(entries):
    """Each range-policy row beside its base mode at the same grant and budget and beside
    software (docs/metrics.md, Range policy counters), with the labels every such table
    carries. A row whose runs use one declared policy alone is marked: it equals another run."""
    ranges = [e for e in entries if e["mode"] in RANGE_MODES]
    if not ranges:
        return []
    software = [e for e in entries if e["mode"] == SOFTWARE]
    heads = ["mode", "read grant", "budget", "misses", "directory evictions", "messages", "logical bytes",
             "memory reads", "memory writes", "link crossings (cpu / accelerator)", "modeled cycles / op",
             "tracked line share"]
    rows = []
    for entry in ranges:
        base_mode = RANGE_MODES[entry["mode"]]
        equal = {"software": "software", "uncached": f"{base_mode}_uncached",
                 "hardware": base_mode}.get(entry["ranges_single_policy"])
        label = f"{entry['mode']} (equal to {equal})" if equal else entry["mode"]
        base = [e for e in entries if e["mode"] == base_mode and e["read_grant"] == entry["read_grant"]
                and e["budget"] == entry["budget"]]
        for e, name in [(entry, label)] + [(b, b["mode"]) for b in base] + [(s, s["mode"]) for s in software]:
            crossings = " / ".join(fmt(e[f"accelerator_link.{role}.messages.total_per_1k_median"]) or "-"
                                   for role in ROLES)
            rows.append([name, e["read_grant"] or "-", e["budget"] or "-"]
                        + [fmt(e[f"{metric}_per_1k_median"]) for metric in (
                            "cache_misses.total", "directory_evictions.total", "messages.total",
                            "logical_bytes.total", "memory_line_reads", "memory_line_writes")]
                        + [crossings, fmt(e["modeled_cycles_per_op_median"]), fmt(e["tracked_line_share_median"])])
    return (["Range policies, each beside its base mode and software (per 1,000 records; link crossings per "
             "1,000 of each role's own records; modeled cycles include the software cost C of the software "
             "ranges). Software mode and the software ranges both assume best-case handoffs, so no column "
             "decides alone and no row is read as hardware beating software, or the reverse. "
             f"{RANGE_LABELS}", ""] + table(heads, rows))


def mixed_lines(entries, mixed_agents):
    """Each _mixed row beside its base mode and its _uncached mode at the same grant and budget,
    and software_mixed beside software and software_uncached (docs/metrics.md, Untracked
    accelerator counters), with the label every such table carries. mixed_agents is (K, X)."""
    mixed = [e for e in entries if e["mode"] in MIXED_MODES or e["mode"] == SOFTWARE_MIXED]
    if not mixed:
        return []
    heads = ["mode", "read grant", "budget", "messages", "logical bytes", "memory reads", "memory writes",
             "link crossings (cpu / accelerator)", "modeled cycles / op"]
    rows = []
    for entry in mixed:
        if entry["mode"] == SOFTWARE_MIXED:
            beside = [e for e in entries if e["mode"] in (SOFTWARE, SOFTWARE_UNCACHED)]
        else:
            base_mode = MIXED_MODES[entry["mode"]]
            beside = [e for e in entries if e["mode"] in (base_mode, f"{base_mode}_uncached")
                      and e["read_grant"] == entry["read_grant"] and e["budget"] == entry["budget"]
                      and e.get("region_lines", "") == entry.get("region_lines", "")]
        for e in [entry] + beside:
            crossings = " / ".join(fmt(e[f"accelerator_link.{role}.messages.total_per_1k_median"]) or "-"
                                   for role in ROLES)
            rows.append([e["mode"], e["read_grant"] or "-", e["budget"] or "-"]
                        + [fmt(e[f"{metric}_per_1k_median"]) for metric in (
                            "messages.total", "logical_bytes.total", "memory_line_reads", "memory_line_writes")]
                        + [crossings, fmt(e["modeled_cycles_per_op_median"])])
    k, x = mixed_agents
    return (["Tracked and untracked accelerators together, each `_mixed` row beside its base mode and its "
             "`_uncached` mode, and `software_mixed` beside `software` and `software_uncached` (per 1,000 "
             "records; link crossings per 1,000 of each role's own records; modeled cycles include the software "
             "cost C in the software rows). Misses cannot rank these rows, and software mode assumes best-case "
             "handoffs, so no column decides alone and no row is read as hardware beating software, or the "
             f"reverse. {MIXED_LABEL.format(k=k, x=x)}", ""] + table(heads, rows))


def broadcast_lines(entries):
    """The broadcast baseline per read grant (docs/metrics.md, comparison summaries): its probes
    and unnecessary shares, then broadcast over line mode at each budget of that grant."""
    text = []
    for broadcast in (e for e in entries if e["mode"] == BROADCAST):
        grant = broadcast["read_grant"]
        own = ", ".join(f"{name} {fmt(broadcast[column]) or '-'}" for name, column in (
            ("probes", "coherence_probes_per_1k_median"), ("empty probes", "empty_probe_targets_per_1k_median"),
            ("unnecessary probe share", f"{PROBE_SHARE}_median"),
            ("per-request share", "oracle_line_private_share_median")))
        cells = [[line["budget"]] + [fmt(ratio(broadcast[f"{metric}_per_1k_median"], line[f"{metric}_per_1k_median"]))
                                     for _, metric in BROADCAST_VERSUS_LINE]
                 for line in entries if line["mode"] == "line" and line["read_grant"] == grant]
        text += [f"Broadcast baseline, {grant} (medians): {own}. The probe share is empty probes over its probes, "
                 "counting messages; a ProbeS to an S holder answers held, so it counts as needed although a "
                 "line directory sends none there. The per-request share is the misses no other cache could "
                 "answer, Cantin et al.'s (ISCA 2005) unnecessary broadcasts per request."
                 + (" Broadcast over line mode (blank where line mode's median is 0):" if cells else ""), ""]
        if cells:
            text += table(["line budget"] + [h for h, _ in BROADCAST_VERSUS_LINE], cells)
    return text


def switch_lines(entries, rows, profiled_wanted):
    """One workload's Mode switching section (docs/metrics.md, Mode switch counters), with its
    labels: per read grant, budget and R, the best single base mode, the free oracle bound and the
    switch modes. Each ratio is per seed, over that seed's best single base mode's total misses,
    then its median, min and max over seeds. entries and rows are the workload's summary entries
    and raw rows."""
    switched = [r for r in rows if r["mode"] in SWITCH_MODES]
    if not switched:
        return []

    def total(row):
        return row["cache_data_misses"] + row["cache_permission_misses"]

    def per_1k(count, row):
        operations = row["read_ops"] + row["write_ops"]
        return 1000 * count / operations if operations else None

    def ratios(values):
        stats = spread(values)
        return f"{fmt(stats['median'])} [{fmt(stats['min'])}, {fmt(stats['max'])}]" if values else "-"

    def where(row):
        return row["read_grant"], row["budget"], row.get("region_lines", "")

    raw = {(r["mode"], *where(r), r["seed"]): r for r in rows}
    keyed = {group_key(e): e for e in entries}
    body = []
    for grant, budget, size in dict.fromkeys(map(where, switched)):
        def base(mode, seed=None):
            r = "" if mode == "line" else size  # line mode runs once, at every R
            return (raw.get((mode, grant, budget, r, seed)) if seed is not None
                    else keyed.get((rows[0]["workload"], mode, grant, budget, r)))
        seeds = sorted({r["seed"] for r in switched if where(r) == (grant, budget, size)})
        best = {}
        for seed in seeds:
            totals = [total(row) for row in (base(m, seed) for m in MODES) if row]
            best[seed] = min(totals) if len(totals) == len(MODES) and min(totals) else None
        singles = [base(m) for m in MODES if base(m)]
        single = min(singles, key=lambda e: e["cache_misses.total_per_1k_median"], default=None)
        lead = [grant or "-", budget or "-"] + ([size or "-"] if "region_lines" in rows[0] else []) + [
            single["mode"] if single else "-", fmt(single["cache_misses.total_per_1k_median"]) if single else "-"]
        bounds = {s: raw[(m, grant, budget, size, s)]["oracle_bound_misses"] for m in SWITCH_MODES
                  for s in seeds if (m, grant, budget, size, s) in raw}
        bound_rows = {s: raw.get((SWITCH_ORACLE, grant, budget, size, s)) or raw.get(
            (SWITCH_PROFILED, grant, budget, size, s)) for s in bounds}
        body.append(lead + ["oracle bound", fmt(spread([per_1k(bounds[s], bound_rows[s]) for s in bounds])["median"]),
                            ratios([bounds[s] / best[s] for s in bounds if best.get(s)])] + ["-"] * 8)
        for mode in SWITCH_MODES:
            members = {s: raw[(mode, grant, budget, size, s)] for s in seeds if (mode, grant, budget, size, s) in raw}
            entry = keyed.get((rows[0]["workload"], mode, grant, budget, size))
            if not members or not entry:
                continue
            agreement = [letter_agreement(row["mode_schedule"], raw[(SWITCH_ORACLE, grant, budget, size, s)]
                                          ["mode_schedule"])
                         for s, row in members.items() if mode == SWITCH_PROFILED
                         and (SWITCH_ORACLE, grant, budget, size, s) in raw]
            recalls = [per_1k(sum(row[f"mode_switch.traffic_by_link.{link}.messages"] for link in LINKS), row)
                       for row in members.values()]
            body.append(lead + [
                f"`{mode}`", fmt(entry["cache_misses.total_per_1k_median"]),
                ratios([total(row) / best[s] for s, row in members.items() if best.get(s)]),
                fmt(spread([row["mode_switch.switches"] for row in members.values()])["median"]),
                fmt(entry["data_miss_causes.mode_switch_per_1k_median"]), fmt(spread(recalls)["median"]),
                fmt(entry["modeled_cycles_per_op_median"]), fmt(entry["modeled_cycles_per_op_without_recall_median"]),
                f"{fmt(entry['modeled_cycles_per_op_sweep_min'])}-{fmt(entry['modeled_cycles_per_op_sweep_max'])}",
                fmt(spread(agreement)["median"]) if agreement else "-",
                ", ".join(dict.fromkeys(row["profile_source"] for row in members.values() if row["profile_source"]))
                or "-"])
    heads = (["grant", "budget"] + (["R"] if "region_lines" in rows[0] else [])
             + ["best single mode", "its misses / 1k", "row", "misses / 1k", "ratio to best single, median [min, max]",
                "switches", "mode_switch misses / 1k", "recall messages / 1k", "cycles / op", "without recall",
                "cycles / op sweep", "profile agreement", "profile source"])
    text = ["### Mode switching", "", *(f"- {label}" for label in SWITCH_LABELS), ""] + table(heads, body)
    if profiled_wanted and not any(r["mode"] == SWITCH_PROFILED for r in switched):
        first = switched[0]
        why = ("no profile_from source" if not first["synthetic"]
               else "its profile source's records, values left out, equal its own (a seed-invariant workload), "
                    "or it has one seed")
        text += [f"No `{SWITCH_PROFILED}` run for {first['workload']}: {why}.", ""]
    return text


def git_state():
    state = {"commit": None, "modified": None}
    try:
        def git(*arguments):
            return subprocess.run(["git", *arguments], cwd=ROOT, capture_output=True, text=True,
                                  check=True).stdout.strip()
        state["commit"] = git("rev-parse", "HEAD")
        state["modified"] = bool(git("status", "--porcelain"))
    except (OSError, subprocess.CalledProcessError):
        pass
    return state


def write_tables(results_dir, experiment, rows, failures, command, seed_invariant=()):
    """raw.csv, summary.csv, deciders_by_cell.csv, deciders.csv and summary.md of the rows;
    nothing when there are none."""
    if not rows:
        return
    threshold, seeds = experiment["sufficient_threshold"], len(experiment["seeds"])
    base = read_flat_config(ROOT / experiment["base_config"])
    coefficients = latency_estimate.load_coefficients(latency_estimate.COEFFICIENTS_FILE)
    summary = summarize(rows, threshold, experiment["budgets"], seeds, seed_invariant, base, coefficients)
    by_cell, aggregates = decider_tables(summary, rows, latency_estimate.sweep_settings(coefficients))
    no_software = ([w for w in experiment["workloads"] if not has_software_trace(w)]
                   if SOFTWARE in experiment["modes"] else [])
    capacities = role_capacities(base, experiment["budgets"], experiment["region_sizes"],
                                 [m for m in ROLE_MODES if any(r["mode"] == m for r in rows)])
    write_csv(results_dir / "raw.csv", rows)
    write_csv(results_dir / "summary.csv", summary)
    write_csv(results_dir / "deciders_by_cell.csv", by_cell)
    write_csv(results_dir / "deciders.csv", aggregates)
    (results_dir / "summary.md").write_text(
        summary_markdown(results_dir.name, command, rows, summary, failures, threshold, no_software,
                         seed_invariant, seeds, aggregates,
                         (experiment["tracked_accel_agents"], base["agent_count"] - base["cpu_agents"]), capacities,
                         SWITCH_PROFILED in experiment["modes"]),
        encoding="utf-8")


def write_results(results_dir, experiment_path, experiment, outcomes, command, args, timing):
    results_dir.mkdir(parents=True, exist_ok=True)
    successes = [o for o in outcomes if "result" in o]
    failures = [o["failure"] for o in outcomes if "failure" in o]
    write_tables(results_dir, experiment, [raw_row(o) for o in successes], failures, command)
    name = results_dir.name
    shutil.copyfile(experiment_path, results_dir / "experiment.yml")
    build_info = Path(args.build_info).read_bytes()
    details = {
        "experiment": {"name": name, "path": str(experiment_path),
                       "sha256": hashlib.sha256(Path(experiment_path).read_bytes()).hexdigest()},
        "command": command, "backend": "model",
        "synthetic": {w: True for w in experiment["workloads"]} | {r: False for r in experiment["real_traces"]},
        "full_check_every": experiment["full_check_every"], "jobs": args.jobs,
        "warmup_records": experiment["warmup_records"], "timeseries_every": experiment["timeseries_every"],
        "runs": len(outcomes), "completed": len(successes), "failures": failures,
        "started_utc": timing["started"], "wall_seconds": round(timing["wall"], 1),
        "python": platform.python_version(), "git": git_state(),
        "model_binary": display_path(args.original_binary),
        "model_build_info_sha256": hashlib.sha256(build_info).hexdigest(),
        "model_build_info": json.loads(build_info),
        "per_run_details": "each result.json (raw.csv result_path) has the run's provenance",
    }
    (results_dir / "run-details.json").write_text(
        json.dumps(details, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return len(successes), failures


def added_column(column):
    """Whether a raw.csv column is one that files saved before it existed lack
    (docs/metrics.md, comparison summaries)."""
    return (column in ZERO_IF_MISSING + BLANK_IF_MISSING + OCCUPANCY_COUNTERS + SWITCH_COLUMNS
            + ("tracked_cache_lines", "dual_region_owner")
            or column.startswith(NC_TRAFFIC + (ROLE_PREFIX, POLICY_PREFIX) + LINK_PREFIXES + OWNER_ROLE_PREFIXES))


def added_columns():
    """Every column added_column names, so that a file saved without any of them still gets
    each one (by missing_value), not only those another file has."""
    traffic = [f"{prefix}{cause}.{count}" for prefix in NC_TRAFFIC for cause in CAUSES + ("prefetch",)
               for count in ("messages", "control_bytes", "payload_bytes", "logical_bytes")]
    roles = [f"{ROLE_PREFIX}{role}.{key}" for role in ROLES
             for key in ("read_ops", "write_ops", "cache_data_misses", "cache_permission_misses",
                         "directory_demand_lookups", *(f"data_miss_causes.{c}" for c in DATA_MISS_CAUSES),
                         *(f"permission_miss_causes.{c}" for c in PERMISSION_MISS_CAUSES))]
    links = [f"accelerator_link.{role}.{link}.{count}" for role in ROLES for link in LINKS
             for count in ("messages", "payload_bytes", "logical_bytes")]
    links += [f"accelerator_back_invalidations.{role}" for role in ROLES]
    declared = [f"{POLICY_PREFIX}{policy}.{key}" for policy in DECLARED_POLICIES for key in POLICY_COUNTERS]
    declared.append(f"{POLICY_PREFIX}software_handoff_ops")
    return (*ZERO_IF_MISSING, *BLANK_IF_MISSING, *OCCUPANCY_COUNTERS, "tracked_cache_lines", "dual_region_owner",
            *traffic, *roles, *links, *declared, *OWNER_ROLE_COUNTERS, *SWITCH_COLUMNS)


def missing_value(column, row, base):
    """An added column's value in a file saved without it. A run before the uncached and
    self-invalidating accelerators made no such access, and its directory tracked every
    cache (none in a mode without a directory), and any agent could own a region entry; the
    oracle, occupancy, role, accelerator link, declared-policy and region owner role counters
    measure what an old run had but did not count, so they are blank. Mode switching did not
    exist, so an old run switched nothing and its switch columns are blank."""
    if column.endswith("data_miss_causes.mode_switch"):
        return 0
    if (column in BLANK_IF_MISSING + OCCUPANCY_COUNTERS + SWITCH_COLUMNS
            or column.startswith((ROLE_PREFIX, POLICY_PREFIX) + LINK_PREFIXES + OWNER_ROLE_PREFIXES)):
        return ""
    if column == "tracked_cache_lines":
        return 0 if row["mode"] in NO_DIRECTORY_MODES else cached_lines(base)
    if column == "dual_region_owner":
        return "any"
    return 0


def read_saved_rows(paths, experiment, base):
    """The rows of saved raw.csv files together, in the experiment's workload order.

    A file without region_lines predates region_sizes, so each of its runs used the base
    config's region size: with region_sizes in the experiment its rows get that R (blank for
    line and software). The files must have the same columns, apart from the added columns of
    added_column, which a file without them gets by missing_value; no run may appear twice.
    """
    sized = bool(experiment["region_sizes"])
    order = {name: i for i, name in enumerate(experiment["workloads"] + experiment["real_traces"])}
    rows, seen, columns, added = [], set(), None, dict.fromkeys(added_columns())
    for path in paths:
        with open(path, newline="", encoding="utf-8") as handle:
            reader = csv.DictReader(handle)
            file_rows = list(reader)
            file_columns = [c for c in reader.fieldnames or []
                            if c not in ("region_lines", "warmup_records", "cxl_home") and not added_column(c)]
            added |= dict.fromkeys(c for c in reader.fieldnames or [] if added_column(c))
        if columns is None:
            columns = file_columns
        elif set(file_columns) != set(columns):
            raise ValueError(f"{path} has other columns than {paths[0]}: "
                             f"{sorted(set(file_columns) ^ set(columns))}")
        has_size = "region_lines" in (reader.fieldnames or [])
        if has_size and not sized:
            raise ValueError(f"{path} has region_lines, but the experiment has no region_sizes")
        for text_row in file_rows:
            row = {}
            for column, text in text_row.items():
                row[column] = raw_value(column, text)
                if column == "budget_bits" and sized and not has_size:
                    row["region_lines"] = ("" if row["mode"] in REGIONLESS + (SOFTWARE, SOFTWARE_UNCACHED, SOFTWARE_MIXED)
                                           else base["region_lines"])
                # A file without the column predates the warm-up, so it counted every record.
                if column == "full_check_every" and "warmup_records" not in text_row:
                    row["warmup_records"] = 0
            # A file with the CXL count but no placement predates it, so it is host-homed.
            if "cxl_traffic.requests" in text_row and "cxl_home" not in text_row:
                row["cxl_home"] = "host"
            # A file without the region fill's, the probe filters' or the non-inclusive
            # filter's summary columns predates them, so it read no fill line, filtered
            # no grant, skipped or cleared nothing, and hid nothing.
            for name in ("traffic_by_opcode.MemRead.prefetch.messages", "unused_prefetched_lines",
                         "bypass.bypass_grants_filtered", "bypass.bypass_filter_skips",
                         "bypass.bypass_filter_clears", "hidden_filter_bits", *HIDDEN_PER_1K):
                row.setdefault(name, 0)
            if row["workload"] not in order:
                raise ValueError(f"{path}: workload {row['workload']} is not in the experiment")
            key = group_key(row) + (row["seed"],)
            if key in seen:
                raise ValueError(f"{path}: the run {'/'.join(map(str, key))} is in the files twice")
            seen.add(key)
            rows.append(row)
    for row in rows:
        for column in added:
            if column not in row:
                row[column] = missing_value(column, row, base)
    if len({row["warmup_records"] for row in rows}) > 1:
        raise ValueError("the raw.csv files have runs with different warmup_records")
    if len({row.get("cxl_home") for row in rows}) > 1:
        raise ValueError("the raw.csv files have runs with different cxl_home")
    rows.sort(key=lambda r: order[r["workload"]])
    return rows


def summarize_saved(raw_paths, experiment_path, results_root, command):
    """Write summary.csv and summary.md, with the merged raw.csv, from saved raw.csv files.

    A synthetic workload with one seed in the rows, where the experiment has several, is
    taken as choosing no addresses by seed: its one seed stands for all of them.
    """
    experiment = load_experiment(experiment_path)
    base = read_flat_config(ROOT / experiment["base_config"])
    rows = read_saved_rows(raw_paths, experiment, base)
    if not rows:
        raise ValueError("the raw.csv files have no rows")
    seeds_of = {}
    for row in rows:
        if row["synthetic"]:
            seeds_of.setdefault(row["workload"], set()).add(row["seed"])
    seed_invariant = ([w for w, s in seeds_of.items() if len(s) == 1]
                      if len(experiment["seeds"]) > 1 else [])
    sources, failures = [], []
    for path in map(Path, raw_paths):
        details_path = path.parent / "run-details.json"
        details = json.loads(details_path.read_text(encoding="utf-8")) if details_path.is_file() else None
        failures += details["failures"] if details else []
        sources.append({"raw_csv": str(path.resolve()), "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                        "run_details": details})
    results_dir = Path(results_root) / Path(experiment_path).stem
    results_dir.mkdir(parents=True, exist_ok=True)
    write_tables(results_dir, experiment, rows, failures, command, seed_invariant)
    shutil.copyfile(experiment_path, results_dir / "experiment.yml")
    details = {"experiment": {"name": results_dir.name, "path": str(experiment_path),
                              "sha256": hashlib.sha256(Path(experiment_path).read_bytes()).hexdigest()},
               "command": command, "summarized_from": sources, "seed_invariant": seed_invariant,
               "python": platform.python_version(), "git": git_state()}
    (results_dir / "run-details.json").write_text(
        json.dumps(details, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return results_dir, len(rows), seed_invariant


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--experiment", required=True)
    parser.add_argument("--binary", help="model_runner (required unless --summarize-from)")
    parser.add_argument("--build-info", help="its build manifest (required unless --summarize-from)")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--work-root", default="runs/compare")
    parser.add_argument("--results-root", default="results")
    parser.add_argument("--real-trace-root", default="runs/real")
    parser.add_argument("--summarize-from", nargs="+", metavar="RAW_CSV",
                        help="summarize these saved raw.csv files instead of running")
    args = parser.parse_args(argv)
    argv = sys.argv[1:] if argv is None else argv
    command = shlex.join(["python", "scripts/compare_modes.py", *argv])
    if args.summarize_from:
        try:
            results_dir, count, seed_invariant = summarize_saved(
                args.summarize_from, args.experiment, args.results_root, command)
        except (OSError, ValueError) as error:
            sys.exit(f"compare_modes.py: {error}")
        print(f"summarized {count} saved runs into {results_dir}"
              + (f"; one seed stands for all in {', '.join(seed_invariant)}" if seed_invariant else ""))
        return 0
    if not (args.binary and args.build_info):
        parser.error("--binary and --build-info are required unless --summarize-from is given")
    # Each job runs one single-threaded generator or model process: at most 8 of
    # them, on the same 8 CPUs as the RTL regression, so the two together stay
    # within the lab machine's 8 cores (AGENTS.md "Concurrent agents").
    if not 1 <= args.jobs <= rtl_test.MAX_JOBS:
        parser.error(f"--jobs takes 1 to {rtl_test.MAX_JOBS}")
    if rtl_test.pin_process() is None:
        parser.error(f"could not pin to {rtl_test.MAX_JOBS} CPUs")

    try:
        experiment = load_experiment(args.experiment)
        base_config_path = ROOT / experiment["base_config"]
        base = read_flat_config(base_config_path)
        # Before anything is deleted: a real trace may be missing, or a budget too small.
        real = load_real_traces(experiment["real_traces"], Path(args.real_trace_root), base)
        runs = expand(experiment, base, real)
    except ValueError as error:
        sys.exit(f"compare_modes.py: {error}")
    name = Path(args.experiment).stem
    work = Path(args.work_root).resolve() / name
    shutil.rmtree(work, ignore_errors=True)  # generated output only; runs are never reused
    for sub in ("traces", "configs", "model"):
        (work / sub).mkdir(parents=True)
    args.binary, args.build_info = str(Path(args.binary).resolve()), str(Path(args.build_info).resolve())
    args.original_binary = args.binary
    # One private copy for the whole experiment: a rebuild mid-comparison cannot
    # change the binary the runs use. Each run still checks its hash against the
    # build manifest (run_model.py --shared-binary).
    shared = work / "model_runner"
    shutil.copyfile(args.binary, shared)
    shared.chmod(0o700)
    args.binary = str(shared)

    started = datetime.datetime.now(datetime.timezone.utc)
    clock = time.monotonic()
    outcomes = run_experiment(experiment, runs, base_config_path, args, work, real)
    timing = {"started": started.isoformat(timespec="seconds"), "wall": time.monotonic() - clock}
    completed, failures = write_results(Path(args.results_root) / name, Path(args.experiment),
                                        experiment, outcomes, command, args, timing)
    print(f"{completed} of {len(outcomes)} runs completed in {timing['wall']:.1f} s; "
          f"results in {Path(args.results_root) / name}")
    for failure in failures:
        print(f"FAILED {failure['run_id']}: {failure['stage']}: {failure['message']}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
