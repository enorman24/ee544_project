#!/usr/bin/env python3
"""Run the standalone model once and save its result, inputs, and build details.

Each run gets a new private directory under the output root holding captured
copies of the configuration, trace, runner binary and its build manifest, plus
stdout/stderr logs. The captured binary is run on the captured inputs; with
--shared-binary the binary is hashed and run in place, not copied, and with
--shared-trace the trace is hashed and read in place. Only a
fully checked success writes result.json; any failure writes failure.json and
exits nonzero. This script does not parse configuration or trace contents: the
seed and effective configuration come from the runner's own result.
"""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

PROVENANCE_VERSION = 1
# Causes of the nested invalidated_lines and dirty_writeback_lines objects; traffic also
# has the region fill's prefetch.
CAUSES = ["coherence", "cache_replacement", "directory_replacement", "split_replacement", "software"]
TRAFFIC_CAUSES = CAUSES + ["prefetch"]
CONFIG_FIELDS = {
    "mode": str, "memory_bytes": int, "line_bytes": int, "region_lines": int,
    "agent_count": int, "cpu_agents": int, "cpu_cache_lines": int, "accel_cache_lines": int,
    "cache_ways": int, "directory_line_entries": int, "directory_line_ways": int,
    "directory_region_entries": int, "directory_region_ways": int, "replacement": str,
    "read_grant": str, "dirty_transfer": str, "upgrade_grant": str, "clean_eviction": str,
    "owner_bypass_entries": int, "owner_bypass_ways": int, "region_entry": str,
    "dual_merge": str, "dual_pool_entries": int, "dual_pool_ways": int, "dual_pool_index": str,
    "dual_region_owner": str, "region_victim_probe": str, "region_victim_choice": str, "region_fill": str,
    "bypass_resync": str, "bypass_filter_bits": int, "split_filter_bits": int, "split_filter_period": int,
    "filter_hashes": int, "hidden_filter_buckets": int, "hidden_filter_counter_bits": int,
    "accel_coherence": str, "tracked_accel_agents": int, "range_policy": str, "mode_switch_window": int,
    "mode_schedule": str, "switch_dual_line_entries": int, "switch_dual_region_entries": int, "seed": int,
}
# Allowed values of the word fields other than mode.
CONFIG_WORDS = {
    "replacement": ("round_robin", "tree_plru"), "read_grant": ("shared", "exclusive"),
    "dirty_transfer": ("memory", "forward"), "upgrade_grant": ("data", "permission"),
    "clean_eviction": ("notify", "silent"), "region_entry": ("coarse", "sectored"),
    "dual_merge": ("none", "lazy"), "dual_pool_index": ("modulo", "hash", "skew", "skew_relocate"),
    "dual_region_owner": ("any", "accelerator"), "region_victim_probe": ("per_line", "region"), "region_victim_choice": ("replacement", "fewest_lines"),
    "region_fill": ("none", "region"),
    "bypass_resync": ("none", "held_mask"), "accel_coherence": ("tracked", "uncached", "self_invalidate"),
    "range_policy": ("none", "trace"),
}
COUNTERS = [
    "read_ops", "write_ops", "handoff_ops", "cache_read_hits", "cache_write_hits",
    "cache_data_misses", "cache_permission_misses", "directory_demand_lookups",
    "directory_release_lookups", "memory_line_reads", "memory_line_writes",
    "downgraded_lines", "invalidated_lines", "dirty_writeback_lines",
    "false_invalidated_lines", "collateral_downgraded_lines",
    "line_directory_evictions", "region_directory_evictions",
    "peak_line_entries_live", "peak_region_entries_live",
    "split_line_allocations", "split_owner_transfers",
    "forwarded_lines", "permission_only_grants", "silent_evictions", "empty_probe_targets",
    "traffic_by_opcode", "traffic_by_link",
]
OPCODES = [
    "GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM", "ReleaseAck", "ProbeS", "ProbeI",
    "ProbeData", "ProbeDone", "FwdData", "Commit", "CommitAck", "MemRead", "MemWrite", "MemData", "MemAck",
    "ReadNC", "WriteNC", "DataNC", "AckNC",
]
LINKS = ["cache_to_directory", "directory_to_cache", "cache_to_cache", "directory_to_memory",
         "memory_to_directory"]
TRAFFIC_COUNTS = ["messages", "control_bytes", "payload_bytes", "logical_bytes"]
# The model_only_counters object, which RTL results do not have.
MODEL_ONLY_COUNTERS = ["data_miss_causes", "permission_miss_causes", "bypass_eligible_lookups",
                       "owner_region_lookups", "bypass", "dual_variant", "directory_line_probes",
                       "directory_region_probes", "unused_prefetched_lines", "hidden_filter",
                       "uncached_reads", "uncached_writes", "self_invalidated_lines",
                       "oracle_line_private_misses", "oracle_region_private_misses",
                       "line_entries_live_sum", "region_entries_live_sum", "cached_lines_live_sum",
                       "cached_regions_live_sum", "line_entry_allocations", "region_entry_allocations",
                       "directory_victims_empty", "region_victim_cached_lines", "demand_by_role",
                       "accelerator_link", "accelerator_back_invalidations", "region_entry_allocations_by_role",
                       "splits_by_role", "split_owner_transfers_by_role", "region_victims_changed",
                       "by_declared_policy", "pool_walk", "mode_switch"]
