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
recently-split filter off. Every other mode runs with the probe
filters off. The modes region_buffer and region_buffer_charged are coarse region mode with
region buffer tables of that size: region_buffer keeps them outside the budget,
and region_buffer_charged sizes its region table within the budget less them.
The mode region_sectored is region mode with sectored entries (region_entry:
sectored), sized like region mode with its larger entry; plain region is coarse.
The mode region_fill is coarse region mode with region_fill: region at region
mode's tables; every other directory mode runs with region_fill: none.
The modes line_hidden and dual_hidden are line and dual mode with the non-inclusive
filter of the experiment's hidden_filter_buckets and hidden_filter_counter_bits, whose
F = buckets * bits count in tracking_bits: line_hidden gets the largest line table within
B - F, dual_hidden each table within (B - F) / 2. Every other mode runs with the filter
off, and line_hidden, like line, runs once with region_sizes. The modes dual_merge, dual_pool and dual_pool_merge are dual mode with lazy merge
on dual's tables, and with the shared pool, which takes the most whole sets of
the base line table's ways within all of B. The modes dual_pool_hash and
dual_pool_merge_hash are dual_pool and dual_pool_merge with dual_pool_index: hash
at the same pool; a budget at which that pool's set count is not a power of two
stops the experiment before any run. The modes dual_region_probe, dual_pool_region_probe
and dual_pool_merge_region_probe are dual, dual_pool and dual_pool_merge with
region_victim_probe: region at the same tables; every other mode runs with per_line.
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
                 "dual_pool_entries", "dual_pool_ways", "dual_pool_index", "region_victim_probe", "region_fill",
                 "bypass_resync", "bypass_filter_bits", "split_filter_bits", "split_filter_period", "filter_hashes", "hidden_filter_buckets",
                 "hidden_filter_counter_bits", "seed")
EXPERIMENT_KEYS = {"base_config", "modes", "read_grants", "budgets", "full_check_every"}
# seeds is required only with workloads; a real-only experiment runs each trace once.
OPTIONAL_EXPERIMENT_KEYS = {"sufficient_threshold": 0.05, "owner_bypass_entries": 0, "owner_bypass_ways": 1,
                            "dual_line_shares": [], "workloads": [], "real_traces": [], "seeds": [],
                            "region_sizes": [], "warmup_records": 0, "timeseries_every": 0,
                            "split_filter_bits": 0, "split_filter_period": 1, "bypass_filter_sizes": [],
                            "hidden_filter_buckets": 0, "hidden_filter_counter_bits": 4,
                            "cxl_traffic": False}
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
# region mode's tables, since the fill adds no bits. Every other directory mode runs
# without it.
REGION_FILL = "region_fill"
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
POOL_MODES = ("dual_pool", "dual_pool_merge", "dual_pool_hash", "dual_pool_merge_hash", "dual_pool_region_probe",
              "dual_pool_merge_region_probe")
HASH_MODES = ("dual_pool_hash", "dual_pool_merge_hash")
MERGE_MODES = ("dual_merge", "dual_pool_merge", "dual_pool_merge_hash", "dual_pool_merge_region_probe")
VARIANT_MODES = ("dual_merge",) + POOL_MODES + ("dual_region_probe",)
# Broadcast mode (decision 0018): no directory, so no budget; it runs once per workload,
# seed and read grant, with every directory option off.
BROADCAST = "broadcast"
# The modes whose runs are region, software or broadcast configurations, which the CXL
# traffic count does not support (docs/metrics.md, Modeled CXL.cache traffic).
NOT_LINE_OR_DUAL_MODES = ("region", SECTORED, REGION_FILL, "software", BROADCAST) + REGION_BUFFER_MODES
LINE_SHARE = "dual_line"
VARIANT_OFF = {"dual_merge": "none", "dual_pool_entries": 0, "dual_pool_ways": 1, "dual_pool_index": "modulo"}
# Line and dual mode with the non-inclusive filter of the experiment's hidden_filter_buckets
# and hidden_filter_counter_bits (docs/metrics.md, Non-inclusive filter storage), its
# F = buckets * bits charged: the tables fit within B - F. Every other mode runs with
# the filter off. line_hidden, like line, has no regions.
HIDDEN_MODES = ("line_hidden", "dual_hidden")
HIDDEN_FILTER_OFF = {"hidden_filter_buckets": 0, "hidden_filter_counter_bits": 4}
REGIONLESS = ("line", "line_hidden")
SOFTWARE = "software"
READ_GRANTS = ("shared", "exclusive")
# random is a stress test without the handoffs software mode needs (decision 0007 row 15).
NO_SOFTWARE_PATTERNS = ("random",)
CAUSES = ("coherence", "cache_replacement", "directory_replacement", "split_replacement",
          "software")
