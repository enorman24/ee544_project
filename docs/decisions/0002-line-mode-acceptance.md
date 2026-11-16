# 0002 — Line-mode protocol acceptance and planned evolution

Date: 2026-10-25. Status: accepted for line mode. Region, dual, and software
details from [0001](0001-initial-protocol.md) were accepted later by
[0004](0004-region-mode-acceptance.md), [0005](0005-dual-mode-acceptance.md),
and [0007](0007-realism-pass.md).

## Decision

Elliot accepted the line-granularity rules of [the protocol](../protocol.md) as
the v1 design. These are deliberate simplifications for initial testing, chosen so
that later versions can relax them:

1. **Global serialization.** One trace operation is active at a time, including
   hits; the directory accepts one request at a time. The protocol therefore
   has no transient states.
2. **Memory-mediated dirty transfers.** A dirty owner writes back through memory
   before another agent is granted the line; there is no cache-to-cache
   forwarding.
3. **Full-line upgrade grants.** An S-to-M upgrade receives the full line, which
   counts as a memory read.

Costs are the same in every hardware mode, so mode comparisons stay fair. v1
makes no claims about concurrent throughput, and its absolute traffic is higher
than a production protocol's.

## Planned evolution

These are expected later work, not v1 scope. Track them in docs/tasks.md.

| Feature | Planned approach | Order |
| --- | --- | --- |
| Cache-to-cache forwarding | Configuration option (for example `dirty_transfer: memory \| forward`) rather than a replacement, so it becomes an experiment axis | First: easy while serialized |
| Transient states and concurrent requests | Line mode first: per-line busy state in a blocking directory (Primer ch. 8 style); requests to a busy line stall. Agents issue independently under a new trace version with explicit dependencies | After forwarding; stretch goal after dual-grain RTL works |
| Concurrency in region and dual modes | Keep the directory frozen during a split even when other requests are concurrent | Only after line-mode concurrency is verified |
| Permission-only upgrades | Optional; full-line upgrades are acceptable for now | Low priority |

Forwarding comes before concurrency because, under serialization, forwarding
adds only a data path; under concurrency it also adds owner/directory races
that need transient states.

## Build v1 so that these changes stay cheap

- **Model:** keep the C++ model atomic (one stable-state step per operation).
  Under concurrency, the RTL logs the directory's per-line serialization order
  and the model replays it; transient states do not enter the model. Forwarding
  later changes only traffic accounting.
- **Cache controller:** assert that no probe targets a line with the cache's own
  request outstanding, with a comment that this is where transient states go.
  Grant installation must not depend on where the data came from.
- **Directory:** hold the active transaction as a struct (requester, ID, line,
  phase) so it can later become a per-line table with busy bits. Use state
  enums that can gain values.
- **Metrics:** count data messages by source (memory or peer cache) so
  forwarding shows up as a measurable difference. Deferred until forwarding
  is built (Elliot, 2026-11-01; see 0003 resolved question 8).
- **Interfaces:** keep the separate channels, transaction IDs, and completion
  messages (ProbeDone, Commit/CommitAck) even where serialization makes them
  look redundant; concurrency depends on them.

## Related tooling decisions (2026-10-25)

The model is C++17 built with GNU Make and integrates with VCS through DPI-C.
Model before RTL for each mode. See [tb/sim/](../../tb/sim/README.md).