# Each requester role's object in splits_by_role and split_owner_transfers_by_role
# (docs/metrics.md, Region owner role counters).
OWNER_ROLES = ["cpu_owner", "accelerator_owner"]
# model_only_counters.pool_walk (docs/metrics.md, Skewed pool counters).
POOL_WALK = ["free_slot", "free_slot_after_move", "victim", "victim_after_move", "expansions"]
# model_only_counters.mode_switch (docs/metrics.md, Mode switch counters); traffic_by_link
# has LINK_CROSSINGS for each link.
MODE_SWITCH = ["switches", "recalled_entries", "invalidated_lines", "dirty_writeback_lines", "empty_probe_targets",
               "traffic_by_link"]
# model_only_counters.by_declared_policy: a count object per declared policy, then
# software_handoff_ops (docs/metrics.md, Range policy counters).
DECLARED_POLICIES = ["hardware", "software", "uncached"]
POLICY_COUNTERS = ["read_ops", "write_ops", "cache_data_misses", "cache_permission_misses",
                   "directory_demand_lookups", "messages", "logical_bytes", "cached_lines_live_sum"]
# The occupancy and allocation counters' objects, and each requester role's object in
# demand_by_role, its two cause objects last (docs/metrics.md, Occupancy, allocation and
# requester-role counters).
VICTIMS_EMPTY = ["line", "region"]
REGION_VICTIM_CACHED_LINES = ["zero", "one", "two", "three_or_more"]
ROLES = ["cpu", "accelerator"]
ROLE_COUNTERS = ["read_ops", "write_ops", "cache_data_misses", "cache_permission_misses",
                 "directory_demand_lookups", "data_miss_causes", "permission_miss_causes"]
# Each link class of a role in accelerator_link (docs/metrics.md, Accelerator link counters).
LINK_CROSSINGS = ["messages", "payload_bytes", "logical_bytes"]
# The classes of each table-search object.
TABLE_SEARCHES = ["demand", "release", "internal"]
# The warm-up window's records and operations (the result's warmup object).
WARMUP = ["records", "read_ops", "write_ops", "handoff_ops"]
# The lazy merge and shared pool counters of model_only_counters.dual_variant.
DUAL_VARIANT_COUNTERS = ["line_entry_merges", "unmerged_single_sharer_victims", "merged_line_upgrades",
                         "pool_peak_entries_live", "region_entries_evicted_by_splits",
                         "line_entries_evicted_by_region_allocations"]
# The owner bypass counters of model_only_counters.bypass; bypass_revocations is an object.
BYPASS_COUNTERS = ["bypassed_misses", "bypass_grants", "bypass_grants_refused", "bypass_revocations",
                   "bypass_stale_probes", "bypass_sweep_probes", "bypass_unseen_releases", "bypass_table_evictions",
                   "bypass_filter_skips", "bypass_grants_filtered", "bypass_filter_clears"]
BYPASS_REVOCATIONS = ["split", "region_replacement"]
# The non-inclusive filter counters of model_only_counters.hidden_filter.
HIDDEN_FILTER_COUNTERS = ["hidden_victims", "hidden_victim_copies", "hidden_overflow_victims", "hidden_releases",
                          "hidden_searches", "hidden_search_holders", "hidden_requester_copies",
                          "hidden_empty_searches", "hidden_line_allocations", "peak_hidden_copies"]
DATA_MISS_CAUSES = ["cold", "cache_replacement", "coherence", "false_invalidation", "directory_replacement",
                    "split_replacement", "software", "self_invalidation", "mode_switch"]
PERMISSION_MISS_CAUSES = ["shared_grant", "coherence", "collateral_downgrade", "sharer_present", "region_sharer"]
# The opcodes of the optional cxl_traffic object's events_by_opcode.
CXL_OPCODES = ["GetS", "GetM", "PutS", "PutM", "GrantS", "GrantM", "ReleaseAck", "ProbeS",
               "ProbeI", "ProbeData", "ProbeDone"]
RESULT_FIELDS = {
    "schema_version": 1, "status": "success", "backend": "model",
    "measurement_scope": "diagnostics_v4",
}


class RunFailure(Exception):
    def __init__(self, stage, message, **context):
        super().__init__(message)
        self.stage = stage
        self.context = context


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def utc_now():
    return datetime.datetime.now(datetime.timezone.utc)


def write_atomic(path, text):
    handle, temporary = tempfile.mkstemp(dir=path.parent, prefix=f".{path.name}.")
    try:
        with os.fdopen(handle, "w", encoding="utf-8") as output:
            output.write(text)
        os.replace(temporary, path)
    except BaseException:
        os.unlink(temporary)
        raise


def count(value):
    return type(value) is int and value >= 0


def traffic_counts(value):
    return (isinstance(value, dict) and list(value) == TRAFFIC_COUNTS and all(map(count, value.values()))
            and value["logical_bytes"] == value["control_bytes"] + value["payload_bytes"])


