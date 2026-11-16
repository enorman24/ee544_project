# Region RTL Implementation Plan

> **For agentic workers:** use subagent-driven development. Elliot authorized
> implementation of the proposed sequence, with user review at the end.

**Goal:** run line and region configurations through shared RTL and compare
completed operations, state and diagnostic counters with CoherenceModel.

**Architecture:** generalize the existing dgc_line_* modules in place; retain
module/test names to avoid an unrelated rename. Private caches remain line
arrays. Directory lookup/probe scope uses the configured tracking unit, while
memory/grant/commit addresses remain actual lines. Use the accepted serialized,
memory-mediated protocol and existing channels.

**Tech stack:** SystemVerilog/SVA, C++17 DPI/reference model, Python via .venv,
GNU Make, VCS and Verible.

**Spec:** [protocol](../protocol.md), [metrics](../metrics.md),
[0004](../decisions/0004-region-mode-acceptance.md),
[0003](../decisions/0003-line-rtl-interface.md).

## Global constraints

- Preserve existing user changes; never stage, commit, push, or clean builds.
- One RTL simulation/build owner at a time. Parent owns docs/tasks.md.
- Line and region only; dual/software, concurrency, forwarding and latency
  metrics remain outside scope.
- Probe targets in agent order; matching lines in address order. Stream dirty
  lines with memory acknowledgment before continuing; exactly one ProbeDone.
- Keep every data, metadata, pointer and counter comparison after each record.
- Use the approved region model; do not change it to accommodate RTL mismatches.
- Follow local lowRISC RTL/DV guides, including _d/_q and FSM conventions.
- Existing 38 line regression cases must continue to pass. New region counts
  must agree with the independent hand values already checked by the model.

## Review focus

- Last dirty line released then another line of the same region requested:
  free first; a subsequent GetS receives S. Covered by task 2 directed test.
- S requester writes an absent sibling: promote its surviving S lines only
  after other holders lose permission. Covered by task 2 directed test.
- Dirty slots in reverse address order, with stalls: ordered data returns,
  stable payload and one final ProbeDone. Covered by tasks 1–3.
- Region replacement probes requester while it waits for a different region:
  preserve independent probe service and target address. Covered by task 3.
- R=1, E different from L, and one cache/directory slot: no zero-width indexing,
  unintended line-table sizing or stale registrations. Covered by tasks 1–3.

## Task 1: region-capable DPI comparison

Files: tb/dpi/dgc_dpi.{hpp,cc}, dgc_dpi_pkg.sv, dgc_dpi_test.cc;
all dgc_probe call sites under tb/sim; decision 0003 and tb/dpi/README.md.

- [x] Extend dgc_probe(agent, base, invalidate, scope): append unsigned scope
  (0 line, 1 region), update all C++/SV callers, and compare scope explicitly.
- [x] Accept line/region, reject dual/software. Size/bound directory reports
  with active L/E. Keep all per-record completeness and metadata checks.
- [x] Compare accepted memory write order to model MemWrite events, with the
  existing byte validation. Add negative order/scope tests and region replay
  through the fake-RTL DPI harness, including E != L and multi-dirty probes.
- [x] Update decision 0003/API docs with current comparison behavior, keeping
  actual RTL support status line-only until task 2.
- [x] Targeted make model-dpi-test, make model-test, then make sim TEST=dpi_check
  WAVES=0 and make sim TEST=line_trace WAVES=0; lint/format changed SV.
- [x] Independent source review before task 2.

## Task 2: shared controllers, measurements and assertions

Files: rtl/common/dgc_pkg.sv, dgc_line_top.sv, dgc_line_counters.sv;
rtl/cache/dgc_line_cache.sv, rtl/directory/dgc_line_dir.sv;
tb/assertions/* relevant SVA/binds; tb/sim/line_trace/line_trace_tb.sv;
package check tests and decision 0003. Small directed traces/configs if needed.

- [x] Add req_t.last_line for PutS/PutM (line releases always true; demand
  unused field zero), document/update package checks. Use active L/E capacity
  and configured scope in top/directory/SVA with checked width conversions.
- [x] Directory transactions retain target line and tracked-unit base. Lookup,
  replacement and probe scope use unit; reads/grants/commits retain target.
  Last-line release controls registration removal; no pointer change on free.
- [x] Cache probes visit matching valid lines in increasing address order,
  emitting each dirty payload and local change before one final ProbeDone.
  Keep probe service independent of a waiting demand; preserve stalled payloads.
- [x] Compute last_line excluding victim, accept owner GetS GrantM, promote
  requester S siblings on coarse GrantM installation before store/Commit.
- [x] Classify collateral measurement events against aligned demand target;
  exclude directory replacement. Retain correct allocation/free/eviction peaks.
- [x] Generalize scope/alignment/outstanding-request assertions. Check release
  bit, grant promotion, response membership/order, pending writes and final
  ProbeDone, without weakening existing line checks.
- [x] Derive/update watchdog for cache scan, region dirty returns, both agents
  and memory service bound. Document derivation beside testbench rules.
- [x] Run smallest relevant region traces as behaviors arrive, then all eleven
  directed cases once, existing line regression, lint and format checks.
- [x] Independent correctness/FSM review before task 3.

## Task 3: automated region regression

Files: scripts/rtl_test.py, Makefile/mk targets only if needed, tb/sim/README.md,
README.md and test documentation; directed trace/config additions as needed.

- [x] Extend make rtl-test with all eleven region-directed replays at seeds
  1–3 and four tiny presets on region-default and region-evict at seeds 1–3.
  Keep the existing 38 cases and filtering/reproducer behavior.
- [x] Add directed coverage absent from existing traces: R=1, one-slot geometry,
  reverse-address dirty probes, sole M release followed by same-region GetS,
  and requester-as-victim. Preserve expected values and configuration/seed.
- [x] For directed runs, verify all counters against the independent expected
  values as well as per-record model checks. No invented expected counts.
- [x] Run full make rtl-test once after targeted cases pass, make model-test,
  make sv-lint, make sv-format-check and make check. Save failures/reproducers.
- [x] Independent task review.

## Task 4: current documentation and final review

- [x] Update supported-mode status in owning specs, decision 0004, root/model/
  config/test/DPI/SVA/simulation READMEs and tasks, without rewriting history.
- [x] Review complete diff against the starting uncommitted worktree. Resolve
  correctness findings, rerun affected checks only, and record commands/outcomes.
- [x] Final independent review; report result and limitations to Elliot. No
  staging or commits. Model-only fallback is no longer needed for region if
  the RTL pass bar is met; dual remains a separate decision.
