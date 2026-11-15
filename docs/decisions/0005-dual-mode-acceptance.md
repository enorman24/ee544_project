# 0005 — Dual-grain mode acceptance

Date: 2026-11-11; redrafted 2026-11-12 around MGD's split (Elliot's choice).
Status: **accepted** 2026-11-12 by Elliot, reviewed one row at a time,
including `diagnostics_v3` as the results scope, and by Joydeep. Implemented
in the C++ model ([plan](../plans/2026-11-12-dual-model.md)) and the RTL
([plan](../plans/2026-11-12-dual-rtl.md)).
The rule text now lives in [the protocol](../protocol.md),
[metrics](../metrics.md), and [configuration](../configuration.md); this record
gives the reasons and alternatives. Software mode, latency, and traffic byte
counts stay out of scope.

## Context

Region-only mode ([0004](0004-region-mode-acceptance.md)) uses one entry per
region but probes the whole region, so sharing one line costs collateral
downgrades and false invalidations on the others. Line mode avoids that at R
entries per region. Dual mode tracks a region coarsely while one agent uses it
and gives shared lines their own line entries.

[0001](0001-initial-protocol.md) chose a full split: reserve all R line slots,
inherit the region's permissions into each, and keep a SPLIT marker. It rejected
"sparse materialization with subregion presence tracking" for simpler
accounting. This draft reverses that and follows the dual-grain directory of
Zebchuk, Falsafi, and Moshovos, *Multi-Grain Coherence Directories*, MICRO 2013,
§3.3–3.4: a region entry has one owner and a presence bit per line, and a split
creates one line entry. Presence bits make registration exact, which removes
reservation, the L < R fallback, inherited registrations, and markers.

## Decision

| Topic | Decision | Alternatives considered |
| --- | --- | --- |
| Tables | E region slots and L line slots, each round-robin with its own pointer. Line slots are as in line mode | One table with mixed entry sizes, as in MGD: adapts capacity to the workload, but replacement and storage budgeting get harder. Deferred, not rejected; listed under Later in [tasks](../tasks.md) |
| Region entry | Valid, region tag, one owner, and a presence bit for each line the owner caches that no line entry tracks. Permission is always M: an owner's GetS gets GrantM, like MESI's exclusive state for private data. No S state, so no upgrades and no promotion in dual mode | Region-mode entry with S/M and mask (0004): a region GrantM would promote owner lines that line entries track, unless grants carried the presence vector. S/M plus presence: saves one ProbeS when another agent first reads an owner's clean line, at the same promotion cost |
| Demand routing | Search both tables in the same cycle; a line entry takes precedence. Line entry: line-mode transition. Else a region entry owned by the requester: read memory, set the presence bit, GrantM. Else a region entry with another owner: split. Else allocate a region entry owned by the requester with that line present, GrantM. Line entries for other lines of the region may exist meanwhile. Table-search counters count only searches whose result is used: one line-table search on a line hit, plus one region-table search otherwise | Region first: valid only if region and line entries never overlap, which this design allows. Sequential search in RTL: adds a cycle real hardware would not, biasing dual-mode latency |
| Split trigger | A GetS or GetM from an agent other than the owner, for a line no line entry tracks. Reads and writes alike. Hits and releases never split | Writes only: a read of the owner's dirty line would need a coarse probe. A sharing threshold: extra state and a tuning parameter |
| Split | Allocate one line entry for the target with ordinary line-table replacement; a victim's traffic has cause `split_replacement`. If the owner's presence bit is set, clear it and start the entry as M, {owner}; otherwise start it in U. Then apply the line-mode transition. Free the region entry if its presence vector becomes empty. Other lines are untouched | Full split (0001): reserves R slots, inherits permissions into absent lines, and needs a marker and a fallback for L < R |
| Releases | A line tracked by a line entry uses the line rule. Otherwise the owner's PutS/PutM clears its presence bit, writing data for PutM, and the entry is freed when no bit is set. Dual mode ignores the last-line bit | Last-line rule (0004): coarser than the presence bits the directory already has |
| Region replacement | Inclusive: the victim's owner gets a LINE-scope ProbeI for each present line, in address order. Line entries of that region are unaffected. Dual mode sends no REGION-scope probes | One REGION-scope ProbeI: also invalidates owner lines that line entries track |
| Merging | None. A line entry is freed when its mask empties; the owner's next miss on that line sets its presence bit again | MGD's lazy merge when evicting a line entry whose only sharer owns the region: saves that ProbeI and refetch, but needs a region lookup during replacement |
| Invariants | Each line is tracked by at most one of a line entry or a set presence bit. A valid region entry has at least one presence bit. Registration is exact in both tables: every cached copy is registered, and a set presence bit means the owner holds that line in M | Coverage-only checks (the full split needed them for inherited registrations) |
| Metrics | `false_invalidated_lines` and `collateral_downgraded_lines` stay in dual results and are always 0. Split counters and storage change as in Consequences | — |