def check_traffic(counters):
    by_opcode = counters["traffic_by_opcode"]
    if not isinstance(by_opcode, dict) or list(by_opcode) != OPCODES:
        raise RunFailure("result", "counters.traffic_by_opcode: unexpected opcodes")
    for opcode, by_cause in by_opcode.items():
        if not isinstance(by_cause, dict) or list(by_cause) != TRAFFIC_CAUSES:
            raise RunFailure("result", f"counters.traffic_by_opcode.{opcode}: unexpected causes")
        for cause, value in by_cause.items():
            if not traffic_counts(value):
                raise RunFailure("result", f"counters.traffic_by_opcode.{opcode}.{cause}: expected "
                                 "integer messages, control, payload and logical bytes")
    by_link = counters["traffic_by_link"]
    if not isinstance(by_link, dict) or list(by_link) != LINKS:
        raise RunFailure("result", "counters.traffic_by_link: unexpected links")
    for link, value in by_link.items():
        if not traffic_counts(value):
            raise RunFailure("result", f"counters.traffic_by_link.{link}: expected integer messages, "
                             "control, payload and logical bytes")


def check_model_only(model_only, counters, mode, switched=False):
    if not isinstance(model_only, dict) or list(model_only) != MODEL_ONLY_COUNTERS:
        raise RunFailure("result", "model_only_counters: unexpected fields")
    for key, causes, total in (("data_miss_causes", DATA_MISS_CAUSES, "cache_data_misses"),
                               ("permission_miss_causes", PERMISSION_MISS_CAUSES, "cache_permission_misses")):
        value = model_only[key]
        if not isinstance(value, dict) or list(value) != causes or not all(map(count, value.values())):
            raise RunFailure("result", f"model_only_counters.{key}: expected integer counts by cause")
        if sum(value.values()) != counters[total]:
            raise RunFailure("result", f"model_only_counters.{key}: causes do not sum to counters.{total}")
    for key in ("bypass_eligible_lookups", "owner_region_lookups", "unused_prefetched_lines", "uncached_reads",
                "uncached_writes", "self_invalidated_lines", "oracle_line_private_misses",
                "oracle_region_private_misses", "line_entries_live_sum", "region_entries_live_sum",
                "cached_lines_live_sum", "cached_regions_live_sum", "line_entry_allocations",
                "region_entry_allocations", "region_victims_changed"):
        if not count(model_only[key]):
            raise RunFailure("result", f"model_only_counters.{key}: expected a nonnegative integer")
    # Each changed victim is a region entry evicted (docs/metrics.md, Region victim choice counters).
    if model_only["region_victims_changed"] > counters["region_directory_evictions"]:
        raise RunFailure("result", "model_only_counters.region_victims_changed: more than the region evictions")
    # A region-private miss is line-private (docs/metrics.md, Oracle counters).
    if model_only["oracle_region_private_misses"] > model_only["oracle_line_private_misses"]:
        raise RunFailure("result", "model_only_counters.oracle_region_private_misses: more than line-private")
    if model_only["oracle_line_private_misses"] > counters["cache_data_misses"] + counters["cache_permission_misses"]:
        raise RunFailure("result", "model_only_counters.oracle_line_private_misses: more than the misses")
    bypass = model_only["bypass"]
    if (not isinstance(bypass, dict) or list(bypass) != BYPASS_COUNTERS
            or not isinstance(bypass["bypass_revocations"], dict)
            or list(bypass["bypass_revocations"]) != BYPASS_REVOCATIONS
            or not all(map(count, bypass["bypass_revocations"].values()))
            or not all(count(v) for k, v in bypass.items() if k != "bypass_revocations")):
        raise RunFailure("result", "model_only_counters.bypass: expected the owner bypass counters")
    variant = model_only["dual_variant"]
    if not isinstance(variant, dict) or list(variant) != DUAL_VARIANT_COUNTERS or not all(map(count, variant.values())):
        raise RunFailure("result", "model_only_counters.dual_variant: expected the dual variant counters")
    for key in ("directory_line_probes", "directory_region_probes"):
        searches = model_only[key]
        if not isinstance(searches, dict) or list(searches) != TABLE_SEARCHES or not all(map(count, searches.values())):
            raise RunFailure("result", f"model_only_counters.{key}: expected integer searches by class")
    hidden = model_only["hidden_filter"]
    if not isinstance(hidden, dict) or list(hidden) != HIDDEN_FILTER_COUNTERS or not all(map(count, hidden.values())):
        raise RunFailure("result", "model_only_counters.hidden_filter: expected the non-inclusive filter counters")
    check_occupancy_and_roles(model_only, counters)
    check_accelerator_link(model_only, counters)
    check_region_owner_roles(model_only, counters, mode, switched)
    check_declared_policy(model_only, counters)
    check_pool_walk(model_only)
    check_mode_switch(model_only, counters)


