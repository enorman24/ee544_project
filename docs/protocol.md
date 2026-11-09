# Coherence protocol v1 specification

Status: **line mode and region-only mode accepted and implemented in the C++
model and RTL**. Dual and software rules remain proposed.
Accepted: every rule that applies to line- or region-granularity tracking
in Scope and ordering, States and data authority, Cache behavior, Logical
interfaces and backpressure, Demand transitions, Capacity and replacement, and
Reset, errors, and verification. Still proposed: sentences specific to dual
mode (COARSE/SPLIT records and markers), Dual-grain split, and Software
baseline and explicit handoff (HANDOFF is a no-op in hardware modes, which is
accepted). See [0002](decisions/0002-line-mode-acceptance.md) and
[0004](decisions/0004-region-mode-acceptance.md) for the acceptances and
[0001](decisions/0001-initial-protocol.md) for the design rationale.
These are project choices, not a reproduction of a paper's protocol.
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
hold every line. A coarse entry has no per-line resident/dirty bitmap. Memory
holds the newest bytes unless a cache holds a dirty line; at most one dirty
holder exists. An M owner with no copy of a particular line leaves memory as
that line's authority. Never read old memory before completing owner probes.

Dual regions have COARSE records with region permissions or SPLIT markers whose
permissions reside in line entries. SPLIT markers have no active MSI state/mask.
No active coarse and line permissions may overlap for the same region.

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
upgrade promotion when a coarse GrantM is installed (see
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
coarse releases are still proposed: they retain conservative region
permissions after writing any dirty data. An empty cache still acknowledges probes.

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
or REGION. Data payloads are exactly B bytes; no partial writebacks.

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

Apply this table to the tracked unit, a line or a region. Dirty transfers pass
through memory; no direct cache-to-cache forwarding is used in version 1.

| Before | Request | Action before grant | State after commit |
| --- | --- | --- | --- |
| U / absent | GetS from a | Read target from memory; GrantS | S, {a} |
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
and invalidates all matching copies. When upgrading a coarse S unit (a GetM from
an agent in its mask, whether the target line is S or absent), the
requester also promotes its other resident S lines in that region to M, clean,
at grant installation. Region permission does not fetch the whole
region; every subsequent missing line still requires a directory request.
In region mode a valid entry always has a nonempty mask, so "U / absent"
means absent.

This version does not bypass directory requests using a private region-permission
table. Coarse tracking changes metadata capacity and interference; a reduction
in logical demand lookups is not guaranteed and must be measured.

## Capacity and replacement

Line mode uses L slots; region mode uses E slots; dual uses both. Dual retains
one region slot per tracked region, including every SPLIT marker. Line slots
are used only for split regions. Software uses neither table.

Each directory table follows the cache allocation policy with its own pointer.
Permission changes, freeing an entry, and changing COARSE to SPLIT do not move
the pointer. Before
reusing a directory slot, ProbeI every registered holder and finish all dirty
writebacks and probe completions. Valid U entries require no probes. This is
inclusive replacement: no cached permission survives removal of its tracking.

Evicting a split line leaves its marker. A later miss allocates a line entry,
never a new coarse entry under that marker. Evicting a SPLIT marker first evicts
all surviving child lines in address order. Even an empty marker persists until
selected for replacement. A region can start a new coarse lifetime after its
entire marker is evicted; this is not merging live line entries.

## Dual-grain split

A new region starts COARSE. A GetS or GetM triggers a split when its region mask
contains any agent other than the requester. Both reads and writes qualify,
including an existing sharer's request when another sharer is registered.
Local hits and releases do not trigger splits. Conservative masks may trigger
a split even if the other agent holds no data; do not label that active sharing.

1. Freeze the parent and snapshot its state/mask. Global serialization prevents
   demands from observing the transition.
2. If L < R, count a capacity fallback and execute this demand at coarse
   granularity, retaining COARSE. Later qualifying demands attempt again.
3. Otherwise reserve R slots, evicting other line entries as necessary and
   completing their probes/writebacks. Exclude reserved slots from subsequent
   victim selection. The parent stays COARSE while slots are reserved.
4. Initialize all R child entries with the inherited state/mask, even for absent
   cache lines. These are conservative registrations, requiring no data movement.
5. Atomically publish the children and change the parent to SPLIT with no coarse
   permissions. Process the triggering request using its target line entry.

No merging is supported. Successful expansion initially allocates all R lines;
subsequent evictions can make the children sparse. Dirty cache data remains
where it is until the ordinary line transition requires it. An inherited owner
without data returns an empty ProbeDone, so memory supplies the target.

Count the retained marker, temporary state/mask snapshot, and reservation bitmap
in storage. Reservations consume real capacity. Split-driven victim traffic is
measured separately from the triggering access's coherence conflict.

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
- At most one dirty holder exists; no accepted dirty payload is discarded.
- Exactly one completion per accepted request and one completion per required
  probe target precede each dependent grant.
- Partially expanded regions expose no conflicting permissions; live plus
  reserved slots never exceed capacity.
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
split inheritance and dirty data, L < R fallback, split-driven replacement,
marker eviction/reaccess, stalls, cold reset/abort, and valid/invalid software
handoffs. Start with the [worked test trace](../workloads/tests/README.md).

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
