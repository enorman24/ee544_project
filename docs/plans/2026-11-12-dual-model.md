# Dual-Grain Model Implementation Plan

Status: **approved by Elliot 2026-11-12 with every recommendation below**,
including the decision 3 renames (made in metrics at stage 3, owner first) and
the decision 5 line RTL counter edits. **Stages 0–4 implemented and verified
2026-11-12; waiting for Elliot's review.** Rules:
[protocol](../protocol.md#dual-grain-mode) and [metrics](../metrics.md),
accepted in [0005](../decisions/0005-dual-mode-acceptance.md). Log exact commands
and outcomes in [tasks](../tasks.md).

## Goal

Run dual-grain mode in the C++ model with the `diagnostics_v3` counter set,
verified by the byte scoreboard, the dual invariants, and hand-written test
traces. Line and region behavior must not change. Dual RTL and software mode
are outside this plan; the RTL plan follows it.

## Approach

Extend `CoherenceModel` rather than add a separate dual model. In dual mode the
existing table becomes the line table, and the tracked unit is the line
(`unit_base` returns the line), so every probe, the line-mode transition table,
and the line release rule are reused unchanged. Dual mode adds a region table
beside it, a routing step before the transition, the one-line split, region
releases, and region replacement. Each is a few branches on code that the line
and region regressions already cover.

## Decisions needed

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | Where do dual region entries live? | A new `RegionEntry` (valid, base, owner, presence) in a separate `ModelSnapshot::dual_regions` vector with its own `dual_region_next_slot`, empty outside dual mode. `directory` stays the only table in line and region modes and is the line table in dual. Folding owner and presence into `DirectoryEntry` would give region-mode entries fields they never use |
| 2 | Presence vector type | `std::vector<bool>` sized R. A 64-bit mask would need a new `region_lines` ≤ 64 limit in configuration, and 1–8 KiB regions with 64-byte lines need up to R = 128 |
| 3 | Per-table occupancy and evictions in `diagnostics_v3` | Metrics already requires a peak for each table, but no field names exist. Replace `peak_entries_live` and `directory_evictions` with `peak_line_entries_live`, `peak_region_entries_live`, `line_directory_evictions`, and `region_directory_evictions` in every mode; the inactive table reports 0. v3 is a new scope, so this costs no compatibility, but it renames two line/region fields in the model, RTL counters, and DPI. Alternative: keep the v2 names and add dual-only per-table fields, so line/region results have two names for one quantity. Changes accepted metrics text ("report one peak, `peak_entries_live`"). Per-table evictions satisfy "by table and cause" because each table has one eviction cause in every mode: line-table victims are `split_replacement` in dual and `directory_replacement` otherwise; region-table victims are `directory_replacement` |
| 4 | Events for the new counters | Add a `DirectoryTable` field (line or region) to DirectoryAllocate/Free/Evict events, and two event kinds: `Split` (one per split, at Commit) and `PresenceTransfer` (the owner's bit was set). Each counter keeps one event source, as in the region plan |
| 5 | Line RTL counter edits in stage 3 | Stage 3 must change `dgc_line_counters.sv`, `line_trace_tb.sv`, and `dgc_dpi.cc`, which Elliot owns: the DPI adapter's `static_assert` requires the RTL to report every model counter. Authorize those edits (new fields 0, renames from decision 3) |
| 6 | Review | One review of the completed implementation, as for the region model; subagent review allowed |

## Traps

- **Mode ternaries.** Every `mode == Mode::Line ? x : y` treats dual as region:
  `reset()` would size `directory` to E, `unit_base()` would return the region
  base, and `invariants.cc` has its own region-sized `unit_bytes` and an E
  `capacity` check. Dual needs the line unit and L in all of them. Grep for
  `Mode::Line ?` rather than trusting this list.
- **Allocation before routing.** `apply()` calls `allocate_directory(tx)` for
  every demand. In dual that would create a line entry on every miss; route
  first, and allocate a line entry only for a split.
- **Invariant loop.** The per-line loop requires a directory entry for every
  cached line and a line entry for every M copy, so it rejects every present
  line. It needs a dual branch: the line entry if one exists, else the presence
  bit. Checks added after the loop cannot fix this.
- **Release coverage.** `release()` throws "release has no directory coverage"
  when `find_directory` misses; check the region table before that throw.
- **Positional `Event` initialization** in `emit()` and the hit/miss
  `push_back`: add the `DirectoryTable` field last, with a default.

## Stage 0: baseline

`build/region-baseline/compare.sh` covers only 12 line cases. Copy it to
`build/dual-baseline/` and add region mode: the 12 `region-*-v1` traces on
their configs (see [workloads/tests](../../workloads/tests/README.md)), the
three line traces on `region-default.yml`, and the tiny presets on
`region-default.yml`. Save with the current HEAD build. Stages 1–2 must
reproduce every file exactly (`cmp`).

## Stage 1: dual tables, private regions, releases, region replacement

- Accept `Mode::Dual`. `reset()` sizes `directory` to L and `dual_regions` to E.
  `unit_base` is the line in dual mode; add `region_base`.
- **Routing** in `apply()` for a GetS/GetM: line entry for the target, then the
  existing path. Else a region entry owned by the requester: read memory,
  GrantM, set the presence bit. Else no entry: allocate a region slot (below),
  GrantM, owner and one presence bit. A region entry with another owner throws
  a ModelError until stage 2.
- **Releases:** a line entry tracks the line, then the existing line rule (the
  last-line bit is always set because the unit is the line). Else the owner's
  present line: clear the bit after any PutM writeback; free the entry with a
  region-table DirectoryFree when no bit remains. Anything else is a ModelError.
- **Region replacement:** round-robin over `dual_regions`; for the victim, one
  `probe(owner, line, invalidate)` per present line in address order, cause
  `DirectoryReplacement`, then a region-table DirectoryEvict.
- **Invariants** (`invariants.cc`): region entries have an aligned unique base,
  an owner below `agent_count`, and at least one presence bit; no line has both
  a line entry and a set presence bit; every cached line is covered by a line
  entry naming its holder or by its owner's presence bit with the line in M;
  every presence bit names a line the owner holds. The existing line-entry checks
  already give exact registration with the unit as the line.
- Result JSON and `run_model.py` keep refusing dual mode until stage 3.
- Core tests in `coherence_model_test.cc` for each rule, checked through events
  and snapshots.

Pass: stage 0 files identical; `make model-test`; `make rtl-test` (113 tests).

## Stage 2: splits

- In routing, a region entry with another owner splits: allocate a line entry
  with the existing `allocate_directory`, giving a victim cause
  `SplitReplacement` (a new `Cause`); if the owner's bit is set, clear it and
  start the entry as M, {owner}, else U; then run the existing line transition.
  Free the region entry if no bit remains. `Metrics` has no `split_replacement`
  field until stage 3, so stage 2 tests check the cause through events.
- The first line transition after a present-bit split is "M, b != a", so the
  owner gets a LINE ProbeS or ProbeI and memory gets any dirty data, as in line
  mode.
- Core tests: splits of present and absent lines on reads and writes,
  precedence of a line entry over the owner's region, a split that empties the
  presence vector, and a split whose line-table victim belongs to another
  region.

Pass: as stage 1.

## Stage 3: `diagnostics_v3`

Add `split_line_allocations`, `split_owner_transfers`, and a `split_replacement`
member in each cause-nested counter, plus the decision 3 fields. Write mode
`dual` and scope `diagnostics_v3` for every mode in `result.cc`, and update
`run_model.py` and its tests. Update the RTL counters, line testbench, and DPI
adapter in the same stage (decision 5), following the counter and result-JSON
rows of the [change-together table](../README.md#change-these-together).
The table-search counters (`directory_line_probes`, `directory_region_probes`)
are still proposed and stay out of v3.

Pass: stage 0 counters unchanged after mapping renamed fields (a short compare
script in the session scratchpad), new fields 0 in line and region results;
`make model-test`; `make rtl-test`; `make sv-lint`; `make sv-format-check`.

## Stage 4: test traces and end-to-end runs

- The 0005 directed tests as `workloads/tests/dual-*-v1.trace`, with counts
  calculated by hand in [workloads/tests/README.md](../../workloads/tests/README.md).
- Replay the line and region test traces in dual mode: identical read data,
  new counts, and `false_invalidated_lines` 0.
- Configs `dual-default.yml` (`default.yml` with only `mode` changed),
  `dual-small-l.yml` (forces split victims), and `dual-small-e.yml` (forces
  region replacement with surviving line entries). Ask before staging them.
- Run the tiny presets in dual mode with `make workload-run`.
- `make check`, `make model-test`, and the dual runs from `make model-run`.

Then Elliot's review, and the dual RTL plan.