def check_mode_switch(model_only, counters):
    """The mode_switch object: each count is the recalls' share of a directory_replacement
    total (docs/metrics.md, Mode switch counters)."""
    switched = model_only["mode_switch"]
    shape = "model_only_counters.mode_switch: expected the mode switch counters"
    if not isinstance(switched, dict) or list(switched) != MODE_SWITCH:
        raise RunFailure("result", shape)
    entries, links = switched["recalled_entries"], switched["traffic_by_link"]
    if (not all(count(switched[k]) for k in MODE_SWITCH if k not in ("recalled_entries", "traffic_by_link"))
            or not isinstance(entries, dict) or list(entries) != VICTIMS_EMPTY
            or not all(map(count, entries.values()))
            or not isinstance(links, dict) or list(links) != LINKS
            or not all(isinstance(v, dict) and list(v) == LINK_CROSSINGS and all(map(count, v.values()))
                       for v in links.values())):
        raise RunFailure("result", shape)
    for key, total in (("invalidated_lines", counters["invalidated_lines"]["directory_replacement"]),
                       ("dirty_writeback_lines", counters["dirty_writeback_lines"]["directory_replacement"]),
                       ("empty_probe_targets", counters["empty_probe_targets"])):
        if switched[key] > total:
            raise RunFailure("result", f"model_only_counters.mode_switch.{key}: more than its total")
    for link, value in links.items():
        if value["messages"] > counters["traffic_by_link"][link]["messages"]:
            raise RunFailure("result", f"model_only_counters.mode_switch.traffic_by_link.{link}: more than "
                             "the link's messages")


def check_pool_walk(model_only):
    """The pool_walk object: in a skewed pool every allocation takes its slot by one of the
    four ways, and each move follows an expansion; with any other index all are 0."""
    walk = model_only["pool_walk"]
    if not isinstance(walk, dict) or list(walk) != POOL_WALK or not all(map(count, walk.values())):
        raise RunFailure("result", "model_only_counters.pool_walk: expected the skewed pool counters")
    walks = sum(walk[k] for k in POOL_WALK[:4])
    if walks not in (0, model_only["line_entry_allocations"] + model_only["region_entry_allocations"]):
        raise RunFailure("result", "model_only_counters.pool_walk: walks are neither 0 nor every allocation")
    if walk["free_slot_after_move"] + walk["victim_after_move"] > walk["expansions"]:
        raise RunFailure("result", "model_only_counters.pool_walk: more moves than expansions")


def check_declared_policy(model_only, counters):
    """The by_declared_policy object: each key summed over the three policies is its total."""
    declared = model_only["by_declared_policy"]
    if (not isinstance(declared, dict) or list(declared) != DECLARED_POLICIES + ["software_handoff_ops"]
            or not count(declared["software_handoff_ops"])
            or declared["software_handoff_ops"] > counters["handoff_ops"]):
        raise RunFailure("result", "model_only_counters.by_declared_policy: expected the declared-policy counters")
    for policy in DECLARED_POLICIES:
        value = declared[policy]
        if not isinstance(value, dict) or list(value) != POLICY_COUNTERS or not all(map(count, value.values())):
            raise RunFailure("result", f"model_only_counters.by_declared_policy.{policy}: expected integer counts")
    links = counters["traffic_by_link"].values()
    totals = dict(counters, messages=sum(link["messages"] for link in links),
                  logical_bytes=sum(link["logical_bytes"] for link in links),
                  cached_lines_live_sum=model_only["cached_lines_live_sum"])
    for key in POLICY_COUNTERS:
        if sum(declared[policy][key] for policy in DECLARED_POLICIES) != totals[key]:
            raise RunFailure("result", f"model_only_counters.by_declared_policy: {key} does not sum to its total")


def check_accelerator_link(model_only, counters):
    """The accelerator link counters' objects. A message crosses at most once per endpoint: once
    on every link but cache_to_cache (FwdData), which has two."""
    link = model_only["accelerator_link"]
    if not isinstance(link, dict) or list(link) != ROLES:
        raise RunFailure("result", "model_only_counters.accelerator_link: expected the cpu and accelerator roles")
    for role, links in link.items():
        if not isinstance(links, dict) or list(links) != LINKS or not all(
                isinstance(v, dict) and list(v) == LINK_CROSSINGS and all(map(count, v.values()))
                for v in links.values()):
            raise RunFailure("result", f"model_only_counters.accelerator_link.{role}: expected integer crossings "
                             "by link class")
    for name in LINKS:
        limit = 2 if name == "cache_to_cache" else 1
        for key in ("messages", "payload_bytes"):
            if sum(link[role][name][key] for role in ROLES) > limit * counters["traffic_by_link"][name][key]:
                raise RunFailure("result", f"model_only_counters.accelerator_link: {name} {key} exceed the traffic")
    back = model_only["accelerator_back_invalidations"]
    if not isinstance(back, dict) or list(back) != ROLES or not all(map(count, back.values())):
        raise RunFailure("result", "model_only_counters.accelerator_back_invalidations: expected integer counts "
                         "by role")
    probes = counters["traffic_by_opcode"]["ProbeI"]
    if sum(back.values()) > probes["directory_replacement"]["messages"] + probes["split_replacement"]["messages"]:
        raise RunFailure("result", "model_only_counters.accelerator_back_invalidations: more than the replacement "
                         "ProbeI messages")


