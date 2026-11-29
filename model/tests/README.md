# Model tests

`make model-test` runs small exception-based C++17 test binaries with no
external framework, then the Python integration suites. Run from the repository
root so paths to test traces and configurations resolve.

`parser_test.cc` checks actual test trace parsing, strict rejection, numeric
boundaries, and all-or-nothing trace loading. Select a group with
`MODEL_TEST_FILTER=handoff`, `config-valid`, `config-lexical`, `config-semantic`,
`encoding`, `trace-valid`, `trace-header`, `trace-records`, or `complete-input`.

`coherence_model_test.cc` checks typed-operation transitions, actual returned bytes,
stable metadata, event ordering/causes/IDs, reset, and basic cache/directory
replacement. `make model-core-test MODEL_CORE_TEST_FILTER=sharing` runs one
group; groups are `cold`, `private`, `sharing`, `writers`, `releases`,
`directory`, `invariants`, `region-registration`, `region-sharing`,
`region-probes`, `region-promotion`, `region-owner`, `region-releases`,
`region-replacement`, `region-invariants`, `region-one-line`,
`sectored-invariants` (each per-line encoding and coverage rule of
[sectored entries](../../docs/protocol.md#sectored-invariants) rejects a
corrupted snapshot), and the dual groups
`dual-private`, `dual-releases`, `dual-replacement`, `dual-line-releases`,
`dual-present-splits`, `dual-absent-splits`, `dual-split-free`,
`dual-split-victim`, `dual-replacement-lines`, `dual-invariants`, and
`dual-variant-invariants` (each lazy-merge and pool invariant of the
[variant](../../docs/protocol.md#variant-invariants) rejects a corrupted
snapshot beside one that validates), then
`exclusive-line`, `exclusive-region`, and `exclusive-dual`. `tree-plru` checks
the tree bit layout, victim and touch order on the bits alone; `sets` checks set
placement, set-local victims, both policies' victims in one set, a region probe
across sets, and dual's touch of a region entry that a line entry overrides.
`software` checks software mode event by event: misses and writes, a HANDOFF
rejected before any change, flushes and invalidations in address order (also
for a range longer than the cache), and the one-dirty-holder invariant.

`replay_test.cc` checks the byte scoreboard, counters, replay, and JSON writer.
Scoreboard corruption tests edit copies of a real step's result/snapshot (no
model hooks) and target state the stable invariants cannot see, such as dirty
bytes or memory-only lines. `make model-replay-test MODEL_REPLAY_TEST_FILTER=handoff`
runs one group; groups are `scoreboard-history`, `scoreboard-memory`,
`scoreboard-reads`, `scoreboard-metadata`, `scoreboard-reset`,
`scoreboard-touched-lines`, `full-check-interval`, `metrics`,
`handoff`, `replacements`, `boundaries`, `rejections`, `json`, `region-json`,
`dual-metrics`, `shared-metrics`, `region-traces`, `dual-traces`,
`exclusive-traces`, `sets-traces`, `traffic-traces`, `option-traces`,
`software-traces`, `miss-cause-traces`, `miss-cause-sums`, `bypass-traces`,
`bypass-properties`, `sectored-traces`, `sectored-properties`, `dual-variant-traces`,
`dual-variant-properties`, and the
directed groups `widths`, `transitions`, `evictions`, `directory`, `pointers`,
and `eof`. The directed groups run every record through `check_order`, which
checks the logical event order in `docs/protocol.md` (each probe and writeback
completes before the memory read and grant) and that probe targets are exactly
the set the transition table requires given the state before the record. These checks follow the model's fixed event order, which is stricter than the
protocol requires of RTL; they do not check RTL timing. They also check that only GetS/GetM/PutS/PutM consume requester IDs,
consecutively.

`region-traces` replays all twelve region test traces and all three existing line
traces on their region configs. Every shared counter is compared with the
independent hand values in [the trace walkthrough](../../workloads/tests/README.md#region-counters),
and the byte scoreboard checks every record.

`sets-traces` replays the traces under
[Agents, sets and replacement](../../workloads/tests/README.md#agents-sets-and-replacement)
on their configs, comparing every counter with the hand values and the events
that show each probe order and victim; its line-mode cases also run through
`check_order`.

`traffic-traces` replays four traces (one per mode, plus a dual release) and
compares every `diagnostics_v4` message and byte count with the hand values in
[Traffic](../../workloads/tests/README.md#traffic). The region, dual,
exclusive, sets and option groups also check identities that tie the traffic
to the v3 counters (for example, MemRead messages equal memory_line_reads, one
ProbeDone per probe, and one grant or FwdData per demand), and that each option
scalar is 0 unless its option is on (`empty_probe_targets` is 0 under `notify`).

`option-traces` replays the traces under
[Protocol options](../../workloads/tests/README.md#protocol-options) on the
`-forward`, `-permission` and `-silent` configs of all three hardware modes
(and `forward-scope` in line mode with `read_grant: exclusive`), comparing
every counter and traffic entry with the hand values. It also checks the
line-mode message order of a forwarded GetM and GetS, an Upgrade, a silent
eviction and the empty probe after it, and that a silently evicted line's
stale registration passes the invariants under `silent` but fails the
`notify`-only ones.

`software-traces` replays the software traces under
[Software mode](../../workloads/tests/README.md#software-mode), comparing every
counter and traffic entry with the hand values, and checks that the rejected
handoff and the missing return handoff fail in software mode with their errors
but pass in line mode.

`exclusive-traces` replays the six `exclusive-*` traces on the exclusive
configs, comparing every counter with the hand values in
[the Exclusive read grant section](../../workloads/tests/README.md#exclusive-read-grant),
and every other hand-written trace on its mode's exclusive config, checking that
the byte scoreboard passes. The core groups `exclusive-line`, `exclusive-region`
and `exclusive-dual` check the grant, probe and entry transitions event by event.

`dual-traces` replays the nine dual test traces and the three line traces on
dual configs, comparing every counter with the hand values in
[the Dual mode section](../../workloads/tests/README.md#dual-mode). It also
replays every region test trace in dual mode on `dual-default.yml` and on its
own region geometry, checking only that the byte scoreboard passes and that
false invalidations and collateral downgrades are 0.

`miss-cause-traces` replays the traces under
[Miss causes and bypass-eligible lookups](../../workloads/tests/README.md#miss-causes-and-bypass-eligible-lookups),
comparing every model-only counter and the listed shared counters with the hand
values. `miss-cause-sums` replays every test trace on every config in
`configs/` and its mode directories and checks that the causes sum to the
misses (and to the demand lookups in hardware modes), that no cause exceeds its
invalidation or downgrade counter, that bypass-eligible lookups are 0 in
line and software mode and in dual mode with `clean_eviction: notify`, and
that `sharer_present` and `region_sharer` are 0 with `read_grant: shared` and
`region_sharer` outside region mode, and that owner-region lookups are 0
outside dual mode and at least the dual bypass-eligible lookups. Pairs the model rejects are skipped
unless the metrics layer raised the error.

`bypass-traces` replays the fourteen owner bypass traces under
[Owner bypass](../../workloads/tests/README.md#owner-bypass) on their configs
(an existing dual config with its bypass table set in the test), comparing
every counter (0 unless the hand table lists it), each opcode's messages, the
cause totals given, and every link's message and byte counts, and reports all
mismatches together. `bypass-properties` replays every test trace and five
generated `random-tiny` traces (seeds 1-3 on `default.yml`, 1-2 on `dual-a4.yml`;
the make target generates them and passes them in `DGC_REPLAY_TEST_TRACES`) on
every config in `configs/dual/` with bypass tables of 1, 2 and 4 entries. Each
record runs with the bypass off and on: read bytes must agree, and the bypass
run passes the invariants and full scoreboard after every record; lookups plus
bypassed misses must equal the misses; under `notify` every empty non-sweep
probe must count in `bypass_stale_probes`. Over the suite every bypass counter must
be nonzero, and some GetS must come from an agent already in its line entry's
mask (a split's owner that holds nothing reading the line again).

`sectored-traces` replays the ten sectored traces and test 10 under
[Sectored region](../../workloads/tests/README.md#sectored-region) with
`region_entry: sectored` set in the test, comparing every counter, and the
messages and links where the hand tables give them, in the same way as
`bypass-traces`; each line column runs the same config with `mode: line`, and
each coarse column checks only the counters it lists. It also checks the probe
orders and victims the text names. `sectored-properties` replays every test
trace and the generated `random-tiny` traces on every config in
`configs/region/`, and on `region-silent.yml` with `read_grant: exclusive`, with
sectored entries: the invariants and full scoreboard
after every record, no demand probe, invalidation or downgrade beyond its
target line, no S-to-M change but a record's own grant, and the counters 0010
makes 0 at 0, with replacements, empty probes, forwarding, Upgrades,
`sharer_present` misses and an owner's miss on its own M line all exercised
over the suite. The two
[line equivalences](../../docs/protocol.md#sectored-invariants) are checked after
every record (read bytes, probe order, caches with their replacement state, and
every counter including traffic): each run again with fully associative tables
holding every unit the trace touches against line mode, and every config in
`configs/line/` against a sectored region config with `region_lines: 1` and the
line table's entries and ways. Every test trace on `configs/default.yml` and
every config in `configs/line/`, `configs/dual/` and `configs/software/` runs
with `region_entry: sectored` and must equal its coarse run in the same way,
since the field is inactive outside region mode.

`dual-variant-traces` replays the 21 traces under
[Dual variant](../../workloads/tests/README.md#dual-variant) with the merge and
pool fields set in the test, comparing every counter, message and link as
`bypass-traces` does, plus the counters each merge-off note names, and the
three pool traces that replace nothing against their two-table runs after every
record. It also checks the stale-owner mark through a merge on three short traces
written in the test (no README hand count): the mark continues through the
merge, and ends when the region entry holding the merged bit is freed or
replaced (each ending run gives one stale probe more without that rule). Two
more inline traces with merge, the bypass and (one of them) the pool keep that
mark's other rules as regression values from the model, not hand counts: a
split of the merged line moves the mark back into a line entry, and freeing
another region's entry leaves it. A hand-derived
pool trace under `tree_plru` checks the demand's touch order, region entry
first, through the victim of the next allocation. The result JSON's
`dual_variant` object is checked on the merge-shared trace.
`dual-variant-properties` replays every test trace and the generated
`random-tiny` traces on every config in `configs/dual/`, bypass off and on,
with lazy merge, a 4-slot 2-way pool, and both with an 8-slot 4-way pool: the
invariants and full scoreboard after every record, read bytes equal to the
off run, and lookups plus bypassed misses equal to the misses. A merge run that
replaces no line entry must equal the merge-off run after every record, and
each config with fully associative tables holding every unit the trace touches
must give equal pool and two-table runs (but for the pool's peak) with no
replacement. Over the generated traces every `dual_variant` counter must be
nonzero.

`poison_test.cc` is a separate binary because it replaces global
`operator new` to fail exactly one chosen allocation, then disarms itself so
error reporting can allocate. The `poison` group sweeps that failure across
every allocation of a probe, a cache-replacement, and a directory-replacement
step: each failure must surface as `ModelError`, the model rejects `apply` and
`snapshot` until reset, and a cold reset restores zero data and IDs. The
`replay` group sweeps a whole `replay()` call: a failed call yields no result
and the next call is unaffected. No other test binary links the hook. `make model-poison-test MODEL_POISON_TEST_FILTER=poison` runs
one group; groups are `poison` and `replay`. The `replay` group accepts any
`std::exception` from a failed `replay()`, so a bare `bad_alloc` escaping the record
loop would still pass (it only requires at least one `ModelError`). The sweep bounds
(500 and 20000 allocations) depend on compiler, flags, and libstdc++; exceeding them
fails deterministically rather than flaking.

`cfg_sv_test.cc` checks `dgc_cfg_sv` (`model/tools/`) by calling its CLI
function in-process: the exact package text for `configs/default.yml`,
agent counts, sets and ways, every mode, the `read_grant`, `dirty_transfer`
and `upgrade_grant` bits, exact 64-bit literals, the RTL-subset rejections
(software mode, `clean_eviction: silent`, a nonzero `owner_bypass_entries`, `region_entry: sectored`,
`dual_merge: lazy` and a nonzero `dual_pool_entries`), usage errors (exit 2), input
errors (exit 1, with the path) and a failed write, with no output on any failure.
`make model-cfg-sv-test MODEL_CFG_SV_TEST_FILTER=expected-output` runs one group;
groups are `expected-output`, `agents`, `sets`, `modes`, `read-grant`,
`dirty-transfer`, `upgrade-grant`, `wide`, `rtl-subset`, `usage`, `input`, and
`output`.

`scripts/test_model_runner.py` (`make model-runner-test`) runs the real
`model_runner` and wrapper as subprocesses on temporary copies: exact test trace
counters and hashes, CRLF/comment byte identity, awkward paths, rejected
traces/configs/expectations/binaries/manifests/runner output, non-overwriting
runs, build-fingerprint changes, a no-op second `make model-build`, and
`make model-run` with spaces and quotes in its path variables.

Each filter applies to its own suite; unknown selections fail. No RTL
simulation or stall timing is claimed here.
Record deterministic random seeds and minimized traces for any future
generated reproducer.
