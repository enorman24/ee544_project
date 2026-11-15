# Coherence protocol v1 specification

Status: **accepted**. Line, region, and dual modes are implemented in the C++
model and RTL. Software mode ([Software baseline](#software-baseline-and-explicit-handoff))
is implemented in the model only. See
[0002](decisions/0002-line-mode-acceptance.md),
[0004](decisions/0004-region-mode-acceptance.md), and
[0005](decisions/0005-dual-mode-acceptance.md), and the exclusive read grant
in [0006](decisions/0006-exclusive-read-grant.md) for the acceptances and
[0001](decisions/0001-initial-protocol.md) for the original design rationale.
[0007](decisions/0007-realism-pass.md) accepts agents with CPU and accelerator
roles, set-associative caches and tables, `tree_plru` replacement, and
software mode, all implemented in the model. It also accepts three protocol
options: [direct forwarding](#direct-forwarding),
[upgrades without data](#upgrades-without-data), and
[silent clean evictions](#silent-clean-evictions), which the model runs in
every hardware mode. The RTL runs only the [RTL subset](configuration.md#rtl-subset).
These are project choices, not a reproduction of a paper's protocol; dual mode
adapts the split of Zebchuk, Falsafi, and Moshovos's dual-grain directory
(MICRO 2013).
The RTL is checked against the model after every trace record
(`make sim TEST=line_trace`).

v1 runs one trace operation at a time, a project simplification; concurrent
operations are planned later (see [Planned evolution](#planned-evolution)).
Three configuration options set how much each transaction moves. The settings
that reproduce the original protocol are:

- `dirty_transfer: memory`: dirty data goes through memory before another
  cache receives it;
- `upgrade_grant: data`: every grant includes a full line, even when the
  requester already has a read-only copy;
- `clean_eviction: notify`: every eviction is reported to the directory.

The other settings are `forward`, `permission`, and `silent`.

## Scope and ordering

A trace-driven agents (`agent_count`, 2 through 16) have private write-back,
write-allocate caches. Agents 0 through `cpu_agents` - 1 are CPUs and the rest
accelerators. A role sets only the agent's cache size (`cpu_cache_lines` or
`accel_cache_lines`) and its label; the protocol treats every agent alike, and
workload generators decide what each agent does. One central directory and
backing memory serve line, region, and dual modes. Software mode bypasses the
directory. Private caches always hold individual lines. No atomics,
speculation, or real cores are needed.

One trace operation is active globally, including hits and maintenance. Complete
all internal transactions before issuing the next record. A cache releases its
victim before requesting new data. The directory accepts one request at a time;
other caches must continue servicing probes. Response handling remains enabled
while demand acceptance is blocked. This version measures serialized operation
latency and functional behavior, not concurrent CPU/accelerator throughput.

Let A be agents, B bytes per line, R lines per aligned region, L line-directory
slots, and E region-directory slots. See [configuration](configuration.md) for
each field's allowed values and [configs/default.yml](../configs/default.yml)
for an example. Memory starts at zero. Use the [trace order](trace-format.md),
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
state and mask; with `clean_eviction: notify`, registration in dual mode is
exact. See [Dual-grain mode](#dual-grain-mode). Software caches have no
permission states; see [Software baseline](#software-baseline-and-explicit-handoff).

## Cache behavior

| Operation | Local state | Action |
| --- | --- | --- |
| Read | S or M | Return local bytes, no directory request |
| Read | I | Obtain slot, GetS, install grant |
| Write | M | Update requested bytes, set dirty |
| Write | S | GetM (`upgrade_grant: data`) or Upgrade (`permission`), then update bytes after grant |
| Write | I | Obtain slot, GetM, install grant, update bytes |

Partial writes preserve other bytes. Every grant contains a full line except
the GrantM that answers an Upgrade (see
[Upgrades without data](#upgrades-without-data)). With `dirty_transfer:
forward`, a holder's FwdData can take the grant's place (see
[Direct forwarding](#direct-forwarding)). No silent S-to-M promotion is allowed; the one exception is
upgrade promotion when a region-mode GrantM is installed (see
[Demand transitions](#demand-transitions)). An upgrade preserves
its S data until the grant. A clean victim is an S line or an M line that is
not dirty.

A cache of N lines has `cache_ways` ways in each of N / `cache_ways` sets. A
line goes in set (line address / B) mod sets; one set is fully associative.
Allocation takes a way in that set by the configured `replacement` (see
[Capacity and replacement](#capacity-and-replacement)). With `round_robin`
each set has a next-way pointer: scan the set's ways cyclically from it for an
invalid way; if all are valid, choose the pointed-to way. Advance past the
chosen way on new allocation, never on a hit, upgrade, or probe. Before
replacement, send PutM with full data if the victim is dirty. For a clean
victim, send PutS with `clean_eviction: notify`, or nothing with `silent` (see
[Silent clean evictions](#silent-clean-evictions)). Keep a released victim
until ReleaseAck. Line releases remove the agent from the mask and free an
entry when its mask becomes empty. A region-mode release carries a "last line
in region" bit, set when the releasing cache holds no valid line of that region
other than the victim. On a set bit the directory removes the agent from the
mask and frees the entry when its mask becomes empty; on a clear bit the entry
is unchanged. Line mode is the R = 1 case, where the bit is always set. Dual
mode ignores the bit and uses presence bits instead (see
[Dual-grain mode](#dual-grain-mode)). An empty cache still acknowledges probes.

### Silent clean evictions

With `clean_eviction: silent`, in every hardware mode, replacing a clean
victim sends nothing and waits for nothing: the slot is reused at once. A dirty
victim still sends PutM and waits for ReleaseAck. A region-mode PutM's
last-line bit is still computed from the lines the cache holds at that moment.

The directory never learns of a silent eviction, so registration is
*covering*, not exact: every cached copy is registered, but a registered agent
may hold nothing. This applies to line and region masks, to M owners, and to
dual presence bits. A stale registration stays until its entry is replaced or
a later demand changes it:

- A demand that probes a stale holder gets only ProbeDone from it, which is
  already legal for an empty probe. For example, with a at S, {a} after a
  silently dropped the line, b's GetM sends ProbeI to a. a answers ProbeDone,
  the directory reads memory, and the entry becomes M, {b}.
- An M owner that silently dropped a clean line requests it again through the
  row M, a in [Demand transitions](#demand-transitions): memory supplies the
  line.
- In dual mode, the owner's later miss on a line whose presence bit is stale
  sets a bit that is already set. A split of such a line starts its line entry
  as M, {owner}, because that is the directory's state; the line transition
  probes the owner, which answers only ProbeDone. The split counters follow
  directory state too, so `split_owner_transfers` counts this split. Region
  replacement sends one ProbeI per set presence bit, stale or not.
- A PutM always finds its registration, because a dirty line is M and M copies
  are registered.

This is common in real directories, many of which drop clean lines silently.
The cost is probes to agents that hold nothing, plus entries that live longer
than their copies. Notifying evictions costs a PutS and a ReleaseAck for every
clean victim.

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
| Upgrade | Cache to directory: requester, ID, target line address, for a line the requester holds in S (`upgrade_grant: permission` only) |
| PutS / PutM | Cache to directory: requester, ID, victim line, last-line-in-region bit (region mode); PutM includes data |
| GrantS / GrantM | Directory to requester: ID, target line, full data; the GrantM that answers an Upgrade has no data |
| ReleaseAck | Directory to releaser: ID, victim line, after required memory acknowledgment |
| ProbeS / ProbeI | Directory to holder: ID, scope and base; downgrade or invalidate; a demand probe's address is its target line, and it names the requester ([Direct forwarding](#direct-forwarding)) |
| ProbeData | Holder to directory: ID, responder, dirty line address, full data |
| ProbeDone | Holder to directory: ID, responder, scope/base, forwarded bit, after processing all matching lines |
| FwdData | Holder to requester: ID, target line, full data, dirty flag (`dirty_transfer: forward` only) |
| Commit / CommitAck | Requester/directory: ID and target line, finishing a granted demand |
| MemRead / MemWrite | Directory to memory: ID and line address; writes include data |
| MemData / MemAck | Memory to directory: ID, line address, read data or write completion |

Process probe targets in agent-ID order and matching cache lines in address
order. A probe emits data for dirty lines, then one ProbeDone even for an empty
scope. With `dirty_transfer: forward`, a demand probe's dirty target line goes
to the requester in FwdData instead (see [Direct forwarding](#direct-forwarding)).
ProbeDone's forwarded bit is set only then. Hold dirty data until its transfer is accepted; the directory then owns
the obligation to preserve it. Apply local downgrade/invalidation before
ProbeDone. The directory streams dirty returns to memory, waiting for MemAck
before accepting another data payload. Require ProbeDone and every corresponding
MemAck before granting conflicting permissions. Only one memory operation may
be outstanding. A region-sized data buffer and retry/NACK mechanism are not
required; a busy request waits via ready/valid.

The requester installs the grant and performs the original access, then sends
Commit. A requester waiting for a grant accepts either the directory's grant or
a holder's FwdData; exactly one arrives. The directory accepts Commit only
after every ProbeDone and MemAck of the transaction. On Commit acceptance the directory publishes the new stable state and
sends CommitAck. It holds the proposed state in its active transaction until
then and accepts no new request. The agent reports completion after CommitAck.
Hits complete locally; releases complete at ReleaseAck without Commit messages.

## Demand transitions

Apply this table to the tracked unit, a line or a region. In dual mode it
applies to line entries; region entries follow
[Dual-grain mode](#dual-grain-mode). With `dirty_transfer: memory`, dirty
transfers pass through memory. The forward rows apply with `forward` when the
holder's target line is dirty; otherwise the memory rows apply.

| Before | Request | Action before grant | State after commit |
| --- | --- | --- | --- |
| U / absent | GetS from a, `read_grant: shared` | Read target from memory; GrantS | S, {a} |
| U / absent | GetS from a, `read_grant: exclusive` | Read target from memory; GrantM | M, {a} |
| U / absent | GetM from a | Read target from memory; GrantM | M, {a} |
| S, Q | GetS from a | Read target from memory; GrantS | S, Q union {a} |
| S, Q | GetM from a | ProbeI Q except a; read target; GrantM | M, {a} |
| S, Q, a in Q | Upgrade from a | ProbeI Q except a; GrantM without data | M, {a} |
| M, a | GetS/GetM from a | Read missing target from memory; GrantM | M, {a} |
| M, b != a | GetS from a | ProbeS b; finish writebacks; read target; GrantS | S, {a,b} |
| M, b != a | GetM from a | ProbeI b; finish writebacks; read target; GrantM | M, {a} |
| M, b != a, forward | GetS from a | ProbeS b; b sends FwdData (clean) to a, and the target as ProbeData; finish writebacks | S, {a,b} |
| M, b != a, forward | GetM from a | ProbeI b; b sends FwdData (dirty) to a; finish writebacks of other lines | M, {a} |

An M owner requests its own unit only when the target line is absent; present
M lines hit locally. Its prior dirty eviction must have completed before a new
request. Coarse probes affect every cached line in the region. ProbeS writes
all dirty matching lines and makes them S. ProbeI writes dirty matching lines
and invalidates all matching copies. When upgrading a region-mode S unit (a GetM or Upgrade from
an agent in its mask, whether the target line is S or absent), the
requester also promotes its other resident S lines in that region to M, clean,
at grant installation. Region permission does not fetch the whole
region; every subsequent missing line still requires a directory request.
With `read_grant: exclusive`, a reader that finds no registered agent gets a
writable copy, installed M and clean; a later store sets dirty with no request.
This is MESI's E state ([0006](decisions/0006-exclusive-read-grant.md)): M is
a permission and the dirty bit is separate, so clean M is E. The cost is a
probe when another agent first reads the line.
In region mode a valid entry always has a nonempty mask, so "U / absent"
means absent.

This version does not bypass directory requests using a private region-permission
table. Coarse tracking changes metadata capacity and interference; a reduction
in logical demand lookups is not guaranteed and must be measured.

### Direct forwarding

With `dirty_transfer: forward`, a demand whose probe finds the target line
dirty at the holder gets that line straight from the holder. This takes three
hops (requester, directory, holder, requester) instead of a trip through
memory, as in CHI's direct cache transfer and the Primer's directory protocol.

A probe sent for a demand names the requester, and its address field carries
the target line; the holder derives the probe's base (the region, in region
mode) by alignment, so no bits are added. A replacement probe's address is its
unit base. The holder processes its matching lines in address order, as for any
probe:

- A dirty line other than the target goes to the directory as ProbeData and on
  to memory, as with `dirty_transfer: memory`. This happens only in a
  region-mode probe's scope.
- A dirty target line goes to the requester as FwdData: ID, target line, full
  data, and a dirty flag. The requester installs it as its grant: dirty M for
  a GetM (the flag is set), clean S for a GetS (the flag is clear).
- For a GetS the holder then also sends the target as ProbeData, which the
  directory writes to memory, because S is clean and there is no O (owned)
  state to keep the dirty copy at the holder. The holder keeps the line as S.
- For a GetM the holder invalidates the target; memory is not written.

ProbeDone's forwarded bit tells the directory that the holder forwarded. If it
did not, the directory reads memory and grants as with `memory`. Either way the
directory accepts the requester's Commit only after ProbeDone and every MemAck,
so the state is published exactly as before.

A GetM saves the MemWrite and the MemRead; a GetS saves the MemRead. A clean
or absent target is read from memory as with `memory`, and a clean M holder (an
exclusive read grant, or a dual owner's present line it has not written) never
forwards, since memory is current. Forwarding happens only in the M, b rows
and in a dual split whose owner holds the target dirty; S holders are always
clean. Replacement probes (directory, region, and split victims) never
forward, because their scope never covers the demand's target line.

A GetM example in line mode, with b holding the line dirty: a sends GetM; the
directory sends ProbeI to b naming a; b sends FwdData (dirty) to a, invalidates
its copy, and sends ProbeDone with the forwarded bit; a installs M dirty and
writes; a sends Commit; the directory publishes M, {a} and sends CommitAck.
The memory protocol would have added a ProbeData, a MemWrite and MemAck, and a
MemRead and MemData.

### Upgrades without data

With `upgrade_grant: permission`, a write to a line the requester holds in S
sends Upgrade instead of GetM. The directory counts it as a demand lookup and
applies the GetM transition, which for an S entry with the requester in its
mask is ProbeI to the other sharers. It reads no memory and returns GrantM
without data. The requester changes its line to M, keeps its bytes, and
performs the write. A write miss still sends GetM. Region mode's sibling
promotion applies as for a GetM ([Demand transitions](#demand-transitions)).
Dual region entries hold only M lines, so an Upgrade always finds a dual line
entry.

Upgrade plays the part of CHI's CleanUnique. The requester's S copy equals
memory, because S is clean. Nothing can invalidate that copy while the Upgrade
waits, because only one operation is active. In a concurrent system another
writer's ProbeI could arrive first. The directory would then have to notice
that the requester is no longer a sharer and send data, as for a GetM. This
protocol does not need that.

## Capacity and replacement

Line mode uses L slots; region mode uses E slots; dual uses both, region slots
for owned regions and line slots for lines split from them. Software uses
neither table.

Each table has entries / ways sets, from `directory_line_ways` and
`directory_region_ways`. A unit goes in set (unit number) mod sets: the line
number in the line table, the region number in the region table. A dual split
allocates in the target line's line-table set. Each table follows the cache
allocation policy with its own replacement state per set. Permission or
presence changes and freeing an entry do not move a `round_robin` pointer.
In every cache and table, slot s × W + w is way w of set s. The RTL computes
the same modulus with a constant divisor; RTL tests use power-of-two sets.

`replacement` applies to every cache and table. `round_robin` is the rule in
[Cache behavior](#cache-behavior). `tree_plru` keeps a binary tree of W - 1
node bits per set of W ways (W a power of two):

- Fill the first invalid way in way order; otherwise follow the tree bits to
  the victim.
- A node bit of 0 points to the victim in the lower-numbered half. Touching way
  w sets each node on its path to point away from w.
- Nodes are numbered as a binary heap: node 0 is the root, node n's children
  are 2n + 1 (the lower-numbered half of its ways) and 2n + 2, and way w is
  leaf W - 1 + w. Reset clears every bit. For W = 4, node 0 chooses between
  ways 0-1 and 2-3, node 1 between ways 0 and 1, node 2 between ways 2 and 3;
  touching way 1 sets node 0 to 1 and node 1 to 0.
- A cache touches a way on a hit and on a grant install. A directory table
  touches an entry on a demand lookup that finds or allocates it. Releases,
  probes, and changes to permission or presence touch nothing.
- A dual demand looks up both tables, so it touches the entry it finds in
  each: a region entry is touched even when a line entry for the target takes
  precedence, and a split touches the owner's region entry as well as the
  line entry it allocates.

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
With `clean_eviction: notify`, registration is exact in both tables: every
cached copy is registered, and every registered agent holds the line. With
`silent` it is covering: a line entry's mask or a set presence bit may name an
agent that dropped the line (see [Silent clean evictions](#silent-clean-evictions)).
A valid region entry still always has a set presence bit.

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

Software mode has no directory and no hardware coherence: software flushes and
invalidates caches at explicit handoffs, as on accelerators without coherent
caches. It is the baseline the three hardware modes are compared against, and
it runs in the model only.

Software caches use valid/dirty lines, the same geometry (sets and ways), write
policy, and replacement, with the same touch rules: a hit and a fill touch the
way. A read or write hits any valid line; a write sets dirty. A miss obtains a
slot, reads the line from memory (MemRead, MemData), installs it clean, and
performs the access. A dirty victim is written to memory first (MemWrite, then
MemAck); a clean victim is dropped. There are no coherence probes, directory
lookups, grants, or Commit messages. Retained copies can be stale. The directory
fields, `read_grant`, `dirty_transfer`, `upgrade_grant`, and `clean_eviction`
are inactive.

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
checked against prior completed writes by the architectural scoreboard, so a
missing handoff shows up as a stale read. For example, if agent 0 writes a
line, hands it to agent 1, and agent 1 overwrites it, agent 0 still holds the
old bytes as a valid clean line. Without the return handoff from agent 1 to
agent 0, agent 0's next read of that line hits its stale copy and the run
fails. The generators' two handoff rules
([trace generators](../workloads/generators/README.md)) are exactly what
software mode needs.

The flushes and invalidations are counted as in
[metrics](metrics.md#latency-and-software-maintenance).

## Reset, errors, and verification

Reset is a cold experiment reset: clear caches, directory, messages, IDs,
replacement state and counters; initialize memory to zero. Use it only before a trace
or after explicitly aborting a run. Mid-run reset does not preserve dirty data
and cannot count as successful completion. Warm reset is outside version 1.

Validate complete inputs before executing. Unsupported configuration, malformed
trace, unexpected message/ID, handoff conflict, or data mismatch terminates the
run with an error and operation/transaction context, never a successful result.
A rejected handoff is an input error raised before the handoff changes any
state.

Compare model/RTL after each completed trace record, including its required
CommitAck, release acknowledgments, writebacks and maintenance. Compare read
bytes and architectural memory with dirty cache bytes overlaid; raw backing
memory can be stale. EOF does not implicitly drain caches. Any diagnostic drain
must have separate counters excluded from the workload measurement interval.

Safety checks must cover:

- Per line, in hardware modes, M excludes any other valid copy; S data equals
  memory.
- All cached copies are covered by directory permissions in hardware modes.
- With `clean_eviction: notify`, in line and region modes, every agent in a
  valid entry's mask holds at least one line of that tracked unit.
- In dual mode, no line is tracked by both a line entry and a presence bit and
  every valid region entry has a set presence bit. With `notify`, registration
  is also exact: every registered agent holds the line.
- At most one dirty holder exists, in every mode; no accepted dirty payload is
  discarded. In software mode two dirty copies of a line mean a missing
  handoff.
- Software mode has no directory, and a retained clean copy may legally differ
  from memory. Its checks are the cache structure (sets, tags, payload sizes,
  replacement state) and the one dirty holder; the byte scoreboard checks
  every read.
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
reset/abort, and valid/invalid software handoffs. Each protocol option adds its
own: forwarded GetM and GetS, a clean M holder that does not forward, an
Upgrade granted without data, and a silent eviction followed by a probe that
finds nothing. Start with the [worked test trace](../workloads/tests/README.md).

## Planned evolution

Not v1 scope; recorded so that v1 implementations do not close these off. See
[0002](decisions/0002-line-mode-acceptance.md) for the approach and order.

Two items of the original list are now accepted as options of the serialized
protocol ([0007](decisions/0007-realism-pass.md)): cache-to-cache forwarding of
dirty data as [`dirty_transfer: forward`](#direct-forwarding), and
permission-only upgrade grants as
[`upgrade_grant: permission`](#upgrades-without-data). One item remains
planned: transient states and concurrent requests, line mode first. This
would use a blocking directory with per-line busy state and a new trace
version with explicit dependencies. Splits stay directory-frozen under
concurrency.

Until then, v1 RTL asserts that no probe's scope covers the line of the cache's
own outstanding request; that assertion marks where transient states will go.