def check_region_owner_roles(model_only, counters, mode, switched):
    """The region owner role counters' objects and their sums, which hold in dual mode; every other
    mode has no dual region entry or split, so they are 0 there. A mode switching run's region
    windows allocate region entries that no dual owner holds, so its dual ones are at most the
    region table's allocations."""
    allocations = model_only["region_entry_allocations_by_role"]
    if not isinstance(allocations, dict) or list(allocations) != ROLES or not all(map(count, allocations.values())):
        raise RunFailure("result", "model_only_counters.region_entry_allocations_by_role: expected integer counts "
                         "by role")
    for key in ("splits_by_role", "split_owner_transfers_by_role"):
        value = model_only[key]
        if not isinstance(value, dict) or list(value) != ROLES or not all(
                isinstance(v, dict) and list(v) == OWNER_ROLES and all(map(count, v.values())) for v in value.values()):
            raise RunFailure("result", f"model_only_counters.{key}: expected integer counts by role and owner role")
    allocated = model_only["region_entry_allocations"] if mode == "dual" or switched else 0
    for key, total in (("region_entry_allocations_by_role", allocated),
                       ("splits_by_role", counters["split_line_allocations"]),
                       ("split_owner_transfers_by_role", counters["split_owner_transfers"])):
        value = model_only[key]
        found = sum(value.values()) if key == "region_entry_allocations_by_role" else sum(
            sum(owners.values()) for owners in value.values())
        if found != total and not (switched and key == "region_entry_allocations_by_role" and found < total):
            raise RunFailure("result", f"model_only_counters.{key}: does not sum to its total")


def check_occupancy_and_roles(model_only, counters):
    """The objects of the occupancy, allocation and requester-role counters, and their identities."""
    for key, keys in (("directory_victims_empty", VICTIMS_EMPTY),
                      ("region_victim_cached_lines", REGION_VICTIM_CACHED_LINES)):
        value = model_only[key]
        if not isinstance(value, dict) or list(value) != keys or not all(map(count, value.values())):
            raise RunFailure("result", f"model_only_counters.{key}: expected integer counts")
    victims = model_only["region_victim_cached_lines"]
    empty = model_only["directory_victims_empty"]
    if sum(victims.values()) != counters["region_directory_evictions"] or victims["zero"] != empty["region"]:
        raise RunFailure("result", "model_only_counters.region_victim_cached_lines: does not match the region "
                         "table's evictions and empty victims")
    if empty["line"] > counters["line_directory_evictions"]:
        raise RunFailure("result", "model_only_counters.directory_victims_empty.line: more than the evictions")
    roles = model_only["demand_by_role"]
    if not isinstance(roles, dict) or list(roles) != ROLES:
        raise RunFailure("result", "model_only_counters.demand_by_role: expected the cpu and accelerator roles")
    for role, value in roles.items():
        path = f"model_only_counters.demand_by_role.{role}"
        if (not isinstance(value, dict) or list(value) != ROLE_COUNTERS
                or not all(count(value[key]) for key in ROLE_COUNTERS[:5])):
            raise RunFailure("result", f"{path}: expected integer counts")
        for key, causes, total in (("data_miss_causes", DATA_MISS_CAUSES, "cache_data_misses"),
                                   ("permission_miss_causes", PERMISSION_MISS_CAUSES, "cache_permission_misses")):
            by_cause = value[key]
            if not isinstance(by_cause, dict) or list(by_cause) != causes or not all(map(count, by_cause.values())):
                raise RunFailure("result", f"{path}.{key}: expected integer counts by cause")
            if sum(by_cause.values()) != value[total]:
                raise RunFailure("result", f"{path}.{key}: causes do not sum to {total}")
    # Each count summed over the two roles is its total.
    for key in ROLE_COUNTERS[:5]:
        if sum(roles[role][key] for role in ROLES) != counters[key]:
            raise RunFailure("result", f"model_only_counters.demand_by_role: {key} does not sum to counters.{key}")
    for key in ("data_miss_causes", "permission_miss_causes"):
        for cause, total in model_only[key].items():
            if sum(roles[role][key][cause] for role in ROLES) != total:
                raise RunFailure("result", f"model_only_counters.demand_by_role: {key}.{cause} does not sum "
                                 f"to its total")


def check_cxl_traffic(report, home):
    byte_fields = {"host_to_device_payload_bytes", "device_to_host_payload_bytes"}
    if not isinstance(report, dict) or set(report) != byte_fields | {"home", "events_by_opcode"}:
        raise RunFailure("result", "cxl_traffic: unexpected fields")
    if report["home"] != home:
        raise RunFailure("result", f"cxl_traffic.home: expected {home}")
    if not all(count(report[key]) for key in byte_fields):
        raise RunFailure("result", "cxl_traffic: expected nonnegative payload byte counts")
    events = report["events_by_opcode"]
    if not isinstance(events, dict) or set(events) != set(CXL_OPCODES):
        raise RunFailure("result", "cxl_traffic.events_by_opcode: unexpected fields")
    for op, causes in events.items():
        if (not isinstance(causes, dict) or set(causes) != set(TRAFFIC_CAUSES)
                or not all(map(count, causes.values()))):
            raise RunFailure("result", f"cxl_traffic.events_by_opcode.{op}: expected counts by cause")