LINKS = ("cache_to_directory", "directory_to_cache", "cache_to_cache", "directory_to_memory",
         "memory_to_directory")
DATA_MISS_CAUSES = ("cold", "cache_replacement", "coherence", "false_invalidation",
                    "directory_replacement", "split_replacement", "software")
PERMISSION_MISS_CAUSES = ("shared_grant", "coherence", "collateral_downgrade", "sharer_present",
                          "region_sharer")
# Coherence-caused misses (docs/metrics.md, comparison summaries): every cause but
# cold, the agent's own replacement, and its own shared grant. A self-invalidation is a
# HANDOFF's maintenance, like software.
COHERENCE_CAUSED = (
    *(f"data_miss_causes.{c}" for c in ("coherence", "false_invalidation", "directory_replacement",
                                         "split_replacement", "software", "self_invalidation")),
    *(f"permission_miss_causes.{c}" for c in ("coherence", "collateral_downgrade", "sharer_present",
                                               "region_sharer")),
)
# Modes with no directory, so no budget: never in a cell, never a cell's best other mode.
NO_DIRECTORY_MODES = (SOFTWARE, "software_uncached", BROADCAST)
# raw.csv columns added after files were saved without them (read_saved_rows). An old run
# could only have counted the first group, and the ReadNC, WriteNC, DataNC and AckNC
# traffic, as 0; it had what the oracle counters measure but did not count it.
ZERO_IF_MISSING = ("uncached_reads", "uncached_writes", "self_invalidated_lines",
                   "data_miss_causes.self_invalidation")
NC_TRAFFIC = tuple(f"traffic_by_opcode.{op}." for op in ("ReadNC", "WriteNC", "DataNC", "AckNC"))
BLANK_IF_MISSING = ("oracle_line_private_misses", "oracle_region_private_misses")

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
    "directory_lookups.total")), ("modeled_cycles_per_op", "modeled_cycles_per_op_median"))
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
    return mode in BYPASS_MODES or bloom_bits(mode) is not None


