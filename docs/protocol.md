# Coherence protocol v1 specification

Status: **line mode and region-only mode accepted and implemented in the C++
model and RTL; dual-grain mode accepted and implemented in the model and RTL**.
Software rules remain proposed. Accepted: every section except Software baseline and explicit
handoff (HANDOFF is a no-op in hardware modes, which is accepted). See
[0002](decisions/0002-line-mode-acceptance.md),
[0004](decisions/0004-region-mode-acceptance.md), and
[0005](decisions/0005-dual-mode-acceptance.md), and the exclusive read grant
in [0006](decisions/0006-exclusive-read-grant.md) for the acceptances and
[0001](decisions/0001-initial-protocol.md) for the original design rationale.
These are project choices, not a reproduction of a paper's protocol; dual mode
adapts the split of Zebchuk, Falsafi, and Moshovos's dual-grain directory
(MICRO 2013).
The RTL is checked against the model after every trace record
(`make sim TEST=line_trace`).

v1 runs one trace operation at a time. Dirty data goes through memory before
another cache receives it, and every grant includes a full line, even when the
requester already has a read-only copy. These are project simplifications.
Cache-to-cache forwarding and concurrent operations are planned later; see
[Planned evolution](#planned-evolution).

## Scope and ordering

Two trace-driven agents (CPU-like and accelerator-like) have private write-back,
write-allocate caches. One central directory and backing memory serve line,
region, and dual modes. Software mode bypasses the directory. Private caches
always hold individual lines. No atomics, speculation, or real cores are needed.

One trace operation is active globally, including hits and maintenance. Complete
all internal transactions before issuing the next record. A cache releases its
victim before requesting new data. The directory accepts one request at a time;
other caches must continue servicing probes. Response handling remains enabled
while demand acceptance is blocked. This version measures serialized operation
latency and functional behavior, not concurrent CPU/accelerator throughput.

Let A be agents, B bytes per line, R lines per aligned region, L line-directory
slots, and E region-directory slots. See [configuration](configuration.md) for
proposed defaults. Memory starts at zero. Use the [trace order](trace-format.md),
which is distinct from execution cycles.

## States and data authority

Data authority means which copy has the latest bytes: memory or a dirty cache
line. A dirty line contains writes that have not yet reached memory.

Private hardware cache lines have I (invalid), S (readable/clean), and M
(readable/writable) states plus a dirty bit. M is permission: only an actual
store sets dirty. S is always clean. Directory entries have U (no registered
permission), S (sharer mask), or M (one owner). Reuse an A-bit mask for ownership;
M has exactly one bit and U has none. An invalid slot is distinct from valid U.

Directory permissions may conservatively name agents without resident data.
Every valid cached copy must be covered, but every registered agent need not
hold every line. A region-mode entry has no per-line resident/dirty bitmap. Memory
holds the newest bytes unless a cache holds a dirty line; at most one dirty
holder exists. An M owner with no copy of a particular line leaves memory as
that line's authority. Never read old memory before completing owner probes.

A dual region entry has one owner and a presence bit per line instead of a
state and mask; registration in dual mode is exact. See
[Dual-grain mode](#dual-grain-mode).

## Cache behavior

| Operation | Local state | Action |
| --- | --- | --- |
| Read | S or M | Return local bytes, no directory request |
| Read | I | Obtain slot, GetS, install grant |
| Write | M | Update requested bytes, set dirty |
| Write | S | GetM, then update bytes after grant |
| Write | I | Obtain slot, GetM, install grant, update bytes |

Partial writes preserve other bytes. All demand grants contain a full line,
including upgrades. No silent S-to-M promotion is allowed; the one exception is
upgrade promotion when a region-mode GrantM is installed (see
[Demand transitions](#demand-transitions)). An upgrade preserves
its S data until the grant. A clean M line can be evicted with PutS.

Caches are fully associative. Allocation scans cyclically from a next-slot
pointer for an invalid slot; if full, choose the pointed-to slot. Advance past
the chosen slot on new allocation, never on a hit, upgrade, or probe. Before
replacement, send PutM with full data if dirty, otherwise PutS. Keep the victim
until ReleaseAck. Line releases remove the agent from the mask and free an
entry when its mask becomes empty. A region-mode release carries a "last line
in region" bit, set when the releasing cache holds no valid line of that region
other than the victim. On a set bit the directory removes the agent from the
mask and frees the entry when its mask becomes empty; on a clear bit the entry
is unchanged. Line mode is the R = 1 case, where the bit is always set. Dual
mode ignores the bit and uses presence bits instead (see
[Dual-grain mode](#dual-grain-mode)). An empty cache still acknowledges probes.

## Logical interfaces and backpressure

Use separate ready/valid channels for requests, grants/release acknowledgments,
probes, probe responses, Commit, CommitAck, and memory requests/responses.
Transfer on a rising edge with both ready and valid. Hold valid and payload
stable while stalled; valid must not depend on ready. Busy controllers must
service response channels independently of new demand acceptance.

This specifies message semantics and fields. Packed SystemVerilog types, the
channel list, testbench memory, and the VCS/model adapter are decided in
[0003](decisions/0003-line-rtl-interface.md). Every directory
transaction has a 32-bit ID increasing within its requesting cache, distinct
from trace seq. IDs wrap at 2^32, which no trace approaches, and only one
transaction is active, so a wrap is harmless. The transaction key is requester
plus ID; the directory retains the requester for its single active transaction.
Dependent messages echo the ID. Probe responses include responder ID; they are
matched to that active transaction, never to the responder's own ID counter.
Addresses are aligned byte addresses. Probe scope is LINE
or REGION; dual mode uses only LINE. Data payloads are exactly B bytes; no
partial writebacks.

| Message | Direction and content |
| --- | --- |
| GetS / GetM | Cache to directory: requester, ID, target line address |
| PutS / PutM | Cache to directory: requester, ID, victim line, last-line-in-region bit (region mode); PutM includes data |
| GrantS / GrantM | Directory to requester: ID, target line, full data |
| ReleaseAck | Directory to releaser: ID, victim line, after required memory acknowledgment |
| ProbeS / ProbeI | Directory to holder: ID, scope and base; downgrade or invalidate |
| ProbeData | Holder to directory: ID, responder, dirty line address, full data |
| ProbeDone | Holder to directory: ID, responder, scope/base, after processing all matching lines |
| Commit / CommitAck | Requester/directory: ID and target line, finishing a granted demand |
| MemRead / MemWrite | Directory to memory: ID and line address; writes include data |
| MemData / MemAck | Memory to directory: ID, line address, read data or write completion |

Process probe targets in agent-ID order and matching cache lines in address
order. A probe emits data for dirty lines, then one ProbeDone even for an empty
scope. Hold dirty data until its transfer is accepted; the directory then owns
the obligation to preserve it. Apply local downgrade/invalidation before
ProbeDone. The directory streams dirty returns to memory, waiting for MemAck
before accepting another data payload. Require ProbeDone and every corresponding
MemAck before granting conflicting permissions. Only one memory operation may
be outstanding. A region-sized data buffer and retry/NACK mechanism are not
required; a busy request waits via ready/valid.

The requester installs the grant and performs the original access, then sends
Commit. On Commit acceptance the directory publishes the new stable state and
sends CommitAck. It holds the proposed state in its active transaction until
then and accepts no new request. The agent reports completion after CommitAck.
Hits complete locally; releases complete at ReleaseAck without Commit messages.

## Demand transitions

Apply this table to the tracked unit, a line or a region. In dual mode it
applies to line entries; region entries follow
[Dual-grain mode](#dual-grain-mode). Dirty transfers pass through memory; no
direct cache-to-cache forwarding is used in version 1.

| Before | Request | Action before grant | State after commit |
| --- | --- | --- | --- |
| U / absent | GetS from a, `read_grant: shared` | Read target from memory; GrantS | S, {a} |
| U / absent | GetS from a, `read_grant: exclusive` | Read target from memory; GrantM | M, {a} |
| U / absent | GetM from a | Read target from memory; GrantM | M, {a} |
| S, Q | GetS from a | Read target from memory; GrantS | S, Q union {a} |
| S, Q | GetM from a | ProbeI Q except a; read target; GrantM | M, {a} |
| M, a | GetS/GetM from a | Read missing target from memory; GrantM | M, {a} |
| M, b != a | GetS from a | ProbeS b; finish writebacks; read target; GrantS | S, {a,b} |
| M, b != a | GetM from a | ProbeI b; finish writebacks; read target; GrantM | M, {a} |

An M owner requests its own unit only when the target line is absent; present
M lines hit locally. Its prior dirty eviction must have completed before a new
request. Coarse probes affect every cached line in the region. ProbeS writes
all dirty matching lines and makes them S. ProbeI writes dirty matching lines
and invalidates all matching copies. When upgrading a region-mode S unit (a GetM from
an agent in its mask, whether the target line is S or absent), the
requester also promotes its other resident S lines in that region to M, clean,
at grant installation. Region permission does not fetch the whole
region; every subsequent missing line still requires a directory request.
With `read_grant: exclusive`, a reader that finds no registered agent gets a
writable copy, installed M and clean; a later store sets dirty with no request.
This is MESI's E state ([0006](decisions/0006-exclusive-read-grant.md)): M is
a permission and the dirty bit is separate, so clean M is E. The cost is a
probe when the other agent first reads the line.
In region mode a valid entry always has a nonempty mask, so "U / absent"
means absent.

This version does not bypass directory requests using a private region-permission
table. Coarse tracking changes metadata capacity and interference; a reduction
in logical demand lookups is not guaranteed and must be measured.

## Capacity and replacement

Line mode uses L slots; region mode uses E slots; dual uses both, region slots
for owned regions and line slots for lines split from them. Software uses
neither table.

Each directory table follows the cache allocation policy with its own pointer.
Permission or presence changes and freeing an entry do not move the pointer.
Before reusing a directory slot, ProbeI every registered holder and finish all
dirty writebacks and probe completions. Valid U entries require no probes. A
dual region entry's victim probes are one LINE-scope ProbeI to the owner per
present line, in address order; line entries of that region are unaffected.
This is inclusive replacement: no cached permission survives removal of its
tracking.

## Dual-grain mode

A region entry tracks lines private to one agent, its owner; a line another
agent uses gets its own line entry. A region entry holds a valid bit, the region
tag, the owner, and a presence bit per line. A set bit means the owner holds
that line in M and no line entry tracks it. Present lines always have M
permission, like MESI's exclusive state for private data, so a region entry has
no S state, no upgrades, and no promotion. Line entries are as in line mode.

Each line is tracked by at most one of a line entry or a set presence bit. A
region entry and line entries for other lines of the same region may coexist.
Registration is exact in both tables: every cached copy is registered, and
every registered agent holds the line.

A demand from agent a looks up both tables (in the same cycle in RTL); a line
entry for the target takes precedence:

| Found | Action before grant | After commit |
| --- | --- | --- |
| Line entry | The line-mode transition in [Demand transitions](#demand-transitions) | As that table says |
| Region entry owned by a | Read target from memory; GrantM | Target's presence bit set |
| Region entry owned by b != a | Split (below) | — |
| Neither | Allocate a region slot; read target from memory; GrantM | Owner a, only the target present |

A split happens on a GetS or GetM from a non-owner for a line no line entry
tracks, for reads and writes alike. Hits and releases never split.

1. Allocate a line entry for the target with ordinary line-table replacement.
   A victim's probes and writebacks have cause `split_replacement`.
2. If the owner's presence bit for the target is set, clear it and start the
   line entry as M, {owner}. Otherwise start it in U.
3. Apply the line-mode transition for the request. The owner's other lines are
   untouched.
4. If no presence bit remains, free the region entry.

As with any demand, the new entry, the cleared bit, and a freed region entry are
published at Commit.

A release of a line that a line entry tracks follows the line rule. Otherwise
the release must come from the owner for a present line: clear its presence bit
after writing any PutM data, and free the region entry when no bit remains. A
release that matches neither is an error.

There is no merging. A line entry is freed when its mask empties, and the
owner's next miss on that line sets its presence bit again.

## Software baseline and explicit handoff

Software caches use valid/dirty lines, the same geometry, write policy, and
replacement. Misses read memory, dirty evictions write memory. There are no
coherence probes or directory lookups. Retained copies can be stale.

HANDOFF names a producer, consumer, and line-aligned range. Hardware modes need
only the trace ordering and perform no extra cache maintenance. Software mode:

1. Reject the handoff before mutation if the consumer has any dirty line in the
   range; conflicting writers are unsupported by this handoff contract.
2. Scan producer lines in address order. Write dirty matching lines to memory,
   waiting for acknowledgment, and mark them clean. Keep producer copies valid.
3. Invalidate every valid matching consumer line, in address order.
4. Complete only after all writes and invalidations finish.

A comparison workload must hand off newly written data before another agent
uses it, including a return handoff before a former producer reads an updated
value. Trace order alone does not make software caches coherent. Missing
maintenance is a negative test, not a valid comparison. All actual reads are
checked against prior completed writes by the architectural scoreboard.

## Reset, errors, and verification

Reset is a cold experiment reset: clear caches, directory, messages, IDs,
pointers and counters; initialize memory to zero. Use it only before a trace
or after explicitly aborting a run. Mid-run reset does not preserve dirty data
and cannot count as successful completion. Warm reset is outside version 1.

Validate complete inputs before executing. Unsupported configuration, malformed
trace, unexpected message/ID, handoff conflict, or data mismatch terminates the
run with an error and operation/transaction context, never a successful result.

Compare model/RTL after each completed trace record, including its required
CommitAck, release acknowledgments, writebacks and maintenance. Compare read
bytes and architectural memory with dirty cache bytes overlaid; raw backing
memory can be stale. EOF does not implicitly drain caches. Any diagnostic drain
must have separate counters excluded from the workload measurement interval.

Safety checks must cover:

- Per line, M excludes any other valid copy; S data equals memory.
- All cached copies are covered by directory permissions in hardware modes.
- In line and region modes, every agent in a valid entry's mask holds at least
  one line of that tracked unit.
- In dual mode, no line is tracked by both a line entry and a presence bit,
  every valid region entry has a set presence bit, and registration is exact.
- At most one dirty holder exists; no accepted dirty payload is discarded.
- Exactly one completion per accepted request and one completion per required
  probe target precede each dependent grant.
- Ready/valid payloads remain stable while stalled.

Check stable metadata at transaction boundaries; transient assertions include
active-transaction state and pending data obligations. A byte scoreboard tracks
prior completed writes, independently of protocol metadata.

Progress tests assume pending transfers are serviced and accepted memory
operations respond within a recorded fairness bound F cycles. Set each test's
watchdog from its maximum scan, replacement, probe, and split work plus those
service bounds. Record F and the watchdog; internal cycle bounds must be derived
from the eventual RTL before claiming bounded progress.

Directed cases include private hits/misses, sharing, dirty transfers, clean/dirty
cache and directory eviction, same-region/different-line accesses, boundaries,
splits of present and absent lines, line-entry precedence, split-driven
replacement, region replacement with surviving line entries, stalls, cold
reset/abort, and valid/invalid software handoffs. Start with the [worked test trace](../workloads/tests/README.md).

## Planned evolution

Not v1 scope; recorded so that v1 implementations do not close these off. See
[0002](decisions/0002-line-mode-acceptance.md) for the approach and order.

1. Cache-to-cache forwarding of dirty data, as a configuration option alongside
   memory-mediated transfer.
2. Transient states and concurrent requests, line mode first, using a blocking
   directory with per-line busy state and a new trace version with explicit
   dependencies. Splits stay directory-frozen under concurrency.
3. Optionally, permission-only upgrade grants.

Until then, v1 RTL asserts that no probe's scope covers the line of the cache's
own outstanding request; that assertion marks where transient states will go.