def check_result(result, warmup_records=0, cxl_traffic=False, cxl_home="host"):
    """Check that the JSON fields match the C++ result format."""
    expected_keys = set(RESULT_FIELDS) | {"mode", "completed_records", "warmup", "configuration", "counters",
                                          "model_only_counters"}
    if cxl_traffic:
        expected_keys.add("cxl_traffic")
    if not isinstance(result, dict) or set(result) != expected_keys:
        raise RunFailure("result", "unexpected result fields")
    for key, value in RESULT_FIELDS.items():
        if result[key] != value or type(result[key]) is not type(value):
            raise RunFailure("result", f"{key}: expected {value!r}")
    if not count(result["completed_records"]):
        raise RunFailure("result", "completed_records: expected a nonnegative integer")
    warmup = result["warmup"]
    if not isinstance(warmup, dict) or list(warmup) != WARMUP or not all(map(count, warmup.values())):
        raise RunFailure("result", "warmup: expected integer records and operations")
    if warmup["records"] != warmup_records:
        raise RunFailure("result", f"warmup.records: expected {warmup_records}")
    config = result["configuration"]
    if not isinstance(config, dict) or set(config) != set(CONFIG_FIELDS):
        raise RunFailure("result", "configuration: unexpected fields")
    for key, kind in CONFIG_FIELDS.items():
        if (kind is int and not count(config[key])) or (kind is str and type(config[key]) is not str):
            raise RunFailure("result", f"configuration.{key}: wrong type")
    for key, allowed in CONFIG_WORDS.items():
        if config[key] not in allowed:
            raise RunFailure("result", f"configuration.{key}: expected {' or '.join(allowed)}")
    schedule = config["mode_schedule"]
    if (schedule != "none") != (config["mode_switch_window"] > 0) or (
            schedule != "none" and (not schedule or set(schedule) - set("lrd"))):
        raise RunFailure("result", "configuration.mode_schedule: expected none, or a word of l, r and d with "
                         "mode_switch_window above 0")
    if result["mode"] not in ("line", "region", "dual", "software", "broadcast"):
        raise RunFailure("result", "mode: expected line, region, dual, software, or broadcast")
    if config["mode"] != result["mode"]:
        raise RunFailure("result", "configuration.mode differs from result mode")
    counters = result["counters"]
    if not isinstance(counters, dict) or list(counters) != COUNTERS:
        raise RunFailure("result", "counters: unexpected fields")
    check_traffic(counters)
    for key, value in counters.items():
        if key in ("traffic_by_opcode", "traffic_by_link"):
            continue
        if key in ("invalidated_lines", "dirty_writeback_lines"):
            if not isinstance(value, dict) or list(value) != CAUSES or not all(map(count, value.values())):
                raise RunFailure("result", f"counters.{key}: expected integer counts by cause")
        elif not count(value):
            raise RunFailure("result", f"counters.{key}: expected a nonnegative integer")
    check_model_only(result["model_only_counters"], counters, result["mode"], config["mode_switch_window"] > 0)
    if cxl_traffic:
        check_cxl_traffic(result["cxl_traffic"], cxl_home)


def capture(run_dir, name, source, copy=True):
    """Read and hash source; with copy=False, record its own path instead of a copy."""
    try:
        data = Path(source).read_bytes()
    except OSError as error:
        raise RunFailure("capture", f"{source}: {error.strerror or error}") from error
    if copy:
        (run_dir / name).write_bytes(data)
    return data, {"original_path": str(Path(source).resolve()),
                  "captured_path": name if copy else str(Path(source).resolve()),
                  "sha256": sha256(data), "bytes": len(data)}


