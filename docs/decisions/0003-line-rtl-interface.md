# 0003 — Line-mode RTL interface and model integration

Date: 2026-11-01. Status: **accepted by Elliot on 2026-11-01** (answers under
"Resolved questions" at the end). Amended 2026-11-05 (Elliot): `ADDR_W` and
`AGENTS` are fixed constants, no longer config fields; `SIZE_W` is 32 because
memory_bytes is capped at 2^31; transaction IDs wrap, with no exhausted flag.
Amended 2026-11-14 ([0007](0007-realism-pass.md) row 3, RTL plan
[stage 1](../plans/2026-11-14-realism-rtl.md)):
`AGENTS` comes from `agent_count` (2 to 16), and each cache has its role's
size. Amended 2026-11-14 (0007 rows 4 and 5, RTL plan
[stage 2](../plans/2026-11-14-realism-rtl.md)): caches and tables are
set-associative with either replacement policy, and the DPI reports each set's
replacement state instead of one pointer per cache and table (section 5).
Amended 2026-11-15 (0007 row 9, RTL plan stage 3): the RTL counts
`diagnostics_v4` (section 5, "Other conventions", resolved questions 8 and
10). Amended 2026-11-15 (0007 rows 6 and 7, RTL plan Phase 3B): section 6,
the interface for forwarding and Upgrade. Both are implemented: forwarding
(3B.1, with the FwdData channel in sections 1, 4 and 5) and Upgrade (3B.2,
with the Upgrade request and the grant's `has_data` bit in sections 1 and 5).
Elliot is implementing both the directory and
the cache, so Joydeep should be told about this decision. The implementation
plan is
[2026-11-01-line-rtl.md](../plans/2026-11-01-line-rtl.md). It
settles the four RTL questions that
[0002](0002-line-mode-acceptance.md) and docs/tasks.md left open:
1. packed message types and widths;
2. who owns backing memory;
3. how configuration reaches RTL parameters;
4. which channels the first RTL needs.

It also fixes how the testbench compares RTL against the C++ model, because
that choice decides what the RTL must expose.

## Context

[The protocol](../protocol.md#logical-interfaces-and-backpressure) is accepted
for line mode. It fixes:
- message meanings;
- separate ready/valid channels;
- 32-bit per-requester transaction IDs;
- full-line payloads;
- one active directory transaction;
- the completion boundary for model comparison (after each trace record).

It leaves packed SystemVerilog types and the VCS/model adapter to this
milestone. The [proposal](../proposal.md) asks for line-only RTL working end
to end, with a scoreboard and directed tests, on 11/02. Region and dual RTL
follow on 11/09–11/16, so this interface must not need rework for them.

Tools are fixed: VCS Q-2020.03-SP1, DPI-C to the C++17 model, and GNU Make
(`TEST=<name>`, the `DGC_RESULT: PASS` token).

## Decision summary

| Question | Proposed | Main alternative |
| --- | --- | --- |
| Message types | One packed struct per channel, in `rtl/common/dgc_pkg.sv`. Opcode enums with spare values; full 32-bit aligned byte addresses; 512-bit little-endian data | One generic header-plus-payload flit for every channel |
| Backing memory | Testbench-owned, behind the MemRead/MemWrite channels, with seeded latency and backpressure | An RTL memory module inside the DUT |
| Config to RTL | A small C++ tool built on the existing parser emits a generated `dgc_cfg_pkg.sv` per config. The testbench re-reads the config through DPI and checks it at time 0 | VCS `-pvalue` overrides, or Python generating the package |
| First channels | All eight protocol channels, plus a driver ↔ cache operation channel; LINE scope only | A reduced subset (for example no releases) |
| Model comparison | At each record's completion, the testbench sends the RTL's stable state to the model through DPI, where it must equal the model snapshot | Compare read data only, or architectural memory only |

## 1. Message types: one packed struct per channel

`rtl/common/dgc_pkg.sv` defines enums and structs. Widths are package
parameters taken from the generated configuration package (section 3):

| Name | Initial value | Source |
| --- | --- | --- |
| `ADDR_W` | 32 | protocol (fixed) |
| `LINE_BYTES` / `DATA_W` | 64 / 512 | `line_bytes`; `DATA_W = 8 * LINE_BYTES` |
| `AGENTS` / `AGENT_W` | 2 / 1 | `agent_count` (2 to 16); `AGENT_W = $clog2(AGENTS)`, 1 to 4 |
| `ID_W` | 32 | protocol (fixed) |

Encoding rules:
- **Addresses** are full aligned byte addresses, matching the protocol, the
  trace and the model. An assertion checks that the low `log2(LINE_BYTES)`
  bits are zero.
- **Data** byte *i* of a line is `data[8*i +: 8]`. That is little-endian,
  matching trace values and model bytes.
- **Fields a message doesn't use** are driven to zero (for example, the data
  of PutS or ProbeDone).
- **Opcode enums** are 3 bits wide even where 2 would do, so forwarding and
  transient-state messages can be added later without resizing every port
  (0002: "state enums that can gain values").

| Channel | Direction | Opcodes | Fields |
| --- | --- | --- | --- |
| `req` | cache → dir | GetS, GetM, PutS, PutM, Upgrade | requester, id, line, last_line (releases), data (PutM) |
| `grant` | dir → cache | GrantS, GrantM, ReleaseAck | requester, id, scope, line, data (grants), has_data (0 on ReleaseAck and on an Upgrade's GrantM) |
| `probe` | dir → cache | ProbeS, ProbeI | requester, id, scope, addr (a demand probe's target line, a replacement probe's unit base), forward |
| `probe_resp` | cache → dir | ProbeData, ProbeDone | requester, id, responder, scope, line or base, data (ProbeData), forwarded (ProbeDone) |
| `fwd` | cache → cache | FwdData | requester, id, responder, line, data, dirty |
| `commit` | cache → dir | Commit | requester, id, line |
| `commit_ack` | dir → cache | CommitAck | requester, id, line |
| `mem_req` | dir → mem | MemRead, MemWrite | requester, id, line, data (MemWrite) |
| `mem_resp` | mem → dir | MemData, MemAck | requester, id, line, data (MemData) |

`requester` plus `id` is the transaction key. Every dependent message echoes
it: probes, probe responses and memory messages carry the key of the
directory's active transaction (protocol: "matched to that active transaction,
never to the responder's own ID counter"). `scope` is a 1-bit `LINE`/`REGION`
field. Line mode drives `LINE`; region mode drives `REGION`, including R=1.
Assertions enforce the configured scope. Requests carry `last_line`: releases
set it exactly when no valid sibling remains in the releasing cache's tracked
unit; line releases always set it. Demands drive it to zero. A clear bit leaves
the directory registration unchanged after any dirty writeback; a set bit removes
the releaser and frees an empty entry without changing the directory's
replacement state.

Each channel is a `valid` bit, a `ready` bit, and a payload of that channel's
struct type. Cache-side channels are per agent; the directory sees arrays of
`AGENTS`. Modules use plain ports of these types, not SystemVerilog
`interface`s, which keeps parameterization, hierarchical references and Verdi
display simple.

`fwd` (section 6) is the one channel that does not touch the directory: each
cache has a FwdData output and a FwdData input, and `dgc_line_top` routes an
output to the cache its `requester` field names. A holder derives a probe's
base from `addr` by alignment (`probe_base`).

**Grant scope (amended 2026-11-01, Elliot).** Grants also carry `scope`. In
dual mode the directory decides whether a demand gets coarse (region) or split
(line) permission. The cache must know which one it received, because on a
coarse upgrade it promotes its other resident S lines in that region to M
(protocol, proposed text). Without the field, dual mode would change
`grant_t`. Line RTL drives `LINE`, under the same assertion as probe scope.
`line` stays the target line for either scope. The stage-1 review found
this.

**Region grants.** Line mode drives `LINE` on grants and region mode `REGION`,
as on probes. Region GrantM installation promotes the requester's resident S
siblings to M, clean, before performing the target access; an absent target
also qualifies. Existing M lines retain their dirty data. Memory, release
acknowledgment and commit addresses also use the actual target line. Directory
tags and probe bases use aligned tracked units, and the active table has L
entries in line mode or E entries in region mode.

**Region probe service.** A cache scans for the lowest-address valid matching
line beyond its saved cursor. A separate cursor-valid bit admits address zero.
Clean matches change locally in the scan state; dirty matches hold their full
payload until ProbeData acceptance, then change locally. Scanning continues
until every match is processed, followed by exactly one ProbeDone. The directory
streams each accepted dirty line to memory and waits for MemAck before accepting
the next response. Probe service remains independent of the demand FSM: inclusive
replacement may probe the requester for a different region while it awaits data.

**Standard or simplification?** Typed per-channel messages are common in
academic and FPGA designs. Real interconnects such as CHI or AXI use fixed
flit or channel formats tuned for wire count, and send a 64 B line as several
beats on a narrower bus. A 512-bit single-beat payload is a simulation
convenience. [Metrics](../metrics.md#traffic-data-movement-and-invalidation)
already counts logical bytes with its own reference encoding, so the RTL
widths don't affect reported traffic.

## 2. Backing memory: the testbench owns it

The DUT is the shared line/region directory plus the `AGENTS` private cache controllers.
Memory is a testbench model behind `mem_req`/`mem_resp`:
- It is a sparse associative array of lines, zero-initialized (protocol cold
  reset).
- It handles one outstanding operation, which the protocol already requires
  of the directory.
- Its response latency and `ready` stalls are drawn from `+ntb_random_seed`
  (`SEED`), with a per-test bound F cycles. F and the watchdog are recorded in
  the result, as the protocol asks.

Why:
- Memory isn't under study, and keeping it out of the DUT keeps the RTL small.
- The testbench can inject the latency and backpressure the progress checks
  need.
- Its writes can be streamed to the model comparison directly (section 5).

Real systems also put memory behind a separate controller.

**Alternative:** an RTL SRAM sized by `memory_bytes`. That's 1024 × 512 bits
at 64 KiB, which simulates fine. But it would need a separate stall-injection
wrapper and a backdoor for checking, and it adds nothing the project measures.

## 3. Configuration to RTL parameters: generated package, one parser

Add a small C++ tool, `dgc_cfg_sv`, to the model library build. It parses a
flat `.yml` with the existing `parse_config`/`validate_config` and prints
`dgc_cfg_pkg.sv`:
- `localparam`s for every numeric field; `dgc_pkg` sizes each cache with
  `cache_lines_of(agent)`: `cpu_cache_lines` below `cpu_agents`, else
  `accel_cache_lines`;
- `CFG_READ_GRANT_EXCLUSIVE`, a bit that is 1 for `read_grant: exclusive`
  ([0006](0006-exclusive-read-grant.md); `dgc_pkg` exposes it as
  `READ_GRANT_EXCLUSIVE`, used by the directory's GetS grant);
- a mode enum value;
- a header comment with the config's SHA-256.

Make generates this file into the VCS build directory, keyed by the config, so
switching configs recompiles. At time 0 the testbench opens the same config
through DPI (section 5). It compares every field against `dgc_cfg_pkg`, and
`$fatal`s on any mismatch, so a stale build can't silently run another
configuration. The RTL top elaborates line, region, and dual modes and `$fatal`s otherwise.

Why: it keeps exactly one config parser. PyYAML is more lenient than the flat
subset; it accepts hex, `_` separators and duplicate keys, which a gate-1
generator review found. Parameters must be elaboration-time because they size
arrays (cache slots, directory slots).

**Alternatives:**
- VCS `-pvalue+` overrides need the same generation step and are harder to
  read in logs.
- Python generation would create a second parser.
- Runtime plusargs with maximum-size arrays would hide sizing bugs.

## 4. Channels: all eight, line scope only, plus an operation channel

Existing traces already use every channel, though not every opcode. Model
replay (2026-11-01) shows:
- The test trace has demand misses, an upgrade, ProbeS and ProbeI with
  ProbeData/ProbeDone, Commit and CommitAck, and memory reads and writes.
- `handoff-tiny` adds 48 releases. All are PutS with ReleaseAck; it has no
  dirty replacement writeback and no ProbeI.

No current trace sends a PutM. The protocol's directed list already includes
dirty cache eviction, so that test comes with the first RTL. A subset would
have to be widened within days, so the first RTL implements all eight channels
with LINE scope only. Forwarding later added a ninth, FwdData, from cache to
cache (section 6).

Each trace agent drives its cache through one more pair of channels, which is
not a protocol message:
- `op_req`: driver → cache, carrying `{seq, op, addr, size, wdata}`.
- `op_done`: cache → driver, carrying `{seq, rdata}`. `rdata` is up to 8
  bytes, little-endian, with the bytes above `size` zero.

HANDOFF goes through the cache, which completes it at once in line mode. Then
software mode can reuse the same channel when HANDOFF triggers flushes.
[Metrics](../metrics.md#latency-and-software-maintenance) measures latency at
these two handshakes.

**Serialization.** The testbench issues record `seq + 1` only after `op_done`
for `seq`. The directory accepts one request at a time. An assertion checks
that at most one cache drives `req.valid` in any cycle; under global
serialization only the active agent's cache sends requests. This is an
assertion, not an arbiter, which is a project simplification. Concurrency
(0002) will need a real arbiter and the per-line busy table.

## 5. Model comparison at the completion boundary

The DPI adapter accepts line, region and dual configurations; software mode is
rejected. It reports L directory slots in line and dual mode and E in region
mode. The shared controllers and directory support line, region, and dual
modes.

Dual mode adds a region table, reported after the line table by three calls:
`dgc_region_entry(slot, valid, base, owner)`, `dgc_region_presence(slot, word,
bits)` and `dgc_region_replacement(set, word, bits)`. Presence is one bit per line of the
region (R bits) in 32-bit words, word 0 holding lines 0-31 in address order.
Every slot's entry and presence words and every set's replacement words are
required each record; an invalid entry's base, owner and presence are not
compared. Outside dual mode the region table has no slots and the calls are
refused.

One DPI-C adapter, `tb/dpi/dgc_dpi.cc`, links the model library. It doesn't
parse anything itself: the C++ trace and config parsers stay the only
parsers. The adapter lifecycle:

1. **open** (time 0): parse and validate the config and trace and return the
   record count. Any InputError ends the run before cycle 0.
2. **next record** (driver): return record *i*'s fields.
3. **memory write** (testbench memory): log each accepted MemWrite line.
4. **complete** (at `op_done`): apply record *i* to the `LineModel` and the
   `ByteScoreboard`. Then compare the RTL read data, and the RTL stable state
   reported through calls 5 and 6, against the model snapshot.
5. **cache slot**: report each RTL cache slot's state, dirty bit, line and
   data, and each cache set's replacement state.
6. **directory entry**: report each directory slot's valid bit, line, state
   and mask, and each set's replacement state.
7. **finish**: compare the RTL counters with the model's counters. Write a
   result in the [model result format](../metrics.md#model-result-format-v1)
   with `backend: rtl`, plus F, the watchdog and the seed.

**Exact match required.** The model and the RTL use the same deterministic
replacement policy, so after every record the RTL's stable cache, directory
and replacement state must equal the model snapshot exactly. Memory is compared
line by line from the MemWrite log, not by scanning all of memory. The
RTL comparison itself costs O(cache slots + directory slots + lines written)
per record. As built (stage 2), though, each record still runs the model's
snapshot and `ByteScoreboard`, which cost O(footprint). That is fine for tiny
presets and is the separate model-speed question in docs/tasks.md.

**Comparison details (stage 2, 2026-11-01; accepted by Elliot the same day).** The
adapter, `tb/dpi/dgc_dpi.cc`, settles these points 0003 left open:
- **Invalid entries.** For an invalid cache slot, only its state and its dirty
  bit (which must be 0) are compared. For an invalid directory entry, only
  `valid` is compared. A stale tag or stale data in an invalid slot is
  legitimate design freedom: allocation and lookup read only the state, and
  the replacement state is compared. The dirty bit still matters: a dirty invalid
  slot would mean dirty data was dropped.
- **Read data.** `rdata` bytes above `size`, and all of `rdata` for WRITE and
  HANDOFF, must be zero, by the same rule as unused message fields.
- **Memory writes.** The lines the testbench memory accepted in a record must
  be exactly the model's MemWrite lines for that record, in event order.
  Matching dirty lines return in increasing address order within each probe.
  Each write's data must equal model memory; the accepted serialized protocol
  writes a line at most once per record in both modes. Both memories start at zero, so by induction they
  then agree everywhere. This holds only if the testbench logs exactly what
  its memory stores, from the same accepted handshake.
- **Probes** (amended 2026-11-01, resolved question 9). The testbench logs
  every accepted probe (target cache, aligned base, ProbeS or ProbeI, and
  scope) during a record; the base is derived from the probe's address
  (section 6). The API is `dgc_probe(agent, base, invalidate, scope)`:
  scope is unsigned 0 for line or 1 for region, and the base must be aligned
  to that scope. Expected scope follows the configured mode, since each
  supported mode has one tracking granularity. The log must equal the model's ProbeS/ProbeI events for that
  record, in order. The protocol fixes the order: a replaced entry's
  holders, then the demand's targets, each in agent-ID order. The check runs
  first, so a missing probe is reported as the cause, not as the state
  difference it leaves. It also catches what stable state can't: a probe to
  a cache without the line, or ProbeS to a plain sharer, changes nothing.
- **Forwards** (amended 2026-11-15, Phase 3B.1). The testbench logs every
  accepted FwdData with `dgc_fwd_data(holder, requester, line, dirty)`. The
  log must equal the model's FwdData events for that record, in order; the
  check runs after the probe check and before state. The model's event has no
  dirty flag, so the adapter expects it set exactly when the record is a
  WRITE. A dirty line that went through memory instead can leave the same
  stable state, so only this check and the counters see a wrong forward.
- **Replacement state** (amended 2026-11-14, stage 2). One call per table,
  `dgc_cache_replacement(agent, set, word, bits)`, `dgc_dir_replacement(set,
  word, bits)` and `dgc_region_replacement(set, word, bits)`, replaces the
  three pointer calls. With `round_robin` a set reports one word, its way
  pointer. With `tree_plru` it reports ceil(W/32) words of its W - 1 node bits
  in the model's heap order, 32 per word, with the bits above them zero, so a
  1-way set reports one zero word (W can exceed 32 with one set). Slots are
  numbered set × W + way and sets are unit number mod sets, as in the model,
  so a slot or tree-bit layout that differs fails at the first record that
  fills a set. Only the configured policy's state is reported; the RTL keeps
  the other policy's registers at their reset value.
- **Completeness.** Every slot, entry, set's replacement words and counter
  must be reported exactly once per record, so a testbench that forgets a
  report fails.
- **Counters** (amended 2026-11-15, stage 3). At every record the RTL reports
  each counter's cumulative value, by its result-JSON name, and the adapter
  compares them, so a miscount names its seq. The set is `diagnostics_v4`:
  the v3 counters, the v4 scalars (including the `software` causes), and each
  `traffic_by_opcode.<opcode>.<cause>.messages`, which `dgc_line_counters`
  counts at accepted handshakes. The adapter derives the control, payload and
  logical bytes and `traffic_by_link` from those message counts with the
  [metrics](../metrics.md#traffic-data-movement-and-invalidation) byte rule,
  and compares them with the model's too. FwdData and `forwarded_lines` are
  counted at the caches' FwdData handshakes (section 6), and
  `permission_only_grants` at each GrantM handshake without data. The DPI
  takes those grants out of GrantM's payload bytes. What the RTL subset
  cannot produce is reported as 0: `silent_evictions` and the `software`
  causes. Line mode reports the two coarse-scope subset counters as zero.
  Region mode
  compares each affected line with the actual demand target, excluding directory
  replacement, to classify collateral effects. Latency is still review draft
  in [metrics](../metrics.md), so it is not compared or written.
- **Result.** The model result format with `backend: rtl`, plus an `rtl`
  object: `fairness_bound_cycles` (F), `watchdog_cycles` and
  `simulation_seed`.

**Completion and progress checks.** Before reporting a record, every cache's demand and probe FSMs
must be idle, and every checker probe, request, writeback, memory and commit
obligation must be clear. Channel-valid checks alone cannot detect a silent cache
scan. The per-record watchdog uses K=min(the largest cache's slots, configured unit lines),
P probe targets, and M=2+P*K memory operations (dirty release, target read and
every matching line dirty). P is 2*A (replacement plus demand), plus in dual
mode min(R, the largest cache's slots) for a region victim's one ProbeI per
present line (`RegionProbes` in `line_trace_tb`). The bound is
`M*(2*F+8) + P*(2*K+4) + W + 64` cycles, where W is 2*P with `dirty_transfer:
forward` (each probe target's FwdData state and handshake, section 6) and 0
otherwise. The first term budgets memory ready stalls,
response latency and directory steps; the second budgets each scan/data step and
probe setup/completion; the last budgets release, grant, commit and completion
backpressure. All products use 64-bit arithmetic. This is a conservative progress
bound for the implemented combinational minimum-address search, not a latency
measurement.

**How the testbench reads state.** It reads the RTL's arrays by hierarchical
reference. The DUT gets no debug ports, which is standard verification
practice. As built, the reads are in the testbench top
(`line_trace_tb`), not a separate bound module (resolved question 10).

**Why compare full state, not just read data?** A wrong permission or a
misplaced dirty bit can stay invisible in read data for many records.
Comparing stable state catches it at the record where it happens, which keeps
failing traces short.

**Between completion boundaries,** SVA covers:
- ready/valid payload stability;
- one request at a time;
- probe-vs-outstanding-request (0002);
- every probe of the transaction sent and answered with its one ProbeDone,
  and any victim entry replaced, before a dependent grant;
- no dropped dirty payload;
- forwarding (section 6): one answer per demand, a grant or FwdData; Commit
  only after every ProbeDone and MemAck.

The adapter doesn't compare these, so the testbench must cover them too
(added after the stage-2 review):
- **transaction IDs** (bound SVA): +1 per request, and echoed by every
  dependent message;
- **MemRead addresses** (bound SVA): `mem_req.line` equals the active
  transaction's line (or its replacement victim);
- **no pending work at each completion** (an immediate check in the testbench,
  just before the report): no active directory transaction, no valid
  channel, and memory idle;
- **`!$isunknown`** (immediate checks at the report) on everything reported
  through DPI, which passes 2-state `bit` values.

## 6. Forwarding and Upgrade (2026-11-15, Phase 3B)

Status: reviewed and implemented. Forwarding (3B.1) and Upgrade (3B.2) are
built as specified here, with the differences listed under
[As built: 3B.1](#as-built-3b1), [As built: 3B.2](#as-built-3b2),
[As built: review fixes](#as-built-review-fixes) and
[As built: final review fixes](#as-built-final-review-fixes). This
section fixes the RTL encoding and checks for
[direct forwarding](../protocol.md#direct-forwarding) (3B.1, `dirty_transfer:
forward`) and [upgrades without data](../protocol.md#upgrades-without-data)
(3B.2, `upgrade_grant: permission`); the behavior is the protocol's and the
model's. Each substage lifts its reject and, when it lands, updates sections
1, 4 and 5 and Consequences to describe what was built.

### Answers to the RTL plan's questions

| # | Question | Decision | Why |
| --- | --- | --- | --- |
| 1 | FwdData channel shape | One output channel per cache (`fwd_valid_o`, `fwd_ready_i`, `fwd_o`, driven by its probe side) and one input (`fwd_in_valid_i`, `fwd_in_ready_o`, `fwd_in_i`, read by its demand side). `dgc_line_top` routes holder h's output to cache `fwd_o[h].requester`: the input's valid is the OR of the outputs addressed to it, its payload the addressed one, and each holder's ready is its requester's ready. `OneForward_A` in the top: at most one output valid | 0007 row 6 chose a cache-to-cache message over a relay through the directory. One transaction is active and only its one M holder can forward, so a mux suffices; there is no arbitration |
| 2 | FwdData fields | `fwd_t {requester, id, responder, line, data, dirty}`, no opcode (one message type, like `commit_t`). `requester` is the destination and the key's half, `line` the target, `dirty` 1 for ProbeI (GetM) and 0 for ProbeS (GetS), driven by the holder from the probe opcode | The protocol's ID, target line, full data and dirty flag, plus the key and responder that every other dependent message carries for SVA and the DPI |
| 3 | How the holder knows to forward, and which line | `probe_t.base` is renamed `addr`. A demand probe's `addr` is the target line; a replacement probe's is its unit base (a dual region victim's, its present line). The holder derives the base by alignment (`unit_of(addr)` under REGION scope). A new `forward` bit is 1 on every demand probe when `DIRTY_TRANSFER_FORWARD`, 0 on replacement probes. The requester is already in `probe_t` as the key | The protocol and metrics define the address this way. The bit is still needed: replacement probes carry the demand's key too, and a line-mode victim's base can be a dirty line of the holder, which must not be forwarded. Alternative: keep `base` and add a `line` field. That touches fewer checks, but it would carry one fact twice and depart from the protocol's message |
| 4 | Order at the holder | Matching lines in address order, as today. At the target line, when `forward` is set and the line is dirty: FwdData; then for ProbeS the same line as ProbeData, with the downgrade at that handshake; for ProbeI the invalidation at the FwdData handshake and no ProbeData. ProbeDone last | The model's event order. FwdData before ProbeData lets the requester install while memory is written. Deadlock freedom is below |
| 5 | ProbeDone's forwarded bit | `presp_t.forwarded`, set on the ProbeDone of a probe whose FwdData was accepted; 0 on ProbeData. ProbeDone's `addr` stays the probe's base | One explicit bit beside the opcode |
| 6 | Directory after a forwarded ProbeDone | `tx_t.forwarded` is set at that handshake. When the probes finish, a forwarded demand goes to `StCommit` with no MemRead and no grant | Commit is accepted only in `StCommit`, which is reached only after every ProbeDone and MemAck, so publication is unchanged |
| 7 | When the proposal is final | When the probe phase ends, for every demand: below | Forwarding and Upgrade remove the MemRead that marks it today |
| 8 | Forwarded region GetM and sibling promotion | No promotion from FwdData; `FwdNoSiblings_A` asserts that the requester holds no line of the target's unit when FwdData arrives | Forwarding happens only in the M, b rows, so the requester is not registered, and registration covers every copy, so it holds nothing to promote (the model promotes only for an S entry with the requester in its mask). The plan recommended promoting; the assertion checks the reason it isn't needed |
| 9 | Upgrade encoding | `UPGRADE = 3'd4` in `req_op_e`; fields requester, id, line; data and `last_line` zero | Its own opcode, as in traffic and the model. Details below |
| 10 | Grant flags | `grant_t.has_data`: 1 on GrantS and on a GrantM with data, 0 on ReleaseAck and on the GrantM answering an Upgrade, whose data field is zero. No dirty bit on grants | GrantM keeps its meaning for promotion and every existing check; directory data is always clean. A forwarded line's dirtiness is in `fwd_t` |
| 11 | DPI | `dgc_fwd_data(holder, requester, line, dirty)` logs each accepted FwdData; it must equal the model's FwdData events in order | Like the probe log: a wrong forward can leave the same stable state |
| 12 | Watchdog | Add 2 cycles per probe target (`ProbeCount`) when `DIRTY_TRANSFER_FORWARD`, else 0: the FwdData state and its handshake | Conservative; forwarding removes memory operations, so the memory term still bounds them. Zero otherwise keeps every existing `watchdog_cycles` value |

These are RTL packing choices. Logical traffic still uses the metrics
reference encoding, where the forwarded bit and dirty flag ride in spare
opcode values and add no header bits; RTL widths never affect reported
traffic (section 1).

**Package.** `dgc_pkg` adds `DIRTY_TRANSFER_FORWARD` and `UPGRADE_PERMISSION`
from the `CFG_*` bits `dgc_cfg_sv` already emits, as for
`READ_GRANT_EXCLUSIVE`. `msg_e` gets 19 values in `traffic_by_opcode` order
(Upgrade 2, FwdData 12, the others shift), and `MSGS` = 19. Hand widths for
`pkg_check`, with a = `AGENT_W` (values at A = 2): `grant_t` 3 + a + 32 + 1 +
32 + 512 + 1 (582); `probe_t` 3 + a + 32 + 1 + 32 + 1 (70); `presp_t` 3 + 2a +
32 + 1 + 32 + 512 + 1 (583); `fwd_t` 2a + 32 + 32 + 512 + 1 (579); `req_t`
unchanged (581). `pkg_check` also checks the two parameters and `msg_e`'s
values against the model's opcode order.

**Probe address users.** The derived base replaces `base` in the cache's scan
(`in_scope`), ProbeDone's address, `NoProbeOnOutstanding_A`,
`NoProbeOnRelease_A`, `ProbeDoneState_A`, `ProbeKey_A`, `ProbeOrder_A`,
`PrespKey_A`, `PrespMatch_A`, `RegionProbeOrder_A` (dual, where the two are
equal), and the testbench's probe log (`dgc_probe` still receives the
base). In the directory, `tx_q.probe_line` holds the target line for demand
probes (set at acceptance and after a victim's reuse). In line and dual mode
the address equals today's base; in region mode only demand probes change, and
the DPI compares the base, so no expected value or cycle count changes.

### FwdData: stalls and deadlock

The FwdData output follows the ready/valid rules (`dgc_chan_sva` on each
cache's output): valid never depends on ready, and the holder keeps valid,
payload and its dirty line until the handshake. The requester's
`fwd_in_ready_o` is `demand_state_q == StDemGrant` and nothing else.

Only the requester could stall FwdData, and `FwdNeverStalls_A` asserts it
never does. It enters `StDemGrant` at the edge where the directory accepts its
request, before the directory can send any probe. It leaves only on a grant or
FwdData. The waits then form one chain: the directory waits on the holder's
ProbeData and ProbeDone, and the holder waits on the requester's always-ready
input. Nothing waits in the other direction. The requester waits on the
directory only for Commit, after FwdData has been accepted, so that wait never
blocks the holder. With one active transaction nothing else competes. This is
a serialization simplification. A concurrent protocol can deliver data before
the requester expects it, so it needs transient states such as the Primer's
IS_D, or buffering.

### Holder and requester

**Holder.** The probe side gains a state, `StPrbFwd` (`probe_state_e` grows to
3 bits), and a flop `forwarded_q`, cleared when a probe is accepted. The scan
forwards the line with `probe_q.forward && dirty && tag == probe_q.addr`. A
clean M target is processed as today and never forwarded, since memory is
current; other dirty lines in a region scope send ProbeData as today.
`DirtyTransfer_A` also allows dirty to clear at a ProbeI's FwdData handshake.

On a forwarded GetS, between the FwdData and ProbeData handshakes, the holder
still has the line M and dirty while the requester has it S with the same
bytes. Nothing can observe this: one transaction is active, and the directory
accepts the requester's Commit only after the ProbeData's MemAck, so at
publication S equals memory. On a forwarded GetM the dirty data moves at one
clock edge: the holder invalidates and the requester installs M dirty. So at
every edge at most one cache holds the line dirty.

**Requester.** In `StDemGrant` both `grant_ready_o` and `fwd_in_ready_o` are 1.
`OneGrantSource_A` asserts that the two never arrive in the same cycle and
that at most one arrives per demand. From FwdData:
- the slot, I because a forward answers only a data miss, installs S clean
  for a READ, or M dirty for a WRITE;
- the flag must match the request (`dirty` = GetM, asserted);
- the replacement state is touched as at a grant install;
- the access runs and Commit is sent.

From the directory, the grant is installed as today, except that a GrantM with
`has_data` 0 keeps the slot's own bytes. `PermissionGrant_A` asserts that the
request was an Upgrade and that the slot holds `line_q` in S. Region scope
then promotes S siblings as today.

### Upgrade

The cache sends UPGRADE instead of GET_M when `UPGRADE_PERMISSION` holds and a
WRITE finds its line in S (the permission miss). It decides this at `op_req`
acceptance and keeps the decision in one flop for the demand, because the
request payload must stay stable while valid. The slot and replacement
pointer are kept, as for today's upgrade. A write miss still sends GetM.

The directory treats UPGRADE as a demand: it is a demand lookup, it touches
replacement state, and `decide` gives it the GetM row (ProbeI the other
sharers; M, {r}). Once the probes finish it goes to `StGrant` without a
MemRead. `UpgradeFromSharer_A` asserts at acceptance what the model raises as
"Upgrade requester is not a registered sharer": an entry of the one
directory table (a line entry in dual mode) in S with the requester in its
mask. So an Upgrade never splits or goes to a dual region
entry. Every `GET_S || GET_M` test in the directory (lookup and touch events,
`ReqFields_A`) gains UPGRADE; `split_demand` does not.

This is correct for one reason: under serialization the requester's S copy
cannot be invalidated before the grant. The Upgrade's own probes skip the
requester, and no other transaction runs. S data equals memory, so the copy it
keeps is current. A concurrent directory must instead detect the lost copy
and send data ([protocol](../protocol.md#upgrades-without-data)).

### When the proposal is final

The bound checker's `await_commit_q`, which `PublishNotEarly_A` and
`check_idle` use, is now set in the first cycle in which all of these hold:
- a transaction is active (`tx_valid_i`) and is a demand (new bound port
  `tx_op_i`). The valid bit matters: an idle `tx_q` is all zeros, and
  `GET_S` is 0;
- it is not probing a victim (`!tx_replacement_i`);
- no probe is left to send (new bound port `tx_probe_todo_i`) or awaiting
  ProbeDone;
- no dirty payload or MemWrite is pending;
- its Commit has not been accepted (a checker flop set at the Commit
  handshake and cleared at request acceptance). Without this the flag would
  set again in `StCommitAck`, after the Commit that cleared it.

Then probes, writebacks and allocation are done, with or without a later
MemRead or grant. This covers a demand with no probes (an Upgrade from the
only sharer, a GetS on S) at once.

What is checked: `PublishNotEarly_A` holds the transaction's line entry
stable only from that cycle to Commit. From the cycle a demand is accepted,
the directory's own `DemandEntryStable_A` (every slot of the line table, or
of the region table in region mode) and `RegionDemandEntryStable_A` (dual's
region table) allow only allocation into a free way, the reuse of a replaced
slot, and the Commit-cycle publication; see
[As built: review fixes](#as-built-review-fixes).

### Assertions

| Where | Assertion | Rule |
| --- | --- | --- |
| `dgc_line_dir_sva` | `ProbeForward_A` | `forward` = `DIRTY_TRANSFER_FORWARD && !tx_replacement_i`; a demand probe's `addr` is `tx_line_i`, a replacement probe's its unit base |
| | `ForwardedDone_A` | A forwarded ProbeDone answers a probe with `forward` set |
| | `NoReadAfterForward_A` | After a forwarded ProbeDone, the transaction sends no MemRead and no grant |
| | `CommitAfterProbes_A` | Commit is accepted only with no probe, memory operation or dirty payload pending. With FwdData the requester raises Commit early, so `GrantAfterProbes_A` no longer guards publication |
| | `GrantData_A` | `has_data` is 0 exactly on ReleaseAck and the grant of an Upgrade, with zero data |
| | `ReqFields_A` (changed) | UPGRADE only with `UPGRADE_PERMISSION` |
| `dgc_line_cache_sva` (new ports for both FwdData channels) | `FwdMatch_A` | FwdData only during a probe with `forward`, echoing its key, naming this cache, `line` = `addr`, `dirty` = ProbeI; at most one per probe |
| | `ForwardedBit_A` | ProbeDone's bit equals "this probe's FwdData was accepted" |
| | `FwdThenData_A` | After FwdData, a ProbeS sends that line's ProbeData before ProbeDone and a ProbeI sends no ProbeData for that line (a region probe's higher dirty lines still send theirs) |
| | `FwdInMatch_A` | Accepted FwdData answers this cache's outstanding GetS or GetM (never an Upgrade or release): key, line, and `dirty` = GetM |
| | `FwdNeverStalls_A`, `OneGrantSource_A` | As above |
| | `GrantMatch_A`, `CommitMatch_A` (changed) | An Upgrade gets GrantM without data, GetS and GetM grants have data; FwdData counts as the grant for Commit |
| `dgc_line_cache` | `FwdNoSiblings_A`, `PermissionGrant_A` | As above; also FwdData installs only into an I slot |
| | `StoreHasM_A`, `DirtyTransfer_A` (changed) | A store's FwdData is dirty; dirty also clears at a ProbeI's FwdData |
| `dgc_line_dir` | `UpgradeFromSharer_A` | As above |
| | `DemandEntryStable_A`, `RegionDemandEntryStable_A` | No entry changes from a demand's acceptance to its Commit except allocation, a replaced slot's reuse and the publication ([As built: review fixes](#as-built-review-fixes)) |
| `dgc_line_top` | `OneForward_A` | At most one FwdData valid, never to its own sender |

No new lowRISC exception: the checkers keep the accepted ones (full `assert
property` statements, hand-laid assertion blocks), and the new ports follow
the `_i`/`_o` rules.

### Counters

- `dgc_line_counters` gains UPGRADE's arm on `req` and the caches' FwdData
  outputs as inputs. Each FwdData handshake (`fwd_valid_o && fwd_ready_i`)
  counts `messages[MSG_FWD_DATA][cause]` and `forwarded_lines`. Its cause is
  `dir_ev_t.cause` in that cycle, always coherence, since replacement probes
  never forward. A GrantM handshake with `has_data` 0 counts
  `permission_only_grants`.
- The testbench reports both scalars from the counters, and all 19 opcode
  rows from `messages_q`. Its `absent` list goes.
- The DPI's byte rule subtracts permission-only grants from GrantM's payload:
  GrantM.coherence payload = (messages - `permission_only_grants`) × B. Every
  Upgrade is coherence, so a count larger than those messages is an error.
  FwdData is cache_to_cache and carries a line, as the table already says.

### DPI and testbench

- At `dgc_complete`, after the probe check and before state, the FwdData log
  must equal the model's FwdData events in order: holder (the event's agent),
  requester (the transaction's), and line. The model's event has no dirty
  flag, so the adapter derives it from the demand: set exactly when the
  record is a WRITE. Only GetS and GetM forward, never an Upgrade.
- ProbeDone's forwarded bit isn't passed to the DPI. SVA ties it to the
  FwdData, and a wrong bit shows up as a missing grant (watchdog) or as an
  extra MemRead, grant and counters.
- `check_idle` adds the FwdData valids. The cache checker's new tracking flops
  must be clear at the report, like `probe_active_q`.
- `dgc_tb_mem` is unchanged: a forwarded GetM simply sends it nothing.
- `validate_rtl_subset` (`model/src/config.cc`, shared by `dgc_cfg_sv` and
  `dgc_open`) stops rejecting `forward` (3B.1) and `permission` (3B.2), and
  still rejects `silent` and software mode. `cfg_sv_test`'s two rejects
  become accepted-config cases. `dgc_dpi_test` adds a fake-RTL replay with a
  forward and an Upgrade, plus negatives: a missing, extra or wrongly dirty
  FwdData, and a GrantM payload miscount.

### Tests

The 558 existing `make rtl-test` cases keep their counters, per-record cycle
counts and watchdog values: no new state is entered without `forward` or
`permission`, and region demand probes change only their address field.
Directed hand values are the ones already in
[workloads/tests/README.md](../../workloads/tests/README.md#protocol-options).
`rtl_test.py` checks them by name: the v3 counters, `forwarded_lines`,
`permission_only_grants`, and the traffic entries. "Options twin" means a
config with only `read_grant: exclusive`, `dirty_transfer: forward` and (in
3B.2) `upgrade_grant: permission` changed. `rtl_test.py` generates it under
`build/rtl-test/configs/`, as it does agent-count twins.

| Cases | Count |
| --- | ---: |
| Hand-counted, seeds 1-3: `forward-v1` and `forward-scope-v1` on `{line,region,dual}-forward.yml`, `region-getm-fwd-v1` on `region-forward.yml`, `forward-scope-v1` on the options twin of `default.yml` (the README's "line, exclusive" column), `upgrade-v1` on `{line,region,dual}-permission.yml` (3B.2) | 33 |
| Model-checked, seed 1: the 24 directed traces of the exclusive replay, the 6 exclusive traces and the 4 option traces, on the options twins of `default.yml`, `region-default.yml` and `dual-default.yml`, less the hand-counted pair | 101 |
| The 7 tiny presets other than `random` on those three twins, seed 1 | 21 |
| The same 7 presets on `{line,region,dual}-forward.yml` (3B.1) and on `{line,region,dual}-permission.yml` (3B.2), seed 1: the shared read grant, where Upgrades are common, including the one with no probe | 42 |
| `random-tiny` on the options twins of `line-evict.yml`, `region-evict.yml`, `dual-small-l.yml` and `dual-small-e.yml` (directory, region and split replacement with forwarding configured), seeds 1-3 | 12 |
| 4 agents and sets: `random-tiny` and `read_shared-tiny` generated with `line-a4.yml` on the options twins of the three `*-sets-a4.yml`, seeds 1-3 (18); `random-tiny` on the twins of `{region,dual}-sets-a4-evict.yml`, seed 1 (2); `three-sharers-v1` on the three `*-sets-a4` twins, seed 1, where a clean M holder must not forward at seq 1 and agent 2 forwards to agent 3 at seq 4 (3) | 23 |
| `pkg_check` on the options twin of `default.yml` | 1 |
| Added in 3B.1 from the review notes: the hand-counted `region-fwd-above-v1` on `region-forward.yml`, seeds 1-3 (3), and `forward-v1` on the options twins of the three tree_plru `*-sets-plru.yml`, seed 1 (3) | 6 |
| Added in 3B.2 from the review notes: `upgrade-v1` on the same three tree_plru twins, seed 1 | 3 |
| Added after the 3B review: the hand-counted `upgrade-touch-v1` on `{line,region,dual}-permission.yml` and `line-sets-plru-perm.yml`, seeds 1-3 (12), and on the three tree_plru twins, seed 1 (3); `region-fwd-above-v1` on the three options twins of the default configs, seed 1 (3); `forward-v1`, `upgrade-v1` and `bulk_shared-tiny` on two-option twins of `default.yml`, `region-default.yml` and `dual-default.yml`, seed 1: `exclusive` and `forward` with `upgrade_grant: data`, and `shared` with `forward` and `permission` (18); a generated forwarding trace on the shared/forward/permission twins of those three configs at 3 and 16 agents, seed 1 (6) | 42 |
| Added after the final review: the hand-counted `dual-upgrade-touch-v1` on `dual-sets-plru-perm.yml`, seeds 1-3 (3); `random-tiny`, generated at each agent count, on the forward/permission twins of the three `*-sets-a4.yml` at 16 agents and of `dual-sets-a4.yml` at 5 agents, seed 1 (4) | 7 |
| Added after the delta review: `dual-upgrade-touch-v1` on the options twin of `dual-sets-plru.yml`, seed 1 | 1 |
| **Total new** | **292** |

3B.1 ran everything except the 3 `upgrade-v1` pairs, the presets on the
permission configs and the tree_plru `upgrade-v1` cases, with twins that
lacked `permission`: 209 cases, 767 in all. 3B.2 adds `permission` to the
twins, so their cases keep their names but get a new baseline, and adds the 9
hand-counted Upgrade cases, 21 presets and 3 tree_plru cases: 242 new, 800 in
all. The review fixes add 42: 284 new, 842 in all. The final review adds 7:
291 new, 849 in all. The delta review adds 1: 292 new, 850 in all. The
README's `forward-scope-v1` options case says why `upgrade_grant`
changes nothing there: no write in that trace finds an S line. A silent
configuration stays model only, so the three silent traces get no RTL case.

**Standard or simplification?** FwdData is CHI's direct cache transfer:
the snooped cache sends CompData straight to the requester. The forwarded bit
is CHI's SnpRespFwded, and Upgrade with a dataless GrantM is CleanUnique
answered by Comp. Two choices are simplifications that serialization allows:
an always-ready requester, and "exactly one of grant or FwdData." A real
requester must accept data and directory responses in either order.

### Decisions for Elliot

0007 does not settle these. Each has a recommendation.

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | How to mark a grant without data | A `has_data` bit in `grant_t`, not a new grant opcode: GrantM keeps its meaning in the cache, the SVA and traffic |
| 2 | Sibling promotion on a forwarded region GetM (plan question 8) | None, with `FwdNoSiblings_A`. The plan's recommendation to promote would never fire |
| 3 | Keep FwdData's dirty flag, though the requester knows GetS from GetM | Keep it, as the protocol lists, and assert that it matches the request. The model has no flag, so the DPI derives it |
| 4 | Option test configs | Generate options twins in `rtl_test.py`, as for agent counts (plan decision 1), instead of committing about 12 near-duplicate configs |
| 5 | The watchdog term for FwdData | Only with `forward`, so existing results keep their `watchdog_cycles` |
| 6 | Requester backpressure on FwdData | Assert it never stalls (`FwdNeverStalls_A`), which makes deadlock freedom immediate; revisit with concurrency |

### As built: 3B.1

Forwarding is built as above. These points differ from, or add to, the text:

- **Package.** 3B.1 adds only what forwarding needs: `probe_t.addr` and
  `forward` (70 bits at A = 2), `presp_t.forwarded` (583), `fwd_t` (579),
  `DIRTY_TRANSFER_FORWARD` and `probe_base(addr, scope)`. `msg_e` has all 19
  values, so `pkg_check` compares it with the model's whole opcode list; the
  Upgrade row is never counted. `grant_t` stays 581 bits, and `UPGRADE`,
  `has_data` and `UPGRADE_PERMISSION` come with 3B.2.
- **Holder.** After a ProbeS's FwdData handshake the probe side goes straight
  from `StPrbFwd` to `StPrbData` for the same slot, without a second scan
  step. `forwarded_q` only feeds ProbeDone's bit.
- **Requester.** A grant and FwdData share one install path: state, data,
  access and the replacement touch are the same code, with the state taken
  from the cache's own operation for FwdData.
- **Routing.** `dgc_line_top` compares each output's `requester` with every
  agent ID instead of indexing by it, so an unused ID (an agent count that is
  not a power of two) reads nothing out of range. "Never to its own sender"
  and "to an existing agent" are a second assertion, `ForwardToOther_A`.
- **Proposal final.** `PublishNotEarly_A`'s antecedent is "final now or
  already final": a forwarded demand's Commit can be accepted in the cycle
  after the proposal becomes final, which the flop alone would miss.
- **Assertions.** `ProbeKey_A` now checks that the address is line aligned;
  the unit-base check of a replacement probe moved to `ProbeForward_A`.
  `ProbeVsInstall_A` covers FwdData installs. "FwdData installs only into an I
  slot" is `FwdIntoInvalid_A`. `FwdThenData_A` also fails a ProbeData for the
  target of a probe with `forward` that was not preceded by FwdData.
  `FwdInMatch_A` holds whenever FwdData is valid at a cache's input, not only
  when it is accepted, so a FwdData routed to a cache with no outstanding
  GetS or GetM fails; with four agents that catches a route that compares
  only part of the requester field. Checker
  flops: `committed_q` and `forwarded_q` (directory), `answered_q`,
  `fwd_sent_q` and `fwd_data_sent_q` (cache); the three cache flops must be
  clear at each report.
- **DPI.** `dgc_dpi_test` has the forward replays and the missing, extra,
  misdirected and wrongly dirty FwdData negatives; the GrantM payload miscount
  comes with 3B.2. `dpi_check` reports one FwdData the model did not send and
  requires the error to repeat its four arguments.
- **Tests.** The counts in the table above are the real ones: 558 cases
  before, 209 new, 767 in all. Case names start `options/`, and a twin is
  `<config>-options.yml`, so 3B.2 can add `permission` without renaming.
  `region-fwd-above-v1` covers a forwarded target below another dirty line of
  the scope, for a GetS and a GetM.

### As built: 3B.2

Upgrade is built as above. These points differ from, or add to, the text:

- **Package.** `UPGRADE = 3'd4`, `UPGRADE_PERMISSION`, and `grant_t.has_data`
  as the struct's last bit (582 at A = 2). `pkg_check` checks the width and
  the parameter.
- **Requester.** One flop, `upgrade_q`, set at `op_req` acceptance to
  `UPGRADE_PERMISSION` for a WRITE that finds its line in S, selects UPGRADE
  over GET_M. A grant without data installs through the same path as any
  grant (state, the replacement touch, region promotion, the access), with
  the slot's own bytes in place of the grant's data.
- **Directory.** No new state or flop: `tx_q.op` already holds UPGRADE. One
  combinational signal, `selected_demand` (GetS, GetM or Upgrade), drives the
  demand lookup counter and the touch of both tables; `decide` gives UPGRADE
  the GetM row; when the probes finish an Upgrade goes from `StProbe` to
  `StGrant`. The grant's data and `has_data` are driven only for a grant that
  is not an Upgrade's, since `buf_data_q` keeps stale bytes.
- **Assertions.** `final_now` includes UPGRADE, so `PublishNotEarly_A`
  covers an Upgrade; `GrantData_A` is in `dgc_line_dir_sva`;
  `PermissionGrant_A` also requires GrantM and the slot's tag. No checker
  flop was added.
- **DPI.** The byte-rule error names the record: "counter
  permission_only_grants N exceeds traffic_by_opcode.GrantM.coherence.messages
  M". `dgc_dpi_test`'s `upgrade` group replays `upgrade-v1` on the three
  permission configs and on a line config with both forwarding and Upgrade,
  and has the GrantM payload negatives (a miscounted `permission_only_grants`
  and one larger than the GrantM messages).
- **Tests.** The counts in the table above are the real ones: 558 cases
  before Phase 3B, 242 new (33 of them in 3B.2), 800 in all. `upgrade-v1`'s
  S lines hold zeros and on the 2-way tree_plru twins each upgraded entry and
  slot is alone in its set, so a dropped S copy or a missing Upgrade touch
  passes it. A missing touch fails the 4-agent `random` preset on all three
  4-way `*-sets-a4` twins (and `read_shared` on the line and dual twins); a
  dropped S copy fails `read_shared` on `line-permission.yml` and `random` on
  the `line-evict.yml` and `line-sets-a4.yml` twins. `upgrade-touch-v1`
  (below) now catches both in a directed case.

### As built: review fixes

- **Publication.** `PublishNotEarly_A` starts only when the proposal is
  final, so a directory that published a demand's entry at acceptance or at a
  probe handshake passed every check. Two assertions in the directory's
  checker block now cover each demand from the cycle its request is accepted
  through its Commit, slot by slot. `DemandEntryStable_A` covers the `dir_*`
  table (line entries, or region entries in region mode) and
  `RegionDemandEntryStable_A` dual's region table, which replaces
  `RegionPublishNotEarly_A` (its window started at MemRead). An entry may
  change only in three ways, the ones the protocol and the RTL make:
  - a lookup miss takes a free way as a new entry: `{U, {}}`, or `{M,
    {owner}}` for a dual split whose owner holds the target (Dual-grain mode,
    step 2), or a region-routed demand's region entry `{owner the requester,
    no line present}`;
  - a replaced entry's slot is reused with those values once its probes and
    writebacks are done (Capacity and replacement);
  - in the Commit cycle the transaction's entry takes the proposal, with valid
    and tag kept, or for dual's region table, the target's presence bit set or
    cleared, the entry freed when no bit remains (`PublishAtCommit_A` and
    `RegionPublishAtCommit_A` check the values).

  The start values are restated in the check, not read from the RTL's
  `new_entry_state`, so allocating straight into the proposed state fails.
  Region promotion changes only the requester's cache, and a split's presence
  bit is cleared at Commit, so neither needs another exception. Replacement
  state is not part of an entry; `TreeOnTouch_A` and the pointer assertions
  govern it.
- **Upgrade touch and bytes.** `upgrade-touch-v1` writes nonzero data before
  the S reads and puts two lines in one 2-way set, so the Upgrade's touch
  decides the next victim under `tree_plru`. It is hand-counted on the three
  permission configs and on `line-sets-plru-perm.yml`, a new config
  (`line-sets-plru.yml` with `upgrade_grant: permission`; no existing config
  has both 2-way sets and `permission`), and model-checked on the tree_plru
  options twins.
- **Option combinations and agent counts.** `rtl_test.py` also generates
  two-option twins (`<config>-exclusive-forward.yml` and
  `<config>-forward-permission.yml`) and their 3- and 16-agent twins, and
  writes the agent-count forwarding trace under `build/rtl-test/traces/`.
  The trace forwards 2 to 0, 0 to 1, 1 to 2 and 2 to 0 at 3 agents, and 15
  to 0, 0 to 7, 7 to 9 and 9 to 15 at 16, with an Upgrade between.

### As built: final review fixes

- **Grant after probes.** `GrantAfterProbes_A` also requires no probe left to
  send (`tx_probe_todo_i`) and no victim being replaced
  (`tx_replacement_i`). Before, it checked only probes already accepted, so a
  directory that granted a GetM or Upgrade before sending its last ProbeI
  (or its only one) passed every check; only cycle counts changed. A dual
  region victim's ProbeIs go one line at a time, so between two of them
  nothing is pending while the replacement continues: the replacement flag
  covers that window.
- **Touched ways.** `TouchHoldsLine_A` (cache), `TouchHoldsUnit_A` and
  `RegionTouchHoldsUnit_A` (directory) require the touched way to hold the
  operation's or transaction's unit after the edge, so `TreeUpdatesOnTouch_A`
  and the pointer assertions no longer trust the RTL's own way signal. The
  cache gains `PointerAdvances_A`: a miss takes a slot of its set and moves
  the set's pointer past that slot's way.
- **`OneTable_A`.** One assertion per line entry, searching only the ways of
  its line's region set, instead of one per line entry and region entry;
  `RegionInSet_A` keeps every valid region entry in its set, so the check is
  equivalent. On a 5-agent dual config with 512 line and 128 region entries
  and a 1497-record random trace, compile time drops from 126 s to 15 s and
  simulation from 100 s to 8 s.
- **Tests.** `dual-upgrade-touch-v1` gives a dual Upgrade's region-entry touch
  a directed case: on `dual-sets-plru-perm.yml` (`dual-sets-plru.yml` with
  `upgrade_grant: permission`, a new config) it decides the next region
  victim. The 16- and 5-agent `random-tiny` cases make agents 8 and up hit,
  miss and hold dirty lines; `rtl_test.py`'s twins now replace any
  `agent_count`, so a 4-agent config has 16- and 5-agent twins.

## Other conventions

- **Clock and reset (amended 2026-11-05, Elliot):** one clock `clk_i` and an
  asynchronous active-low reset `rst_ni`, as the lowRISC style guide requires.
  Reset is a cold reset only (protocol). This replaces the original synchronous
  active-high `rst` (resolved question 4). Testbench processes that draw random
  numbers still sample reset at the clock, so each seed keeps its timing.
- **Transaction IDs:** each cache has a 32-bit counter that wraps, like the
  model's. No trace approaches 2^32 requests.
- **Directory active transaction:** a struct `{requester, id, line, phase}`,
  as in 0002, so it can later become a per-line table.
- **Counters (amended 2026-11-15, stage 3):** the RTL counts the
  `diagnostics_v4` set that [metrics](../metrics.md) defines, at accepted
  handshakes or stable metadata changes. `dgc_line_counters` counts every
  message accepted on a directory-side channel by opcode (`msg_e`, in the
  result's `traffic_by_opcode` order) and cause; the DPI derives bytes and
  link totals (section 5). `dir_ev_t` has allocated, freed and evicted pulses per table
  (`line_*`, `region_*`; line and region mode drive the pulses of their one
  table): allocate when an invalid slot becomes valid; free when the last
  registered holder's PutS is accepted or its PutM receives MemAck; evict when
  all victim probes finish and the slot is reused. Reuse emits allocation and
  eviction together. The counter block updates each table's live occupancy by
  allocated minus freed minus evicted before sampling its peak, so replacement
  does not raise the peak above capacity. Cold reset clears live and peak
  occupancy. `split` and `presence_transfer` pulses feed the dual split
  counters. `dir_ev_t.cause` has the model's four hardware causes in
  `dgc::Cause` order (coherence, cache replacement, directory replacement,
  split replacement; `pkg_check` checks the values); software mode has no
  RTL. The directory derives it each cycle from the active transaction: a
  release's messages are cache replacement; while a victim entry is probed,
  its probes, responses, MemWrites and MemAcks are directory or split
  replacement; everything else is coherence. Every message, invalidation and
  writeback counted in a cycle takes that cycle's cause (resolved question 10).
- **File layout:**
  - `rtl/common/dgc_pkg.sv`, `rtl/directory/`, `rtl/cache/`;
  - `tb/agents/` (testbench memory), `tb/assertions/` (SVA and binds),
    `tb/dpi/`; the empty `tb/scoreboard/` was removed on 2026-11-05 (the byte
    scoreboard is in the model; see resolved question 10);
  - `tb/sim/line_trace/` as the first `TEST`; it holds the trace driver
    and the state reporting.
- **Response channels:** the directory is ready for a response whenever the
  active transaction expects it, and only from the expected sender. It is
  never gated on accepting new demand, which is the protocol's requirement.
  The one gap is a probe response while a MemWrite awaits its MemAck, which
  the protocol requires.

## Consequences

- **Model:** the comparison reuses `LineModel`, `ByteScoreboard` and
  `Counters` unchanged. New code is the DPI adapter and `dgc_cfg_sv`, both
  outside the protocol core.
- **RTL:** packed types are fixed before the FSMs are written. Region and dual
  mode add a REGION scope and new directory logic, not new channels.
  Forwarding adds one channel, FwdData, between caches, and one bit each to
  `probe_t` and `presp_t`; Upgrade adds one request opcode and `grant_t`'s
  `has_data` bit.
- **Verification:** model and RTL must agree exactly on stable state after
  every record. A mismatch reports the seq, the component and the first
  differing field.
- **Experiments:** RTL results use the model's result format with
  `backend: rtl`. Cycle latency fields appear only in RTL results.

## Resolved questions (Elliot, 2026-11-01)

1. **Memory:** testbench-owned memory is accepted.
2. **Exact stable-state equality with the model:** accepted; Elliot left the
   call to the agent. The protocol already specifies the cyclic allocation
   scan, the victim choice and the pointer-advance rules for caches and the
   directory. Exact equality therefore forbids only RTL that breaks the
   protocol, not legitimate design freedom. Revisit when concurrency arrives
   (0002); then the check must accept any permitted outcome.
3. **Ports:** plain packed-struct ports, no SystemVerilog `interface`s.
4. **Reset:** synchronous active-high `rst`, for simplicity. **Superseded
   2026-11-05** by question 11.
5. **Ownership:** Elliot implements the directory and the cache controller,
   working with an implementation agent.
6. **Grant scope** (later the same day): add a 1-bit `scope` to `grant_t`;
   see section 1. **`peer` on `op_req`:** not added. Software-mode RTL is out
   of scope; revisit if it is built.
7. **Comparison details** (section 5, stage 2): accepted by Elliot on
   2026-11-01 as written.
8. **Data-by-source counters** (0002): Elliot said to add them only if the
   change was lightweight. It isn't, so they are deferred until forwarding is
   built. Adding them changes the result's counter set, which means a new
   `measurement_scope` and edits to `run_model.py` (it enforces the exact
   counter list), the expected JSON in `replay_test.cc`, the Python runner and
   generator tests, the DPI name table, `dpi_check`, and a new definition in
   [metrics](../metrics.md). In v1 they would carry no information: every
   grant's data comes from memory (the directory writes dirty probe data back
   first), so the memory count equals `memory_line_reads` and the peer-cache
   count is always 0. The model's events already carry a `data_source` field,
   so adding them later is a counting change only. **Closed 2026-11-15:**
   `diagnostics_v4` (0007 row 9) has no data-by-source counter;
   `forwarded_lines` counts the lines a cache supplies, and every other grant
   with data comes from memory, so none is added.
9. **Probe comparison** (after the stage-3 review): Elliot asked for it. The
   review showed extra probes passed, because they change no stable state.
   An ordered rather than multiset comparison is used, because the
   protocol fixes probe order under global serialization. Revisit with
   concurrency, as in question 2. Region mode will need it more: coarse
   probes that invalidate extra lines are the false-invalidation effect
   metrics measures.
10. **Stage-3 departures** (Elliot agreed 2026-11-01): the decision follows
    the code in five places, none of which weakens a check.
    - **State reporting** is in the testbench top, not a bound checker
      module. The reads are the same hierarchical references, and a bound
      module would need the same generate-scope workaround.
    - **Quiescence and `!$isunknown`** are immediate checks at the report.
      They must hold at exactly that point, so a check there is as strong
      as an assertion and simpler.
    - **`dgc_pkg`** gained the measurement-event structs `cache_ev_t` and
      `dir_ev_t`. The change is additive; the protocol structs and widths
      are unchanged, and pkg_check still passes.
    - **Invalidation cause:** a probe invalidation's counter cause comes
      from the directory's `repl` level in the same cycle. That is valid
      only while one probe is in flight (v1 global serialization).
      Amended 2026-11-15 (stage 3): traffic by cause uses the same
      same-cycle pairing with `dir_ev_t.cause`, which is likewise valid only
      under global serialization. Concurrency will need a cause carried with
      each message or tracked per transaction.
    - **Response channels** are ready when the transaction expects them (see
      "Other conventions"), rather than always.
11. **Style guides** (Elliot, 2026-11-05): RTL follows the lowRISC Verilog style
    guide and testbench code follows its DV guide. The existing line RTL was
    converted, including the reset in "Other conventions". Timing is unchanged:
    all 18,702 per-record cycle counts in `make rtl-test` matched the earlier
    RTL. Names in older plans and logs predate this.

    **Exceptions, accepted by Elliot on 2026-11-05:**
    - **Testbench tops** stay `<test>_tb`, not `tb`. `vcs.mk` selects one
      independent top per test, and the guide's naming serves shared UVM
      sources this project doesn't have.
    - **SVA** uses full `assert property` statements, not the guide's `ASSERT`
      macros. As far as the agent recalls (not checked against the OpenTitan
      source), those report through `$error` with a generated message, and every
      failure here must be `$fatal` and say what it saw.
    - **`dgc_cfg_pkg`** keeps `localparam` and a 2-state enum, because it holds
      only elaboration constants and the `dgc_cfg_sv` test checks its exact text.
    - **The guide's UVM rules** don't apply, because this testbench isn't UVM.
      That includes clocking blocks in interfaces.
    - **Formatting:** Verible's formatter damages multi-line assertions, so
      `*_sva.sv` and assertion blocks in RTL keep their hand layout.
