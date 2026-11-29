# Design decisions

- [0001: Initial protocol](0001-initial-protocol.md) — proposed details for the
  selected MSI/two-agent starting point and October 19 specification milestone.
- [0002: Line-mode acceptance](0002-line-mode-acceptance.md) — accepts the v1
  line-mode simplifications and records planned forwarding and transient-state
  work.
- [0003: Line RTL interface](0003-line-rtl-interface.md) — accepted packed
  message types, testbench memory, generated config package, channels, and
  model comparison at completion boundaries.
- [0004: Region-only mode acceptance](0004-region-mode-acceptance.md) — accepts
  the region-only rules, with releases changed to carry a "last line in region"
  bit; implemented in the model and RTL.
- [0005: Dual-grain mode acceptance](0005-dual-mode-acceptance.md) — dual
  mode with MGD's one-line split and presence bits; accepted, implemented
  in the model and RTL.
- [0006: Exclusive grant for a lone reader](0006-exclusive-read-grant.md) —
  accepted: an option to grant M for a GetS that finds no entry, like MESI's
  E state, so the mode comparison does not credit it to dual mode.
- [0007: Realism pass](0007-realism-pass.md) — accepted and implemented in the specs and model (software mode and silent
  clean evictions model only; the RTL runs the rest); row 14 pending: up to 16 agents,
  set-associative tables with pseudo-LRU, forwarding, upgrades without data,
  silent clean evictions, traffic counters, and software mode, each with a
  setting that keeps today's behavior.
- [0008: Owner bypass](0008-owner-bypass.md) — accepted, implemented in the model: a dual region's
  owner skips the directory on its own misses, using the region entry as the
  permission; model only, with a masked REGION probe as the sweep.
- [0009: MGD-style dual variant](0009-mgd-dual-variant.md) — accepted,
  implemented in the model: two dual-mode options, MGD's lazy merge and one shared pool for
  line and region entries, with a fixed-split sweep as the control; model only.
- [0010: Sectored region entries](0010-sectored-region.md) — accepted,
  implemented in the model: a region-mode option that keeps one tag per region but a sharer
  mask and M bit per line, the equal-bit control for dual mode; model only.

Use `NNNN-short-title.md` for decisions that affect multiple components. Record:

- Status and date.
- The problem and relevant proposal constraints.
- The selected behavior and alternatives considered.
- Consequences for model, RTL, verification, and experiments.

Protocol state choices, split/capacity behavior, trace encoding, simulator
integration, and storage-budget comparisons merit records. Keep the current
interface definitions in the main design documents; link to decisions for why.
