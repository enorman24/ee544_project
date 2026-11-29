# Concurrency Plan: Transient States and Overlapping Requests

Status: **proposed**, for Elliot's review. It changes no accepted rule and
nothing here is implemented. It works out the one item left under
[Planned evolution](../protocol.md#planned-evolution), in the order
[0002](../decisions/0002-line-mode-acceptance.md) fixed: line mode first, then
region and dual with splits freezing the directory. On acceptance it would
change the [protocol](../protocol.md), the [trace format](../trace-format.md)
and [0003](../decisions/0003-line-rtl-interface.md) (sections 4 to 6), and
needs a decision record. Two smaller edits follow:
[configuration](../configuration.md#fixed-values) lists serial scheduling as a
fixed value that would return as a field, where this plan selects it by trace
version; and the RTL latency fields of [metrics](../metrics.md) assume
records never overlap (`dgc_cycles` requires each issue after the previous
completion), so v2 runs report none until those rules are revisited. Tell
Joydeep first, since it widens scope ([tasks](../tasks.md)).

Source labels: **[repo]** is a statement already in this repository's
documents; **[recalled]** is from memory of a paper or book and was not
re-read for this plan, so check it before quoting; **[inferred]** is my own
reasoning. Nothing here was read from a paper during this work.

## Goal

Let different agents' trace operations overlap, and make the directory and
caches correct when their messages cross. Three things stay as they are:

- **One operation per agent.** A cache still finishes one trace record before
  taking the next. So at most A records are in progress, and the directory
  has at most one transaction per requester (an agent's release and its
  demand come one after the other).
- **The model stays atomic** (0002 [repo]): one record, one step, no
  transient states.
- **Commit and CommitAck stay.** A unit is busy from the cycle its request is
  accepted until its transaction ends, so Commit is the "unblock" message.

**Coherence or consistency?** This plan is about coherence: for each line, one
writer or many readers at any instant (SWMR), and a reader sees the last
write. Consistency, the order across lines, needs no new rule here. Each agent
performs one access at a time in trace order, with no store buffer, so
ordering all accesses by the clock edge at which they happen gives one total
order that every agent's reads agree with [inferred]. That is sequential
consistency. A real core with a store buffer would give TSO instead (Primer
ch. 4 [recalled]). The cross-agent dependencies in the new trace version are
workload synchronization (a lock, a queue hand-over), not a consistency model.

Examples use line X, agents a, b and c, and region G = lines G0-G3 (R = 4).

## Blocking directory

**Busy unit.** A transaction locks its tracked unit: the line in line mode, the
region in region and dual mode. It also locks the unit of the valid entry it
must replace, if any. The directory entry itself has no transient state: the
entry keeps its published state, and the transaction (`tx_q[requester]`)
holds the phase and the proposed state until Commit, exactly as `tx_q` does
today.

**What blocks.** A request is accepted only when, in that cycle:

1. no active transaction locks its unit;
2. if its lookup misses and the way it would take holds a valid entry, no
   active transaction locks that entry's unit;
3. no older waiting request is for the same unit; and
4. the directory is not [frozen](#region-and-dual-splits-freeze-the-directory).

Both locks are taken in the acceptance cycle or not at all. Hits never block:
they are local. Probe responses, Commit and memory responses are never held up
by request acceptance (already the protocol's rule).

**No queue, no NACK.** A blocked request keeps `valid` high on its own agent's
`req` channel. Each agent has one request at most, so that channel is the
whole queue. The protocol already says a busy request waits by ready/valid
and that no NACK is needed [repo]. One consequence drives the next section: a
waiting request cannot be withdrawn or edited (valid and payload must hold),
so the directory must cope with requests that went stale while they waited.

**Fairness.** Oldest first among requests that pass the four tests, by
arrival cycle, ties by agent ID. Test 3 makes each unit first come, first
served, so a request for unit U waits for at most A - 1 older requests for U.
(It also means a stale release, rule R1 below, is served right after the
transaction that made it stale.) One gap remains: a request blocked
by test 2 can watch younger requests for its victim's unit go by. The
backstop is the freeze, which line mode therefore needs too: a request that
has waited longer than a recorded bound is served with the directory frozen,
which always succeeds. Plain round-robin is not enough: a pointer that skips
blocked requesters can pass the same one over forever [inferred].

**Why nothing deadlocks** (the wait-for chain, as 0003 argues for FwdData):

- A waiting request holds no lock.
- An active transaction waits only for a probe target's answer, the memory
  port, or its requester's Commit.
- A cache's probe side never waits for its own demand side (true today), only
  for the directory to take its ProbeData, which needs only the memory port.
- A transaction asks for the memory port only with a payload or a read in
  hand, and holds it for one write (to MemAck) or one read (to the grant
  handshake). The requester is always ready for a grant or FwdData in
  `StDemGrant`.
- The requester sends Commit without waiting for anything.

So every wait points one way: request, lock holder, probe target, memory port,
memory. Memory answers within F cycles.

**Why this is the standard first step.** Per unit, transactions run one after
another, so each starts from a published state and the
[demand transition table](../protocol.md#demand-transitions) applies
unchanged. Only messages already on their way when a transaction starts can
race, and the next section lists them all. The alternative is a directory
that forwards a new request to an owner that has not yet received its own
data; the complexity then moves into cache states such as IM^AD receiving a
forwarded request (Primer ch. 8 [recalled]). Real designs block in similar
ways: SGI Origin NACKs requests to a busy entry and the requester retries;
gem5's Ruby directory protocols hold the entry until the requester's Unblock;
CHI's CompAck plays the part of our Commit (all [recalled]).

## Transient states and the races they resolve

The cache gains no new stored state. Its transient states are pairs of what
it already has: the demand FSM's state and the slot's I, S or M.

| Primer name [recalled] | Here | A probe covering the line |
| --- | --- | --- |
| IS^D, IM^AD (not yet accepted) | `StDemGet`, slot I | Finds nothing; ProbeDone |
| SM^AD, then IM^AD | `StDemGet` for a write, slot S | ProbeI invalidates the copy; the request stays (race 2) |
| IS^D, IM^D, SM^A (accepted) | `StDemGrant` to `StDemCommitAck` | Cannot arrive: the unit is locked. `NoProbeOnOutstanding_A` keeps this window |
| MI^A, SI^A, then II^A | `StDemPut`, `StDemReleaseAck`, victim M or S | Served as for any held line; the release goes stale (race 1) |

Holding the unit busy until Commit is why the third row is empty. The Primer's
baseline protocol frees the directory earlier and pays for it in that row.

**Race 0: a GetS for a busy line.** a's GetM(X) is in progress. b's GetS(X)
waits on b's `req` channel. After a's Commit publishes M, {a}, b's GetS is
accepted and takes today's M, b row: ProbeS to a, writeback, MemRead, GrantS.
Had it been served early, the directory would have read memory while a's
grant was still on its way, and b would hold S beside a's M.

**Race 1: a PutM crosses a ProbeI.** X is M, {a}, dirty at a.

1. b's GetM(X) is accepted. a, unaware, picks X as a victim and raises
   PutM(X, data). X is locked, so the PutM waits.
2. ProbeI(X) reaches a. a still holds X (a victim is kept until ReleaseAck),
   so it sends ProbeData (or FwdData to b), invalidates X, sends ProbeDone.
3. b installs M; Commit publishes M, {b}.
4. a's PutM is accepted. a is not in the mask: ReleaseAck only, no MemWrite.

*Rule R1 (stale release).* A release from an agent the entry does not
register, or for a unit with no entry, gets ReleaseAck and changes nothing. A
PutM whose entry is not M, {releaser} is handled as a PutS: no MemWrite. In
dual mode "registered" means in the line entry's mask or, with no line entry,
the region entry's owner with the line's presence bit set (an owner's PutM
under a set bit is written, as today).

*Why it is safe to drop the data.* A waiting releaser cannot issue another
request, so it cannot re-register. If another agent got M after a's probe, a
is unregistered and stays so: dropped, which is essential, because b may
already hold newer bytes. If a is still registered (a ProbeS left X at
S, {a, b}), nobody has had M since a's ProbeData, so a's bytes equal memory
and dropping them loses nothing. Region mode's last-line bit can go stale only
because a ProbeI took a's lines, and that probe also took a out of the mask.
(Standard: the Primer acks a PutM from a non-owner without using its data
[recalled].) The owner bypass breaks this argument; see
[below](#owner-bypass-a-bypass-read-against-a-revocation).

**Race 2: an Upgrade races an invalidation**
([the case the protocol names](../protocol.md#upgrades-without-data)). X is
S, {a, b}; both write, with `upgrade_grant: permission`.

1. b's Upgrade is accepted; a's waits.
2. ProbeI(X) reaches a: its S copy goes. a's Upgrade is still on the wire.
3. b gets GrantM without data, writes, commits: M, {b}.
4. a's Upgrade is accepted. a is not in the mask.

*Rule R2.* An Upgrade whose requester the lookup does not find registered as
a sharer of the line is a GetM **in every respect, with data**: here ProbeI
to b, then FwdData from b or MemRead and a GrantM carrying the line. The
cache accepts either answer to an Upgrade. "In every respect" covers two more
cases:

- *No entry* (it was replaced while the Upgrade waited, and the replacement's
  ProbeI took a's copy): allocate as for a GetM miss.
- *Dual mode, no line entry:* the region lookup decides, so the Upgrade can
  take the owner row, split, or allocate a region entry.

A grant without data is sent only when the requester is registered at
acceptance: only a ProbeI can remove its copy, that ProbeI also removes the
registration, and after acceptance the unit is locked. Without R2, a would
write into a dead copy and b's write would be lost. The atomic model never
sees these cases and keeps its errors for them; this rule is exercised by the
RTL alone. (CHI: a CleanUnique that loses its copy must be followed by a full
read request; Primer: SM^AD goes to IM^AD on Inv. Both [recalled].)

**Race 3: a hit against a probe at one cache.** a's probe side is sending
ProbeData for X while the driver gives a a write to X. Today the payload is
read from the array until the handshake, so a write hit would change a
payload that is already valid.

*Rule R3.* The probe side takes a line at one clock edge: it latches the bytes
and changes the state there (M to S, or to I). An access performed before
that edge is before the probe; one after it finds the new state, misses if
it must, and waits behind the busy unit. The two never share an edge: the
cache accepts no trace operation in a cycle in which its probe side takes a
line, so the probe goes first and `ProbeVsHit_A` holds by construction.

**Race 4: forwarded data against the writeback** (forwarded GetS). b holds X
dirty; a reads. Today b sends FwdData, then the same line as ProbeData, and
downgrades at the second handshake
([0003](../decisions/0003-line-rtl-interface.md) says nothing can observe the
gap). With overlap, b could write-hit X between the two: a would keep a stale
S copy for good. R3 closes it: b becomes S and latches the bytes when it
starts FwdData, and both messages carry the latched bytes. The directory
already takes a's Commit only after ProbeDone and MemAck, so X stays locked
until memory has the bytes and no third reader can see old memory. A stale
PutM that crosses a forwarded GetM is race 1: its bytes are older than the
requester's dirty copy and must not reach memory.

## Trace version 2

One parser reads both versions and fills one record type.

- **Header** `DGTRACE 2`; eight fields, v1's seven plus `after`.
- **`after`** is `-` or a comma-separated list of seqs, each lower than the
  record's own, each of another agent, at most one per agent.
- **Per-agent order** is implicit: an agent's records are issued in seq
  order, each after its previous one completes.
- **Cross-agent order** is only what `after` says: a record is issued after
  every record it names completes (`op_done`). Nothing else is ordered.
- **Seq order is always legal**, because dependencies point backward. The
  standalone model and software mode run a v2 trace in seq order, as today.
- **v1 is the total-order case:** each record depends on seq - 1. No v1 file
  changes meaning or hash.
- **HANDOFF** needs no special rule. It is a record of its producer, so it
  follows the producer's writes by agent order, and the consumer's first use
  names it in `after`: write (p), HANDOFF (p to c), read (c, after the
  HANDOFF). Hardware modes still complete it at once.
- **No timestamps or delays**, as in v1. Timing comes from the testbench.

*Race-free traces.* Two records conflict when different agents touch a common
byte and at least one writes. A trace is race-free when dependencies order
every conflicting pair, directly or through a chain. Then every legal order
returns the same read values and final memory as seq order, because
conflicting pairs keep their order and all other pairs commute [inferred].
`TraceBuilder` would emit, for each access, the last conflicting record of
each other agent (it already tracks the last writer; it would add the readers
since). Accesses to different bytes of one line stay unordered, which is
false sharing, the best stress for the protocol. No dependencies at all is
also legal v2: agents free-run and the trace is racy. That is useful for
`random` and wrong for workloads, where a consumer could read before its
producer writes.

Changes together: [trace-format.md](../trace-format.md), `trace.hpp`,
`trace.cc`, `dgtrace.py`, the DPI's record call, and the
[test traces](../../workloads/tests/README.md).

## Checking: the observed legal order

**Why exact equality cannot survive.** X is M, {c}, dirty; nobody holds Y.

1. b's GetM(X) is accepted. It needs a ProbeI to c and a writeback.
2. a's GetS(Y) is accepted next. It needs one memory read and finishes
   first: a reads Y.
3. b installs X and writes.

The directory accepted X before Y, but the accesses happened Y before X. The
atomic model, replaying records in the order they took effect, allocates and
touches Y's entry before X's, the opposite of the RTL's directory, so
replacement state can differ. Hits make directory order plainly wrong: a
sharer may read-hit a line after the directory accepted another agent's
Upgrade and before the ProbeI lands. It legally reads the old value, and a
replay in directory order would return the new one. A stale PutM or an
Upgrade answered with data has no model counterpart at all. So for
overlapping runs, state, probe logs and counters cannot match record by
record. 0003 (resolved questions 2 and 9) expected this [repo].

**The order that is checked.** A record's *access point* is the clock edge
where its cache performs the read or write: `op_req` acceptance for a hit,
the install for a miss. Sort records by access point, ties by seq. If SWMR
holds at every edge, two same-edge accesses to one line are both reads, and
each read in this order returns the last write before it [inferred]. This
refines 0002's "the RTL logs the directory's order": the order must come from
the caches, since hits (and bypass fills) never reach the directory.

**What a v2 run checks:**

| Check | How |
| --- | --- |
| The order is legal | The DPI, from the trace alone, requires each access point to follow the completion of the record's `after` list and of its agent's previous record. Otherwise a bug could explain itself |
| Every read value | The testbench reports each access point; the DPI applies that record to the atomic model and the `ByteScoreboard` in that order and compares the RTL's read bytes |
| Memory | At quiescent points (no operation in progress: seeded pauses and the end), testbench memory with dirty cache lines overlaid equals the scoreboard's bytes |
| Stable invariants | At quiescent points the DPI assembles the reported RTL slots and entries into a `ModelSnapshot` and runs the model's own `validate_snapshot` on it |
| Between quiescent points | SVA ([Verification](#verification)) |
| Race-free traces only | Read values also equal the model's seq-order run, whatever the interleaving |

Not checked for v2 runs: per-record state, replacement state, probe and
FwdData logs, counters.

**v1 traces keep every exact check.** A v1 trace is a total order, so the
driver issues one record at a time and today's per-record comparison of
state, probes, forwards, memory writes and counters applies unchanged. That
is how the directed cases carry over, and it keeps the protocol logic pinned
to the model while v2 runs test the interleavings.

**Model work** (before any RTL, per the design rules): the v2 parser; replay
in a given legal order (the seq check moves from `CoherenceModel::apply` and
the scoreboard to the runner); an order-legality check; and a permutation
test that replays a race-free trace in seeded legal orders and requires the
read values and final memory of seq order. `dgc_dpi_test`'s second model can
play a concurrent RTL by applying records in a shuffled legal order, with
negatives for an illegal order, a wrong value and a final-memory mismatch.

## Owner bypass: a bypass read against a revocation

[0008](../decisions/0008-owner-bypass.md) relies on serialization here and
notes that HSC needs MSHRs for this race (§2.2, as cited there [repo]). a owns
G, granted, and holds the tag.

**What goes wrong.**

1. a misses on G2, finds the tag, and sends MemRead(G2) straight to memory.
2. b's GetM(G2) is accepted: a split. The line entry starts M, {a};
   ProbeI(G2, revoke) goes to a.
3. a holds nothing for G2 yet: it drops the tag and answers ProbeDone, empty.
4. The directory reads memory and grants M to b.
5. a's MemData arrives and a installs G2 in M. Two writers.

The freeze does not help: a bypass read never goes to the directory. A probe
without the revoke bit fails the same way once G is revoked, so the rule
cannot key on that bit.

*Rule B1.* A cache starts a bypass read only in a cycle where its probe side
is idle and accepts no probe, and it accepts no probe from then until the
fill is installed and its access performed. A probe covering G drops the tag
in the cycle it is accepted.

Checked against each case:

- **Same line** (above): the ProbeI waits; a installs and accesses G2; the
  probe then finds G2 and takes it, with ProbeData if a wrote. a's access is
  ordered before b's.
- **Another line** (b's GetM of G3): the probe waits for the G2 fill, then a
  drops the tag and answers empty. G is revoked and a's G2 is an unseen line
  of a revoked entry, a state 0008 already covers.
- **Sweep:** as the same-line case; the fill is swept.
- **Memory port:** a transaction holding the port never waits on a probe to a
  (it asks for the port only with a's payload in hand), so the fill always
  gets the port and the probe is then served. No cycle.
- **Progress:** the delay is one memory read, bounded by F.

**A second hazard: stale releases of unseen lines.** Rule R1 infers staleness
from registration. With the bypass, "the owner of a granted or revoked entry"
is a registration that another agent's M does not remove. a's PutM of unseen
G2 can wait while b takes G2 by a split, writes, and later loses that line
entry to another split's replacement. a's PutM then looks like a legal unseen
release and writes old bytes over b's. *Rule B2:* with the bypass, ProbeDone
carries one bit, "my outstanding release's line was in this probe's scope",
and the directory drops that agent's next release. The bypass RTL is deferred
(0008), so B1 and B2 are recorded here, not built.

## Region and dual: splits freeze the directory

**Region mode.** The busy unit is the region, which is the tracked unit.
Races 1 to 4 apply at REGION scope with nothing new. Promotion at a region
GrantM is safe because the unit is locked from acceptance.

**Dual mode.** The busy unit is the region number, covering the region entry
and every line entry of that region. Why the lock must cover both: a (owner)
misses on G0 while b splits G1, the last present line. b's Commit frees G's
entry; a's Commit then sets G0's bit in a freed slot, and a holds M with no
coverage. With one lock per region, b's request waits for a's.

**The freeze.** When the oldest acceptable request needs a split:

- *What freezes:* request acceptance, for every agent. Transactions already
  active finish. Probe responses, Commit, memory and local hits go on.
- *For how long:* from that cycle, through the drain of active transactions,
  to the split's Commit: its victim's probes, the owner's probe and
  writeback, the read, the grant and Commit.
- *Why it stays simple:* during a split the directory is exactly today's
  one-transaction machine, so the split path and its checks (`OneTable_A` and
  `RegionNotEmpty_A`, which hold only between transactions) are reused as
  verified. The lookup that said "split" stays true through the drain,
  because G is not locked and nothing new starts.

Region and victim locks would in fact be enough for a split, which is one
line allocation plus one Commit that writes both tables [inferred]. 0002
chose the freeze as the first step; open question 4 asks whether to keep it.
Its cost falls on dual mode alone, at every split.

**Sectored entries (0010, model only).** No splits, so no freeze. The lock is
the region entry. That is coarser than the per-line tracking and could later
become per line, with the entry locked only for allocation and replacement.

**MGD variant (0009, model only).** A [lazy merge](../protocol.md#lazy-merge)
writes the region entry of the victim line's own region, so the victim lock
already covers it. In a [pool](../protocol.md#shared-pool) any allocation can
evict either type; the victim lock is the victim's region either way. The
rule that a split never evicts the entry it is splitting stays: it is the one
lock a request would otherwise wait on itself for. With two tables, merges
happen only inside splits, which are frozen. The bypass grant's R searches
read the target's own region; the sweep is a victim.

Neither variant changes the steps below. Each would get concurrency only
after its own RTL.

## RTL changes

| Where | Change | Size |
| --- | --- | --- |
| [Directory](../../rtl/directory/dgc_line_dir.sv) | `tx_q` becomes `tx_q[AGENTS]`, one per requester, each running today's phase FSM | A copies of `tx_t` without the data buffers |
| | Lock compare: a candidate's target and victim units against two units per active transaction, and its target against each waiting request's (test 3) | 5A comparators of unit-number width |
| | Request arbiter: oldest first, one candidate and one table lookup per cycle; freeze flag, its requester and the wait bound | A x A order bits |
| | Memory port arbiter; `buf_data_q` and `wb_line_q` stay single and belong to the port's holder | A-way |
| | One probe arbiter per target cache; probe responses routed to a transaction by the key they echo | A arbiters, A-way |
| | R1 in the release path, R2 in `decide`; one acceptance and one publication per cycle | Small |
| | `ev_o.cause` per handshake, from the transaction that owns it (0003 resolved question 10) | Small |
| [Cache](../../rtl/cache/dgc_line_cache.sv) | A release's opcode, line, last-line bit and data are latched when issued. Today they are read from the arrays, which a crossing probe changes | One `req_t` register |
| | R3: the probe side latches the line and changes state at one edge; FwdData and ProbeData use the latch | One line register |
| | An Upgrade accepts a grant with data or FwdData into a slot that may now be I | Small |
| | ReleaseAck for a victim that is already I or S; no `op_req` accepted in a cycle the probe side takes a line | Small |
| [Top](../../rtl/common/dgc_line_top.sv) | FwdData: at most one per destination, no longer one in all | Assertion only |
| [Testbench](../../tb/sim/line_trace/line_trace_tb.sv) | One driver per agent that waits for `after`; access-point and completion reports; seeded issue delays and pauses; `check_idle` only at quiescent points; the watchdog gains the waiting bound | Driver rewrite |
| [DPI](../../tb/dpi/dgc_dpi.hpp) | The `after` list, an access call, the order check, the snapshot check | Additive |

Interface ([0003](../decisions/0003-line-rtl-interface.md)): no new channel
and no new field for line, region and dual. Four statements there stop
holding and would be amended: "at most one cache drives `req.valid`" (section
4), exact comparison for every trace (section 5), and in section 6 "an
Upgrade's GrantM never carries data" and "an Upgrade never splits or goes to
a dual region entry" (`split_demand` excludes it today). `FwdNeverStalls_A`
stays true.

Assertions that change: `OneRequester_A` and `OneTransaction_A` go;
`NoProbeOnRelease_A` goes; `ReleaseCovered_A` and `UpgradeFromSharer_A`
become R1 and R2; `ReleaseLastLine_A` holds at issue only;
`GrantMatch_A` and `FwdInMatch_A` allow data for an Upgrade;
`PermissionGrant_A` stays and now guards a real race; `ProbeVsHit_A` stays;
`OneForward_A` is per destination; `DemandEntryStable_A` is per transaction.

## Verification

**SVA** (names are proposals):

- *One owner:* in every cycle, a line that is M in one cache is invalid in
  every other, checked by a testbench module across all caches (affordable at
  test sizes).
- *Busy implies a transaction:* no two active transactions lock one unit; an
  entry changes only in the acceptance, reuse, release or Commit cycle of the
  transaction that locks its unit; no request waits a cycle in which it is
  the oldest that passes the four tests.
- *No lost writeback:* a dirty bit clears only with an accepted ProbeData,
  FwdData or PutM; each accepted ProbeData and each non-stale PutM gets one
  MemWrite and MemAck before its transaction ends.
- *Stale releases are real:* a release answered under R1 had its victim
  changed by a probe while it waited. This keeps the error check that
  `ReleaseCovered_A` gives today.
- *R2:* a GrantM without data only to a requester registered at acceptance.
- *Order:* no request for a unit is accepted while an older one for it waits
  (test 3).
- *Freeze:* the frozen request's transaction is the only active one, and
  nothing else is accepted from the freeze until it ends.
- *Progress:* every request is accepted within the recorded bound.

**Covers.** One cover property per race (0 to 4, the freeze, a waiting
victim). A directed race case fails unless its cover fired, since a trace
cannot force timing: the case is a v2 trace with the racing records
unordered, plus seeded issue delays that `rtl_test.py` records.

**Random tests.** `random` gains a dependency setting from race-free to none.
Each trace runs under several simulation seeds, which already vary memory
latency and stalls, and now issue delays. A failure keeps the config, trace,
seed and the observed order. Replaying that order through the model alone
says at once whether the RTL returned a wrong value in a legal order or
produced an illegal order. Today's `repro.trace` is a prefix, not a minimized
trace; step 4 adds a reducer that drops records (and dependencies on them)
while the same seed still fails, and the reduced trace joins
`workloads/tests/`.

**Directed tests** carry over as v1 traces with every exact check. Their
cycle counts may change and are reported.

## Effort

| Step | Delivers | Checked by | Size |
| --- | --- | --- | --- |
| 0 | Decision record; proposed protocol and trace-format text | Elliot's acceptance; `make check` | 1 day |
| 1 | Model: v2 parser, ordered replay, `TraceBuilder` dependencies, permutation test, value-level race traces | `make model-test`, `make workload-test`; v1 hashes unchanged | 2 days |
| 2 | DPI and testbench checks, on today's RTL with a serial driver | `make model-dpi-test`; `make rtl-test` unchanged | 2 days |
| 3 | Line-mode RTL and SVA, including the freeze as the fairness backstop; then the concurrent driver | Every v1 case exact; race cases and the freeze with covers hit; `make sv-lint`, `make sv-format-check` | 6-8 days |
| 4 | Random concurrent tests, kept failures, the reducer | Seeds recorded; an injected bug per race is caught | 2 days |
| 5 | Region mode | As 3, at REGION scope | 2 days |
| 6 | Dual mode: the region lock over both tables, and splits served frozen | As 3; split-freeze cover and count | 2-3 days |

Step 2 proves the new checker before any RTL moves. In step 3 the RTL first
passes all v1 cases through a serial driver, so a regression there is the
directory rewrite and not the interleaving.

## Standard or new

- **Standard:** a blocking directory with a busy state per entry, and a stall
  or a NACK for requests that find it busy; a completion message that
  unblocks; acking a stale PutM without using its data; turning an upgrade
  that lost its copy into a full request; MSHR handling of a fill that races
  an invalidation (all [recalled]; HSC's per 0008).
- **Simplifications:**
  - one operation per agent, where a real core or accelerator has many
    outstanding misses [recalled];
  - busy until Commit on every transaction, where the Primer's protocols
    unblock earlier and add cache states [recalled];
  - one memory operation at a time;
  - a region-wide lock in dual and sectored modes;
  - the freeze on splits;
  - waiting on a locked victim instead of choosing another.
- **Project choices:** traces with explicit dependencies in place of timed
  traces; checking by access-point order; running the model's invariant
  checker on RTL state; rules B1 and B2.

Reading: Primer ch. 2 (the SWMR and data-value invariants) and ch. 8
(directory protocols, their transient-state tables and races) [recalled
chapter numbers].

## Open questions for Elliot

Six decisions pending.

1. **What is the reference for overlapping runs?**
   - *Recommendation:* permitted outcomes for v2 (order legality, read values,
     memory and invariants at quiescent points), exact comparison for v1.
   - *Other side:* split the model into smaller steps (release, demand)
     replayed in the directory's order, to keep exact state. It catches a
     wrong-but-safe mask or an extra probe at once, but it puts interleavings
     and stale messages into the model, against 0002.
2. **May a v2 trace be racy?**
   - *Recommendation:* yes. Generators emit race-free workloads; `random` can
     also emit races, and the observed-order check handles both.
   - *Other side:* have the parser reject races. Then the seq-order model run
     is the full reference for every run and a READ's literal value is always
     meaningful. It costs a happens-before check over the whole trace.
3. **Oldest first with the freeze as backstop, or round-robin?**
   - *Recommendation:* oldest first.
   - *Other side:* round-robin is smaller, traces are finite, and the
     watchdog would report a starved request.
4. **Keep the freeze for splits?**
   - *Recommendation:* yes for the first dual step, as 0002 says, and count
     freezes.
   - *Other side:* region and victim locks already suffice, and the freeze
     penalizes dual at exactly its distinguishing event.
5. **What may an overlapping run report?**
   - *Recommendation:* correctness only. Results stay from the serialized
     model; RTL counters from v2 runs are labeled RTL-only and never
     compared across modes.
   - *Other side:* the novelty review (H5 [repo]) says serialization flatters
     region and dual on latency, and overlapping RTL cycles would be the
     first evidence. A fair number needs several requests per agent and
     splits that do not freeze.
6. **Busy until Commit, or unblock at the grant?**
   - *Recommendation:* until Commit: it empties the third row of the
     transient table.
   - *Other side:* unblocking earlier is closer to the Primer's protocols and
     teaches more, at the price of IS^D-style states, stalled forwards in the
     cache, and their verification.

Check your understanding: in race 1, a's PutM still carries X's bytes when the
directory finally accepts it. How does the directory know not to write them,
and what could be lost if it did?