## Consequences

- **Specs (applied):** set the dual status in the protocol, configuration,
  and metrics headers. In the protocol, replace the dual sentences in States
  and data authority (COARSE records, SPLIT markers, and "a coarse entry has
  no per-line resident bitmap"), the dual release sentence, the dual capacity
  sentence, and the Dual-grain split section with the rules above. In
  configuration, drop the sentence that L < region_lines exercises split
  fallback. In metrics:
  - Replace the split table with `split_line_allocations` (line entries a split
    creates) and `split_owner_transfers` (splits whose target was present at the
    owner, so the owner was probed). Drop `split_attempts`, `split_completed`,
    `split_capacity_fallbacks`, `split_reserved_slots_peak`,
    `split_victim_entries`, `split_line_initializations`, `line_slots_reserved`,
    and `split_markers_live`.
  - Keep the `split_replacement` cause for line-table victims evicted to make
    room for a split, so invalidations, writebacks, and bytes caused by splits
    stay separate from region-table `directory_replacement`.
  - Storage: a dual region slot costs 1 valid + T_R tag + p(A) owner + R
    presence bits, with no split workspace:
    `dual = L * (1 + T_L + 2 + A) + p(L) + E * (1 + T_R + p(A) + R) + p(E)`.
    The example configuration gives 622 bits, not 645.
  - Note in 0001 that 0005 supersedes its split choices.
- **Results:** `measurement_scope` `diagnostics_v3` replaces `diagnostics_v2`
  for all three modes, following 0004's precedent: one shared counter set, with
  the split counters 0 in line and region modes. Update `run_model.py`, the RTL
  counters, the DPI comparison, the tests that check the scope string, and the
  saved region baseline JSON in the same change.
- **Model:** a region table keyed by region base beside the line table in
  `CoherenceModel`, with the routing above, the one-line split, region
  replacement by per-line ProbeI, the new counters, and the invariants. Every
  dual probe and grant is LINE scope, so the earlier concern about probes
  matching by `unit_base` does not arise in dual mode.
- **RTL:** the directory gains a region table (tag, owner, presence) searched
  in the same cycle as the line table. A split is a line allocation inside the
  existing transaction; region replacement steps through the presence bits
  sending line ProbeIs. The cache needs no change: with LINE-scope probes and
  grants it behaves as in line mode (`UNIT_LINES` = 1, so the last-line bit is
  unused), and it already installs a GrantM for a GetS. New assertions: no line
  tracked by both a line entry and a presence bit; no valid region entry with
  an empty presence vector; no REGION-scope probe or grant in dual mode.
- **Configs:** `dual-default.yml` (`default.yml` with only `mode` changed), a
  small-L config that forces line-table victims during splits, and a small-E
  config that forces region replacement with surviving line entries.
- **Directed tests** (hand-calculated counts):
  - a private region with reads then writes: the owner's GetS gets GrantM and
    the later write hits, so no permission miss;
  - a split on read of an owner's dirty line: line ProbeS and one writeback;
    the owner's other lines stay M;
  - a split on write: ProbeI of the target line only;
  - a split on a line the owner does not hold: no probe, entry from U;
  - an owner miss on a line a line entry tracks (precedence);
  - owner releases emptying the presence vector, then the other agent getting
    its own region entry with no split;
  - a split that clears the last presence bit and frees the region entry;
  - region replacement: per-line ProbeI to the owner, line entries survive;
  - a line-table victim evicted to make room for a split;
  - the line and region test traces replayed in dual mode.

## RTL

The dual RTL extends the existing directory module (`dgc_line_dir`) with a
region table; the cache and top level are shared with line and region modes.
