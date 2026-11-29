# 0001 — Initial coherence and experiment contract

Date: 2026-10-18. Status: line-mode details accepted on 2026-10-25 by
[0002](0002-line-mode-acceptance.md), region details by
[0004](0004-region-mode-acceptance.md). Its split choices (full reservation,
inherited permissions, SPLIT markers, L < R fallback) are superseded by
[0005](0005-dual-mode-acceptance.md); only the split-on-access trigger remains.
Software details were accepted by
[0007](0007-realism-pass.md) row 15 (model only). The user selected MSI, two
agents, globally serialized operations, and splitting on another agent's access
as the starting point. The remaining details below require review of the draft.

## Context

The October 19 milestone in [the proposal](../proposal.md) is protocol
specification and reviewing resources. The user has done reading; this change
addresses the repository specification. It does not claim to complete or
summarize that reading, reproduce a cited paper, or implement the next milestone.

One contract must support the C++ reference model, SystemVerilog directory and
caches, scoreboard, and four-mode experiments. Small explicit ordering and
capacity rules make a first end-to-end implementation feasible.

## Selected starting point and proposed details

- MSI permissions with write-back/write-allocate private line caches. A separate
  dirty bit distinguishes permission from actual modification.
- Two agents and one globally active trace operation. Use ready/valid channels
  and explicit probe and grant completion acknowledgments.
- Route dirty data through memory before another agent receives data. Keep
  cache geometry and scheduling constant across modes.
- Coarse state covers an aligned region with conservative permission masks.
  Invalidate/downgrade actual cached lines throughout that region.
- Split on a demand with another agent registered, for reads as well as writes.
  Reserve all child slots before publishing, inherit permissions, retain a
  SPLIT marker, and keep dirty data in the caches until ordinary transitions.
- If a full split cannot fit the entire line table, handle the request coarsely
  and expose a capacity-fallback counter. Otherwise reclaim line slots with
  completed inclusive evictions. Do not merge live split regions.
- A versioned text trace carries explicit HANDOFF records. Software mode expands
  them into producer writeback and consumer invalidation; hardware modes use
  their ordering without extra maintenance.

Canonical details are in [protocol](../protocol.md),
[trace format](../trace-format.md), [configuration](../configuration.md), and
[metrics](../metrics.md). The [test trace](../../workloads/tests/README.md)
provides a concrete example for review.

## Alternatives and tradeoffs

| Choice | Alternative | Reason for proposal and limitation |
| --- | --- | --- |
| MSI | MESI/MOESI | Fewer permission transitions; extra clean upgrades and memory traffic are accepted |
| Global serialization | Concurrent requests with per-unit arbitration | Simpler reference order and acknowledgment rules; no throughput claims |
| Memory-mediated transfers | Direct owner forwarding | One memory authority after downgrade; transfer costs reflect this choice |
| Full-region split reservation | Sparse materialization with subregion presence tracking | Straightforward inheritance/capacity accounting; initially consumes slots for absent lines |
| Coarse fallback when L < R | Reject configuration or flush/restart line-only | Preserves progress and data for undersized tables; dual mode can remain coarse |
| Retained SPLIT marker | Merge after inactivity | Prevents accidental mixed permissions; costs region storage even when children are gone |
| Simple text records | JSON lines or binary trace | Easy inspection and C++ parsing without a JSON trace dependency; intentionally limited operations |

These are controlled project design choices, not performance claims about the
alternatives. The functional model cannot establish cycle-accurate latency.

## Review and next milestone

Review particularly the global ordering limit, conservative ownership, full
split reservation/fallback, and software handoff contract. Once accepted, change
the draft statuses together and implement the standalone line model and test trace
replay before dependent RTL. Simulator adapter selection remains a later harness
decision; the documents do not presume DPI is installed or selected.
