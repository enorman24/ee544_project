#pragma once

#include "dgc/trace.hpp"

#include <map>

namespace dgc {

using Bytes = std::vector<std::uint8_t>;

class ModelError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class CacheState { I, S, M };
enum class DirectoryState { U, S, M };
// A directory victim takes its allocation's cause: SplitReplacement for a dual
// split's or hidden-line allocation's line entry (in the shared pool its victim
// may be a region entry), DirectoryReplacement for every other allocation, a
// CPU's "Neither" line entry under accelerator-owned regions included. Software is software mode's
// memory traffic and its HANDOFF flushes and invalidations. Prefetch is the
// region fill's memory reads, and no line counter's cause: a fill's victims are
// CacheReplacement.
enum class Cause { Coherence, CacheReplacement, DirectoryReplacement, SplitReplacement, Software, Prefetch };
enum class DataSource { None, Memory, Cache };
// Region mode's single table is the region table; dual mode has both.
enum class DirectoryTable { Line, Region };

// Logical accepted/completed work, not simulated ready/valid cycles. Byte
// payloads live in cache/memory snapshots, not duplicated in the event log.
enum class EventKind {
    ReadHit, WriteHit, DataMiss, PermissionMiss,
    GetS, GetM, PutS, PutM, ProbeS, ProbeI, ProbeData, ProbeDone,
    MemRead, MemData, MemWrite, MemAck, GrantS, GrantM,
    ReleaseAck, Commit, CommitAck, Invalidate, Downgrade, DirtyWriteback,
    DirectoryAllocate, DirectoryFree, DirectoryEvict,
    // Dual mode, at Commit: Split names the requester; PresenceTransfer names the
    // owner whose presence bit became the new line entry's M state.
    Split, PresenceTransfer,
    // Upgrade is a demand message (upgrade_grant: permission). FwdData names its
    // sender, the holder (dirty_transfer: forward). SilentEviction marks a clean
    // victim replaced with no message (clean_eviction: silent); its Invalidate follows.
    Upgrade, FwdData, SilentEviction,
    // Owner bypass bookkeeping, none of them messages. BypassFill: a data miss
    // served by a bypass read, at its install. BypassGrant: the GrantM carried
    // the grant bit. BypassGrantRefused: a "Neither" allocation started in none
    // because a line entry tracks a line of the region. BypassGrantFiltered: a
    // "Neither" allocation whose line-table check passed started in none because
    // the recently-split filter hit. BypassRevoke: a granted
    // entry revoked, by a split (cause coherence, at Commit) or as a region-table
    // victim (cause directory_replacement). BypassSplitProbe: a split probed the
    // owner although the target's presence bit was clear. BypassUnseenRelease: an
    // owner release accepted with the presence bit clear. BypassTableEvict: a
    // valid tag dropped from a full bypass-table set; its line is the region base.
    // BypassFilterSkip: a split of a revoked entry started its line entry in U
    // because the owner's bypassed-line filter said the target is absent (agent:
    // the owner, at Commit). BypassFilterClear: a Commit or ReleaseAck published
    // that agent owns no granted or revoked entry, after it owned one, and its
    // bypassed-line filter was cleared.
    // The region buffer emits only BypassFill and BypassTableEvict.
    BypassFill, BypassGrant, BypassGrantRefused, BypassGrantFiltered, BypassRevoke, BypassSplitProbe,
    BypassUnseenRelease, BypassTableEvict, BypassFilterSkip, BypassFilterClear,
    // Lazy merge bookkeeping, not messages; each names the victim line entry's
    // one sharer and its line, and its DirectoryEvict follows. LineMerge: the
    // victim was folded into the sharer's published region entry instead of
    // probed. UnmergedVictim: no published region entry of the sharer covers
    // the line, so the victim was probed.
    LineMerge, UnmergedVictim,
    // Region fill bookkeeping, not a message: a fill line installed, after its
    // MemData. target_line is the demand's target, and found_entry the demand
    // lookup's, which classifies an S fill line as it classified the target.
    PrefetchFill,
    // Non-inclusive filter bookkeeping, not messages; each names the requester
    // or releaser. HiddenVictim: a line-entry victim hidden instead of probed
    // (holders: its mask), before its DirectoryEvict. HiddenOverflow: an S victim
    // probed because its counter had no room (holders: its mask), before its
    // probes. HiddenRelease:
    // a PutS that found no coverage, before its ReleaseAck. HiddenSearch: at the
    // Commit of a demand that searched (holders: the agents that answered held;
    // held: the requester's own copy was hidden). HiddenLineAllocation: at the
    // same Commit, a dual search that is not a split.
    HiddenVictim, HiddenOverflow, HiddenRelease, HiddenSearch, HiddenLineAllocation,
    // Untracked accelerators (docs/protocol.md, Untracked accelerators). Uncached
    // is a local outcome, like ReadHit: an accelerator READ or WRITE that is
    // neither a hit nor a miss. ReadNC and WriteNC are its requests to the
    // directory, DataNC and AckNC their responses. SelfInvalidation, not a
    // message: a HANDOFF to a self-invalidating accelerator dropped its line
    // (agent: the accelerator).
    Uncached, ReadNC, WriteNC, DataNC, AckNC, SelfInvalidation
};

struct TransactionKey {
    std::uint32_t requester{};
    std::uint32_t id{};
};

// One line of a sectored region entry: U is an empty mask with M clear, S a
// nonempty mask with M clear, M one mask bit with M set.
struct LineBits {
    std::uint32_t mask{};
    bool m{};
};
inline DirectoryState line_state(const LineBits& bits) {
    return bits.m ? DirectoryState::M : bits.mask != 0 ? DirectoryState::S : DirectoryState::U;
}

struct DirectoryEntry {
    bool valid{}; // Invalid and valid U are distinct.
    std::uint64_t base{}; // Base address of the tracked unit, which is one line in line and dual modes.
    DirectoryState state{DirectoryState::U};
    std::uint32_t mask{};
    // A valid sectored region entry's R lines in address order, its only state:
    // state stays U and mask 0. Empty in every other entry and in invalid slots.
    std::vector<LineBits> lines;
};

struct Event {
    EventKind kind{};
    Cause cause{Cause::Coherence};
    std::uint32_t agent{}; // Cache participant; memory events name the requester.
    std::uint64_t line{}; // Aligned byte address, including replacement victims.
    std::optional<TransactionKey> transaction; // Absent for local cache outcomes.
    DataSource data_source{DataSource::None}; // Origin of data, where applicable.
    std::uint64_t target_line{}; // Triggering target, distinct from a probed/victim line.
    DirectoryTable table{DirectoryTable::Line}; // Set on DirectoryAllocate/Free/Evict.
    bool empty_probe{}; // ProbeDone: the target held no valid line in the probe's scope.
    bool forwarded{}; // ProbeDone: the holder sent the target line in FwdData.
    // GetS/GetM/Upgrade: what the demand lookup found. The requester's own cache
    // victim is released first, which can change or free that entry; the lookup
    // comes before any directory replacement, allocation or split. found_entry
    // is the line- or region-mode entry for the target's unit (in dual mode, its
    // line entry; with sectored entries, the target line's bits as a line entry
    // for that line); found_region_owner is the owner of a dual region entry for the
    // target's region, and found_region_present that entry's presence bit for
    // the target. A region buffer's BypassFill also carries found_entry: the
    // region entry the skipped lookup would have found, read without a search.
    std::optional<DirectoryEntry> found_entry{};
    std::optional<std::uint32_t> found_region_owner{};
    bool found_region_present{};
    // ProbeI: a REGION-scope ProbeI whose header carries an R-bit exclusion
    // mask: the owner bypass's sweep or the region victim probe.
    bool sweep{};
    // GetS/GetM: the dual region entry found is granted or revoked, so a split
    // starts its line entry M, {owner} whatever the presence bit says, unless
    // the bypassed-line filter skips it (U, so a GetS gets S only under shared).
    bool found_region_bypassed{};
    // PutS/PutM: the last-line-in-region bit, which releases carry in region
    // mode and in dual mode with the owner bypass; false elsewhere.
    bool last_line{};
    // ProbeDone: the answer to a revoke probe under the resync, whose header
    // carries the owner's R-bit held mask.
    bool held_mask{};
    // With the non-inclusive filter: a GetM's held bit (the requester holds the
    // target in S), a search ProbeDone's (the responder had the target), and
    // HiddenSearch's (the requester's copy was hidden). In broadcast mode, every
    // ProbeDone's (the responder had the target) unless it is forwarded, which
    // implies held.
    bool held{};
    // HiddenVictim, HiddenOverflow and HiddenSearch: a mask of agents, bit a for agent a.
    std::uint32_t holders{};
    // WriteNC: the record's size in bytes, its payload.
    std::uint64_t write_size{};
    // DirectoryEvict: the lines the victim tracked of which an agent it
    // registered held a valid copy when its replacement began (docs/metrics.md,
    // Occupancy, allocation and requester-role counters).
    std::uint64_t cached_lines{};
    // DirectoryEvict: a dual region entry's allocation removed the victim. A
    // victim's cause cannot tell, since a CPU's line allocation under
    // accelerator-owned regions has the region allocation's cause.
    bool region_allocation_victim{};
    // With the dual region fill: a region row's GrantM carries its exclusion
    // mask (bit i: a line entry tracks line i of the region), and that
    // transaction's Commit its fill mask (the lines planned). R bits, even all
    // clear; empty on every other event.
    std::vector<bool> region_mask{};
    // Part of a mode switch's recall (docs/protocol.md, Mode switching), whose
    // events have no transaction key and come before the record's own.
    bool recall{};
};

// Tag searches of one directory table by the work they serve (docs/metrics.md,
// Table searches). In the dual pool, searches for a line entry count as the line
// table's and searches for a region entry as the region table's.
struct TableSearches {
    std::uint64_t demand{}, release{}, internal{};
};

// A skewed pool's allocations by how they took their slot, and the candidates
// their walks expanded (docs/metrics.md, Skewed pool counters). A record makes
// at most one pool allocation.
struct PoolWalk {
    std::uint64_t free_slot{}, free_slot_after_move{}, victim{}, victim_after_move{}, expansions{};
};

struct StepResult {
    std::uint32_t seq{};
    std::uint32_t agent{};
    Op op{};
    Bytes read_bytes; // Address order; empty for writes and HANDOFF.
    std::vector<Event> events;
    // Region mode's one table is the region table.
    TableSearches line_searches{};
    TableSearches region_searches{};
    // The region victim choice evicted another region entry than the one the
    // replacement policy named (docs/metrics.md, Region victim choice counters).
    bool region_victim_changed{};
    PoolWalk pool_walk{};
    // The record's byte range, which the range policy counters classify.
    std::uint64_t address{};
    std::uint64_t size{};
    // The record opened a window of a new mode, so a recall ran first.
    bool mode_switch{};
};

// Software caches have only valid and dirty bits, and any valid line may be
// written, so every valid software line is M. A self-invalidating accelerator's
// line is valid with no permission and never dirty; it is held as clean S.
struct CacheLine {
    CacheState state{CacheState::I};
    bool dirty{};
    std::uint64_t line{};
    Bytes data;
};

// Victim-choice state of one cache or directory table, kept per set. Slot
// set * ways + way holds a way of set set. Only the configured policy's vector
// is sized; the others are empty.
struct ReplacementState {
    std::vector<std::size_t> next_way; // round_robin: each set's next way.
    // tree_plru: W - 1 node bits per set of W ways; set s's node n is
    // tree[s * (W - 1) + n]. Node 0 is the root, and node n's children are
    // 2n + 1 (the lower-numbered half of its ways) and 2n + 2.
    std::vector<bool> tree;
    // tree_plru in a skewed pool, least-recent touch (docs/protocol.md, Skewed
    // pool): each slot's stamp, the counter's value at its last touch, and the
    // counter. The tree is then empty.
    std::vector<std::uint64_t> stamps;
    std::uint64_t touch_counter{};
};

// tree_plru on one set's node bits: the way they point to, and the update that
// makes every node on way's path point away from it. W is a power of two.
std::size_t plru_victim(const std::vector<bool>& tree, std::size_t set, std::size_t ways);
void plru_touch(std::vector<bool>& tree, std::size_t set, std::size_t ways, std::size_t way);

// The way of set the policy names if only the ways eligible marks (at least
// one) may be victims (docs/protocol.md, Region victim choice): round_robin's
// first eligible way at or after the set's pointer, cyclically; tree_plru's
// walk that follows each node's bit unless that half holds no eligible way.
// With every way eligible, both give the unrestricted victim.
std::size_t victim_among(const ReplacementState& state, Replacement policy, std::size_t set, std::size_t ways,
                         const std::vector<bool>& eligible);

struct CacheSnapshot {
    std::vector<CacheLine> slots; // Slot set * cache_ways + way.
    ReplacementState replacement;
};

// Owner bypass state of a dual region entry. None: every dual rule holds.
// Granted: the owner may hold the tag and "unseen" lines, whose presence bits
// are clear; no line entry tracks a line of the region. Revoked: the tag is
// gone, but unseen lines may remain. The resync never revokes, so it uses only
// None and Granted.
enum class BypassState { None, Granted, Revoked };

// Dual mode: a set presence bit means the owner holds that line in M (with
// lazy merge, untracked accelerators or in an uncached range, in S or M) and no line entry tracks it,
// so the entry needs no state or sharer mask.
struct RegionEntry {
    bool valid{};
    std::uint64_t base{};
    std::uint32_t owner{};
    std::vector<bool> presence; // One bit per line in address order; always R bits.
    BypassState bypass{BypassState::None};
};

// One agent's owner bypass table or region buffer: a valid bit and a region
// base per slot, set = region number mod sets. The region buffer adds the tag's
// permission bit, M (m set) or S; the owner bypass leaves it clear.
struct BypassTag {
    bool valid{};
    std::uint64_t base{};
    bool m{};
};
struct BypassTable {
    std::vector<BypassTag> slots; // Slot set * owner_bypass_ways + way.
    ReplacementState replacement;
};

// Tables index sets by unit number mod sets: the line number in caches and the
// line table, the region number in the region table; the dual pool may hash
// instead (table_set), or be skewed (pool_row). With the dual shared pool,
// directory and dual_regions are the pool's two entry types: each has the
// pool's P slots, slot i holds a valid entry in at most one of them, and
// directory_replacement is the pool's one state per set (a skewed pool's
// stamps).
struct ModelSnapshot {
    std::vector<CacheSnapshot> caches; // One per agent.
    std::vector<DirectoryEntry> directory; // The line table in dual mode.
    ReplacementState directory_replacement;
    std::vector<RegionEntry> dual_regions; // Empty outside dual mode.
    ReplacementState dual_region_replacement; // Empty outside dual mode and with the pool.
    std::map<std::uint64_t, Bytes> memory; // Absent lines contain zeroes.
    // One per agent. Wraps at 2^32, like the RTL's counter; no trace comes close.
    std::vector<std::uint32_t> next_transaction_id;
    std::uint64_t next_seq{};
    // One per agent with the owner bypass or the region buffer on; empty otherwise.
    std::vector<BypassTable> bypass_tables;
    // The recently-split filter's split_filter_bits bits over region numbers, and
    // the demand Commits since its last clear; empty and 0 with the filter off.
    std::vector<bool> split_filter;
    std::uint64_t split_filter_commits{};
    // The bypassed-line filters, one per agent of bypass_filter_bits bits over
    // line numbers; empty with the filter off.
    std::vector<std::vector<bool>> bypass_filters;
    // The non-inclusive filter's hidden_filter_buckets counters, line X's being
    // number (X / B) mod H; empty with the filter off.
    std::vector<std::uint32_t> hidden_counters;
    // The trace's policy declarations, fixed for the run; they apply only with
    // range_policy: trace.
    std::vector<PolicyDeclaration> policies;
};

// The non-inclusive filter counter of line, a line address (filter on).
inline std::size_t hidden_bucket(const Config& config, std::uint64_t line) {
    return static_cast<std::size_t>(line / config.line_bytes & (config.hidden_filter_buckets - 1));
}

// Bucket of H3 hash hash of a line or region number x in a filter of bits
// buckets, a power of two (docs/protocol.md, Filter hash): the XOR of
// Q[hash][j] over the set bits j < 32 of x, mod bits. The probe filters use
// hashes 0 and 1; a skewed pool's way w uses hash w.
std::uint64_t filter_bucket(std::uint64_t x, std::size_t hash, std::uint64_t bits);
// The set of unit number u (a line or region number) in a table of sets sets:
// u mod sets, or with PoolIndex::Hash, which only the dual pool uses
// (docs/protocol.md, Pool index), pool_row(u, sets, 0). Not for a skewed pool.
std::uint64_t table_set(PoolIndex index, std::uint64_t u, std::uint64_t sets);
// The row of unit number u in way of a pool of sets rows per way, a power of
// two: (u mod sets) XOR (H_way(u >> log2(sets)) mod sets), H_way being filter
// hash way; 0 with one row. A skewed pool's way w uses it with way w
// (docs/protocol.md, Skewed pool); the hashed index is way 0's row in every way.
std::uint64_t pool_row(std::uint64_t u, std::uint64_t sets, std::size_t way);
// Whether x is maybe present in a Bloom filter of filter.size() bits: all of
// its first hashes buckets set. Otherwise x is absent.
bool filter_maybe_present(const std::vector<bool>& filter, std::uint64_t x, std::uint64_t hashes);

// The slot holding a valid copy of line in cache, or cache.slots.size() if none.
// Searches only the line's set.
std::size_t find_cache_slot(const Config&, const CacheSnapshot& cache, std::uint64_t line);

// Whether a dual presence bit on line may cover its owner's S copy: everywhere
// with shared_presence(config), or in an uncached range's region under
// range_policy: trace, where an accelerator's ReadNC leaves the owner S under
// its bit (docs/protocol.md, Uncached-range lines). With no accelerator there
// is no ReadNC, and the range is tracked exactly as hardware.
inline bool shared_presence(const Config& config, const std::vector<PolicyDeclaration>& policies,
                            std::uint64_t line) {
    return shared_presence(config) ||
           (config.mode == Mode::Dual && config.cpu_agents < config.agent_count &&
            line_policy(config, policies, line) == LinePolicy::Uncached);
}

// Checks cache permissions and directory/memory agreement after each operation.
// The runner separately checks data against the trace writes with ByteScoreboard.
void validate_snapshot(const Config&, const ModelSnapshot&);

class CoherenceModel {
public:
    // Validates the configuration (validate_config) and the trace's policy
    // declarations (validate_policies); the model runs every valid pair.
    explicit CoherenceModel(const Config&, std::vector<PolicyDeclaration> policies = {});
    // Cold reset discards dirty data; a runner must reset its scoreboard/counters too.
    void reset();
    // InputError before mutation for malformed/out-of-order records and for a
    // software HANDOFF whose consumer holds a dirty line in its range. ModelError
    // on internal failure leaves the state partly updated; the caller must end
    // the run (or reset) rather than apply further records.
    // READ expectations are checked by the runner, not by this protocol core.
    // validate_state = false skips the invariant check after the record; replay
    // always skips it, because its scoreboard's full check validates the same state.
    StepResult apply(const TraceRecord&, bool validate_state = true);
    // Valid until the next apply() or reset(); copy it to keep it longer.
    const ModelSnapshot& snapshot() const;

private:
    struct Transaction {
        TransactionKey key;
        std::uint64_t unit;
        std::uint64_t line;
        Cause cause;
    };

