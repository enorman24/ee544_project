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
(`make sim TEST=line_trace`). The dual-mode [owner bypass](#owner-bypass) is
accepted in [0008](decisions/0008-owner-bypass.md) and implemented in the model only.
Region mode's [sectored entries](#sectored-region-entries) are accepted in
[0010](decisions/0010-sectored-region.md) and implemented in the model only.
Dual mode's [lazy merge and shared pool](#dual-variant-lazy-merge-and-shared-pool)
are accepted in [0009](decisions/0009-mgd-dual-variant.md) and implemented in the model only.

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

Trace-driven agents (`agent_count`, 2 through 16) have private write-back,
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
hold every line. A region-mode entry has no per-line resident/dirty bitmap
(a [sectored](#sectored-region-entries) one tracks each line instead). Memory
holds the newest bytes unless a cache holds a dirty line; at most one dirty
holder exists. An M owner with no copy of a particular line leaves memory as
that line's authority. Never read old memory before completing owner probes.

A dual region entry has one owner and a presence bit per line instead of a
state and mask; with `clean_eviction: notify` and no owner bypass,
registration in dual mode is exact. See [Dual-grain mode](#dual-grain-mode). Software caches have no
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
[Dual-grain mode](#dual-grain-mode)), except that the owner bypass uses it to
free a granted or revoked entry ([releases](#releases-and-lingering-entries)).
A [sectored](#sectored-region-entries) region entry ignores it too. An empty cache still acknowledges probes.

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
  directory state too, so `split_owner_transfers` counts this split. Without
  the bypass, region replacement sends one ProbeI per set presence bit, stale
  or not; with it, a granted or revoked victim gets one masked sweep instead
  ([sweep](#region-replacement-sweep)).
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
or REGION; dual mode uses only LINE, except the owner bypass's
[sweep](#region-replacement-sweep). Data payloads are exactly B bytes; no
partial writebacks.

| Message | Direction and content |
| --- | --- |
| GetS / GetM | Cache to directory: requester, ID, target line address |
| Upgrade | Cache to directory: requester, ID, target line address, for a line the requester holds in S (`upgrade_grant: permission` only) |
| PutS / PutM | Cache to directory: requester, ID, victim line, last-line-in-region bit (region mode, and dual mode with the [owner bypass](#owner-bypass)); PutM includes data |
| GrantS / GrantM | Directory to requester: ID, target line, full data; the GrantM that answers an Upgrade has no data; with the owner bypass, a dual GrantM carries a [grant bit](#grant) |
| ReleaseAck | Directory to releaser: ID, victim line, after required memory acknowledgment |
| ProbeS / ProbeI | Directory to holder: ID, scope and base; downgrade or invalidate; a demand probe's address is its target line, and it names the requester ([Direct forwarding](#direct-forwarding)); with the owner bypass, a split's probe to the owner carries a [revoke bit](#split-revocation), and a [sweep](#region-replacement-sweep) ProbeI carries an R-bit exclusion mask |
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
[Dual-grain mode](#dual-grain-mode). A [sectored](#sectored-region-entries)
region entry applies it to the target line alone. With `dirty_transfer: memory`, dirty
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

Line and region modes never bypass directory requests using a private
region-permission table; dual mode does only with the [owner bypass](#owner-bypass).
Coarse tracking changes metadata capacity and interference; a reduction
in logical demand lookups is not guaranteed and must be measured.

### Direct forwarding

With `dirty_transfer: forward`, a demand whose probe finds the target line
dirty at the holder gets that line straight from the holder. This takes three
hops (requester, directory, holder, requester) instead of a trip through
memory, as in CHI's direct cache transfer and the Primer's directory protocol.

A probe sent for a demand names the requester, and its address field carries
the target line; the holder derives the probe's base (the region, for a coarse
region-mode entry) by alignment, so no bits are added. A replacement probe's address is its
unit base. The holder processes its matching lines in address order, as for any
probe:

- A dirty line other than the target goes to the directory as ProbeData and on
  to memory, as with `dirty_transfer: memory`. This happens only in a
  coarse region-mode probe's scope; a [sectored](#sectored-region-entries)
  demand probe has LINE scope.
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
entry, except after a [lazy merge](#lazy-merge).

Upgrade plays the part of CHI's CleanUnique. The requester's S copy equals
memory, because S is clean. Nothing can invalidate that copy while the Upgrade
waits, because only one operation is active. In a concurrent system another
writer's ProbeI could arrive first. The directory would then have to notice
that the requester is no longer a sharer and send data, as for a GetM. This
protocol does not need that.

## Capacity and replacement

Line mode uses L slots; region mode uses E slots; dual uses both, region slots
for owned regions and line slots for lines split from them, or one
[shared pool](#shared-pool) for both when that option is on. Software uses
neither table.

Each table has entries / ways sets, from `directory_line_ways` and
`directory_region_ways`. A unit goes in set (unit number) mod sets: the line
number in the line table, the region number in the region table. A dual split
allocates in the target line's line-table set. The [shared pool](#shared-pool)
indexes both entry types in its own sets, with one replacement state per set. Each table follows the cache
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
  line entry it allocates. In the [pool](#shared-pool), where both can share a
  set, the region entry is touched first.

Before reusing a directory slot, ProbeI every registered holder and finish all
dirty writebacks and probe completions; a dual line-entry victim that
[merges](#lazy-merge) sends nothing instead. Valid U entries require no probes. A
dual region entry's victim probes are one LINE-scope ProbeI to the owner per
present line, in address order; line entries of that region are unaffected.
With the owner bypass, a granted or revoked victim gets one masked REGION
ProbeI instead ([sweep](#region-replacement-sweep)).
This is inclusive replacement: no cached permission survives removal of its
tracking.

## Dual-grain mode

A region entry tracks lines private to one agent, its owner; a line another
agent uses gets its own line entry. A region entry holds a valid bit, the region
tag, the owner, and a presence bit per line. A set bit means the owner holds
that line in M (in S or M with [lazy merge](#lazy-merge)) and no line entry
tracks it. Without lazy merge present lines always have M permission, like
MESI's exclusive state for private data, so a region entry has no S state, no
upgrades, and no promotion; lazy merge lets a set bit cover the owner's S copy
too, and the region entry answers its upgrade. Line entries are as in line mode.

Each line is tracked by at most one of a line entry or a set presence bit. A
region entry and line entries for other lines of the same region may coexist.
With `clean_eviction: notify` and no owner bypass, registration is exact in both tables: every
cached copy is registered, and every registered agent holds the line. With
`silent` it is covering: a line entry's mask or a set presence bit may name an
agent that dropped the line (see [Silent clean evictions](#silent-clean-evictions)).
A valid region entry in bypass state none (always, without the
[owner bypass](#owner-bypass)) still always has a set presence bit.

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

Steps 2 and 4 change for a granted or revoked entry
([split revocation](#split-revocation)). As with any demand, the new entry, the
cleared bit, and a freed region entry are published at Commit.

A release of a line that a line entry tracks follows the line rule. Otherwise
the release must come from the owner for a present line: clear its presence bit
after writing any PutM data, and free the region entry when no bit remains. A
release that matches neither is an error. A granted or revoked entry follows
[its own release rule](#releases-and-lingering-entries) instead.

There is no merging, unless [lazy merge](#lazy-merge) is on. A line entry is
freed when its mask empties, and the owner's next miss on that line sets its
presence bit again.

## Owner bypass

Status: **accepted** in [0008](decisions/0008-owner-bypass.md), dual mode,
implemented in the model only. With
[`owner_bypass_entries`](configuration.md#fields) at 0 none of it applies and
dual mode runs exactly as above.

A dual region's owner may skip the directory on its own data misses, like the
region buffer of HSC (Power et al., MICRO 2013, §4). The permission is the
dual region entry the directory already keeps. Examples use R = 4, region G =
lines G0-G3, owner a, another agent b.

### State

- **Agent:** a bypass table per agent of `owner_bypass_entries` entries in
  `owner_bypass_ways` ways; set = region number mod sets. An entry is a valid
  bit and a region tag ("the tag"). It follows `replacement` and is touched on
  an install and on each miss it serves. A capacity victim is dropped
  silently: a missing tag only sends misses down the normal path. Reset clears
  every table.
- **Directory:** each dual region entry gains a 2-bit bypass state:
  - **none:** every rule of [Dual-grain mode](#dual-grain-mode) holds
    unchanged.
  - **granted:** the owner may hold the tag and lines whose presence bits are
    clear ("unseen" lines). No line entry tracks any line of the region.
  - **revoked:** the owner holds no tag but may still hold unseen lines.

### Grant

When the "Neither" row allocates a region entry for a, the directory grants
if bypass is on and no line entry tracks any of the region's R lines (R
line-table searches, one per set, since consecutive lines map to consecutive
sets). Otherwise the entry starts in none. Line entries outlive region
entries, so the check is needed: if a split left G1 at S, {b} and G's entry
was later evicted, a grant at a's next "Neither" miss would let a bypass G1
and install M beside b's copy.

The GrantM carries a grant bit; a installs the tag, and the entry is published
as granted at Commit. An owner that dropped its tag for capacity is re-granted
at its next directory miss on its granted entry (that miss proves the tag is
gone, because a tag would have served it). None and revoked entries are never
granted.

### Bypass path

On a data miss (target I) the cache first releases any victim, then checks its
bypass table. The order matters: a victim in G whose release has the last-line
bit set frees G's entry and drops the tag (see [releases](#releases-and-lingering-entries)),
and the miss then goes to the directory. On a tag hit the cache sends MemRead
(requester and next transaction ID) straight to memory, gets MemData, installs
the line M and clean as for a region GrantM, and performs the access. The
operation completes there: no GetS or GetM, grant, Commit, or CommitAck, and
the directory records nothing.

Memory is current. A granted region has no line entries, so any other agent's
access to G is a split, which revokes first; the only agent that can hold a
line of G is a, which is missing this one. Permission misses never bypass:
dual region lines are M, so an S copy always has a line entry (or, after a
[lazy merge](#variant-and-the-owner-bypass), a set bit in an entry whose
owner holds no tag).

### Releases and lingering entries

A PutS or PutM from the owner for a line no line entry tracks, in a granted or
revoked entry, is accepted whatever its presence bit: write any PutM data,
clear the bit if set, and send ReleaseAck. Other unmatched releases stay
errors.

A granted or revoked entry is **not freed when its presence bits empty**.
Suppose a holds G0 (bit set) and G2 dirty (bypassed, bit clear), and releases
G0. If the empty vector freed the entry, b's GetM of G2 would take "Neither",
read stale memory, and get M beside a's dirty copy.

Instead, with bypass on, dual caches compute region mode's last-line bit over
the region. An owner release that the region entry handles (no line entry
tracks the victim) with the bit set frees a granted or revoked entry: the bit
proves the owner holds nothing else in G, and the owner drops its tag as it
sends the release. A release that a line entry tracks follows the line rule
only and never frees the region entry. None entries still ignore the bit.
Otherwise only region replacement frees the entry.

An entry **lingers** when the owner's last line of G leaves without a release
the region entry handles: silently, to a split's probe, or through a line
entry (a line-entry demand's ProbeI, a line-rule release, or a line-table
victim's probe). Ownership then cannot move: each line b touches is a split
with an empty probe, until replacement sweeps the entry. There is no resync
message ([0008](decisions/0008-owner-bypass.md)).

### Split revocation

A split of a granted or revoked entry (b's GetS or GetM, no line entry for the
target) changes [the split steps](#dual-grain-mode):

1. Allocate the line entry, as today.
2. Start it as M, {owner} whatever the presence bit says, and clear the bit.
   An unseen line is exactly the case where the bit is clear but the owner may
   hold the line dirty.
3. Apply the line transition. If the entry is granted, its probe to the owner
   carries a revoke bit; the owner drops the tag, processes the line, and sends
   ProbeDone. The entry is published as revoked at Commit.
4. Never free the region entry.

### Region replacement sweep

A granted or revoked victim gets one REGION-scope ProbeI to its owner,
replacing the per-present-line LINE ProbeIs of
[Capacity and replacement](#capacity-and-replacement), which none victims
keep. The probe carries an R-bit exclusion mask with a bit set for each line
of the region that a line entry tracks: zero for a granted victim, which has
no line entries, and R line-table searches for a revoked one. Its address is
the region base and its source the directory.

The owner handles it as a region-mode REGION ProbeI, skipping masked lines:
for each unmasked line it holds, in address order, it sends ProbeData if the
line is dirty and invalidates it; then it drops the tag if held and sends one
ProbeDone, even if it held nothing. Line entries of the region are untouched.
The probe is always sent, even when every line is masked.

This is inclusive. An unmasked copy can only be the owner's, covered by the
region entry alone, so it must go. A masked copy (the owner's or anyone's) is
covered by its line entry, which survives, so it must stay; a REGION probe
without the mask would invalidate it. Sweep probes never forward: the demand
that caused the replacement targets another region, as for every replacement
probe ([Direct forwarding](#direct-forwarding)).

### Interactions

| Feature | Effect |
| --- | --- |
| Silent evictions | A bypassed clean victim follows `clean_eviction`. Under `notify` its PutS is an accepted unseen release |
| Exclusive grant | b's GetS of a line of a bypassed entry that a does not hold gets S, not E, after an empty ProbeS, because the split starts the line entry M, {a}; b's later write is a `sharer_present` miss |
| Forwarding | A split may find an unseen dirty target; it is forwarded as for any split. Bypass reads and sweeps never forward |
| Upgrades, line precedence | Upgrades never bypass; a granted region has no line entries to take precedence |
| `tree_plru` | Bypassed misses do not touch the region entry, so an actively used granted region looks idle and is evicted sooner, and its sweep invalidates every unmasked line the owner holds. `round_robin` does not depend on touches |

### Invariants

These replace the dual-mode lines of [verification](#reset-errors-and-verification)
when bypass is on:

- Every cached copy is covered by a line entry, a set presence bit, or (for
  the owner only) its granted or revoked region entry with no line entry for
  that line.
- Registration is covering even under `notify`, with the stale-registration
  rules of [silent evictions](#silent-clean-evictions): a split's line entry
  may name an owner that holds nothing.
- Only a none entry must keep a set presence bit.
- A tag for G at agent a implies G's entry is valid, owned by a, and granted.
- A granted region has no line entries: only splits create one there, and
  every split revokes.

### Message sequences

**Grant, then bypass.** G has no entry and no line entries. a reads G0: GetS,
"Neither", the line-table check passes, MemRead, GrantM with the grant bit; a
installs the tag and sends Commit; the directory publishes G granted, {G0},
and sends CommitAck. a then writes G1: tag hit, MemRead, MemData, install M,
write. G1's bit stays clear.

From here a holds G0 and G1 dirty.

**b's GetS of G1** (a split of an unseen dirty line):

1. G1's entry starts as M, {a} (bit clear, but granted); ProbeS(G1, revoke)
   goes to a.
2. a drops G's tag, sends G1 as ProbeData (MemWrite, MemAck), keeps S, and
   sends ProbeDone.
3. MemRead, MemData, GrantS; b reads and sends Commit.
4. The directory publishes G1 at S, {a, b} and G revoked, and sends CommitAck.

With `forward`, a sends FwdData instead. Under the none rule the entry would
start in U, so b would read stale memory, which the scoreboard catches.

**b's GetM of G3, which a does not hold.** The split starts M, {a}; the ProbeI
gets only a ProbeDone (`empty_probe_targets` +1); MemRead, GrantM; G3 becomes
M, {b}.

**Sweep of a revoked entry.** G is revoked with G0 present and dirty, G1 at S,
{a, b}, and G2 unseen and clean at a. A "Neither" allocation picks G as
victim: the directory searches G0-G3, finds G1's line entry, and sends
ProbeI(REGION G, mask {G1}) to a. a sends G0 as ProbeData (MemWrite, MemAck),
invalidates G0 and G2, keeps G1, and sends ProbeDone. G's slot is reused; G1's
line entry is unchanged. A granted victim is the same with a zero mask and no
searches.

## Dual variant: lazy merge and shared pool

Status: **accepted** in [0009](decisions/0009-mgd-dual-variant.md), dual
mode, and implemented in the model only. Two independent options bring dual mode
closer to MGD's dual-grain directory: [`dual_merge`](configuration.md#fields)
and the pool fields `dual_pool_entries` and `dual_pool_ways`. With
`dual_merge: none` and `dual_pool_entries: 0` none of this applies and dual
mode runs exactly as above. All four combinations run, with or without the
[owner bypass](#owner-bypass). Examples use R = 4, region G = lines G0-G3,
owner a, another agent b.

### Lazy merge

With `dual_merge: lazy`, whenever replacement picks a valid line entry as its
victim, for line X of region G, the directory first checks that:

1. the victim's mask names exactly one agent, o; and
2. a published region entry for G exists and its owner is o.

If both hold it **merges**: it sets X's presence bit in G's entry and frees
the line entry. It sends no probe and no other message, and o's cache does
not change. Otherwise it sends ProbeI to every registered holder, as today.
The merge is published at Commit with the rest of the transaction. It touches
no replacement state, and the slot is then allocated as after any
replacement.

"Lazy" means the directory merges only when it must replace the entry anyway.
It never scans for entries it could merge, and it never creates a region
entry to merge into: a region entry that the same transaction is allocating
is not published, so it does not count. The check is one region lookup during
replacement. With two tables only a split replaces line entries; with the
[pool](#shared-pool) any allocation can.

A merge is correct because it moves one fact between two places. A line entry
with mask {o} says "only o may hold X"; G's entry with X's bit set says "o
owns G, and only o may hold X". The mask covered every copy, so nobody else
holds X. If o holds X dirty, a later split still finds it: the bit is set, so
the split starts the line entry as M, {o} and probes o
([split](#dual-grain-mode) step 2). X stays tracked by exactly one of the
two, because the entry is freed as the bit is set.

**What a set bit means.** A merged copy may be S, so with merge on a set
presence bit means **the owner alone may hold the line, in S or M** (without
merge: in M). The rules that follow from this:

- **The owner's write to a merged S line** is a permission miss. Its GetM
  (`upgrade_grant: data`) or Upgrade (`permission`) finds no line entry and
  its own region entry with the bit set, and is answered by the "Region entry
  owned by a" row: GrantM (with the line read from memory, or without data
  for an Upgrade), no probe, no state change. Memory is current because an S
  copy is clean. An Upgrade that finds no line entry and anything else (no
  region entry, another owner, or its own entry with the bit clear) is an
  error: an S copy is always covered by a line entry or a set bit.
- **A split of a set-bit line** is unchanged: the line entry starts as
  M, {owner} and the line transition probes the owner. If the owner's copy is
  S, a ProbeS leaves it as it is, with no ProbeData and no downgrade, and a
  ProbeI invalidates it; either way the owner sends one ProbeDone. S is clean,
  so the owner never forwards and the directory reads memory. That ProbeS is
  one probe a line directory would not send (S, {a} plus a reader needs
  none), the same price as any split of a present line.
- **Releases and region replacement** are unchanged: the owner's PutS or PutM
  clears the bit, and a victim region entry sends one ProbeI per set bit.
- **A victim in the region being split.** Its bit is set in the same Commit
  that clears the target's bit, and split step 4 sees it: the region entry
  stays if the merged bit is the only one left.

No merge happens for S, {a, b} (two sharers), for M, {b} when a owns G (the
sharer is not the owner), or when G has no region entry. Those victims are
probed.

MGD merges on the same condition, "a block entry with a single sharer" whose
sharer "owns the region" (§3.3), with no test of state; what the owner's copy
is afterwards and how its upgrade is served the paper does not say, so the
S-or-M meaning and the upgrade through the region row are this project's
reading ([0009](decisions/0009-mgd-dual-variant.md)).

### Shared pool

With `dual_pool_entries` P > 0, one table of P slots in W = `dual_pool_ways`
ways (S = P / W sets) replaces dual mode's line table and region table, and
the `directory_line_*` and `directory_region_*` fields are inactive. A slot
holds a valid bit, a type bit (line or region), and one entry of that type in
its usual format. Every slot is as wide as the larger entry, so any slot can
hold either type; MGD's two entry types likewise "have the same size" (§3.1).

- **Lookup.** A line entry goes in set (line number) mod S and a region entry
  in set (region number) mod S. A demand reads the target line's set and its
  region's set and matches type and tag in each. The four rows of the
  [dual lookup table](#dual-grain-mode) and line-entry precedence are
  unchanged. The lines of one region fall in consecutive sets. Two entries of
  different types can have equal stored tags in one set; the type bit tells
  them apart. For example, with 64-byte lines and S = 4 the line entry of
  line 0x1000 (line number 64) and the region entry of region 0x4000 (region
  number 64) both sit in set 0 with stored tag 16.
- **Touches.** A demand touches each entry it finds, the region entry first
  and then the line entry, so that the entry that served the request is the
  more recent when both are in one set. A split touches the region entry,
  then chooses its victim, then touches the line entry it allocates. Each set
  has one replacement state for both types.
- **Victim.** The set's `replacement` state alone picks the victim among all
  W ways, whatever their types (MGD §3.2.2: "Block and region entries are
  selected with equal preference"). A line victim is probed or
  [merged](#lazy-merge). A region victim gets the per-present-line ProbeIs of
  [Capacity and replacement](#capacity-and-replacement), or the bypass
  [sweep](#region-replacement-sweep).
- **One exception: a split never evicts the region entry it is splitting.**
  Under `round_robin`, if every way is valid and the pointer is at that
  entry's way, the victim is the next way (cyclically), and the pointer
  advances past the way taken, as always. Under `tree_plru` no rule is
  needed: the split has just touched that entry, so the tree points away from
  it. The pool therefore needs at least 2 ways.
- **Cause.** A victim's probes, writebacks and invalidations take the cause
  of the allocation that needed the slot: `split_replacement` for a split's
  line entry, `directory_replacement` for a "Neither" row's region entry.
  Either allocation can now evict either type.

Why the exception is needed: suppose a 4-slot, one-set pool holds G's region
entry (owner a, G0 and G1 present) in way 0 and three line entries, with the
pointer at way 0, and b reads G1. Evicting G to make room would send
replacement ProbeIs for G0 and for G1, the demand's own target, and
replacement probes rely on their scope never covering the target
([forwarding](#direct-forwarding)). So the victim is way 1 and the pointer
moves to way 2. A real design locks an entry that a transaction is using;
with one operation at a time, the skip stands in for that lock.

Any other victim is safe. A "Neither" allocation for G can evict a line entry
of G itself (their sets can coincide): that entry is not the target's, since
the target has none, so its probes never cover the target.

### Variant and the owner bypass

- A granted region has no line entries, so a merge only ever targets a none
  or revoked entry. It changes no tag and no bypass state; a revoked entry
  stays revoked and is never re-granted.
- A merge into a revoked entry sets the bit, although a revoked entry is safe
  without it, so that the [sweep](#region-replacement-sweep) and the
  [release rule](#releases-and-lingering-entries) need no special case: the
  merged line has no line entry, so the sweep does not mask it and
  invalidates it.
- Permission misses still never bypass. A merged S copy sits under a set bit
  of a none or revoked entry, whose owner holds no tag, and the bypass path
  serves only a miss whose target is I. An owner's copy that no line entry
  tracks and whose bit is clear (an unseen line) is always M.
- The [grant](#grant) check is unchanged: R searches for line entries of the
  region. With the pool it runs after the allocation's victim is removed, so
  a "Neither" allocation that evicts the last line entry of its own region
  can still grant: the victim's copies went with it. Merges free line entries
  sooner, so the check passes more often.
- With the pool, a split can evict another region's granted or revoked entry.
  Its sweep then has cause `split_replacement`; without the pool every sweep
  is `directory_replacement`.
- Under `tree_plru` a granted region whose owner bypasses looks idle. In a
  pool it competes with line entries as well as region entries, so it may be
  swept sooner.

### Variant invariants

With `dual_merge: lazy`:

- A set presence bit means the owner alone may hold the line, in S or M. With
  `clean_eviction: notify` and no owner bypass it holds it.
- An Upgrade may find no line entry; it then finds the requester's own region
  entry with the target's bit set.

With the pool:

- Each line is tracked by at most one line-type slot or one set presence bit,
  and each region has at most one region-type slot.
- Every valid slot is in the set its type and unit number select.

Unchanged: at most one dirty holder, M excludes any other copy, every copy is
covered, a none region entry keeps a set bit, and the
[bypass invariants](#invariants).

Two equalities follow and are required tests
([0009](decisions/0009-mgd-dual-variant.md)): a run with merge on equals the
same run with merge off whenever no line entry is replaced, and a pool run
equals a two-table run whenever neither replaces an entry.

### Variant message sequences

**Merge of an S copy.** a owns G with G0 and G2 present. b read G1 earlier (a
split, leaving G1 at S, {a, b}) and then replaced its copy (PutS), so G1's
line entry is S, {a}. The line table is full. b now reads a line of another
region that a owns, which is a split, and replacement picks G1's entry.

- *Without merge:* ProbeI(G1) to a, which invalidates its copy and sends
  ProbeDone. a's next read of G1 is a `split_replacement` miss: GetS, MemRead,
  MemData, GrantM, Commit, CommitAck.
- *With merge:* the directory finds G's entry, owner a, sets G1's bit, and
  frees the line entry. No message. a's next read of G1 hits.

**a then writes G1** (`upgrade_grant: permission`). a holds G1 in S: Upgrade.
The directory finds no line entry and G's entry, owner a, G1's bit set:
GrantM without data, no probe; a writes and sends Commit; nothing in the
directory changes; CommitAck.

**b then reads G1** (a line slot is free). A split of a set-bit line: G1's entry starts M, {a} and
G1's bit is cleared; ProbeS(G1) to a, which sends G1 as ProbeData (MemWrite,
MemAck), keeps it S, and sends ProbeDone; MemRead, MemData, GrantS; G1 is
published at S, {a, b}. Had a not written G1, its copy would still be S and
the ProbeS would return only ProbeDone.

**A split in a pool.** The 4-slot pool above: G's entry in way 0, pointer at
way 0, and way 1 holds line entry X at S, {a, b}.

1. b sends GetS(G1). The directory finds no line entry and G's region entry,
   owner a: a split. It touches G's entry.
2. The victim choice skips way 0 and takes way 1. X has two sharers, so it
   could not merge even with merge on: ProbeI(X) to a and to b, a ProbeDone
   from each, cause `split_replacement`. The pointer moves to way 2.
3. G1's line entry starts M, {a} in way 1. ProbeS(G1) to a; a writes G1 back
   if dirty and keeps S; ProbeDone.
4. MemRead, MemData, GrantS; b sends Commit. The directory publishes G1 at
   S, {a, b} and G with only G0 present, and sends CommitAck.

**A split that evicts another region's entry.** The same pool, but way 1
holds H's region entry (owner a, only H2 present). Step 2 becomes one
LINE-scope ProbeI(H2) to a, which writes H2 back if dirty, invalidates it, and
sends ProbeDone, all with cause `split_replacement`; H's slot then takes G1's
line entry. a's next miss on H2 has cause `split_replacement`, although the
entry it lost was a region entry.

**A new region entry that evicts a line entry.** A full pool with the pointer
at line entry X, S, {a, b}. a reads K0, and K has no entry (the "Neither"
row): ProbeI(X) to a and to b, a ProbeDone from each, cause
`directory_replacement`; K's entry takes X's way; MemRead, MemData, GrantM; K
is published with owner a and K0 present. With merge on, had X been S, {a} in
a region whose published entry a owns, X would merge instead and nothing
would be sent for it.

## Sectored region entries

Status: **accepted** in [0010](decisions/0010-sectored-region.md), region
mode, and implemented in the model only. With
[`region_entry`](configuration.md#fields) at `coarse` none of it applies and
region mode runs exactly as above.

A sectored entry keeps region mode's table (one tag, one slot and one
replacement victim per region) but tracks each line of the region by itself.
Every grant, probe and release then follows line mode's rules, so this is a
line directory whose entries share a tag. The name comes from sector caches,
which keep one tag for a group of lines and separate state for each. Examples
use R = 4, region G = lines G0-G3, agents a and b.

### Sectored state

A sectored region entry holds a valid bit, the region tag, and for each of
its R lines an A-bit sharer mask and one M bit:

| Line's bits | Line's state |
| --- | --- |
| Mask empty, M bit clear | U: no registered permission |
| Mask not empty, M bit clear | S, with the mask as sharers |
| Exactly one mask bit, M bit set | M, that agent the owner |

No other combination is legal. The entry has no region-level state or mask:
nothing reads one once grants and probes are per line. Caches are unchanged;
they already hold individual lines in I, S or M.

### Sectored rules

- **Lookup.** A demand looks up the region table by region number, as in
  region mode, and touches the entry it finds or allocates. If the region has
  no entry, one is allocated by the region table's
  [replacement](#capacity-and-replacement) with every line U.
- **Demand.** Apply the [demand transition table](#demand-transitions) with
  the target line as the tracked unit. "Before" is the target line's bits (U
  is an empty mask, in a new entry or an old one), and the state after commit
  is written to those bits only. No row reads or writes another line's bits.
  A demand probe has LINE scope, carries the target line's address, and goes
  to the other agents in the target line's mask in agent-ID order. The new
  bits, and a new entry, are published at Commit.
- **No region-level permission.** A GrantM changes only the target line in
  the requester's cache: there is no promotion of its other S lines. The
  M, a row applies only when the target line itself is M, {a} (the owner
  dropped a clean copy silently), never because a owns other lines.
- **Release.** A PutS or PutM for line X from agent a requires a's bit in X's
  mask; anything else is an error, as in line mode. Write any PutM data, clear
  a's bit and X's M bit, send ReleaseAck, and free the entry when every line's
  mask is empty. The cache still sends the last-line bit; the directory
  ignores it.
- **Replacement.** The region table picks the victim as in region mode. The
  directory sends one REGION-scope ProbeI, addressed to the region base, to
  each agent named in any line's mask, in agent-ID order. Each agent handles
  it as region mode's replacement probe: ProbeData for each dirty line of the
  region it holds, in address order; every line of the region it holds
  invalidated; then one ProbeDone, even if it held nothing. It never forwards.
  The cause is `directory_replacement`.
- **Options.** `read_grant`, `dirty_transfer`, `upgrade_grant` and
  `clean_eviction` act per line, as in line mode. Under `exclusive` a GetS of
  a U line gets M whoever uses the region's other lines. Under `forward` only
  the target can be forwarded, and no other dirty line returns as ProbeData,
  because a demand probe's scope is the target alone. Under `silent` a line's
  mask may name an agent that dropped its clean copy; a probe to it gets only
  ProbeDone.
- **Owner bypass.** None. The [bypass](#owner-bypass) hands out a dual
  region's permission, and a sectored entry has no region permission.

What changes from coarse region mode:

| Rule | Coarse | Sectored |
| --- | --- | --- |
| Unit a transition reads and writes | The region's state and mask | The target line's M bit and mask |
| GetS of a line nobody holds, in a region b uses | Region S: GrantS. Region M, {b}: ProbeS(REGION) to b, then GrantS | No probe. `shared` gives S, `exclusive` gives M |
| A region owner's miss on another line | GrantM, no probe, even for a GetS | That line's own state decides, as for any agent |
| Demand probe | REGION scope, to every agent in the region mask; each loses or downgrades all its lines of the region | LINE scope, the target only, to that line's sharers |
| Upgrade, or GetM on an S copy | ProbeI the region's other sharers; the requester's other S lines of the region become M | ProbeI the target's other sharers; no other line changes |
| Release | The last-line bit decides whether the agent leaves the region mask | The agent leaves the victim line's mask; the bit is ignored |
| Freeing the entry | The region mask is empty | Every line's mask is empty |
| Replacing the entry | REGION ProbeI to every agent in the mask | REGION ProbeI to every agent in any line's mask |

Why these are correct:

- **Grants and probes.** Each line has its own exact sharer set, so line
  mode's argument holds line by line: a writer invalidates exactly the other
  holders of that line, and a reader downgrades only its M owner. Coarse
  region mode had to probe the whole region because its one mask could not
  say who held which line.
- **REGION scope survives only for replacement.** A victim entry is the only
  thing covering any copy of any of its R lines, so every agent it names must
  drop all its lines of the region (inclusive replacement). One probe per
  agent does that. Its scope never covers the demand's target, which lies in
  another region, so it never forwards.
- **Releases.** The directory knows which lines each agent holds, so the
  cache's last-line bit tells it nothing new. Suppose a holds G0 and G1 and
  releases G0. Coarse mode keeps a in G's mask (the bit is clear), so b's
  later GetM of G0 sends ProbeI(REGION G) to a and a loses G1. Sectored
  clears a from G0's mask, so that GetM finds G0 in U and sends nothing.
- **What is given up.** Coarse mode's promotion and its owner row are
  permissions the region state grants. Without a region state they go: a
  sectored owner of G0 that reads G1 gets S under `shared` and takes a
  permission miss on its later write, as in line mode.

A real design would more likely keep one sharer or owner per line plus one
sharer vector for the region (Basu et al.'s hybrid entry), or mark the whole
region shared as HSC's region directory does; a full mask per line is the
storage reference those designs are compared against
([0010](decisions/0010-sectored-region.md)).

### Sectored invariants

With sectored entries these replace region mode's lines of
[verification](#reset-errors-and-verification):

- Each line of a valid entry is U, S or M by the
  [state table](#sectored-state); no other bit combination occurs.
- A valid entry has at least one line with a mask bit set.
- Every cached copy is covered by its own line's bits: the holder is in that
  line's mask, and a holder in M is that line's M owner.
- With `clean_eviction: notify`, every agent in a line's mask holds that line.
  Coarse mode's rule is weaker: it holds at least one line of the region.
- No demand probe has REGION scope.
- A cached line goes from S to M only by its own grant.

Unchanged: M excludes any other copy of the line, S data equals memory, and
at most one dirty holder exists.

**Line equivalence.** Because the per-line rules are line mode's, a sectored
run must match a line-mode run of the same trace with the same caches and
options:

- If neither run replaces a directory entry, the caches (state, dirty bit,
  bytes, slot and replacement state), the bytes read, and every counter are
  equal after every record. The only exceptions are the per-table peaks
  (`peak_line_entries_live`, `peak_region_entries_live`), since one table
  counts lines and the other regions.
- With `region_lines: 1` and the region table given the line table's entries
  and ways, the whole run is equal, replacements included; line mode's
  line-table peak and evictions appear under the region table's names.

Any rule here that would break either statement is a mistake in the rule.

### Sectored message sequences

Start: a holds G0 and G1, both written. Coarse mode has G at M, {a}. Sectored
has G0 at M, {a}, G1 at M, {a}, and G2 and G3 at U.

**b's GetM of G3.**

- *Coarse:* ProbeI(REGION G) to a. a sends G0 and G1 as ProbeData (two
  MemWrites), invalidates both, and sends ProbeDone. MemRead, GrantM; G
  becomes M, {b}. Both invalidations are false: a's next use of G0 or G1 is a
  miss.
- *Sectored:* G3 is U, so no probe. MemRead, MemData, GrantM; b writes and
  sends Commit; the directory publishes G3 at M, {b} and sends CommitAck. a
  keeps G0 and G1 in M.

**b's GetS of G0** (from the sectored state above, `dirty_transfer: memory`):

1. G0 is M, {a}: ProbeS(LINE G0) to a.
2. a sends G0 as ProbeData (MemWrite, MemAck), keeps it S, and sends
   ProbeDone. G1 stays M and dirty at a; coarse mode would have written it
   back and downgraded it too (a collateral downgrade).
3. MemRead, MemData, GrantS; b reads and sends Commit.
4. The directory publishes G0 at S, {a, b} and sends CommitAck.

**a's write to G0, now S** (`upgrade_grant: permission`). Upgrade; G0 is
S, {a, b}, so ProbeI(LINE G0) to b, ProbeDone; GrantM without data; G0 becomes
M, {a}. No other line of a's changes state.

**a replaces G1 in its cache.** PutM with G1's data; MemWrite, MemAck; G1's
mask and M bit are cleared; ReleaseAck. The entry stays, because G0 and G3
are still tracked.

**Replacing G's entry.** The masks name a (G0) and b (G3). ProbeI(REGION G)
goes to a, then to b. Each sends its dirty line as ProbeData (MemWrite,
MemAck), invalidates it, and sends one ProbeDone. Then the slot is reused.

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
  valid entry's mask holds at least one line of that tracked unit. Sectored
  region entries replace the region-mode checks with
  [their invariants](#sectored-invariants).
- In dual mode, no line is tracked by both a line entry and a presence bit and
  every valid region entry has a set presence bit. With `notify`, registration
  is also exact: every registered agent holds the line. The owner bypass
  replaces these with [its invariants](#invariants), and the dual variant
  adds [its own](#variant-invariants).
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
