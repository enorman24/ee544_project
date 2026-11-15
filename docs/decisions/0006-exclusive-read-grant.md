# 0006 — Exclusive grant for a lone reader

Date: 2026-11-13. Status: **accepted** 2026-11-13 by Elliot, every
recommendation below; Joydeep to be told. The rule text lives in
[the protocol](../protocol.md#demand-transitions),
[configuration](../configuration.md), and [metrics](../metrics.md); this
record gives the reasons and alternatives.

## Context

In line and region modes a GetS to an untracked unit gets GrantS, so a private
read followed by a write costs a second request (an upgrade, counted as
`cache_permission_misses`). A dual region entry is always M, so the same
private read gets GrantM and the later write hits
([0005](0005-dual-mode-acceptance.md)). Part of dual mode's advantage on
private data would then come from an exclusive grant, not from granularity, and
the comparison would credit it to the wrong cause.

Real CPUs avoid the upgrade with MESI's E (exclusive, clean) state: a read that
finds no other copy gets a writable clean copy, and a later write needs no
message. Our caches already have that state: M is a permission with a separate
dirty bit (protocol, States and data authority), so M with dirty clear is E.
Region mode already returns GrantM to its M owner's GetS for a missing line
(0004). This decision lets line and region modes use the same rule as MESI for
a lone reader.

## Decision

| # | Question | Recommendation | Alternatives considered |
| --- | --- | --- | --- |
| 1 | What changes | A GetS that finds its entry U or absent gets GrantM and leaves the entry M, {requester}. The line is installed M and clean; a store later sets dirty with no request. Every other transition is unchanged | Also grant M when the only registered agent is the requester (region S, {a}, GetS for another line): saves more upgrades in region mode but changes a second row and triggers upgrade promotion. Silent E→M without M permission: needs a new cache state |
| 2 | Always on, or a configuration option | Option `read_grant: shared \| exclusive`, default `shared`. The 185+ existing cases and hand counts stay valid, and results can show both | Always on: one rule, but every line and region baseline, directed hand count, and saved result changes |
| 3 | Which modes | Line, region, and dual line entries: it is one row of the shared transition table. Dual region entries are already exclusive | Line and region only: dual line entries created from U by a split would follow a different rule from the same row |
| 4 | Counters and storage | No new counters. Upgrades show as fewer `cache_permission_misses`; the cost shows as ProbeS to a clean M holder when the other agent reads (one probe, no writeback). In region mode that ProbeS covers the whole region, so the owner's other clean M lines become S, counted as collateral downgrades. Storage is unchanged: the entry state already has U, S, and M | A separate counter for "probes of clean M lines": derivable from probes minus writebacks |
| 5 | Result format | Keep `diagnostics_v3` (the counter set is unchanged) and record `read_grant` in the result's `configuration` (9 effective fields instead of 8) | New measurement scope `diagnostics_v4`: needed only if counters change |
| 6 | Comparison | Report every mode with `exclusive` as the headline, since real directories grant E, and with `shared` as a second column | `shared` only: overstates dual's private-data advantage |

## Consequences

- **Specs (applied 2026-11-13):** protocol transition table (U/absent GetS
  row, with the option) and a note that clean M is the E state; configuration
  field `read_grant` (required, like every field, so every config file gains
  it); metrics `configuration` field count.
- **Model:** one transition row behind the option; `config` parsing and the
  result `configuration`; `run_model.py` and tests that count configuration
  fields.
- **RTL:** a `READ_GRANT_EXCLUSIVE` package parameter generated from the
  config, and the directory's U-GetS grant. The cache needs no change: it
  already installs GrantM for a GetS (dual mode). Check any assertion that ties
  GrantS to GetS.
- **Configs:** `exclusive` variants of the default line, region, and dual
  configs.
- **Directed tests** (hand-calculated counts), each in line, region, and dual
  mode where it applies:
  - a private read then write: no permission miss with `exclusive`;
  - a read, then the other agent's read: one ProbeS, no writeback, entry
    S, {a, b};
  - a read, then the other agent's write: one ProbeI, no writeback;
  - a read, then a write, then the other agent's read: ProbeS with one
    writeback.
- **Regression:** the existing directed traces and tiny presets replayed on
  the `exclusive` configs in `make rtl-test`.
