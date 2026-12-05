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
[silent clean evictions](#silent-clean-evictions), which the model and RTL run in
every hardware mode. The RTL runs only the [RTL subset](configuration.md#rtl-subset).
These are project choices, not a reproduction of a paper's protocol; dual mode
adapts the split of Zebchuk, Falsafi, and Moshovos's dual-grain directory
(MICRO 2013).
The RTL is checked against the model after every trace record
(`make sim TEST=line_trace`). The dual-mode [owner bypass](#owner-bypass) is
accepted in [0008](decisions/0008-owner-bypass.md) and implemented in the model and the RTL.
Region mode's [sectored entries](#sectored-region-entries) are accepted in
[0010](decisions/0010-sectored-region.md) and implemented in the model and RTL.
Dual mode's [lazy merge and shared pool](#dual-variant-lazy-merge-and-shared-pool)
are accepted in [0009](decisions/0009-mgd-dual-variant.md) and implemented in the model
and the RTL. The bypass's [probe filters](#owner-bypass-probe-filters) are accepted
in [0012](decisions/0012-probe-filters.md) and implemented in the model, and the
resync and the recently-split filter also in the RTL.
Coarse region mode's [region buffer](#region-buffer) is accepted in
[0011](decisions/0011-region-buffer.md), and its [region fill](#region-fill) in
[0014](decisions/0014-region-fill.md); the buffer is implemented in the model
and the RTL, the fill in the model only. The fill's
[dual-mode rules](#dual-region-fill) are accepted in
[0020](decisions/0020-dual-region-fill.md) and implemented in the model only.
The [non-inclusive line directory](#non-inclusive-line-directory)
is accepted in [0013](decisions/0013-non-inclusive.md) for line mode and dual
mode's line entries, and implemented in the model and the RTL. The RTL
(`dgc_cfg_sv` and `dgc_open`) rejects the bypassed-line filter and the region
fill, which stay model only.
Dual mode's [hashed pool index](#pool-index)
([0015](decisions/0015-hashed-pool-index.md)) and
[region victim probe](#dual-region-victim-probe)
([0016](decisions/0016-region-victim-invalidate.md)) are accepted and
implemented in the model only (the RTL rejects them). So is the
[region victim choice](#region-victim-choice) of dual and sectored region
entries ([0019](decisions/0019-region-victim-choice.md)).
The [skewed pool](#skewed-pool) ([0022](decisions/0022-skewed-pool.md)), with
or without relocation, is accepted and implemented in the model only (the RTL
rejects it). So are [accelerator-owned regions](#accelerator-owned-regions)
([0024](decisions/0024-accelerator-regions.md)): region entries for accelerators
only, and line entries for every line a CPU uses.
[Untracked accelerators](#untracked-accelerators)
([0017](decisions/0017-accelerator-coherence.md)) and
[broadcast mode](#broadcast-mode) ([0018](decisions/0018-broadcast-mode.md))
are accepted and implemented in the model, both model only (the RTL rejects
them), and so are [tracked and untracked accelerators together](#tracked-and-untracked-accelerators-together)
([0023](decisions/0023-mixed-accelerators.md)). So is the [coherence policy per address range](#coherence-policy-per-address-range)
([0021](decisions/0021-range-policy.md)): software-managed and uncached ranges
beside hardware-tracked ones, in line, region and dual mode.
[Mode switching](#mode-switching) ([0025](decisions/0025-mode-switching.md)),
which runs line, region and dual mode in turn within one run and recalls every
directory entry at each change, is accepted and implemented in the model only
(the RTL rejects it).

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
workload generators decide what each agent does. The one exception is
`accel_coherence` other than `tracked`, under which accelerators (every one, or
those after the first `tracked_accel_agents`) have no cache
or a write-through cache the directory does not track
([untracked accelerators](#untracked-accelerators)). With `range_policy: trace`
a line's discipline also depends on its address: the trace declares software
and uncached ranges ([range policies](#coherence-policy-per-address-range)). One central directory and
backing memory serve line, region, and dual modes. Software mode bypasses the
directory, and [broadcast mode](#broadcast-mode) has none: an ordering point at
memory probes every other cache. Private caches always hold individual lines. No atomics,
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
Every valid cached copy must be covered (with the
[non-inclusive](#non-inclusive-line-directory) filter, a hidden copy is
covered by its counter), but every registered agent need not
hold every line. A region-mode entry has no per-line resident/dirty bitmap
(a [sectored](#sectored-region-entries) one tracks each line instead). Memory
holds the newest bytes unless a cache holds a dirty line; at most one dirty
holder exists. An M owner with no copy of a particular line leaves memory as
that line's authority. Never read old memory before completing owner probes.

A dual region entry has one owner and a presence bit per line instead of a
state and mask; with `clean_eviction: notify` and no owner bypass,
registration in dual mode is exact (with the non-inclusive filter, a hidden
copy is counted instead of registered). See [Dual-grain mode](#dual-grain-mode). Software caches have no
permission states; see [Software baseline](#software-baseline-and-explicit-handoff).
Nor has a software-range line in a hardware cache
([range policies](#software-range-lines)).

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
until ReleaseAck. Line releases remove the agent from the mask (a release
that finds no line entry is a [hidden release](#non-inclusive-releases) when
the non-inclusive filter is on) and free an
entry when its mask becomes empty. A region-mode release carries a "last line
in region" bit, set when the releasing cache holds no valid line of that region
other than the victim. On a set bit the directory removes the agent from the
mask and frees the entry when its mask becomes empty; on a clear bit the entry
is unchanged. Line mode is the R = 1 case, where the bit is always set. Dual
mode ignores the bit and uses presence bits instead (see
[Dual-grain mode](#dual-grain-mode)), except that the owner bypass uses it to
free a granted or revoked entry ([releases](#releases-and-lingering-entries)).
A [sectored](#sectored-region-entries) region entry ignores it too. An empty cache still acknowledges probes.
An [untracked accelerator](#untracked-accelerators) follows its own rules
instead of this section. With
`range_policy: trace`, a software-range line, and an accelerator's access to an
uncached-range line, follow [their own rules](#coherence-policy-per-address-range).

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
  or not, or with `region_victim_probe: region` one masked REGION ProbeI whose
  unmasked lines are those bits ([region victim probe](#dual-region-victim-probe));
  with the bypass, a granted or revoked victim gets one masked sweep instead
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
[sweep](#region-replacement-sweep) and the
[region victim probe](#dual-region-victim-probe). Data payloads are exactly B
bytes; no partial writebacks. The one shorter payload is a WriteNC's
([untracked accelerators](#untracked-accelerators)), which is a write, not a
writeback.

| Message | Direction and content |
| --- | --- |
| GetS / GetM | Cache to directory: requester, ID, target line address; with the [non-inclusive](#non-inclusive-line-directory) filter on, a GetM carries a held bit, set when the requester holds the target in S |
| Upgrade | Cache to directory: requester, ID, target line address, for a line the requester holds in S (`upgrade_grant: permission` only) |
| PutS / PutM | Cache to directory: requester, ID, victim line, last-line-in-region bit (region mode, and dual mode with the [owner bypass](#owner-bypass)); PutM includes data |
| GrantS / GrantM | Directory to requester: ID, target line, full data; the GrantM that answers an Upgrade has no data; with the owner bypass, a dual GrantM carries a [grant bit](#grant); with the [dual region fill](#dual-region-fill), a dual region row's GrantM carries an R-bit exclusion mask |
| ReleaseAck | Directory to releaser: ID, victim line, after required memory acknowledgment |
| ProbeS / ProbeI | Directory to holder: ID, scope and base; downgrade or invalidate; a demand probe's address is its target line, and it names the requester ([Direct forwarding](#direct-forwarding)), except a ReadNC's or WriteNC's probe, which names none; with the owner bypass, a split's probe to the owner carries a [revoke bit](#split-revocation), and a [sweep](#region-replacement-sweep) ProbeI carries an R-bit exclusion mask, as does a [region victim probe](#dual-region-victim-probe) |
| ProbeData | Holder to directory: ID, responder, dirty line address, full data |
| ProbeDone | Holder to directory: ID, responder, scope/base, forwarded bit, after processing all matching lines; with the [resync](#resync-at-revocation), the answer to a revoke probe carries an R-bit [held mask](#held-mask); with the non-inclusive filter, a [search](#search)'s ProbeDone, and in [broadcast mode](#broadcast-mode) every ProbeDone, carries a held bit, set when the responder had the target when the probe arrived |
| FwdData | Holder to requester: ID, target line, full data, dirty flag (`dirty_transfer: forward` only) |
| Commit / CommitAck | Requester/directory: ID and target line, finishing a granted demand; with the [dual region fill](#dual-region-fill), the Commit after a GrantM with an exclusion mask carries an R-bit fill mask |
| MemRead / MemWrite | Directory to memory: ID and line address; writes include data |
| MemData / MemAck | Memory to directory: ID, line address, read data or write completion |
| ReadNC / WriteNC | Untracked accelerator to directory (`accel_coherence` other than `tracked`), or for a line of an [uncached range](#uncached-range-lines): requester, ID, address. ReadNC's address is the target line. WriteNC's is the write's byte address, and it carries the write's size (1, 2, 4 or 8 bytes) and that many data bytes ([untracked accelerators](#untracked-accelerators)) |
| DataNC / AckNC | Directory to accelerator: ID and target line; DataNC carries the full line, AckNC no data |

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
then and accepts no new request. The agent reports completion after CommitAck
(with the [region fill](#region-fill), after the fill that follows it).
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
region; every subsequent missing line still requires a directory request,
except with the [region buffer](#region-buffer) or the [region fill](#region-fill).
With `read_grant: exclusive`, a reader that finds no registered agent gets a
writable copy, installed M and clean; a later store sets dirty with no request.
This is MESI's E state ([0006](decisions/0006-exclusive-read-grant.md)): M is
a permission and the dirty bit is separate, so clean M is E. The cost is a
probe when another agent first reads the line.
In region mode a valid entry always has a nonempty mask, so "U / absent"
means absent. With the [non-inclusive](#non-inclusive-line-directory) filter,
an absent line entry whose counter is above 0 [searches](#search) instead of
taking the "U / absent" rows.

Line mode never bypasses directory requests using a private region-permission
table; coarse region mode does only with the [region buffer](#region-buffer), and
dual mode only with the [owner bypass](#owner-bypass).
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
entry, except after a [lazy merge](#lazy-merge) or a ReadNC's ProbeS
([accelerator requests](#accelerator-requests)). With the
[non-inclusive](#non-inclusive-line-directory) filter an Upgrade in line or
dual mode may find no line entry: its S copy was hidden, and it
[searches](#search).

Upgrade plays the part of CHI's CleanUnique. The requester's S copy equals
memory, because S is clean. Nothing can invalidate that copy while the Upgrade
waits, because only one operation is active. In a concurrent system another
writer's ProbeI could arrive first. The directory would then have to notice
that the requester is no longer a sharer and send data, as for a GetM. This
protocol does not need that.

## Capacity and replacement

Line mode uses L slots; region mode uses E slots; dual uses both, region slots
for owned regions and line slots for lines split from them (with
[accelerator-owned regions](#accelerator-owned-regions), also for CPUs' lines), or one
[shared pool](#shared-pool) for both when that option is on. Software and
broadcast modes use neither table.

Each table has entries / ways sets, from `directory_line_ways` and
`directory_region_ways`. A unit goes in set (unit number) mod sets: the line
number in the line table, the region number in the region table. A dual split
allocates in the target line's line-table set. The [shared pool](#shared-pool)
indexes both entry types in its own sets, by (unit number) mod sets or, with
`dual_pool_index: hash`, by its [hashed index](#pool-index), with one replacement state per set. With `skew` or
`skew_relocate` it is a [skewed pool](#skewed-pool) instead: a row in each way
for each unit, and a touch stamp per slot. Each table follows the cache
allocation policy with its own replacement state per set. Permission or
presence changes and freeing an entry do not move a `round_robin` pointer.
With `region_victim_choice: fewest_lines`, a dual or sectored region victim
is chosen again among its set's region entries by their line count
([region victim choice](#region-victim-choice)).
In every cache and table, slot s × W + w is way w of set s. The RTL computes
the same modulus with a constant divisor; RTL tests may use non-power-of-two set counts.

`replacement` applies to every cache and table; in a
[skewed pool](#skewed-pool), `tree_plru` means least-recent touch and
`round_robin` is rejected. `round_robin` is the rule in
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
present line, in address order, or with `region_victim_probe: region` one
masked REGION ProbeI ([region victim probe](#dual-region-victim-probe)); line
entries of that region are unaffected.
With the owner bypass, a granted or revoked victim gets one masked REGION
ProbeI instead ([sweep](#region-replacement-sweep)).
With the [non-inclusive](#non-inclusive-line-directory) filter, an S line
entry whose copies fit in its counter is hidden instead: no probe, and its
copies stay. Otherwise this is inclusive replacement: no cached permission
survives removal of its tracking.

## Dual-grain mode

A region entry tracks lines private to one agent, its owner; a line another
agent uses gets its own line entry. With
[accelerator-owned regions](#accelerator-owned-regions) only accelerators own
region entries, and a CPU's demand that finds neither entry allocates a line entry. A region entry holds a valid bit, the region
tag, the owner, and a presence bit per line. A set bit means the owner holds
that line in M (in S or M with [lazy merge](#lazy-merge), an
[untracked accelerator](#accelerator-requests) or, in a region of an
[uncached range](#uncached-range-lines), `range_policy: trace`) and no line entry tracks it.
Without any of these, present lines always have M permission, like MESI's exclusive
state for private data, so a region entry has no S state, no upgrades, and no
promotion; lazy merge, and a ReadNC's ProbeS, let a set bit cover the owner's S
copy too, and the region entry answers its upgrade. Line entries are as in line
mode.

Each line is tracked by at most one of a line entry or a set presence bit. A
region entry and line entries for other lines of the same region may coexist.
With `clean_eviction: notify` and no owner bypass, registration is exact in both tables
(with the non-inclusive filter, except that a hidden copy is counted instead of registered): every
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

With the [dual region fill](#dual-region-fill), the GrantM of the "Region
entry owned by a" and "Neither" rows carries an exclusion mask, and the
Commit's fill mask sets the presence bits of the lines filled as well as the
target's.

A split happens on a GetS or GetM from a non-owner for a line no line entry
tracks, for reads and writes alike. Hits and releases never split. With the
[non-inclusive](#non-inclusive-line-directory) filter, a row without a line
entry and with the target's bit clear searches when the target's counter is
above 0 ([dual rows](#non-inclusive-dual-rows)).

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
release that matches neither is an error, except a hidden copy's
[release](#non-inclusive-releases). A granted or revoked entry follows
[its own release rule](#releases-and-lingering-entries) instead.

There is no merging, unless [lazy merge](#lazy-merge) is on. A line entry is
freed when its mask empties, and the owner's next miss on that line sets its
presence bit again.

## Owner bypass

Status: **accepted** in [0008](decisions/0008-owner-bypass.md), dual mode,
implemented in the model and the RTL. With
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
- **Directory:** each dual region entry gains a 2-bit bypass state (1 bit
  with the [resync](#resync-at-revocation), which never revokes):
  - **none:** every rule of [Dual-grain mode](#dual-grain-mode) holds
    unchanged.
  - **granted:** the owner may hold the tag and lines whose presence bits are
    clear ("unseen" lines). No line entry tracks any line of the region.
  - **revoked:** the owner holds no tag but may still hold unseen lines.

### Grant

When the "Neither" row allocates a region entry for a, the directory grants
if bypass is on and no line entry tracks any of the region's R lines (R
line-table searches, one per set, since consecutive lines map to consecutive
sets), unless the [recently-split filter](#recently-split-filter) hits.
Otherwise the entry starts in none. Line entries outlive region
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
with an empty probe, until replacement sweeps the entry. Without the
[probe filters](#owner-bypass-probe-filters) there is no resync message
([0008](decisions/0008-owner-bypass.md)). The [resync](#resync-at-revocation)
frees a lingering entry at its first split, so ownership can move, and the
[bypassed-line filter](#bypassed-line-filter) skips the split probes it can
prove empty.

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

The [resync](#resync-at-revocation) changes what step 3 publishes, and the
[bypassed-line filter](#bypassed-line-filter) can start a revoked entry's
line entry in U at step 2.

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
| Exclusive grant | b's GetS of a line of a bypassed entry that a does not hold gets S, not E, after an empty ProbeS, because the split starts the line entry M, {a}; b's later write is a `sharer_present` miss. The [probe filters](#filter-interactions) change this |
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
mode, and implemented in the model and the RTL. Two independent options bring dual mode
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
not change. Otherwise it sends ProbeI to every registered holder, as today
(with the [non-inclusive](#non-inclusive-line-directory) filter, an S victim
may be hidden instead).
The merge is published at Commit with the rest of the transaction. It touches
no replacement state, and the slot is then allocated as after any
replacement.

"Lazy" means the directory merges only when it must replace the entry anyway.
It never scans for entries it could merge, and it never creates a region
entry to merge into: a region entry that the same transaction is allocating
is not published, so it does not count. The check is one region lookup during
replacement. With two tables only a split, a non-inclusive
[hidden-line allocation](#non-inclusive-dual-rows) or a CPU's
[line allocation](#accelerator-owned-regions) replaces line entries; with the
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
  for an Upgrade), no probe, no state change (with the
  [dual region fill](#dual-region-fill), the Commit also sets the filled
  lines' bits). Memory is current because an S
  copy is clean. An Upgrade that finds no line entry and anything else (no
  region entry, another owner, or its own entry with the bit clear) is an
  error: an S copy is always covered by a line entry or a set bit. With the
  [non-inclusive](#non-inclusive-line-directory) filter it is instead a
  hidden copy's Upgrade, which [searches](#search) if its counter is above 0
  and is an error only if the counter is 0.
- **A split of a set-bit line** is unchanged: the line entry starts as
  M, {owner} and the line transition probes the owner. If the owner's copy is
  S, a ProbeS leaves it as it is, with no ProbeData and no downgrade, and a
  ProbeI invalidates it; either way the owner sends one ProbeDone. S is clean,
  so the owner never forwards and the directory reads memory. That ProbeS is
  one probe a line directory would not send (S, {a} plus a reader needs
  none), the same price as any split of a present line.
- **Releases and region replacement** are unchanged: the owner's PutS or PutM
  clears the bit, and a victim region entry sends one ProbeI per set bit (one
  masked REGION ProbeI with `region_victim_probe: region`), which invalidates
  an S copy as it does an M one.
- **A victim in the region being split.** Its bit is set in the same Commit
  that clears the target's bit, and split step 4 sees it: the region entry
  stays if the merged bit is the only one left.

No merge happens for S, {a, b} (two sharers), for M, {b} when a owns G (the
sharer is not the owner), or when G has no region entry. Those victims are
probed (an S one may be hidden instead, as above).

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
With `dual_pool_index: skew` or `skew_relocate` the
[skewed pool](#skewed-pool) replaces the set-based parts of the lookup, touch,
victim and split-exception rules below; the rest applies unchanged.

- **Lookup.** A line entry goes in the set its line number selects and a
  region entry in the set its region number selects: (unit number) mod S, or
  the [hashed index](#pool-index). A demand reads the target line's set and its
  region's set and matches type and tag in each. The four rows of the
  [dual lookup table](#dual-grain-mode) and line-entry precedence are
  unchanged. Under `modulo` the lines of one region fall in consecutive sets. Two entries of
  different types can have equal stored tags in one set; the type bit tells
  them apart. For example, with 64-byte lines and S = 4 the line entry of
  line 0x1000 (line number 64) and the region entry of region 0x4000 (region
  number 64) both have stored tag 16 and sit in set 0 under `modulo`, and both
  in set 3 under `hash`.
- **Touches.** A demand touches each entry it finds, the region entry first
  and then the line entry, so that the entry that served the request is the
  more recent when both are in one set. A split touches the region entry,
  then chooses its victim, then touches the line entry it allocates. Each set
  has one replacement state for both types.
- **Victim.** The set's `replacement` state alone picks the victim among all
  W ways, whatever their types (MGD §3.2.2: "Block and region entries are
  selected with equal preference"). With `region_victim_choice:
  fewest_lines`, a region entry it picks gives way to the set's region entry
  with the fewest lines ([region victim choice](#region-victim-choice)); the
  victim's type does not change. A line victim is probed,
  [merged](#lazy-merge), or with the non-inclusive filter
  [hidden](#hidden-copies-and-the-filter). A region victim gets the per-present-line ProbeIs of
  [Capacity and replacement](#capacity-and-replacement), the masked REGION
  ProbeI of the [region victim probe](#dual-region-victim-probe), or the bypass
  [sweep](#region-replacement-sweep).
- **One exception: a split never evicts the region entry it is splitting.**
  Under `round_robin`, if every way is valid and the pointer is at that
  entry's way, the victim is the next way (cyclically), and the pointer
  advances past the way taken, as always. Under `tree_plru` no rule is
  needed: the split has just touched that entry, so the tree points away from
  it. The [region victim choice](#region-victim-choice) never takes it
  either. The pool therefore needs at least 2 ways.
- **Cause.** A victim's probes, writebacks and invalidations take the cause
  of the allocation that needed the slot: `split_replacement` for a split's
  (or a [hidden-line allocation](#non-inclusive-dual-rows)'s) line entry, `directory_replacement` for a "Neither" row's region entry
  (or, with [accelerator-owned regions](#accelerator-owned-regions), a CPU's line entry).
  Any allocation can now evict either type.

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

### Pool index

Status: **accepted** in [0015](decisions/0015-hashed-pool-index.md), dual
mode with the pool; implemented; model only (the RTL rejects `hash`).
With [`dual_pool_index`](configuration.md#fields) at `modulo`, a unit with
number u goes in set u mod S, as above.

With `dual_pool_index: hash`, S must be a power of two, S = 2^n. A unit with
number u (the line number, address / B, for a line entry; the region number,
address / (B × R), for a region entry) goes in set

```text
set = (u mod S) XOR (H(u >> n) mod S)
```

where H is hash 0 of the [filter hash](#filter-hash) (the Q[0] constants) and
mod S keeps the low n bits. MGD indexes its DgD sets with H3 hashing (Zebchuk
et al., MICRO 2013, §4). Under `hash`, the lines of aligned buffers no longer
all start in set 0.

- **Tags.** The stored tag is u >> n, as under `modulo`. Given the set and the
  tag, u mod S = set XOR (H(tag) mod S), so no two units with one stored tag
  share a set, the tag check stays exact, and tags keep their width.
- **Types.** Line and region entries use the one function on their own unit
  numbers; the type bit still tells equal stored tags apart.
- **Scope.** Only the pool hashes. Caches, the line and region tables (line,
  region and two-table dual mode), and the agents' bypass and buffer tables
  keep modulo.
- **Rules.** Every rule above that names an entry's set (lookup, touches,
  victim choice, the split exception) and the
  [variant invariant](#variant-invariants) use this index. No message,
  permission or registration changes: the index decides only where an entry
  lives.
- **One set.** With S = 1, n = 0 and every unit goes in set 0, as under
  `modulo`.

Values of H(t) mod S for small t, from the bucket table of
[0012](decisions/0012-probe-filters.md#h3-constants) (its m = 16 column, and
its m = 8 column mod 4):

| t | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| S = 4 | 0 | 3 | 0 | 3 | 3 | 0 | 3 | 0 |
| S = 16 | 0 | 15 | 4 | 11 | 15 | 0 | 11 | 4 |

H is linear, H(x XOR y) = H(x) XOR H(y), so a larger t is the XOR of its bits'
rows: H(16) is Q[0][4] = 0x51a8749b, so H(16) mod 4 = 3 and H(16) mod 16 = 11.
That gives the S = 4 example in [Shared pool](#shared-pool): u = 64 has
u mod 4 = 0 and tag 16, so set 0 XOR 3 = 3.

**Example**, S = 16 (n = 4), 64-byte lines:

- Lines 0x0, 0x400, 0x800 and 0xC00 have line numbers 0, 16, 32 and 48: each
  has u mod 16 = 0, with tags 0, 1, 2 and 3.
- Under `modulo` all four go in set 0. Under `hash` they go in sets
  0 XOR 0 = 0, 0 XOR 15 = 15, 0 XOR 4 = 4 and 0 XOR 11 = 11.
- Line 0x440 (u = 17: u mod 16 = 1, tag 1) goes in set 1 XOR 15 = 14.
- Reading back set 15 with tag 1: u mod 16 = 15 XOR 15 = 0, so u = 16.

### Skewed pool

Status: **accepted** in [0022](decisions/0022-skewed-pool.md), dual mode with
the pool; implemented; model only (the RTL rejects `skew` and
`skew_relocate`). With `dual_pool_index` at `modulo` or `hash` none of it
applies. MGD's DgD gives each directory way "a different hash function, similar
to a skew-associative cache", and on a replacement "performs a breadth-first
search of possible replacement candidates looking for an invalid entry",
moving entries to make room (Zebchuk et al., MICRO 2013, §3.2). `skew` is the
first; `skew_relocate` adds the second, with at most one move. Both require a
power-of-two S and `replacement: tree_plru`, and
[configuration](configuration.md#fields) lists the settings they are rejected
with. MGD's per-region split of the ways between entry types is left out
([0009](decisions/0009-mgd-dual-variant.md) row 9), so each type may use every
way.

**Structure.** The pool is W ways, each its own array of S rows; slot s × W + w
is way w's row s. A unit u (the line number for a line entry, the region number
for a region entry) has one slot in each way, in row

```text
row(w, u) = (u mod S) XOR (H_w(u >> n) mod S)
```

where n = log2 S and H_w is hash w of the [filter hash](#filter-hash): the
constants Q[w], defined for every w. Way 0's row is the
[hashed index](#pool-index). The stored tag is u >> n in every way, and the way
and row give back u mod S, so tags keep their width. A lookup reads the unit's W
slots and matches type and tag; a dual demand reads the target line's W slots
and its region's W slots. Two ways' rows may coincide (for a unit with tag 0
they all do), but each way is its own array, so the slots differ. With S = 1
every row is 0 and the pool is one fully associative set.

**Replacement.** In the skewed pool `tree_plru` means least-recent touch. The
pool keeps a touch counter, 0 at reset, and each slot a stamp. A touch sets the
slot's stamp to the counter and adds 1 to the counter. Touches are the usual
ones: a demand touches each entry it finds, the region entry first; a split
touches the region entry, chooses its victim, then touches its new line entry;
an allocation touches its new entry. Valid slots' stamps are distinct.

**Choosing a slot.** An allocation (a "Neither" row's region entry or a split's
line entry) lists candidate slots:

1. **Level 1:** the new unit's slot in each way, in way order. If one is
   invalid, the first is taken.
2. **Level 2,** `skew_relocate` only, when every level-1 slot is valid: each
   level-1 candidate in turn is **expanded**: its entry's slots in the other
   ways, in way order, are listed, except slots already listed. The first
   invalid slot listed is taken, and the listing stops.
3. **Otherwise** the victim is the listed slot with the oldest stamp, at either
   level.

**The split's lock.** The region entry a split is splitting is never listed:
not a candidate, not expanded, never moved. Its stamp is the newest, so it
would never be the victim; the lock keeps it in place, as the split's
exception does in a set. Level 1 keeps at least one slot, since W ≥ 2.

**Moves.** The victim is replaced as any victim is (probed,
[merged](#lazy-merge), or with the
[region victim probe](#dual-region-victim-probe)), with the allocation's cause.
A merge sets its bit in the region entry first, so a region entry that then
moves, even one that was the merge's target, carries the bit. Then, if the slot
taken is at level 2, the level-1 entry whose expansion listed
it moves there, the whole slot, stamp included, unchanged. The new entry takes
the level-1 slot. A move sends no message and is not a touch; like the
allocation, it is published at Commit. A mergeable line entry is not an invalid
slot: the walk prefers no victim by type or by mergeability.

One allocation moves at most one entry. A move changes where an entry is, never
what it says, so no message, permission or registration changes. Every victim
the walk can choose is one a one-set pool could choose, and the lock excludes
the same entry the split's exception does, so a replacement probe still never
covers the demand's target.

**Example** (S = 4, W = 2, R = 4, owner a). Region 1's rows are 1 and 1, region
9's 1 and 0, region 12's 3 and 1, region 4's 3 and 0. a writes 0x100, 0x900 and
0xC00: R1 takes way 0 row 1, R9 way 1 row 0 (way 0 row 1 is taken), R12 way 0
row 3. a then writes 0x400, and R4's slots hold R12 (stamp 2) and R9 (stamp 1):

- `skew_relocate`: expanding R12 lists its way-1 slot, row 1, which is free.
  R12 moves there (slot 6 to slot 3) and R4 takes slot 6. The messages are GetM,
  MemRead, MemData, GrantM, Commit, CommitAck, as for any free slot, and none
  names R12. a's next write to 0xC40 finds R12 at slot 3.
- `skew`: R9 is older, so it is the victim: ProbeI(0x900) to a, which sends
  ProbeData (MemWrite, MemAck) and ProbeDone, cause `directory_replacement`,
  before R4's grant. a's later read of 0x900 misses.
- `hash`: R1 and R9 share set 1, and R12 and R4 set 3; nothing is evicted.

Values of H_1(t) mod 4 (Q[1]'s low two bits; way 0's are in
[pool index](#pool-index)):

| t | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| S = 4 | 0 | 0 | 1 | 1 | 3 | 3 | 2 | 2 |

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
  entry with the target's bit set, or, with the non-inclusive filter, its
  copy is hidden and it [searches](#search).

With the pool:

- Each line is tracked by at most one line-type slot or one set presence bit,
  and each region has at most one region-type slot.
- Every valid slot is in the set its type and unit number select under the
  configured [index](#pool-index). In a [skewed pool](#skewed-pool), a valid
  slot in way w at row r holds a unit u with row(w, u) = r, and valid slots'
  stamps are distinct and below the counter. A move is checked as it happens:
  the destination slot afterwards equals the source slot before it, bit for
  bit, and the source then holds the new entry. Changes the transaction makes
  by other rules (the victim's removal, a merge's set bit, a split's cleared
  bit or freed region entry) are outside this check.

Unchanged: at most one dirty holder, M excludes any other copy, every copy is
covered (or, with the non-inclusive filter, hidden:
[its invariants](#non-inclusive-invariants)), a none region entry keeps a set
bit, and the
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
directory changes (with the [dual region fill](#dual-region-fill), the Commit
also sets the filled lines' bits); CommitAck.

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

## Dual region victim probe

Status: **accepted** in [0016](decisions/0016-region-victim-invalidate.md),
dual mode with two tables or the [shared pool](#shared-pool); implemented;
model only (the RTL rejects `region`). With
[`region_victim_probe`](configuration.md#fields) at `per_line` none of it
applies. It is rejected with the [owner bypass](#owner-bypass), whose
[sweep](#region-replacement-sweep) already sends this message for granted and
revoked victims. Examples use R = 4, region G = lines G0-G3, owner a, another
agent b.

When DgD evicts a region entry, MGD sends one invalidation per present line,
which is our `per_line` rule; a single region invalidation carrying the
present vector is an optimization it names but does not evaluate (Zebchuk et
al., MICRO 2013, §3.2.3). With `region_victim_probe: region`, a dual region
entry chosen as a replacement victim (by any allocation, in either table
arrangement) gets that message instead:

- **Message.** One REGION-scope ProbeI to the owner: source the directory,
  address the region base, and an R-bit exclusion mask that is the complement
  of the present vector (bit i set when line i's presence bit is clear). A
  victim with no set bit gets nothing, as today; without the bypass a valid
  region entry always has a set bit, so this does not arise.
- **Owner.** As for the [sweep](#region-replacement-sweep): for each unmasked
  line it holds, in address order, ProbeData if the line is dirty (the
  directory writes it: MemWrite, MemAck), then invalidate; then one ProbeDone,
  even if it held no unmasked line. Masked lines are untouched. There is no
  tag to drop.
- **Cause.** The victim's replacement cause: `directory_replacement` with two
  tables; in the pool, the cause of the allocation that needed the slot
  (`split_replacement` for a split or a hidden-line allocation). Like every
  replacement probe it never forwards.
- **Then** the slot is reused, as after any replacement.

It is correct because the unmasked lines are exactly the present lines, the
ones `per_line` probes, and the owner handles them in the same address order,
so it invalidates the same copies and writes back the same dirty lines. A line
with its own line entry has a clear bit, so it is masked and every copy of it,
the owner's included, stays, as today. Under `silent` a set bit may be stale:
the owner holds nothing there, as a `per_line` probe would find. With
[lazy merge](#lazy-merge) a set bit may cover an S copy, which the ProbeI
invalidates as a `per_line` probe would. A
[hidden copy](#hidden-copies-and-the-filter) has a clear bit, so it is masked
and stays. Lazy merge and the pool change which entries exist, not what a bit
means, so both combine with it.

**Message sequence.** G's entry, owner a, has G0, G1 and G3 present, G1 dirty;
G2 has a line entry, S, {a, b}. A "Neither" allocation picks G as its victim:

- `region`: ProbeI(REGION G, mask {G2}) to a. a invalidates G0, sends G1 as
  ProbeData (MemWrite, MemAck) and invalidates it, invalidates G3, keeps G2,
  and sends one ProbeDone. 1 ProbeI and 1 ProbeDone.
- `per_line`: ProbeI(G0), ProbeI(G1) and ProbeI(G3) to a, each answered by one
  ProbeDone, G1's after its ProbeData (MemWrite, MemAck). 3 ProbeI and 3
  ProbeDone.

Both leave the same caches and memory: a keeps only G2, memory holds G1, and
G2's line entry is unchanged. The slot is then reused.

## Region victim choice

Status: **accepted** in [0019](decisions/0019-region-victim-choice.md), dual
mode (two tables or the [shared pool](#shared-pool)) and region mode with
[sectored entries](#sectored-region-entries); implemented; model only (the RTL
rejects `fewest_lines`). With [`region_victim_choice`](configuration.md#fields)
at `replacement` none of it applies. It is rejected with the dual-mode
[owner bypass](#owner-bypass): a granted or revoked entry's owner may hold
unseen lines under clear bits, so the entry's count would understate what its
[sweep](#region-replacement-sweep) invalidates. Examples use R = 4, regions G, H
and K, owner a and another agent b.

Evicting a region entry invalidates every line it covers (inclusive
replacement). CGCT's region tracker (Cantin et al., ISCA 2005) favors victims
with no cached lines, from a line count kept at the cache. Our directory never
holds an entry it can see is empty. A dual entry is freed when its last bit
clears, and a sectored one when every mask empties. So the rule here is fewest
lines first:

- **Line count.** For a dual region entry, its set presence bits. For a
  sectored entry, its lines whose sharer mask is not empty (lines, not copies).
  The count is directory state, as published before the transaction. Under
  `silent` a stale bit or mask counts, although the line has left the cache. A
  clean drop never clears a bit, so an entry whose lines have all left keeps
  its full count and is passed over while any region entry of its set has
  fewer bits. So under `silent` the rule can keep an entry that covers nothing
  and evict one whose line is cached; CGCT avoids this by counting at the
  cache.
- **Rule.** An allocation that finds an invalid way takes it, as today.
  Otherwise `replacement` names a way v, with the pool's split exception. If v
  holds a line entry (in the pool), v is the victim. If v holds a region
  entry, the candidates C are the set's valid region entries with the smallest
  line count, leaving out the region entry a split is splitting. The victim
  is the way of C that `replacement` would name if only C's ways were
  eligible:
  - `round_robin`: the first way of C at or after the set's pointer,
    cyclically. The pointer then moves past the way taken, as after any
    allocation. When the rule takes a way other than v, v is not taken, and the
    pointer has passed it.
  - `tree_plru`: from the root, follow each node's bit, except where the half
    it points to holds no way of C; there take the other half. Touches are
    unchanged.
  - When v is in C, both policies give v. So a set whose region entries all
    have the same count keeps `replacement`'s victim.
- **Then** the victim is replaced as any region victim is, with the cause of
  the allocation:
  - dual: per-present-line ProbeIs, or the masked ProbeI of the
    [region victim probe](#dual-region-victim-probe);
  - sectored: a REGION ProbeI to every agent in any line's mask.

Line entries never compete. In the pool, `replacement` still decides whether
the victim is a line or a region entry (MGD's equal preference), and the count
only chooses among region entries.

The region entry a split is splitting is never a candidate, under `tree_plru`
too. The count does not read the tree, and that entry may have the fewest bits.
Its victim probes would then cover the split's own target, which replacement
probes must never do ([direct forwarding](#direct-forwarding)). Every other
candidate is safe:

- A "Neither" allocation's candidates track other regions.
- A hidden-line allocation may evict the requester's own region entry, as it
  can today. That entry's probes skip the target, whose bit is clear.

The rule changes only which valid region entry is replaced. Probes,
writebacks, causes and publication at Commit are as for any victim, so no
invariant changes. How it combines with the other options:

- **Lazy merge:** a merged bit counts like any set bit.
- **Hashed pool index:** it chooses the set only.
- **Non-inclusive filter:** a hidden copy has a clear bit. It is not counted,
  and it survives the region's eviction.
- **Untracked accelerators:** a set bit over the owner's S copy after a ReadNC
  counts, whether the owner is a CPU or a tracked accelerator. An untracked
  accelerator's request never allocates.
- **Dual region fill:** a filled line's bit counts like any set bit. A fill
  chooses no directory victim.

A new region entry has one bit, so the newest region in a set is the preferred
victim until it gains a second line. That is the rule as stated; nothing guards
against it.

**Fewer lines lost.** One region set of two ways, `round_robin`. G (owner a; G0,
G1 and G2 present) is in way 0, K (owner a; K0) in way 1, and the pointer is at
0. a reads H0, a "Neither" row, and `replacement` names G. With `fewest_lines`,
C = {K}, so K is the victim:

1. ProbeI(K0) to a, then ProbeDone.
2. H takes way 1, and the pointer moves to 0.
3. MemRead, GrantM.

`replacement` would have sent ProbeI(G0), ProbeI(G1) and ProbeI(G2) instead.
a's next read of G1 then hits rather than missing.

**`tree_plru`, W = 4.** The node bits are 0, 0 and 1 (nodes 0, 1 and 2), so
`replacement` names way 0.

- With counts 3, 2, 1 and 1 in ways 0-3, C = {2, 3}. Node 0 points to ways
  0-1, which hold no candidate, so the walk takes ways 2-3. Node 2 points to
  way 3, which is in C: the victim is way 3.
- With counts 3, 1, 1 and 2, C = {1, 2}. Node 0's half holds way 1, so the
  walk follows it. Node 1 points to way 0, not in C, so it takes way 1. Way 2
  ties, but the tree prefers way 1.

**Sectored: lines, not copies.** G has only G0, at S, {a, b}. K has K0 and K1
at M, {a}. G's count is 1 and K's 2, so G is the victim when `replacement`
names K. ProbeI(REGION G) goes to a and to b: two copies go, but only one line.

**A split in the pool.** A three-way, one-set pool under `round_robin` holds G
{G0, G1, G2} in way 0, K {K0} in way 1 and H {H0, H1} in way 2, with the
pointer at 0. b reads K0, a split of K:

1. `replacement` names G. C leaves out K, so C = {H}, and the victim is H.
2. ProbeI(H0) and ProbeI(H1) go to a, with cause `split_replacement`.
3. K0's line entry starts M, {a} in way 2. ProbeS(K0) goes to a, then GrantS.
4. At Commit K's only bit clears, and K is freed.

Had K been a candidate, its one bit would have chosen it, and ProbeI(K0) would
have covered b's target.

## Accelerator-owned regions

Status: **accepted** in [0024](decisions/0024-accelerator-regions.md), dual mode
with two tables or the [shared pool](#shared-pool); implemented; model only (the
RTL rejects `accelerator`). With [`dual_region_owner`](configuration.md#fields)
at `any` none of it applies. [Configuration](configuration.md#fields) lists the
settings it is rejected with. Examples use R = 4, regions G (G0-G3), H (H0-H3)
and K (K0-K3), CPU a and accelerators h and k.

Dual mode gives a region entry to whichever agent misses first in a region with
no entry, and splits a line out when another agent uses it: it detects private
regions as they happen. With `dual_region_owner: accelerator` the requester's
role decides who may own a region entry instead. Accelerator data is tracked
coarsely until another agent uses a line; a CPU's data is always tracked per line.

- **A CPU's "Neither" row.** A CPU's GetS or GetM that finds no line entry for
  the target and no region entry for its region allocates a line entry for the
  target with ordinary line-table replacement (in the pool, a line-type slot),
  starts it in U and applies the [line-mode transition](#demand-transitions):
  MemRead, MemData, then GrantS or GrantM by `read_grant` for a GetS and GrantM
  for a GetM; Commit, CommitAck. A victim's probes, writebacks and
  invalidations have cause `directory_replacement`, as a line-mode allocation's.
  It is not a split: no region entry is found, changed or allocated. An Upgrade
  never takes it: a CPU's S copy always has a line entry, and an Upgrade that
  finds neither entry is an error, as today.
- **Every other row is unchanged.** A CPU's demand that finds a line entry takes
  the line transition, and one that finds an accelerator's region entry splits.
  An accelerator's demand takes the four rows of the
  [dual lookup](#dual-grain-mode).
- **No CPU owns a region entry.** Only "Neither" makes an owner, so the "Region
  entry owned by a" row never serves a CPU, and every CPU copy is covered by a
  line entry: a CPU is registered only by a line transition or a split. So a
  CPU's Upgrade always finds a line entry, and a merge only ever returns a line
  to an accelerator's region.

The row is correct because no agent can hold its target: every copy is
covered, by a line entry or its owner's set bit (under `silent`, registrations
cover more than is held, never less), and there is neither. So no probe is owed
and memory is current, as in line mode's "U / absent" rows. Its victim never
covers the target, which has no entry of either type, so in the pool it needs no
[split exception](#shared-pool). Each line stays tracked by exactly one line
entry or set bit:

- A line only accelerators use stays under its owner's bit until another
  agent's demand splits it out.
- A line a CPU uses first gets a line entry at once; an accelerator's later
  demand joins it (line-entry precedence).
- An accelerator's line that a CPU then uses moves to a line entry by an
  ordinary split.
- With [lazy merge](#lazy-merge), a replaced line entry whose only sharer owns
  the region merges back into it; that owner is always an accelerator.

A region entry still has one owner. A second accelerator's demand for a line no
line entry tracks splits it, as in plain dual mode, so private-region detection
still decides among accelerators; with one accelerator it never acts. A region
entry shared by several accelerators would need a region S state, REGION probes
masked to the region's own lines and a promotion mask in the GrantM, none of
which dual mode has ([0024](decisions/0024-accelerator-regions.md) row 3).

Lazy merge, the pool with `dual_pool_index` `modulo` or `hash`, the
[region victim probe](#dual-region-victim-probe), the
[region victim choice](#region-victim-choice) and every protocol option keep
their rules: a CPU's "Neither" row is a "Neither" allocation for them, and none
depends on which row allocated an entry.

**Invariants.** Dual mode's, and no valid region entry's owner is a CPU.

**Message sequences** (two tables, `read_grant: shared`, `dirty_transfer:
memory`, `upgrade_grant: data`, `notify`):

1. **A CPU's private lines.** a reads G0, then G1: each a GetS that finds
   neither entry; a line entry, MemRead, MemData, GrantS, Commit, CommitAck; G0
   and G1 are S, {a}. a writes G0: a permission miss; GetM; no other sharer, so
   no probe; MemRead, GrantM; G0 M, {a}. Plain dual allocates one region entry
   owned by a, grants M twice, and a's write hits. Under `read_grant: exclusive`
   both grant M; only the entries differ.
2. **An accelerator reads a CPU's line.** a reads G0: S, {a}. h reads G0: the
   line entry takes precedence; MemRead, GrantS, no probe; S, {a, h}. Plain dual
   splits a's region instead: G0's line entry starts M, {a}, and ProbeS(G0) goes
   to a, which holds G0 clean and answers ProbeDone.
3. **A CPU reads an accelerator's line.** h writes H0 and H1: H owned by h. a
   reads H0: a split; H0's line entry starts M, {h}; ProbeS(H0) to h, which sends
   ProbeData (MemWrite, MemAck), keeps S and sends ProbeDone; MemRead, GrantS;
   H0 S, {h, a}; H keeps H1. This is plain dual's sequence.
4. **The row's victim.** One line entry, holding G0 at S, {a, h}. a reads K0,
   whose region K has no entry: a CPU "Neither" row; ProbeI(G0) to a,
   then to h, each answered by ProbeDone, cause `directory_replacement`; K0 S,
   {a}. h's next read of G0 misses with that cause and takes "Neither": a region
   entry G owned by h. a's next read of G0 splits G, and its line allocation
   replaces K0's entry with cause `split_replacement`.
5. **Two accelerators.** h writes H0 and H1 (H owned by h). k reads H1: a split,
   ProbeS(H1) to h, H1 S, {h, k}. k writes H2: a split of a clear bit, H2's line
   entry starts U; GrantM; M, {k}. As in plain dual mode.

## Owner-bypass probe filters

Status: **accepted** in [0012](decisions/0012-probe-filters.md), dual mode
with the owner bypass, and implemented in the model; the resync and the
recently-split filter are implemented in the RTL too
([0003](decisions/0003-line-rtl-interface.md) section 9). The RTL rejects the
bypassed-line filter (model only). There are three options, each off by default, and
they combine:

- the [resync](#resync-at-revocation) (`bypass_resync`);
- the [bypassed-line filter](#bypassed-line-filter) (`bypass_filter_bits`);
- the [recently-split filter](#recently-split-filter) (`split_filter_bits`).

They apply only in dual mode with `owner_bypass_entries` > 0; elsewhere their
fields are inactive, including coarse region mode with the
[region buffer](#region-buffer). With `bypass_resync: none`,
`bypass_filter_bits: 0` and `split_filter_bits: 0` the owner bypass runs
exactly as above. Examples use R = 4, region G = lines G0-G3 (line numbers
0-3), H = lines 4-7, owner a, and another agent b.

A revoked entry treats every clear-bit line as possibly held, so each line b
touches is a split that probes a, often for nothing
([lingering entries](#releases-and-lingering-entries)). The three options
deal with this in different ways:

- the resync makes presence exact at the revocation;
- the bypassed-line filter skips a probe when it proves that a never bypassed
  the line;
- the recently-split filter avoids grants in regions that were recently
  split.

### Held mask

A ProbeDone may carry a **held mask** of R bits for the region of the probe's
address (base aligned to B × R). Bit i is set when the responder held a valid
copy, S or M, of the line at base + i × B when it accepted the probe, before
processing it. The cache computes the mask with the scan it already makes for
the last-line bit. Only the ProbeDone that answers a probe with the
[revoke bit](#split-revocation) carries it, and only with
`bypass_resync: held_mask`.

### Resync at revocation

With `bypass_resync: held_mask`, a split of a granted entry follows
[split revocation](#split-revocation) up to ProbeDone. The line entry starts
M, {owner} and the probe carries the revoke bit, because the directory learns
what the owner holds only from the probe's answer. At Commit:

1. **Line entry.** If the mask's target bit is clear, the owner is removed
   from the published line entry. The grant the line transition chose is
   unchanged. b's GetS gets GrantS and is published S, {b}, or S, {a, b} if
   a held the target. b's GetM is published M, {b} either way.
2. **Region entry.** Its presence bits become the mask with the target's bit
   cleared, and its state becomes none, not revoked. If no bit remains, the
   entry is freed in the same Commit, as [split step 4](#dual-grain-mode)
   frees an empty entry.

From then on the entry follows plain dual rules:

- it is never granted again;
- a release frees it when its bits empty;
- a split probes the owner only on a set bit.

No entry is ever revoked, so the bypass state needs 1 bit (none or granted),
and only granted victims are [swept](#region-replacement-sweep). A lingering
entry is freed at its first split, so ownership can move.

The mask is exact because operations are serialized: the owner has no
operation of its own, and nothing but the probe changes its cache before
Commit. A granted region has no line entries. So each held line other than
the target is covered by its new bit alone, and no other agent holds a line
of the region. The resync only removes registrations of lines the owner does
not hold. A concurrent design would also have to report lines whose bypass
reads are still in flight (HSC's MSHR race, Power et al. §2.2).

### Bypassed-line filter

With `bypass_filter_bits` m > 0, the directory keeps, per agent, a Bloom
filter of m bits over line numbers (address / B), with `filter_hashes`
[hashes](#filter-hash). A line is **absent** from a filter when at least one
of its bits is clear, and **maybe present** otherwise.

- **Insert.** Each bypass MemRead by agent a sets a's bits for its line.
  Nothing waits for this.
- **Skip.** A split of a revoked entry whose target's presence bit is clear
  tests the owner's filter.
  - If the line is absent, the line entry starts as the none rule starts it
    (in U) and the owner is not probed. Only the line entry's start
    changes: the revoked region entry is never freed by the split, as
    [split revocation](#split-revocation) says.
  - If the line is maybe present, [split revocation](#split-revocation)
    applies.

  A granted entry's split always sends its revoke probe. Sweeps, set-bit
  splits and line-entry demands are never filtered.
- **Clear.** When a Commit or ReleaseAck publishes a state in which agent a
  owns no granted or revoked entry, and a owned at least one before it, a's
  filter is cleared. Reset clears every filter.

The skip is safe because the filter over-states the owner's unseen lines:

- An owner's copy that no line entry tracks and no set bit covers comes only
  from a bypass fill, which sets its bits.
- A filter is cleared only when its agent owns no granted or revoked entry.
  Then no unseen line can exist: a sweep invalidated them, a last-line release
  proved there were none, or the resync turned them into bits.
- So the owner does not hold an absent line. No other agent holds it either,
  since it has no line entry.

A false positive sends the probe the bypass sends today. A silent drop leaves
its bits set, which can only cause a false positive. With the resync no entry
is revoked, so the filter never skips.

### Recently-split filter

With `split_filter_bits` m > 0, the directory keeps one Bloom filter of m bits
over region numbers (address / (B × R)), with the same hashes, and a count of
demand Commits.

- **Insert.** The Commit of a split that revokes a granted entry sets the
  region's bits, with or without the resync.
- **Refuse.** A "Neither" allocation whose [grant](#grant) check passes tests
  its region. If it is maybe present, the entry starts in none and its GrantM
  carries no grant bit; the allocation is otherwise unchanged. A failed check
  refuses as before, whatever the filter says. Re-grants of a granted entry
  are not tested.
- **Age.** Each demand's Commit (GetS, GetM or Upgrade; a bypassed miss has
  none) adds one to the count. When the count reaches
  `split_filter_period`, the filter is cleared and the count reset to 0,
  before that Commit's own insert. A demand's grant check comes before its
  Commit, so it sees the filter as it was before the clear. Reset clears the
  filter and the count.

The filter only chooses between two legal starts, granted or none, for an
allocation whose line-table check passed, and none is plain dual mode. A
clear lets through only grants the check already allows.

### Filter hash

Both filters use H3 hashes:

- Hash h, for 0 ≤ h < `filter_hashes`, of a line or region number x is the
  XOR of the 32-bit constants Q[h][j] over every bit j set in x
  (j = 0..31), taken mod m, which keeps its low log2(m) bits.
- That is x times a 32 × 32 matrix over GF(2) whose row j is Q[h][j].
- Q[h][j] is the low 32 bits of output number 32h + j + 1 of splitmix64
  started at seed 0.

[0012](decisions/0012-probe-filters.md) lists the constants and small bucket
values. The model defines them once and the RTL configuration package uses
the same values, so both hash alike.

### Filter interactions

| Feature | Effect |
| --- | --- |
| Combinations | The resync and the recently-split filter are independent. With the resync no entry is revoked, so the bypassed-line filter never skips; it still fills and clears |
| Lazy merge | A merge targets a none or revoked entry, and only a none one with the resync. A merged line has a set bit, so the bypassed-line filter never tests it |
| Shared pool | The resync's free releases a pool slot at Commit; with the resync a region body carries 1 bypass-state bit. A pool split's sweep of another region's entry can end its owner's last granted or revoked entry, and so clear that owner's filter |
| Silent evictions | The held mask leaves out lines the owner dropped silently, so presence is exact at the revocation, and covering again after later silent drops. A silent drop leaves its bypassed-line filter bits set |
| Forwarding | With the resync an unseen dirty target is forwarded as for any split, and its mask bit is set. Nobody holds a skipped line, so nothing forwards |
| Exclusive grant | With the resync, b's GetS of a line a does not hold still gets S and is published S, {b}, so b's write is a permission miss that probes nobody. A bypassed-line filter skip starts the line entry in U, so b's GetS gets M, clean |
| `tree_plru` | The filters touch no replacement state |

### Filter invariants

With the filters on, the [bypass invariants](#invariants) hold, and:

- With the resync, no entry is revoked, and a held mask has no bit set for a
  line a line entry tracks.
- With the bypassed-line filter, every line that agent a holds, that no line
  entry tracks and that no set presence bit covers is maybe present in a's
  filter.
- With the recently-split filter, the demand-Commit count is below
  `split_filter_period`: the Commit that reaches it clears the filter and
  resets the count.

### Filter message sequences

**Resync.** G is granted. a holds G0 (bit set), and G1 dirty and G2 clean
(both unseen). b sends GetS for G1:

1. G1's line entry starts M, {a}; ProbeS(G1, revoke) goes to a.
2. a drops G's tag, sends G1 as ProbeData (MemWrite, MemAck), keeps S, and
   sends ProbeDone with mask {G0, G1, G2}.
3. MemRead, MemData, GrantS; b reads and sends Commit.
4. The directory publishes G1 at S, {a, b} and G in none with G0 and G2
   present, and sends CommitAck.

b's GetM for G3 is then a plain split of a clear bit: G3 starts in U, with no
probe; MemRead, GrantM; M, {b}. Without the resync it would send an empty
ProbeI.

Had a held only G1, G's bits would be empty at step 4 and G would be freed.
b's next miss in G would then allocate G with owner b, refused a grant while
G1's line entry lives.

**Skip and false positive** (m = 8, 2 hashes). a bypassed G0 (line 0, buckets
0 and 0) and H0 (line 4, buckets 7 and 7), so a's bits 0 and 7 are set, and G
is revoked.

- b's GetM for G2 (line 2, buckets 4 and 1) finds it absent: G2 starts in U,
  with no probe.
- b's GetM for G1 (line 1, buckets 7 and 0) finds it maybe present, although
  a never bypassed G1. ProbeI(G1) goes to a, which answers only a ProbeDone.

**Refused grant.**

1. b's GetS for G1 revokes a's grant and sets G's bits in the recently-split
   filter.
2. Later, G's entry and G1's line entry are replaced.
3. a's GetS for G0 takes "Neither". The line-table check passes and the
   filter hits.
4. G starts in none, the GrantM carries no grant bit, and a's later misses in
   G go to the directory.

Once `split_filter_period` demand Commits have cleared the filter, the same
allocation is granted.

## Sectored region entries

Status: **accepted** in [0010](decisions/0010-sectored-region.md), region
mode, and implemented in the model and the RTL (the RTL with its
[subset](configuration.md#rtl-subset)'s options). With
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
- **Replacement.** The region table picks the victim as in region mode, or
  with `region_victim_choice: fewest_lines` by the
  [region victim choice](#region-victim-choice). The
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
- **Owner bypass, region buffer and region fill.** None. The
  [bypass](#owner-bypass) hands out a dual region's permission, and the
  [buffer](#region-buffer) and the [fill](#region-fill) a coarse region's; a
  sectored entry has no region permission.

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
  counts lines and the other regions, and the model-only
  [table searches](metrics.md#table-searches), which line mode counts in
  `directory_line_probes` and sectored entries in `directory_region_probes`,
  and the model-only entry counts
  ([occupancy](metrics.md#occupancy-allocation-and-requester-role-counters):
  the live-entry sums and the allocations), for the same reason.
- With `region_lines: 1` and the region table given the line table's entries
  and ways, the whole run is equal, replacements included, under either
  `region_victim_choice` (every entry then has one line, so the
  [region victim choice](#region-victim-choice) keeps `replacement`'s
  victim); line mode's
  line-table peak, evictions, table searches, live-entry sum, allocations and
  empty victims appear under the region table's names. The region run also
  sorts its victims into `region_victim_cached_lines`, which line mode leaves
  at 0, and `oracle_region_private_misses` and `cached_regions_live_sum` count
  regions of each run's own `region_lines`.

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

## Region buffer

Status: **accepted** in [0011](decisions/0011-region-buffer.md), coarse region
mode, implemented in the model and the RTL
([0003 section 8](decisions/0003-line-rtl-interface.md#8-region-buffer)). With `owner_bypass_entries` at 0,
or with [sectored entries](#sectored-region-entries), none of it applies and
region mode runs exactly as above.

A region-mode agent remembers the region permission each grant gives it, and
serves its own data misses in such a region straight from memory, like the
region buffer of HSC (Power et al., MICRO 2013, §4). The directory is
unchanged: a coarse entry already names every agent with permission. Examples
use R = 4, region G = lines G0-G3, agents a and b.

### Buffer state

Each agent has a table of `owner_bypass_entries` entries in
`owner_bypass_ways` ways, with the [owner bypass](#state)'s table rules: set =
region number mod sets, `replacement`, capacity victims dropped silently, and
reset clears it. An entry ("the tag") is a valid bit, the region base and a
permission bit, S or M. A tag is touched when it is installed or upgraded and
on each miss it serves.

### Buffer install

- A GrantS installs an S tag. A coarse GrantS always publishes S with the
  requester in the mask, and the requester holds no tag for the region, since
  a tag would have served the read.
- A GrantM, with or without data, installs an M tag, or upgrades the
  requester's S tag to M in place, taking no new way. A coarse GrantM always
  publishes M, {requester}.
- With `dirty_transfer: forward`, a FwdData that takes a grant's place counts
  as that grant: S for a GetS, M for a GetM.

No message carries a grant bit: the grant type is the permission.

### Buffer bypass path

On a data miss (target I) the cache first releases any victim, then checks its
table. On a tag hit:

- an S tag serves a READ miss: MemRead, MemData, install S;
- an M tag serves a READ or WRITE miss: MemRead, MemData, install M and clean,
  as the M, a row would, then perform the access.

The MemRead carries the requester and its next transaction ID. The operation
completes there: no GetS or GetM, grant, Commit or CommitAck, and the
directory, its replacement state included, sees nothing. A WRITE miss under an
S tag, every permission miss and every tag miss go to the directory as usual.

The release comes first because of the last-line bit: if the victim is a's
last line of G, its release removes a from G's mask and drops the tag (below),
and the miss must then go to the directory.

### Losing buffer permission

- A REGION-scope ProbeS downgrades the target's M tag to S.
- A REGION-scope ProbeI, from a demand or a region replacement, drops the tag.
- A region-mode release whose last-line bit is set drops the tag as it is
  sent.
- A release with the bit clear and a silent eviction keep the tag: the
  registration stays, and so does the tag.

### Buffer invariant

Checked after every record, beside region mode's checks: a tag with
permission P at agent a implies that its region's entry registers a with at
least P. For M, a is the owner; for S, a is in the mask.

The rules keep the tag's permission equal to a's region permission (an S tag
only with the region S, an M tag only with M, {a}). A bypassed miss is
therefore a lookup that the directory would answer with no probe and no state
change: S, Q with a in Q gives GrantS and stays S, Q, and M, a gives GrantM.
Memory is current for the target in both, because an S region has no M copy,
and in M, {a} only a may hold lines and it lacks this one.

### Buffer interactions

| Feature | Effect |
| --- | --- |
| Silent evictions | The tag stays with the stale registration; a probe that finds nothing still drops or downgrades it |
| Exclusive grant | A lone reader gets GrantM and an M tag, so its later misses in the region install M |
| Forwarding | A forwarded grant installs the tag as above. Bypass reads never forward |
| Upgrades | Upgrades never bypass; the GrantM upgrades the tag, and promotion applies as usual |
| `tree_plru` | Bypassed misses do not touch the region entry, so an active region looks idle and is replaced sooner, which drops its tags |

### Buffer message sequences

**A read, then a bypassed read.** G has no entry. a reads G0: GetS, MemRead,
MemData, GrantS; a installs G0 S and an S tag; Commit; G is published S, {a};
CommitAck. a reads G1: tag hit, MemRead, MemData, install S.

**A write under the S tag.** a writes G2: GetM; G is S, {a}, so no probe;
MemRead, GrantM; a promotes G0 and G1, installs and writes G2, and upgrades its
tag to M; Commit; G is published M, {a}. a's next miss in G, read or write, is
served by the tag and installs M clean.

**Another agent's read.** b reads G3: GetS; ProbeS(REGION G) to a; a writes
back its dirty lines, makes them S, downgrades its tag, and sends ProbeDone;
MemRead, GrantS; b installs an S tag; G is published S, {a, b}. Both now serve
their read misses in G from memory; the next write by either goes to the
directory, whose ProbeI(REGION G) drops the other's tag.

## Region fill

Status: **accepted** in [0014](decisions/0014-region-fill.md) for coarse
region mode and in [0020](decisions/0020-dual-region-fill.md) for
[dual mode](#dual-region-fill), implemented in the model only
([RTL subset](configuration.md#rtl-subset)). With
[`region_fill: none`](configuration.md#fields) none of it applies.

With `region_fill: region`, a grant of region permission also brings the
region's other lines into the requester's cache, so their first use hits.
Examples use R = 4, region G = lines G0-G3, agents a and b.

### Fill trigger and lines

In coarse region mode a fill follows every GrantS and GrantM to the
requester, with or without data, and a FwdData that takes its place; dual
mode's trigger is [below](#dual-region-fill). A bypassed miss (no grant) and a hit
never fill. The fill lines are the region's lines other than the target, in
address order, that the requester does not hold in any state. They are
installed S after an S grant (a GrantS, or a clean FwdData for a GetS) and M
and clean after an M grant.

Memory is current for each of them: the grant came after the demand's probes
and writebacks, nothing else runs until the fill ends, an S region has no M
copy, and in M, {a} only a may hold the line, and a lacks it.

### Fill plan and victims

The requester plans the fill when it installs the grant, before Commit, and
carries it out after CommitAck: the directory accepts one request at a time,
so a victim's release cannot go during the demand. For each fill line in
address order:

1. Choose a way by the cache's allocation rule, as for any install
   ([Cache behavior](#cache-behavior): `round_robin` scans from its pointer
   for an invalid way, `tree_plru` takes the first invalid way, and either
   otherwise picks its replacement victim).
2. If the chosen way holds a valid line of the region being filled, skip the
   line; nothing changes.
3. Otherwise the line is planned, and the set is updated as an install would
   update it (`round_robin` advances past the way, `tree_plru` touches it), so
   later lines see the choice.

After CommitAck, for each planned line in order: release the victim as for any
miss (PutS or PutM with the usual last-line bit, then ReleaseAck, or a silent
drop), then MemRead and MemData with the requester's next transaction ID, then
install. The operation completes after the last install.

The plan is exact, because every victim lies outside the region and
releasing it changes nothing the plan read. The skip protects the
registration: in a cache of one slot holding G0, a fill of G1 would evict
G0, a's last line of G, and that release (last-line bit set) would remove a
from G's mask just before G1 arrived.

### Fill message sequence

**An S grant.** G has no entry. a reads G0: GetS, MemRead, MemData, GrantS; a
installs G0 S, performs the read, and plans G1, G2 and G3 into free ways;
Commit; G is published S, {a}; CommitAck. Then three times: MemRead, MemData,
install S. a's reads of G1-G3 hit.

### Dual region fill

Status: **accepted** in [0020](decisions/0020-dual-region-fill.md), dual mode
with two tables or the [shared pool](#shared-pool); implemented in the model
only. It is rejected in two combinations:

- With the [owner bypass](#owner-bypass), whose bypass reads already serve the
  owner's misses in its region.
- With the [non-inclusive filter](#non-inclusive-line-directory), whose
  hidden S copies have no line entry, so the exclusion mask below cannot name
  them.

A dual region entry gives its owner every line of the region that no line
entry tracks. So a fill follows the GrantM of the two region rows of the
[dual lookup](#dual-grain-mode), "Neither" and "Region entry owned by a", with
or without data; the Upgrade of a [merged](#lazy-merge) S line is included. A
line-entry grant, a split's grant and a hit never fill. The region rows send
no probe, so no FwdData fills.

- **Exclusion mask.** The region row's GrantM carries R bits. Bit i is set
  when a line entry tracks line i of the region. The directory finds these
  with R line-table searches; in the pool it searches after the allocation's
  victim is removed. The target's bit is always clear. This is not the
  exclusion mask of a [region victim probe](#dual-region-victim-probe) or
  [sweep](#region-replacement-sweep), which is the complement of the presence
  vector.
- **Fill lines.** The region's lines other than the target, in address
  order, that the requester does not hold in any state and whose mask bit is
  clear. They are installed M and clean.
- **Plan.** As in region mode ([plan and victims](#fill-plan-and-victims)).
  The requester's Commit carries an R-bit fill mask that names exactly the
  planned lines. At Commit the directory sets the target's presence bit and
  each bit the fill mask names. A fill mask that names the target or a masked
  line is an error. So is one that names a line whose presence bit is already
  set, under `notify`: the owner held a line it planned to fetch. Under
  `silent` that is legal, because the bit may be stale.
- **After CommitAck.** For each planned line, the requester releases its
  victim by the dual rules, then sends MemRead, receives MemData and installs
  the line. A PutS or PutM clears the victim's bit or follows the line rule,
  and a region entry left with no bit is freed; a silent drop sends nothing.

With the fill on, every region-row GrantM and its Commit carry their masks,
even when nothing is filled. The directory cannot see which lines the
requester holds, and the requester cannot see which lines line entries track.

**Memory is current for each fill line.** A fill line has no line entry, so
only the region's owner may hold it. In the owner's row that owner is the
requester, which lacks the line. In "Neither" the region had no entry, so no
agent may hold the line. In the pool, a "Neither" allocation can evict a line
entry of its own region. That victim is probed before the grant, and the mask
is computed after, so its line becomes a fill line.

**Registration.** Under `notify` registration stays exact: the bits set are
the lines installed, because the plan is exact. Under `silent` a fill line may
have a stale set bit, which stays set.

**The mask is a rule, not a choice.** Line entries outlive region entries.
Suppose b's write left G1 at M, {b}, dirty, and G's region entry was later
replaced. Then a reads G2:

1. "Neither" allocates G. The searches find G1's line entry, so the GrantM
   carries mask {G1}.
2. a plans G0 and G3, and its Commit carries fill mask {G0, G3}.
3. G is published with G0, G2 and G3. Then CommitAck.
4. Two MemReads follow, and a installs G0 and G3.

Without the mask, a would install G1 M from memory, which lacks b's write,
beside b's dirty copy.

**Cost.** A filled line has a set bit. So another agent's first access to it
is a split that probes the owner ([split](#dual-grain-mode) step 2). Without
the fill, that split would start the line entry in U and send no probe. A
region victim also invalidates the filled line with the other present lines.

**Other options.** Lazy merge, the pool and its index, the
[region victim probe](#dual-region-victim-probe) and `silent` combine
unchanged: a filled line's bit is an ordinary set bit.

## Non-inclusive line directory

Status: **accepted** in [0013](decisions/0013-non-inclusive.md), line mode and
dual mode's line entries; implemented in the model and the RTL
([0003 section 10](decisions/0003-line-rtl-interface.md#10-non-inclusive-line-directory)). With
[`hidden_filter_buckets`](configuration.md#fields) at 0 none of it applies.
With it above 0, line and dual mode require `clean_eviction: notify`, and dual
mode also requires `owner_bypass_entries: 0` and `region_fill: none`. Region
mode (coarse or sectored, with or without the [region buffer](#region-buffer))
and software mode ignore both filter fields, which are still validated, and
check nothing else against them. Examples use agents a and b, lines X and Y.

A replaced S line entry may leave its copies in the caches. The directory
counts them in a small filter, and a later miss that finds no entry asks
every other agent whether it holds the line, then rebuilds an exact entry.
This is the approach of Flask (Menezo et al., HPCA 2015, §III.A-B) and Rainbow
(Menezo et al., arXiv 2002.03944, §3.2-3.4), adapted to one operation at a
time.

### Hidden copies and the filter

- **Filter.** H = `hidden_filter_buckets` counters of c =
  `hidden_filter_counter_bits` bits, all 0 at reset. Line X's counter is
  number (X / B) mod H.
- **Hidden copy.** An agent's valid copy of a line that has no line entry
  and is not covered by a set presence bit of a dual region entry that agent
  owns. Each counter holds exactly the number of hidden copies of its lines.
- **Hiding.** When line-table replacement (in the pool, any allocation)
  picks a valid line entry as its victim: first [lazy merge](#lazy-merge),
  if on and it applies; otherwise, if the entry is S and its counter plus the
  number of agents in its mask is at most 2^c - 1, the entry is **hidden**:
  no probe, the counter grows by that number, and the slot is reused.
  Otherwise, an M entry or an S entry that would overflow its counter, the
  victim gets ProbeI to every holder as in
  [Capacity and replacement](#capacity-and-replacement). Dual region entries
  are never hidden. The overflow check reads the counter as it stands when
  the victim is chosen, before the transaction's decrements at Commit
  ([search](#search) step 4).

Only S entries hide, so a hidden copy is always clean S: memory is current
for it, and its holder cannot write it without a request.

### Search

A demand that finds no line entry (in dual mode, and no set presence bit
for its target) reads its target's counter at the lookup, before any victim
of its own allocation is handled. If the counter is 0, nobody holds a hidden
copy of the target and the "U / absent" rows of
[Demand transitions](#demand-transitions) apply. If it is above 0, the
demand **searches**:

1. Allocate a line entry by ordinary replacement (its victim may be hidden,
   merged or probed) and start it in U.
2. Send a LINE-scope probe for the target to every agent except the
   requester, in agent-ID order: ProbeS for a GetS, ProbeI for a GetM or an
   Upgrade. Each ProbeDone carries **held**: the responder had the target
   when the probe arrived. Let Q be the agents that answered held.
3. Grant, and publish at Commit:

| Request from a | Grant | State after commit |
| --- | --- | --- |
| GetS, Q not empty | Read target; GrantS | S, Q ∪ {a} |
| GetS, Q empty | As the "U / absent" GetS rows for `read_grant` | S, {a} or M, {a} |
| GetM | Read target; GrantM | M, {a} |
| Upgrade | GrantM without data | M, {a} |

4. At Commit the target's counter falls by the size of Q, plus 1 if the
   requester's own copy was hidden: an Upgrade, or a GetM with its held bit
   set (a write to an S copy under `upgrade_grant: data`).

Every copy a search reaches is a hidden S copy, so it returns no ProbeData
and never forwards. An Upgrade, or a GetM with held, that finds no line
entry and whose counter is 0 is an error: its S copy has no coverage.

Why the entry is exact: a search asks every other agent, so its mask names
every holder. A line entry therefore never coexists with hidden copies of
its line, and every rule that reads a mask (the S-to-M rows, the exclusive
grant, lazy merge) stays correct. That is also why a GetS searches, though
granting S beside S copies would be safe on its own.

### Non-inclusive releases

A PutS that finds no line entry, and in dual mode is not the owner's release
of a line whose presence bit is set, is a **hidden release**: the releaser's
copy was hidden. Its counter must be above 0, or the run stops with an
error; it falls by 1, and the directory sends ReleaseAck. A PutM that finds
no line entry and no set bit stays an error, since hidden copies are clean.

Counters fall only on these confirmed removals: a hidden release, a search
ProbeDone with held, and the requester's own hidden copy at a search. A
silent drop would never be confirmed, which is why `silent` is rejected.

### Non-inclusive dual rows

With the filter on, dual mode's [lookup](#dual-grain-mode) becomes:

| Found | Target bit | Counter | Action |
| --- | --- | --- | --- |
| Line entry | — | any | Line transition |
| Region entry owned by a | set | any | As today |
| Region entry owned by a | clear | 0 | As today |
| Region entry owned by a | clear | > 0 | Hidden-line allocation |
| Region entry owned by b != a | set | any | Split, as today |
| Region entry owned by b != a | clear | 0 | Split, as today |
| Region entry owned by b != a | clear | > 0 | Split whose line transition is the search |
| Neither | — | 0 | As today |
| Neither | — | > 0 | Hidden-line allocation |

A **hidden-line allocation** is the search with a new line entry; it does
not change or allocate a region entry and is not a split. Its victim's cause
is `split_replacement`, as for a split's line-table victim. A split that
searches keeps split steps 1, 2 and 4 (it starts U, since the bit is clear)
and is counted as a split; it may now be an Upgrade, from a hidden copy.
Rows with the target bit set need no search: a presence bit is set only by
the region row or "Neither" with counter 0, or by a merge of an exact line
entry, so no hidden copy of a set-bit line exists. In the pool a split keeps
its exception; a hidden-line allocation may evict the requester's own region
entry, whose victim probes (per present line, or one masked
[region victim probe](#dual-region-victim-probe)) never cover the target, whose bit is
clear.

An Upgrade or a PutS that finds no line entry is handled by the region entry
when that entry is the requester's own with the target's bit set (a merged
line, or the owner's release); otherwise it is a hidden copy's.

"As today" is for a requester that holds no copy of the target. An Upgrade,
or a GetM with held, reports the requester's own S copy: it is legal in the
"Line entry" row, in the row for a's own entry with the bit set, and in the
three rows that search. In the other four rows (counter 0, or b's entry with
the bit set) it is an error, since nothing covers that copy.

### Non-inclusive invariants

These replace the coverage line of
[verification](#reset-errors-and-verification) when the filter is on:

- Every cached copy is covered by its line entry's mask, by its owner's set
  presence bit, or is a hidden copy.
- Every hidden copy is S and clean.
- Each counter equals the number of hidden copies of its lines and is at
  most 2^c - 1.
- No hidden copy exists of a line that has a line entry or a set presence
  bit.

Unchanged: line-entry registration is exact under `notify`, M excludes any
other copy, at most one dirty holder.

### Non-inclusive message sequences

One line entry, 4 counters of 2 bits; X is in counter 0 and Y in counter 1.

**Hide.** X is S, {a, b}. a reads Y, which has no entry and counter 0: the
victim X fits (0 + 2 ≤ 3), so nothing is sent, counter 0 becomes 2, and Y's
entry is allocated: MemRead, GrantS, Y at S, {a}. Both copies of X stay.

**Search with the requester's copy** (`upgrade_grant: data`). b writes X,
which it holds in S: GetM with held. No entry, counter 0 is 2: allocate (Y's
entry is hidden, counter 1 becomes 1); ProbeI(X) to a; a invalidates and
sends ProbeDone with held; MemRead, GrantM; b writes and sends Commit; X is
published M, {b}, counter 0 falls by 2 (a, and b's own copy); CommitAck.
Without the held bit counter 0 would stay at 1 for good. Under
`permission` b sends Upgrade and gets GrantM without data; the counts are
the same.

**Hidden release.** a replaces Y: PutS, no line entry, counter 1 is 1: it
becomes 0; ReleaseAck.

**Overflow.** With 1-bit counters, the first hide of X, S, {a, b} would need
2 > 1: the victim gets ProbeI at a and at b, as today.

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
only the trace ordering and perform no extra cache maintenance, except that
a HANDOFF to an untracked accelerator under `accel_coherence: self_invalidate` drops its
copies in the range ([untracked accelerators](#untracked-accelerators)), and
that with `range_policy: trace` the steps below apply to the range's
software-range lines ([range policies](#handoff-over-ranges)).
Software mode:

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

## Broadcast mode

Status: **accepted** in [0018](decisions/0018-broadcast-mode.md); implemented
in the model; model only (the RTL rejects it). `mode: broadcast` has no
directory. Every request goes to an ordering point at memory, which probes
every other cache and collects their answers: home-snoop broadcast, as in
AMD's Opteron without a probe filter and HSC's Broadcast protocol (Power et
al., MICRO 2013). This is standard practice, not a project simplification. A
bus-based snooping system orders requests on the bus instead and combines the
answers into one response, so these message counts are higher than a bus would
send. It is the baseline CGCT and HSC measure against. Examples use agents a,
b and c.

The ordering point is the directory endpoint of
[Logical interfaces](#logical-interfaces-and-backpressure) (A in the byte
encoding), with every message and rule there, but it keeps no entries. Caches
behave as in line mode.

- **Probes.** A GetS sends ProbeS, and a GetM or Upgrade sends ProbeI, to all
  A - 1 other agents in agent-ID order, whatever they hold. Each is a
  LINE-scope demand probe for the target line that names the requester. Each
  cache handles it as in line mode: ProbeS takes an M copy to S and returns a
  dirty line, ProbeI returns a dirty line and invalidates, and with
  `dirty_transfer: forward` a dirty target goes to the requester as FwdData
  ([Direct forwarding](#direct-forwarding)). Each answers one ProbeDone with
  the **held** bit set when it had a valid copy of the target when the probe
  arrived. A cache without the target answers ProbeDone with held clear and
  changes nothing. A ProbeDone with the forwarded bit set also means held,
  since only a holder forwards.
- **Grant.** After every ProbeDone and MemAck, the ordering point grants as
  [Demand transitions](#demand-transitions) would, with the agents that
  answered held as the holders:

  | Request from a | Answers | Action | a installs |
  | --- | --- | --- | --- |
  | GetS | some held | Read target from memory; GrantS. If a holder forwarded the target, its FwdData (clean) takes the grant's place: no read, no grant | S |
  | GetS | none held, `read_grant: shared` | Read target from memory; GrantS | S |
  | GetS | none held, `read_grant: exclusive` | Read target from memory; GrantM | M, clean |
  | GetM | any | Read target from memory; GrantM. If a holder forwarded the target, its FwdData (dirty) takes the grant's place: no read, no grant | M |
  | Upgrade | any | GrantM without data | M |

  The requester installs the grant (or FwdData), performs the access and sends Commit; the
  ordering point sends CommitAck. Nothing is published: there is no state.
  Holders end as line mode's probes leave them, S after ProbeS and I after
  ProbeI.
- **Releases.** A dirty victim sends PutM; the ordering point writes it
  (MemWrite, MemAck) and sends ReleaseAck, as in line mode. A clean victim is
  dropped without a message, whatever `clean_eviction` says, since there is no
  entry to update.
- **HANDOFF** does nothing, as in every hardware mode.

`read_grant`, `dirty_transfer` and `upgrade_grant` stay active. The directory
size and way fields, `region_lines`'s use for tracking and `clean_eviction` are
inactive, and every directory option is an input error
([configuration](configuration.md#fields)).

**Correctness.** Every copy is covered trivially, since nothing is registered,
and M excludes other copies because a GetM or Upgrade invalidates every other
cache. Against line mode: line mode at a budget that evicts no entry probes
the agents its entry names; broadcast probes those and every other agent, which
holds nothing and answers without changing state. Under `notify` line mode's
set is exact, so the held answers are its holders and every cache and memory
state after each record is line mode's. Under `silent` with
`read_grant: shared` that still holds, since a stale registration only adds an
empty probe. Under `silent` with `exclusive` it does not: a GetS that finds
only a stale registration gets S in line mode, but M in broadcast, where no
cache answers held.

**Message sequence** (A = 3, `read_grant: exclusive`, `dirty_transfer:
memory`, `upgrade_grant: data`, line X):

1. a reads X, which no cache holds: GetS; ProbeS(X) to b and to c, each
   answering ProbeDone with held clear (2 empty probes); MemRead, MemData;
   GrantM; a installs M, clean, reads, and sends Commit; CommitAck.
2. b writes X: GetM; ProbeI(X) to a, which invalidates and answers held, and
   to c, which answers held clear (1 empty probe); MemRead, MemData; GrantM; b
   writes; Commit, CommitAck.
3. b replaces X, dirty: PutM; MemWrite, MemAck; ReleaseAck. Had X been clean,
   nothing would be sent.

## Untracked accelerators

Status: **accepted** in [0017](decisions/0017-accelerator-coherence.md);
implemented in the model, `uncached` in line, region, dual and software mode and
`self_invalidate` in line, region and dual mode; model only (the RTL rejects
every value but `tracked`). With
[`accel_coherence: tracked`](configuration.md#fields) none of it applies and
every agent's cache is tracked, as above. The other two values apply to the
accelerator agents (`cpu_agents` .. A - 1) after the first
`tracked_accel_agents` (K, 0 by default), so they need at least one: these are
the **untracked** accelerators. CPUs and the first K accelerators keep tracked
caches ([together](#tracked-and-untracked-accelerators-together),
[0023](decisions/0023-mixed-accelerators.md)). Every untracked accelerator of a
run has the same value. They run in line mode, coarse region mode and dual mode; in software
mode `uncached` is non-coherent DMA (below) and `self_invalidate` is
rejected; [configuration](configuration.md#fields) lists the other settings
they are rejected with. Examples use CPUs a and b, untracked accelerator g,
line X.

These are the usual alternatives to a tracked accelerator cache. `uncached` is
Cohmeleon's coherent DMA: no cache, and the directory recalls tracked copies,
CPUs' and tracked accelerators'.
`self_invalidate` is Spandex's GPU coherence: a write-through cache that
drops its own copies at synchronization.

### Accelerator requests

- **Registration.** The directory never registers an untracked accelerator:
  masks, owners and presence bits name CPUs and tracked accelerators only. An
  untracked accelerator's request allocates no entry, so it never causes a
  directory replacement.
- **ReadNC.** The directory looks the target up as for a GetS and sends the
  probes a GetS from an agent that holds nothing would send, by the mode's
  scope: ProbeS to an M holder (LINE scope in line mode, REGION scope for a
  coarse region entry), none to S holders or for an absent entry. The holder
  returns a dirty line (ProbeData; the directory writes it, MemWrite, MemAck)
  and ends S, as after that GetS, and its entry becomes what that GetS would
  leave without the requester: M, {b} becomes S, {b}. Then MemRead, MemData,
  and DataNC with the line.
- **WriteNC.** The directory sends the probes a GetM from an agent that holds
  nothing would send: ProbeI to every registered holder, in agent-ID order, by
  the mode's scope. Each holder returns a dirty line (ProbeData, MemWrite,
  MemAck) and invalidates. An entry whose mask empties is freed, as after any
  invalidation. Then the directory merges the bytes into memory: MemRead,
  MemData, MemWrite with the merged line, MemAck; then AckNC. A holder's dirty
  line (a CPU's or a tracked accelerator's) is written first, so memory ends
  with the accelerator's bytes over the holder's, matching trace order.
- **Completion.** There is no grant, Commit or CommitAck. The directory
  publishes the changed entries when it sends DataNC or AckNC, and the
  accelerator's record completes when it accepts that response.
- **No forwarding.** A ReadNC's or WriteNC's probe names no requester, so
  under `dirty_transfer: forward` too a dirty holder sends ProbeData, not
  FwdData, and its ProbeDone's forwarded bit is clear: one data path, through
  memory.
- **Lookups.** Each ReadNC and WriteNC is a demand lookup: it searches the
  tables a GetS or GetM of its mode searches and touches the entries it finds,
  as any demand lookup does.
- **Dual mode.** A target with a line entry follows the line rules above. A
  target with no line entry and no set presence bit has no copy (only a
  region's owner may hold its lines, and a clear bit says it does not), so
  neither request probes. For a target whose presence bit is set:
  - a WriteNC sends a LINE-scope ProbeI to the owner, as a GetM's split
    would; the owner returns a dirty line and invalidates, the bit is
    cleared, and a region entry with no bit left is freed. No line entry is
    allocated.
  - a ReadNC sends a LINE-scope ProbeS to the owner, as a GetS's split would;
    the owner returns a dirty line and keeps S, and the bit stays set. The
    directory cannot tell S from M under a bit, so every ReadNC to a set bit
    probes, and an owner already in S answers with ProbeDone alone. Like the
    WriteNC, it is not a split: no line entry is allocated. A set
    bit then has [lazy merge](#lazy-merge)'s meaning, whatever `dual_merge`
    says: the owner alone may hold the line, in S or M. The owner's later
    write to that S line is a permission miss whose GetM or Upgrade is
    answered by the "Region entry owned by a" row, as for a merged line, and
    the [variant invariants](#variant-invariants) for `dual_merge: lazy`
    apply. The meaning holds for every set bit of the run, a region a tracked
    accelerator owns included, since a ReadNC can leave any owner S.

### `uncached`

An untracked accelerator has no cache. Every READ sends ReadNC and takes its bytes from
the DataNC line; every WRITE sends WriteNC. Nothing is installed.
`accel_cache_lines` is inactive but validated. HANDOFF does nothing in
hardware modes: tracked copies, CPUs' and tracked accelerators', stay coherent
through the probes above.

### `self_invalidate`

An untracked accelerator's cache has the configured geometry and `replacement` and holds
valid lines with no permission state and no dirty bit, like a software cache.
A hit and a fill touch the way.

| Record | Accelerator's copy | Action |
| --- | --- | --- |
| READ | valid | Return local bytes; no request |
| READ | absent | Drop the set's victim, if every way is valid, with no message (it is never dirty and nothing tracks it); ReadNC; install the DataNC line valid; read |
| WRITE | valid | Update the copy's bytes in place and touch the way; WriteNC with the same bytes |
| WRITE | absent | WriteNC; nothing is allocated (no-write-allocate) |

A HANDOFF whose consumer is an untracked accelerator invalidates every valid line of
that accelerator in the range, in address order, with no message, before it
completes. Any other HANDOFF, one to a tracked accelerator included, does
nothing in hardware modes. Every write
reaches memory before its AckNC, so an accelerator never holds data that
memory lacks.

A copy can be stale: a tracked agent's later write does not reach it, since the
directory does not know it exists. That is legal only under the handoff
contract software mode relies on
([software baseline](#software-baseline-and-explicit-handoff)). The HANDOFF
that orders a producer's writes before the accelerator's reads drops the
accelerator's copies of the range, so its next read misses and fetches current
data with ReadNC, whose ProbeS first recalls a tracked agent's dirty line. A trace that
breaks the contract fails on the byte scoreboard as a stale read. Only traces
that satisfy software mode's two handoff rules may run `uncached` or
`self_invalidate`.

### Software mode with `uncached`

Non-coherent DMA. Untracked accelerators have no cache and read and write memory
directly: a READ is MemRead and MemData; a WRITE is a read-modify-write,
MemRead, MemData, MemWrite with the merged line, MemAck. CPUs and the tracked
accelerators keep their software caches. A HANDOFF applies the [software steps](#software-baseline-and-explicit-handoff)
to its agents that have a cache: such a producer flushes (step 2), and such a
consumer is checked (step 1) and invalidates (step 3); an untracked
accelerator producer has nothing to flush and an untracked consumer nothing to
invalidate.

### Tracked and untracked accelerators together

With `tracked_accel_agents` K > 0 ([0023](decisions/0023-mixed-accelerators.md)),
accelerators `cpu_agents` .. `cpu_agents` + K - 1 are tracked and the rest
untracked, so a run holds both, for example a GPU-like cache beside a DSA-like
engine (Cohmeleon's per-accelerator modes). Each accelerator follows its own
kind: a tracked accelerator's cache is a hardware-mode cache like a CPU's
(GetS, GetM, Upgrade, PutS, PutM; registered and probed), and an untracked one
follows the sections above. No message or transition is new. A ReadNC or
WriteNC sends the probes a GetS or GetM from an agent that holds nothing would
send, so it probes a tracked accelerator's copy exactly as a CPU's: ProbeS to an
M holder, ProbeI to every holder, by the mode's scope, never forwarded. In
dual mode a tracked accelerator owns regions like a CPU, and its set bits have
lazy merge's meaning like every bit of the run. In software mode with
`uncached`, the tracked accelerators have software caches and the HANDOFF steps
apply to them. Examples add tracked accelerator h.

### Accelerator invariants

Checked after every record, with the other hardware-mode checks:

- No directory entry registers an untracked accelerator: no mask bit, owner or
  presence bit names one.
- Under `uncached`, every untracked accelerator's cache is empty.
- Under `self_invalidate`, no untracked accelerator line is dirty. Those lines
  are outside the coverage, M-exclusion and S-equals-memory checks, as software
  caches are: such a line may differ from memory and may sit beside a tracked
  agent's M copy. The caches of CPUs and tracked accelerators keep every check,
  with "any other valid copy" read as any other tracked agent's copy. The byte
  scoreboard checks every accelerator read.

### Accelerator message sequences

Line mode, `dirty_transfer: memory`.

1. **Read of a CPU-dirty line.** X is M, {a}, dirty at a. g reads X: ReadNC;
   ProbeS(X) to a; a sends ProbeData (MemWrite, MemAck), keeps X in S, and
   sends ProbeDone; MemRead, MemData; DataNC. X is published S, {a}. Under
   `uncached` g keeps nothing; under `self_invalidate` g installs X valid.
2. **Write to a line two CPUs share.** X is S, {a, b}. g writes 4 bytes of X:
   WriteNC; ProbeI(X) to a, then to b, each invalidating and sending
   ProbeDone; MemRead, MemData, MemWrite, MemAck; AckNC. X's entry is freed.
3. **Write-through to a held line** (`self_invalidate`). g holds X valid and
   no CPU holds X. g writes X: g updates its copy; WriteNC; no probe; MemRead,
   MemData, MemWrite, MemAck; AckNC.
4. **HANDOFF to the accelerator, then its read** (`self_invalidate`). g holds
   X valid. a writes X: GetM, MemRead, MemData, GrantM, Commit, CommitAck; X
   is M, {a}, dirty at a, and g is not probed. HANDOFF from a to g over X: g's
   copy is invalidated, with no message. g reads X: a data miss with cause
   `self_invalidation`; ReadNC; ProbeS(X) to a, which sends ProbeData
   (MemWrite, MemAck), keeps S and sends ProbeDone; MemRead, MemData; DataNC;
   g installs a's bytes. Without the HANDOFF, g's read would hit its stale
   copy and fail on the scoreboard.
5. **A ReadNC of a tracked accelerator's line** (K = 1). h writes X: GetM,
   MemRead, MemData, GrantM, Commit, CommitAck; X is M, {h}. g reads X: ReadNC;
   ProbeS(X) to h; h sends ProbeData (MemWrite, MemAck), keeps X in S, and
   sends ProbeDone; MemRead, MemData; DataNC with h's bytes. X is S, {h}.
6. **A WriteNC over a tracked accelerator's dirty line** (K = 1). X is M, {h},
   dirty at h. g writes 4 bytes of X: WriteNC; ProbeI(X) to h, which sends
   ProbeData (MemWrite, MemAck), invalidates and sends ProbeDone; X's entry is
   freed; MemRead, MemData, MemWrite with g's bytes over h's, MemAck; AckNC.
7. **A HANDOFF to a self-invalidating accelerator beside a tracked one**
   (`self_invalidate`, K = 1). g holds X valid; X is S, {h}. h writes X: GetM;
   no probe, since only h is registered; X is M, {h}. HANDOFF from h to g over
   X: g's copy is invalidated with no message, and h keeps X M. g reads X: a
   data miss with cause `self_invalidation`; ReadNC; ProbeS(X) to h, which sends
   ProbeData and keeps S; DataNC with h's bytes. A HANDOFF to h would do
   nothing: h's copy is tracked.

## Coherence policy per address range

Status: **accepted** in [0021](decisions/0021-range-policy.md); implemented in
the model; model only (`dgc_cfg_sv` and `dgc_open` reject `range_policy:
trace`). With [`range_policy: none`](configuration.md#fields) none of it applies:
the trace's declarations are ignored and every line takes the run's mode.

With `range_policy: trace`, each address range has one of three policies,
declared in the trace's [`POLICY` lines](trace-format.md#policy-declarations):

- **hardware** (every undeclared line): the run's directory mode tracks it, as in
  the rest of this document;
- **software**: no directory tracks it; every cache handles it as a software-mode
  cache does, and HANDOFF keeps it correct;
- **uncached**: CPUs' copies are tracked as hardware lines are; accelerators reach
  it only with ReadNC and WriteNC, as under `accel_coherence: uncached`.

This is per-page coherence as real systems set it: CXL bias per 4 KB page, the
per-page decisions of Selective GPU Caches, and CtXnL's strict coherence for
metadata beside a node-private primitive for record data. A line's policy is fixed
for the run, a project simplification: real systems change page attributes at run
time with a flush and a TLB shootdown. `trace` runs in line mode, coarse region mode
and dual mode; [configuration](configuration.md#fields) lists the settings it is
rejected with. Examples use CPUs a and b, accelerator g, R = 4, a software range S
(lines S0-S3, one region), an uncached range U (U0-U3) and hardware regions H and K.

### Ranges and regions

In region and dual mode every declared range starts and ends on a region boundary,
or the run is an input error before replay. So every region is wholly one policy: no
region entry, presence bit, REGION-scope probe, sweep or last-line bit involves two
policies. Line mode takes any line-aligned range. A region of two policies would
need its own rules: a coarse REGION ProbeI for a hardware line would otherwise also
write back and invalidate a software-range line of the same region.

### Software-range lines

Every agent's cache, CPU or accelerator, holds a software-range line as a software
cache does: valid or invalid, with a dirty bit and no permission state. A READ or
WRITE of a valid copy hits, and a WRITE sets dirty; there are no permission misses.
A miss takes a way by `replacement` (a hit and a fill touch the way), releases the
victim (below), then sends MemRead, receives MemData, installs the line clean and
performs the access. There is no directory lookup, grant, Commit or probe, and
`read_grant`, `dirty_transfer`, `upgrade_grant` and `clean_eviction` do not apply.

No directory entry ever tracks a software-range line, so no probe, directory
replacement or sweep reaches one. Its memory is written only by its own victim
write-backs and HANDOFF flushes. A retained copy may be stale, as in software mode;
the [handoff contract](#software-baseline-and-explicit-handoff) keeps every read
current.

### Uncached-range lines

A CPU's READ or WRITE of an uncached-range line follows the hardware rules of the
run's mode. An accelerator's READ sends ReadNC and its WRITE sends WriteNC, as in
[accelerator requests](#accelerator-requests), and nothing is installed. So no
accelerator cache holds an uncached-range line, and no entry registers an
accelerator for one: in region and dual mode an uncached region's entry is allocated
only by a CPU. Accelerators keep tracked caches for every other line. In dual mode a
set presence bit of an uncached region has [lazy merge](#lazy-merge)'s meaning,
whatever `dual_merge` says, as under `accel_coherence` other than `tracked`: a
ReadNC of an uncached region's present line leaves the owner S under its bit, and
the [variant invariants](#variant-invariants) for `dual_merge: lazy` apply to
uncached regions. A hardware region keeps `dual_merge`'s meaning. With no
accelerator (`cpu_agents` equal to `agent_count`) an uncached range is tracked
exactly as a hardware one.

### Victims

A cache victim follows its own line's policy, not the requester's. A hardware or
uncached-range victim sends PutS or PutM, or is dropped under
`clean_eviction: silent`, as in [cache behavior](#cache-behavior). A
software-range victim is written to memory if dirty (MemWrite, MemAck), and
otherwise dropped with no message, whatever `clean_eviction` says.

### HANDOFF over ranges

A HANDOFF does nothing to the hardware and uncached-range lines of its range, as in
every hardware mode. To the range's software-range lines it applies the
[software steps](#software-baseline-and-explicit-handoff) 1-4, in address order:
it is rejected before any change if the consumer holds a dirty software-range line
in the range; it writes the producer's dirty ones and keeps them clean; and it
invalidates the consumer's. A consumer's dirty hardware line in the range is
legal. A HANDOFF whose range holds no software-range line does nothing.

### Range policy invariants

Checked after every record, with the mode's checks restricted per line:

- No line entry tracks a software-range line, and in region and dual mode no region
  entry covers a software range.
- Software-range copies are outside coverage, M exclusion and S equals memory, as
  software caches are; at most one cache holds a software-range line dirty.
- No accelerator cache holds an uncached-range line, and no mask bit, owner or
  presence bit names an accelerator for one.
- In dual mode a set presence bit may cover the owner's S copy only in an uncached
  region of a run with an accelerator, or anywhere with `dual_merge: lazy`; in a
  hardware region, or any region of a run with no accelerator, with
  `dual_merge: none` a present line is M, as without range policies.
- Every hardware and uncached-range line keeps every check of the mode, the
  untracked accelerator section's for uncached ranges included.

### Range policy message sequences

Line mode, `dirty_transfer: memory`.

1. **Two disciplines in one cache.** a writes S0: a miss; MemRead, MemData; a
   installs S0 and writes it, dirty. a writes H0: GetM, MemRead, MemData, GrantM,
   Commit, CommitAck; `H0 M{a}`. HANDOFF a to g over S: a's S0 is written (MemWrite,
   MemAck) and kept clean; g holds nothing to invalidate. g reads S0: a miss; MemRead,
   MemData; g installs a's bytes. g writes S0: a write hit, no message; a's clean S0
   is stale now, which is legal. HANDOFF g to a over S: g's S0 is written and a's is
   invalidated. a reads S0: a data miss with cause `software`; MemRead, MemData; g's
   bytes. Without that HANDOFF a's read would hit its stale copy and fail on the
   scoreboard. No entry ever names S0.
2. **A victim of each policy** (one set of two ways). a holds S0 dirty and H0 M
   dirty. a writes H1, and the victim is S0: MemWrite, MemAck, with no directory
   message; then GetM for H1. a writes S1, and the victim is H0: PutM, MemWrite,
   MemAck, ReleaseAck; then MemRead and MemData for S1.
3. **An uncached range in dual mode.** a writes U0: "Neither", region U owned by a
   with U0's bit set. g reads U0: ReadNC; U0's bit is set, so a LINE ProbeS to a,
   which sends ProbeData (MemWrite, MemAck), keeps U0 in S and sends ProbeDone;
   MemRead, MemData, DataNC. U0's bit stays set over a's S copy. a writes U0: a
   permission miss answered by the "Region entry owned by a" row, with no probe.

## Mode switching

Status: **accepted** in [0025](decisions/0025-mode-switching.md); implemented in
the model only (the RTL rejects it). With `mode_switch_window` N above 0, one run
uses line, region and dual mode in turn. The records are cut into windows of N
from seq 0, HANDOFFs included (the [time series](metrics.md#time-series-and-event-log)'
windows at `timeseries_every` N), and window i runs the mode of letter i of
`mode_schedule`: `l` line, `r` region, `d` dual. Windows past the word's end keep
its last letter; the first letter names `mode`. The schedule is fixed before the
run, as a driver writing a mode register would set it (Cohmeleon, MICRO 2021); the
directory decides nothing. This is a project mechanism for measuring what a
change of granularity costs, not a reproduction of a published design. Examples
use agents a and b, region G = G0-G3, `notify`.

**Tables.** A line window uses `directory_line_entries`, a region window
`directory_region_entries`, a dual window `switch_dual_line_entries` and
`switch_dual_region_entries`; every mode uses `directory_line_ways` and
`directory_region_ways`. Only one mode's tables are live at a time
([storage](metrics.md#mode-switch-counters)).

**The recall.** Before the first record of a window whose letter differs from the
previous window's, the directory recalls every entry of the active mode. In table
order (line, then region) and slot order, each valid entry is removed as a
replacement victim of its mode is ([Capacity and replacement](#capacity-and-replacement)),
with no allocation after it:

- a line entry (line mode, or a dual line entry): a LINE ProbeI to each agent of
  its mask, in agent-ID order; a valid U entry is freed with no probe;
- a coarse region entry: a REGION ProbeI to each agent of its mask, in agent-ID
  order;
- a dual region entry: one LINE ProbeI to the owner per present line, in address
  order.

Each holder answers as to any ProbeI: ProbeData for each dirty line in scope, which
the directory writes to memory (MemWrite, MemAck), then invalidation and one
ProbeDone. The probes name no requester and never forward. Each entry's ProbeDones
and MemAcks complete before the next entry's probes, with one memory operation at
a time. No message, field or state is new; the recall is the one new transition. Its
messages belong to no demand transaction (the model gives them no transaction key).
The ID field is unused (zero in the reference encoding); the directory accepts no
request during a recall, so a response can only answer the recall's outstanding
probe. A real directory would tag them with an ID of its own. Under `silent` a stale registration's ProbeI finds nothing and is answered by
ProbeDone alone.

After the recall no cache holds a valid line and every table is empty: every cached
copy was registered (the options under which one can be unregistered are rejected,
below), every registration was probed, and every dirty line was written to memory.
The new mode's tables start as at cold reset, replacement state included; the
caches keep their replacement state, since probes touch nothing. Then the window's
first record issues in the new mode. The recall is part of that record: it is
counted with it ([mode switch counters](metrics.md#mode-switch-counters)). A recall
is not a replacement: it frees entries without allocating one, so no eviction is
counted.

**Message sequence** (line to region, N = 2, `mode_schedule: lr`):

1. a writes G0 and reads G1 in line mode: G0 M{a}, dirty, in slot 0; G1 S{a} in
   slot 1.
2. Recall, before seq 2: ProbeI(G0) to a; a sends ProbeData(G0); MemWrite, MemAck;
   a invalidates G0 and sends ProbeDone. ProbeI(G1) to a; a invalidates G1 and sends
   ProbeDone. The line table is empty and a holds nothing.
3. b reads G0 in region mode: GetS; no region entry, so G is allocated; MemRead
   returns a's bytes; GrantS; Commit, CommitAck. G S{b}.
4. a reads G0: GetS; row "S, Q / GetS": MemRead, GrantS; G S{a, b}. In either fixed
   mode this read hits; here it is a data miss of cause `mode_switch`.

**Invariants.** At the boundary there is no entry and no cached copy, so no line has
two trackers, no presence bit is set, memory holds every completed write, and no
copy is stale. From there the window runs from the state cold reset gives, except
memory contents and the caches' replacement state, which no invariant reads, so
each window's invariants are its mode's. Entries track disjoint lines, so the
recall's order changes no outcome.

**Scope.** `mode` must be `line`, `region` or `dual`. Rejected, naming the field
([configuration](configuration.md#fields)), because each leaves copies no entry
registers or makes a window's mode a variant: the owner bypass and the region
buffer, the non-inclusive filter, `accel_coherence` other than `tracked`,
`range_policy: trace`, lazy merge, the shared pool, `region_victim_probe: region`,
`region_victim_choice: fewest_lines`, `region_fill: region`, sectored region
entries and [accelerator-owned regions](#accelerator-owned-regions); and the runner's
`--cxl-traffic` and `--event-log`. A rebuild that converts
entries from one mode to another is not used: every pair of modes needs probes for
some entries, and a rebuild needs both layouts live at once
([0025](decisions/0025-mode-switching.md) row 6).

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

- Per line, in hardware modes (broadcast included), M excludes any other valid copy; S data equals
  memory.
- All cached copies are covered by directory permissions in hardware modes,
  or with the non-inclusive filter counted as hidden copies
  ([its invariants](#non-inclusive-invariants)). Broadcast mode has no
  directory, so it has no coverage check. Untracked accelerator copies under
  `accel_coherence: self_invalidate` are exempt from this check and the one
  above ([accelerator invariants](#accelerator-invariants)), and so are
  software-range copies under `range_policy: trace`
  ([range policy invariants](#range-policy-invariants)).
- In broadcast mode no directory state exists to check; its checks are the
  per-line ones above, the one dirty holder below, and the cache structure.
- With `clean_eviction: notify`, in line and region modes, every agent in a
  valid entry's mask holds at least one line of that tracked unit. Sectored
  region entries replace the region-mode checks with
  [their invariants](#sectored-invariants).
- In dual mode, no line is tracked by both a line entry and a presence bit and
  every valid region entry has a set presence bit; with
  [accelerator-owned regions](#accelerator-owned-regions) no region entry's
  owner is a CPU. With `notify`, registration
  is also exact: every registered agent holds the line. The owner bypass
  replaces these with [its invariants](#invariants), the dual variant
  adds [its own](#variant-invariants), the probe filters add
  [theirs](#filter-invariants), and the non-inclusive filter
  [its own](#non-inclusive-invariants).
- With [mode switching](#mode-switching), after each recall no cache holds a
  valid line and every table is empty.
- With the [region buffer](#region-buffer), every tag also satisfies
  [its invariant](#buffer-invariant).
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