def cached_lines(config):
    """Lines in all agents' caches together: what a line table must track to cover them."""
    accelerators = config["agent_count"] - config["cpu_agents"]
    return config["cpu_agents"] * config["cpu_cache_lines"] + accelerators * config["accel_cache_lines"]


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
    share, bloom = line_share(mode), bloom_bits(mode)
    if (mode not in MODES + TABLE_MODES + VARIANT_MODES + HIDDEN_MODES + (SECTORED, REGION_FILL)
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
                             dual_pool_index="hash" if mode in HASH_MODES else "modulo"))
    elif mode == REGION_FILL:
        config = dict(base, mode="region", region_entry="coarse", **no_bypass, **VARIANT_OFF)
    elif mode in HIDDEN_MODES:
        config = dict(base, mode=mode.removesuffix("_hidden"), region_entry="coarse", **no_bypass, **VARIANT_OFF)
    else:
        config = dict(base, mode="dual" if share else mode, region_entry="coarse", **no_bypass, **VARIANT_OFF)
    config["region_fill"] = "region" if mode == REGION_FILL else "none"
    config["region_victim_probe"] = "region" if mode in REGION_PROBE_MODES else "per_line"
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
        if mode in HASH_MODES and sets & (sets - 1):
            raise ValueError(f"the pool's {sets} sets are not a power of two, which dual_pool_index: hash needs")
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
    choices("modes", MODES + TABLE_MODES + VARIANT_MODES + HIDDEN_MODES + (SECTORED, REGION_FILL, SOFTWARE, BROADCAST))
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
    if set(TABLE_MODES) & set(experiment["modes"]) and entries == 0:
        raise ValueError(f"{path}: {', '.join(TABLE_MODES)} need owner_bypass_entries")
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
    experiment has broadcast mode, and then its software run, if the experiment has
    software mode and the workload a software trace. No budget applies to either, so
    those fields are blank, as is software's read grant. Their inactive fields keep the
    base values; broadcast's directory options, which it rejects, are off. real is
    load_real_traces' result; the real traces come after the synthetic workloads.

    With region_sizes, line and line_hidden run once per grant and then every other mode
    once per region size, smallest first. Each run then has region_lines, blank for those
    two, broadcast and software: their storage (T_L, the line entry, or none) and their
    protocol have no regions. The budget is line mode's, so it is the same at every R.
    """
    experiment = OPTIONAL_EXPERIMENT_KEYS | experiment
    hardware_modes = ([m for m in experiment["modes"] if m not in (SOFTWARE, BROADCAST)]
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
    software = SOFTWARE in experiment["modes"]
    sources = [(w, experiment["seeds"], software and has_software_trace(w)) for w in experiment["workloads"]]
    # A real trace runs once, under its write-value seed (the model only records the
    # config seed). Its HANDOFFs are built in (workloads/real/README.md, HANDOFFs), so
    # software mode stays correct on it.
    sources += [(name, [trace["manifest"]["seed"]], software) for name, trace in (real or {}).items()]
    runs = []
    for workload, seeds, has_software in sources:
        for seed in seeds:
            for label, factor in experiment["budgets"].items():
                line_entries = budget_line_entries(base, factor)
                for grant in experiment["read_grants"]:
                    for mode, region_lines in sized_modes:
                        mode_base = (bypass_base if mode in TABLE_MODES or bypass_mode(mode) else
                                     hidden_base if mode in HIDDEN_MODES else base)
                        if region_lines:
                            mode_base = dict(mode_base, region_lines=region_lines)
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
                              region_fill="none", **VARIANT_OFF, **PROBE_FILTERS_OFF, **HIDDEN_FILTER_OFF)
                runs.append({
                    "run_id": f"{workload}.s{seed}.{grant}.{BROADCAST}", "workload": workload,
                    "seed": seed, "mode": BROADCAST, "read_grant": grant, "budget": "",
                    "budget_factor": "", "budget_bits": 0, **({"region_lines": ""} if sizes else {}),
                    "config": {field: config[field] for field in CONFIG_FIELDS},
                })
            if has_software:
                config = dict(base, mode=SOFTWARE, seed=seed)
                runs.append({
                    "run_id": f"{workload}.s{seed}.{SOFTWARE}", "workload": workload,
                    "seed": seed, "mode": SOFTWARE, "read_grant": "", "budget": "",
                    "budget_factor": "", "budget_bits": 0, **({"region_lines": ""} if sizes else {}),
                    "config": {field: config[field] for field in CONFIG_FIELDS},
                })
    return runs


def flat_config_text(run):
    if run["mode"] in (SOFTWARE, BROADCAST):
        note = f"{run['mode']} mode, no directory: no budget, inactive fields from the base config."
    else:
        note = f"budget {run['budget']} = {run['budget_bits']} tracking bits (line mode)."
    lines = [f"# {run['run_id']}: expanded by scripts/compare_modes.py; {note}"]
    lines += [f"{field}: {run['config'][field]}" for field in CONFIG_FIELDS]
    return "\n".join(lines) + "\n"


# -- running -----------------------------------------------------------------

def generate_trace(workload, seed, base_config_path, work):
    out = subprocess.run(
        [sys.executable, str(GENERATE), "--preset", str(PRESETS / f"{workload}.yml"),
         "--config", str(base_config_path), "--seed", str(seed), "--out-root", str(work / "traces")],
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
        traces = dict(zip(pairs, pool.map(
            lambda pair: generate_trace(*pair, base_config_path, work), pairs)))
        traces.update({(name, trace["manifest"]["seed"]): trace for name, trace in real.items()})
        print(f"generated {len(pairs)} traces, read {len(real)} real ones; running {len(runs)} "
              f"configurations with {args.jobs} jobs", flush=True)
        futures = [pool.submit(run_one, run, traces[(run["workload"], run["seed"])], args,
                               OPTIONAL_EXPERIMENT_KEYS | experiment, work) for run in runs]
        outcomes = []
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
    row |= {
        "L": config["directory_line_entries"] if mode == "line" or mode == "dual" and not pool(config) else "",
        "E": config["directory_region_entries"] if mode == "region" or mode == "dual" and not pool(config) else "",
        "P": config["dual_pool_entries"] if pool(config) else "",
        # The most lines a sectored table can track, when every line of every entry is in use.
        "lines_covered": config["directory_region_entries"] * config["region_lines"] if sectored(config) else "",
        "tracking_bits": tracking_bits(config), "bypass_table_bits": bypass_table_bits(config),
        "hidden_filter_bits": hidden_filter_bits(config),
        "completed_records": result["completed_records"],
        "backend": result["backend"], "full_check_every": result["provenance"]["full_check_every"],
        "warmup_records": result["warmup"]["records"],
        "trace_sha256": manifest["trace"]["sha256"],
    }
    row.update(flatten_counters(result["counters"]))
    row.update(flatten_counters(result["model_only_counters"]))
    if "cxl_traffic" in result:
        traffic = result["cxl_traffic"]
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
    return PER_1K + tuple(metric for _, metric in CXL_HEADLINE if metric in row)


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
    }
    numbers = {}
    for name in per_1k_metrics(row):
        # A blank oracle counter (a run before the counters) stays blank.
        count = totals[name] if name in totals else row.get(name, "") if name in BLANK_IF_MISSING else row[name]
        numbers[f"{name}_per_1k"] = 1000 * count / operations if operations and count != "" else None
    for share, counter in zip(ORACLE_SHARES, BLANK_IF_MISSING):
        misses = totals["cache_misses.total"]
        numbers[share] = row[counter] / misses if row.get(counter, "") != "" and misses else None
    probes = totals["coherence_probes"]
    numbers[PROBE_SHARE] = row["empty_probe_targets"] / probes if row["mode"] == BROADCAST and probes else None
    numbers["peak_line_over_capacity"] = (
        row["peak_line_entries_live"] / row["L"] if row["L"] != "" else None)
    numbers["peak_region_over_capacity"] = (
        row["peak_region_entries_live"] / row["E"] if row["E"] != "" else None)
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
        entry |= {"budget_factor": members[0]["budget_factor"], "seeds": len(members),
                  "tracking_bits": members[0]["tracking_bits"],
                  "bypass_table_bits": members[0]["bypass_table_bits"],
                  "hidden_filter_bits": members[0]["hidden_filter_bits"]}
        # A group with a run from before the oracle counters gets none of their cells.
        no_oracle = any(row.get(c, "") == "" for row in members for c in BLANK_IF_MISSING)
        for name in (PEAKS + SHARES + tuple(f"{n}_per_1k" for n in per_1k_metrics(members[0]))
                     + ORACLE_SHARES + (PROBE_SHARE,)):
            values = [n[name] for n in numbers]
            if no_oracle and name.startswith("oracle_"):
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
        reference_key = references.get((workload, grant))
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
    return {"directory_entries": entries,
            "entries_per_cached_line": entries / lines if lines else None,
            "tracking_kib": sample["tracking_bits"] / 8192,
            "tracking_percent_of_cache_data": (100 * sample["tracking_bits"] / (lines * base["line_bytes"] * 8)
                                               if lines else None)}


def modeled_columns(members, settings):
    """Modeled cycles per READ/WRITE and directory busy share of one group (latency_estimate.py's
    cost model on each raw.csv row): spread and interval over seeds at the base coefficients,
    and the medians over seeds of each run's least and greatest value over the sweep."""
    estimates = [latency_estimate.row_estimate(row, settings) for row in members]
    per_op = [e["per_op"][0] for e in estimates]
    swept = [[v for v in e["per_op"] if v is not None] for e in estimates]
    busy = [e["busy"] for e in estimates]

    def median(values):
        return spread(values)["median"]

    columns = {f"modeled_cycles_per_op_{stat}": value for stat, value in spread(per_op).items()}
    columns["modeled_cycles_per_op_ci95_low"], columns["modeled_cycles_per_op_ci95_high"] = median_interval(per_op)
    return columns | {"modeled_cycles_per_op_sweep_min": median([min(v) for v in swept if v]),
                      "modeled_cycles_per_op_sweep_max": median([max(v) for v in swept if v]),
                      "directory_busy_share_median": median([b[0] for b in busy]),
                      "directory_busy_share_sweep_min": median([min(b) for b in busy]),
                      "directory_busy_share_sweep_max": median([max(b) for b in busy])}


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
        workload, _, grant, budget, size = key
        if budget != "":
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
    groups = {}
    for row in by_cell:
        if row["workload"] not in adversarial:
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
        if entry["budget"] != "":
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
                     seed_invariant=(), seeds=None, aggregates=()):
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
    if any(e["mode"] == BROADCAST for e in summary):
        text += ["Broadcast mode has no directory (0 tracking bits): every demand probes every other agent. "
                 "It runs once per workload, read grant and seed, with no budget (`-` below).", ""]
    if any(e["mode"] == SECTORED for e in summary):
        text += [f"`{SECTORED}` is region mode with sectored entries "
                 "([storage](../../docs/metrics.md#sectored-region-storage)); its lines covered, E * R, "
                 "are reached only when every line of every tracked region is in use.", ""]
    if summary and "region_lines" in summary[0]:
        text += ["R is the region size in lines. Every budget is line mode's, the same at each R, and "
                 "each mode gets the largest tables within it at each R. Line, software and broadcast modes "
                 "have no regions, so they run once (`-`); trace statistics use the base config's region "
                 "size.", ""]
    if seed_invariant:
        text += [f"{', '.join(seed_invariant)} choose no addresses by seed, so one seed stands for all "
                 f"{seeds} of the experiment: their min and max equal the median.", ""]
    headline_columns = HEADLINE
    if rows and "cxl_traffic.requests" in rows[0]:
        headline_columns += CXL_HEADLINE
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
        entries = [e for e in summary if e["workload"] == workload]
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
        text += smallest_sufficient_lines(entries)
        text += ["Miss causes:", ""] + table(cause_heads, causes)
        software = next((e for e in entries if e["mode"] == SOFTWARE), None)
        if software:
            text += software_lines(software, [e for e in entries if e["mode"] == "line"])
        text += broadcast_lines(entries)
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
                 "not a winner rule.", ""]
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
    """Plain region mode beside its region fill mode, if the experiment has it."""
    rows = [e for e in entries if e["mode"] in ("region", REGION_FILL)]
    if not any(e["mode"] == REGION_FILL for e in rows):
        return []
    cells = [run_cells(entry) + [fmt(entry[f"{metric}_per_1k_median"]) for _, metric in REGION_FILL_HEADLINE]
             for entry in rows]
    return (["Region fill: each region grant also reads the region's other lines the requester lacks "
             "(prefetch reads, within mem reads), at region mode's tables. Unused prefetches left the "
             "cache before their first use.", ""]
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
    return ([f"Software per 1,000 records: {own}. Software over line mode (blank where line "
             "mode's median is 0). Software has no permission misses, so the data-miss ratio "
             "leaves out line mode's permission misses:", ""]
            + table(["line grant", "line budget"] + [h for h, _ in SOFTWARE_VERSUS_LINE], cells))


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
    write_csv(results_dir / "raw.csv", rows)
    write_csv(results_dir / "summary.csv", summary)
    write_csv(results_dir / "deciders_by_cell.csv", by_cell)
    write_csv(results_dir / "deciders.csv", aggregates)
    (results_dir / "summary.md").write_text(
        summary_markdown(results_dir.name, command, rows, summary, failures, threshold, no_software,
                         seed_invariant, seeds, aggregates),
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
    return (column in ZERO_IF_MISSING + BLANK_IF_MISSING + ("tracked_cache_lines",)
            or column.startswith(NC_TRAFFIC))


def missing_value(column, row, base):
    """An added column's value in a file saved without it. A run before the uncached and
    self-invalidating accelerators made no such access, and its directory tracked every
    cache (none in a mode without a directory); the oracle counters measure what an old run
    had but did not count, so they are blank."""
    if column in BLANK_IF_MISSING:
        return ""
    if column == "tracked_cache_lines":
        return 0 if row["mode"] in NO_DIRECTORY_MODES else cached_lines(base)
    return 0


def read_saved_rows(paths, experiment, base):
    """The rows of saved raw.csv files together, in the experiment's workload order.

    A file without region_lines predates region_sizes, so each of its runs used the base
    config's region size: with region_sizes in the experiment its rows get that R (blank for
    line and software). The files must have the same columns, apart from the added columns of
    added_column, which a file without them gets by missing_value when another file has them;
    no run may appear twice.
    """
    sized = bool(experiment["region_sizes"])
    order = {name: i for i, name in enumerate(experiment["workloads"] + experiment["real_traces"])}
    rows, seen, columns, added = [], set(), None, {}
    for path in paths:
        with open(path, newline="", encoding="utf-8") as handle:
            reader = csv.DictReader(handle)
            file_rows = list(reader)
            file_columns = [c for c in reader.fieldnames or []
                            if c not in ("region_lines", "warmup_records") and not added_column(c)]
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
                    row["region_lines"] = "" if row["mode"] in REGIONLESS + (SOFTWARE,) else base["region_lines"]
                # A file without the column predates the warm-up, so it counted every record.
                if column == "full_check_every" and "warmup_records" not in text_row:
                    row["warmup_records"] = 0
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