def execute(run_dir, args, provenance):
    inputs = provenance["inputs"]
    _, inputs["config"] = capture(run_dir, "config.yml", args.config)
    trace, inputs["trace"] = capture(run_dir, "input.trace", args.trace, copy=not args.shared_trace)
    if args.trace_manifest is not None:
        manifest_data, inputs["trace_manifest"] = capture(run_dir, "trace.manifest.json",
                                                          args.trace_manifest)
    binary, inputs["binary"] = capture(run_dir, "model_runner", args.binary, copy=not args.shared_binary)
    manifest_bytes, inputs["build_info"] = capture(run_dir, "model_runner.build.json", args.build_info)
    generator = None
    if args.trace_manifest is not None:
        # Checked after every input is captured, so a failure keeps them all.
        generator = check_trace_manifest(manifest_data, trace)
        provenance["trace_generator"] = generator
    try:
        build = json.loads(manifest_bytes.decode("utf-8"))
        recorded = build["binary"]["sha256"]
        provenance["build"] = build
    except (UnicodeDecodeError, json.JSONDecodeError, KeyError, TypeError) as error:
        raise RunFailure("build_info", f"unreadable build manifest: {error}") from error
    if recorded != sha256(binary):
        raise RunFailure("build_info", "runner binary does not match its build manifest",
                         recorded_sha256=recorded, binary_sha256=sha256(binary))
    if args.shared_binary:
        runner = Path(args.binary).resolve()
    else:
        runner = run_dir / "model_runner"
        runner.chmod(0o700)
    trace_path = Path(args.trace).resolve() if args.shared_trace else run_dir / "input.trace"
    argv = [str(runner), "--config", str(run_dir / "config.yml"), "--trace", str(trace_path),
            "--full-check-every", str(args.full_check_every)]
    # Added only when used, so a run without them keeps its runner command.
    if args.warmup_records:
        argv += ["--warmup-records", str(args.warmup_records)]
    if args.timeseries_every:
        argv += ["--timeseries-every", str(args.timeseries_every), "--timeseries", str(run_dir / "timeseries.csv")]
    if args.event_log:
        argv += ["--event-log", str(run_dir / "events.jsonl")]
    if args.cxl_traffic:
        argv.append("--cxl-traffic")
    if args.cxl_home:
        argv += ["--cxl-home", args.cxl_home]
    provenance["invocation"]["runner_argv"] = argv
    try:
        process = subprocess.run(argv, capture_output=True, cwd=run_dir)
    except OSError as error:
        raise RunFailure("execute", f"cannot start runner: {error}") from error
    (run_dir / "stdout.log").write_bytes(process.stdout)
    (run_dir / "stderr.log").write_bytes(process.stderr)
    if process.returncode != 0:
        raise RunFailure("execute", f"runner exited with status {process.returncode}",
                         returncode=process.returncode)
    try:
        result = json.loads(process.stdout.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RunFailure("result", f"runner output is not JSON: {error}") from error
    check_result(result, args.warmup_records, args.cxl_traffic, args.cxl_home or "host")
    for wanted, name in ((args.timeseries_every, "timeseries.csv"), (args.event_log, "events.jsonl")):
        if wanted and not (run_dir / name).is_file():
            raise RunFailure("result", f"the runner wrote no {name}")
    provenance["config_seed"] = result["configuration"]["seed"]
    if generator is not None:
        # The handoff rules were checked at the generator's line size, so the
        # run must use the same line size. Mode and capacity may differ: one
        # trace replays in every mode. (This script never parses the config, so
        # the check waits for the runner's result.)
        if generator["geometry"]["line_bytes"] != result["configuration"]["line_bytes"]:
            raise RunFailure("trace_manifest", "trace was generated for line_bytes "
                             f"{generator['geometry']['line_bytes']}, run uses "
                             f"{result['configuration']['line_bytes']}")
        configuration = result["configuration"]
        for field in ("agent_count", "cpu_agents"):
            if generator["agents"][field] != configuration[field]:
                raise RunFailure("trace_manifest", f"trace was generated with {field} "
                                 f"{generator['agents'][field]}, run uses {configuration[field]}")
        # The counters leave out the warm-up's operations; the warmup object has them.
        counted = {op: result["counters"][f"{op.lower()}_ops"] + result["warmup"][f"{op.lower()}_ops"]
                   for op in ("READ", "WRITE", "HANDOFF")}
        if counted != generator["record_counts"]:
            raise RunFailure("trace_manifest", "manifest record_counts differ from the replay",
                             manifest=generator["record_counts"], replay=counted)
    return result


def is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


# Required manifest fields and their checks. Everything here reaches result
# provenance, so a manifest missing any of them is rejected rather than recorded.
MANIFEST_FIELDS = {
    "schema_version": lambda v: is_int(v) and v == 1,
    "synthetic": lambda v: type(v) is bool,
    "pattern": lambda v: isinstance(v, str) and v != "",
    "description": lambda v: isinstance(v, str) and v != "",
    "generator_version": lambda v: is_int(v) and v >= 1,
    "seed": lambda v: is_int(v) and 0 <= v < 1 << 32,
    "parameters": lambda v: isinstance(v, dict),
    "geometry": lambda v: isinstance(v, dict) and all(
        is_int(v.get(k)) and v[k] > 0 for k in ("line_bytes", "memory_bytes")),
    "record_counts": lambda v: isinstance(v, dict) and sorted(v) == ["HANDOFF", "READ", "WRITE"]
        and all(count(n) for n in v.values()),
    "trace": lambda v: isinstance(v, dict) and isinstance(v.get("sha256"), str),
    "config": lambda v: isinstance(v, dict) and isinstance(v.get("sha256"), str),
    "agents": lambda v: isinstance(v, dict) and all(
        is_int(v.get(k)) and v[k] > 0 for k in ("agent_count", "cpu_agents")),
    "generator_source": lambda v: isinstance(v, dict) and isinstance(v.get("aggregate_sha256"), str),
}


def named_strings(v, keys):
    return isinstance(v, dict) and all(isinstance(v.get(k), str) and v[k] != "" for k in keys)


# A real trace (`synthetic: false`) must also name the program and the tracer,
# so a generator manifest with the label flipped is still rejected.
REAL_TRACE_FIELDS = {
    "program": lambda v: named_strings(v, ("name", "source_sha256", "binary_sha256")),
    "tracer": lambda v: named_strings(v, ("tool", "version")),
}


def check_trace_manifest(data, trace):
    """Return a complete generator or real-trace manifest for the captured trace.

    It checks the manifest's form and trace hash; after the replay, execute()
    checks geometry and record counts. The remaining fields (parameters,
    source hashes) are recorded as given, not re-derived.
    """
    try:
        manifest = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RunFailure("trace_manifest", f"unreadable trace manifest: {error}") from error
    if not isinstance(manifest, dict):
        raise RunFailure("trace_manifest", "unreadable trace manifest: expected a JSON object")
    required = MANIFEST_FIELDS | (REAL_TRACE_FIELDS if manifest.get("synthetic") is False else {})
    bad = sorted(k for k, ok in required.items() if k not in manifest or not ok(manifest[k]))
    if bad:
        raise RunFailure("trace_manifest", f"trace manifest: missing or invalid {', '.join(bad)}")
    # Optional: real-trace manifests and those generated without a range map
    # lack it, which reads as none.
    if manifest.get("range_policies", "none") not in ("none", "software", "uncached"):
        raise RunFailure("trace_manifest", "trace manifest: range_policies must be none, software or uncached")
    if manifest["trace"]["sha256"] != sha256(trace):
        raise RunFailure("trace_manifest", "trace does not match its manifest",
                         recorded_sha256=manifest["trace"]["sha256"], trace_sha256=sha256(trace))
    return manifest


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--binary", required=True)
    parser.add_argument("--shared-binary", action="store_true",
                        help="run --binary in place, recording its hash, instead of copying it "
                             "into the run directory (the caller keeps it unchanged)")
    parser.add_argument("--build-info", required=True)
    parser.add_argument("--config", required=True)
    parser.add_argument("--trace", required=True)
    parser.add_argument("--shared-trace", action="store_true",
                        help="read --trace in place, recording its hash, instead of copying it "
                             "into the run directory (the caller keeps it unchanged)")
    parser.add_argument("--output-root", required=True)
    parser.add_argument("--trace-manifest", help="generator manifest.json for --trace")
    parser.add_argument("--cxl-traffic", action="store_true",
                        help="report modeled CXL.cache link traffic")
    parser.add_argument("--cxl-home", choices=("host", "device"),
                        help="with --cxl-traffic: the directory and memory on the host (default) or the device")
    parser.add_argument("--full-check-every", type=int, default=1, metavar="N",
                        help="full scoreboard check every N records (default 1: every record)")
    parser.add_argument("--warmup-records", type=int, default=0, metavar="N",
                        help="replay and check the first N records without counting them (default 0)")
    parser.add_argument("--timeseries-every", type=int, default=0, metavar="N",
                        help="save timeseries.csv with one row per N records (default 0: none)")
    parser.add_argument("--event-log", action="store_true", help="save events.jsonl, one line per record")
    args = parser.parse_args(argv)
    if args.full_check_every < 1:
        parser.error("--full-check-every must be at least 1")
    if args.warmup_records < 0 or args.timeseries_every < 0:
        parser.error("--warmup-records and --timeseries-every must be nonnegative")
    if args.cxl_home and not args.cxl_traffic:
        parser.error("--cxl-home needs --cxl-traffic")

    started = utc_now()
    try:
        root = Path(args.output_root)
        root.mkdir(parents=True, exist_ok=True)
        # mkdtemp creates a new mode-0700 directory; earlier runs are never reused.
        # Absolute, so the captured runner path stays valid under cwd=run_dir.
        run_dir = Path(tempfile.mkdtemp(prefix=started.strftime("%Y%m%dT%H%M%SZ-"), dir=root)).resolve()
    except OSError as error:
        print(f"run_model: cannot create run directory under {args.output_root}: {error}", file=sys.stderr)
        return 1

    provenance = {
        "schema_version": PROVENANCE_VERSION,
        "run_id": run_dir.name,
        "run_utc": started.isoformat(timespec="seconds"),
        "invocation": {"argv": [sys.executable] + sys.argv, "cwd": os.getcwd()},
        "python": {"version": platform.python_version(), "executable": sys.executable},
        "inputs": {},
        # How strongly the replay was checked: 1 is the full check after every record.
        "full_check_every": args.full_check_every,
        # The optional outputs beside result.json (docs/metrics.md, Time series and event log).
        "timeseries_every": args.timeseries_every,
        "event_log": args.event_log,
        # Without --trace-manifest a trace has no recorded generator. The
        # configuration seed alone does not prove how the trace was produced.
        # With it, this becomes the checked generator manifest.
        "trace_generator": "unspecified",
    }
    try:
        result = execute(run_dir, args, provenance)
        result["provenance"] = provenance
        write_atomic(run_dir / "result.json", json.dumps(result, indent=2) + "\n")
    except (RunFailure, OSError) as error:
        stage = getattr(error, "stage", "io")
        failure = {"schema_version": PROVENANCE_VERSION, "status": "failure", "stage": stage,
                   "message": str(error), "context": getattr(error, "context", {}),
                   "provenance": provenance}
        try:
            write_atomic(run_dir / "failure.json", json.dumps(failure, indent=2) + "\n")
        except OSError:
            pass
        print(f"run_model: {stage} failed: {error} (logs and captured inputs in {run_dir})", file=sys.stderr)
        stderr_log = run_dir / "stderr.log"
        if stderr_log.exists():
            sys.stderr.write(stderr_log.read_text(encoding="utf-8", errors="replace"))
        return 1
    print(run_dir / "result.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