    // As configured, and as the current record's window runs it: they differ
    // only with mode switching, in mode and the table sizes (window_config).
    Config run_config_;
    Config config_;
    std::vector<PolicyDeclaration> policies_; // Kept across reset().
    ModelSnapshot state_;
    // Agents that lost a granted or revoked entry since the last Commit or
    // ReleaseAck, which decides whether their bypassed-line filters clear. Every
    // loss is published in its own operation, so it is 0 between operations.
    std::uint32_t lost_bypass_entry_{};
    // A skewed pool walk's listed slots, each with the index of the level-1
    // candidate whose expansion listed it (no parent at level 1). Kept between
    // walks only so that a one-set pool of many ways allocates it once.
    std::vector<std::pair<std::size_t, std::size_t>> walk_;
    // The walk's move, if it made one, until the new entry is placed: the source
    // slot's entries and stamp as they moved (docs/protocol.md, Variant invariants).
    struct Move {
        std::size_t source{}, destination{};
        DirectoryEntry line;
        RegionEntry region;
        std::uint64_t stamp{};
    };
    std::optional<Move> move_;

    void reset_directory(ModelSnapshot&) const;
    void recall(std::uint32_t agent, StepResult&);
    LinePolicy policy(std::uint64_t line) const;
    bool software_line(std::uint64_t line) const;
    std::uint64_t unit_base(std::uint64_t line) const;
    std::uint64_t unit_lines() const;
    std::uint64_t region_base(std::uint64_t line) const;
    std::size_t directory_ways() const;
    std::size_t region_ways() const;
    ReplacementState& region_replacement();
    std::size_t directory_set(std::uint64_t unit) const;
    std::size_t region_set(std::uint64_t base) const;
    std::size_t pool_slot(std::uint64_t unit_number, std::size_t way) const;
    std::size_t find_directory(std::uint64_t unit) const;
    std::size_t find_region(std::uint64_t base) const;
    std::vector<std::size_t> unit_slots(std::uint32_t agent, std::uint64_t unit) const;
    std::vector<std::size_t> span_slots(std::uint32_t agent, std::uint64_t base, std::uint64_t lines) const;
    std::vector<bool> tracked_lines(std::uint64_t region, StepResult&) const;
    bool held_by(std::uint32_t agents, std::uint64_t line) const;
    std::optional<std::size_t> find_tag(std::uint32_t agent, std::uint64_t region) const;
    void install_tag(std::uint32_t agent, std::uint64_t region, const Transaction&, StepResult&, bool m = false);
    void drop_tag(std::uint32_t agent, std::uint64_t region);
    Transaction request(std::uint32_t agent, std::uint64_t line, EventKind kind,
                        Cause cause, StepResult& result);
    void emit(StepResult&, EventKind, std::uint32_t agent, std::uint64_t line,
              const Transaction&, DataSource source = DataSource::None,
              DirectoryTable table = DirectoryTable::Line) const;
    Bytes memory_read(const Transaction&, StepResult&);
    void writeback(const CacheLine&, std::uint32_t agent, const Transaction&, StepResult&);
    std::optional<Bytes> probe(std::uint32_t agent, std::uint64_t base, std::uint64_t lines, bool invalidate,
                               const Transaction&, StepResult&);
    void clear_presence(RegionEntry&, std::uint64_t line, const Transaction&, StepResult&);
    void free_region(RegionEntry&, const Transaction&, StepResult&);
    void sweep(const RegionEntry& victim, const std::vector<bool>& masked, const Transaction&, StepResult&);
    void release(std::uint32_t agent, std::size_t slot, StepResult&);
    std::size_t allocate_cache(std::uint32_t agent, std::uint64_t line, StepResult&);
    void evict_line_entry(std::size_t index, Cause, const Transaction&, StepResult&);
    void evict_region_entry(std::size_t index, Cause, const Transaction&, StepResult&);
    std::size_t region_line_count(std::size_t slot) const;
    std::size_t fewest_lines_way(const ReplacementState&, std::size_t set, std::size_t ways, std::size_t way,
                                 std::size_t keep, StepResult&) const;
    std::size_t allocate_skewed(std::uint64_t unit_number, std::size_t keep, Cause, const Transaction&,
                                StepResult&);
    void check_move(std::size_t placed);
    std::size_t allocate_directory(const Transaction&, std::size_t keep, Cause, StepResult&);
    std::size_t allocate_region(const Transaction&, StepResult&);
    bool split_filter_hit(std::uint64_t region) const;
    void count_demand_commit();
    void lose_bypass_entry(std::uint32_t owner);
    void publish_bypass_filters(const Transaction&, StepResult&);
    void access(CacheLine&, const TraceRecord&, StepResult&);
    void bypass_fill(const TraceRecord&, std::size_t index, std::size_t tag, StepResult&);
    void demand(const TraceRecord&, std::size_t index, bool present, StepResult&);
    void broadcast_demand(const TraceRecord&, std::size_t index, bool present, StepResult&);
    std::vector<bool> plan_fill(std::uint32_t agent, std::uint64_t target, const std::vector<bool>& excluded) const;
    // found is a copy: the fill appends to the events that hold the demand's.
    // excluded is the dual exclusion mask, empty in region mode.
    void fill_region(std::uint32_t agent, std::uint64_t target, CacheState grant,
                     std::optional<DirectoryEntry> found, const std::vector<bool>& excluded, StepResult&);
    Bytes uncached_request(const TraceRecord&, StepResult&);
    void self_invalidating_access(const TraceRecord&, StepResult&);
    void self_invalidate(const TraceRecord&, StepResult&);
    void merge_write(const TraceRecord&, const Transaction&, StepResult&);
    void direct_access(const TraceRecord&, StepResult&);
    std::vector<std::size_t> range_slots(std::uint32_t agent, std::uint64_t address, std::uint64_t size) const;
    void software_access(const TraceRecord&, StepResult&);
    void software_evict(std::uint32_t agent, std::size_t slot, StepResult&);
    void software_handoff(const TraceRecord&, StepResult&);
};

} // namespace dgc
