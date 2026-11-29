# Model interfaces

Public C++17 interfaces are in `dgc/`: [config.hpp](dgc/config.hpp) defines the
configuration and parser error type; [trace.hpp](dgc/trace.hpp) defines typed
records and the whole-trace parser. Both parsers throw `dgc::InputError`.

The configuration parser accepts all four mode names, and every valid
configuration runs. A configuration is validated once: `parse_config` validates
what it returns, and `CoherenceModel`'s constructor validates one built in code. `parse_trace` validates all records before returning; it has no
callback that could return only the valid part of a rejected trace.
`validate_record` requires an already
validated configuration and does not check sequence order.

Both parsers reject a bare CR, and the final line may omit its line terminator. A
flat-config value line has no trailing whitespace.

Addresses and geometry use 64-bit unsigned values. Sequence/agent/peer IDs and
seed use 32 bits. A READ's optional
value is an extra expectation, checked by the byte scoreboard alongside its
independent store history.

Keep simulator headers and implementation details out of standalone interfaces.
Document units, ownership of data, and completion/ordering behavior.

## Coherence operations

[coherence_model.hpp](dgc/coherence_model.hpp) defines `CoherenceModel`, `StepResult`, logical
events, and `ModelSnapshot`. Construct from a validated configuration in any
mode, including every setting of the protocol options of
[0007](../../docs/decisions/0007-realism-pass.md). The snapshot holds
one cache per agent; every cache and table stores slot set × ways + way and a
`ReplacementState` per set (a `round_robin` pointer or `tree_plru` node bits;
see [the protocol](../../docs/protocol.md#capacity-and-replacement)).
`find_cache_slot` searches one line's set, and `plru_victim`/`plru_touch` are
the tree rules on one set's bits. `apply` accepts the next consecutive sequence number
from zero and completes all release/probe/writeback/grant/commit work before
returning. Hits and HANDOFF also advance the sequence number. HANDOFF produces no
events in hardware modes; in software mode it flushes and invalidates, and its
rule 1 check throws `InputError` before any change. Software mode keeps an empty
directory, and every valid software line is M (valid, writable).

`read_bytes` are in increasing address order. Expected READ literals remain
runner assertions; the core returns actual data. Snapshots are independent
copies. Memory stores only lines that have been written back; absent lines read
as zero. A dirty cache line holds newer bytes than memory, so checking the latest
data requires using those cache bytes in place of memory bytes.

Events carry kind, cause, cache participant, aligned byte address, optional
requester/ID key, data origin, and the transaction's aligned target line.
ProbeS/ProbeI/ProbeDone use the tracked unit base; data and cache-line changes
use the actual line address. Memory-event `agent` is the requester;
probe/return-event `agent` is the holder. Local hit/miss classifications have no
transaction key. Releases use their own key; replacement probes inherit the
triggering demand's key but use directory-replacement cause and victim address.
DirtyWriteback counts a dirty line once; PutM/ProbeData and MemWrite describe
separate logical transfers. FwdData's `agent` is the holder that sends it, and
the ProbeDone after it has `forwarded` set; a forwarded demand has no grant or
memory read. An Upgrade's GrantM has no data source. A silent eviction is
SilentEviction then Invalidate, both `cache_replacement` with no transaction key.
The owner bypass adds bookkeeping events, none of them messages (each is
described in the header): BypassFill after a bypass read's MemRead and MemData,
BypassGrant after the GrantM that carries the grant bit, BypassGrantRefused,
BypassRevoke (cause `coherence` for a split, the allocation's replacement cause
for a region victim), BypassSplitProbe, BypassUnseenRelease and BypassTableEvict. A
sweep is a ProbeI with `sweep` set at the region base; a demand's
`found_region_bypassed` says its region entry was granted or revoked. With the
bypass on, each `RegionEntry` has its `bypass` state and the snapshot one
`BypassTable` per agent (empty otherwise).
Lazy merge adds LineMerge (a line-entry victim folded into its sharer's region
entry, no message) and UnmergedVictim (a one-sharer victim probed instead),
each before the victim's DirectoryEvict. With the shared pool, `directory` and
`dual_regions` are the pool's two entry types, both P slots long, at most one
valid per slot, with `directory_replacement` the pool's replacement state.
These are synchronous events, not cycle counts.

`InputError` rejects malformed/out-of-order records before mutation. Internal
failures throw `ModelError` and abort the current run; subsequent apply/snapshot
requires `reset`. Reset discards dirty data and clears all state, IDs, and
replacement state. External counters and scoreboard must be reset by their owner too.
`validate_snapshot` checks that cache permissions, directory entries, and memory
agree after an operation. It is independent of the code that changes those
states. The byte scoreboard separately checks data against the trace's writes.

## Replay, scoreboard, counters, result

[scoreboard.hpp](dgc/scoreboard.hpp): `ByteScoreboard` derives expected bytes
only from completed trace WRITEs. Per record it checks completion metadata,
snapshot invariants, every returned read byte, the trace's literal expectation,
and then architectural memory (dirty cache bytes over backing memory, zero when
absent) on every model-resident or store-touched line. Mismatches throw
`ModelError` naming seq, check, byte address, and expected/actual bytes.

[metrics.hpp](dgc/metrics.hpp): `Metrics` accumulates the shared line/region
`Counters` from completed `StepResult`s; each field has one increment source.
It also keeps the model-only counters: each agent's latest change to every line
it has held, which gives each miss its cause (an S fill is classified at its
GetS from `found_entry` and the read grant), and the demand lookups whose
`found_entry`, `found_region_owner` and `found_region_present` show the
requester already had region permission that the lookup would not change,
and the dual lookups that find the requester's own region entry.
These stay out of `counter_values`, so the DPI never compares them.
[replay.hpp](dgc/replay.hpp): `replay` validates configuration, mode, and the
whole record vector before running a fresh core, scoreboard, and collector; it
returns counters, completed count, and final snapshot only if every record
passes. [result.hpp](dgc/result.hpp): `write_result_json` emits the raw
version 1 result JSON (see [metrics](../../docs/metrics.md#model-result-format-v1)).
