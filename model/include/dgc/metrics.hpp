#pragma once

#include "dgc/coherence_model.hpp"

#include <array>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace dgc {

// The four causes the RTL counts; software is in V4Counters.
struct CauseCounts {
    std::uint64_t coherence{}, cache_replacement{}, directory_replacement{}, split_replacement{};
};

// One definition of the diagnostics_v3 fields, preserving JSON order. The two
// forms distinguish integers from the nested cause objects in result JSON.
#define DGC_COUNTER_FIELDS(SCALAR, CAUSED) \
    SCALAR(read_ops) \
    SCALAR(write_ops) \
    SCALAR(handoff_ops) \
    SCALAR(cache_read_hits) \
    SCALAR(cache_write_hits) \
    SCALAR(cache_data_misses) \
    SCALAR(cache_permission_misses) \
    SCALAR(directory_demand_lookups) \
    SCALAR(directory_release_lookups) \
    SCALAR(memory_line_reads) \
    SCALAR(memory_line_writes) \
    SCALAR(downgraded_lines) \
    CAUSED(invalidated_lines) \
    CAUSED(dirty_writeback_lines) \
    SCALAR(false_invalidated_lines) \
    SCALAR(collateral_downgraded_lines) \
    SCALAR(line_directory_evictions) \
    SCALAR(region_directory_evictions) \
    SCALAR(peak_line_entries_live) \
    SCALAR(peak_region_entries_live) \
    SCALAR(split_line_allocations) \
    SCALAR(split_owner_transfers)

// Each field has one increment source: an operation kind or logical event.
struct Counters {
#define DGC_SCALAR_FIELD(name) std::uint64_t name{};
#define DGC_CAUSED_FIELD(name) CauseCounts name;
    DGC_COUNTER_FIELDS(DGC_SCALAR_FIELD, DGC_CAUSED_FIELD)
#undef DGC_SCALAR_FIELD
#undef DGC_CAUSED_FIELD
};

#define DGC_SCALAR_SIZE(name) + 1
#define DGC_CAUSED_SIZE(name) + 4
constexpr std::size_t counter_count = 0 DGC_COUNTER_FIELDS(DGC_SCALAR_SIZE, DGC_CAUSED_SIZE);
#undef DGC_SCALAR_SIZE
#undef DGC_CAUSED_SIZE
// A field added outside the shared list must not escape DPI comparison.
static_assert(sizeof(Counters) == counter_count * sizeof(std::uint64_t),
              "add counters to DGC_COUNTER_FIELDS");

// Flat result-JSON paths, including each cause, for DPI and completeness tests.
std::vector<std::pair<std::string, std::uint64_t>> counter_values(const Counters&);

// Message opcodes in result-JSON order. Upgrade and FwdData appear only with
// upgrade_grant: permission and dirty_transfer: forward, and ReadNC to AckNC,
// which the RTL never sends, only with untracked accelerators.
enum class Opcode {
    GetS, GetM, Upgrade, PutS, PutM, GrantS, GrantM, ReleaseAck, ProbeS, ProbeI,
    ProbeData, ProbeDone, FwdData, Commit, CommitAck, MemRead, MemWrite, MemData, MemAck,
    ReadNC, WriteNC, DataNC, AckNC
};
constexpr std::size_t opcode_count = static_cast<std::size_t>(Opcode::AckNC) + 1;
enum class Link { CacheToDirectory, DirectoryToCache, CacheToCache, DirectoryToMemory, MemoryToDirectory };
constexpr std::size_t link_count = static_cast<std::size_t>(Link::MemoryToDirectory) + 1;
// One per Cause, in Cause order.
constexpr std::size_t traffic_cause_count = static_cast<std::size_t>(Cause::Prefetch) + 1;

// Result-JSON keys, indexed by Opcode, by Cause and by Link.
constexpr std::array<const char*, opcode_count> opcode_names{
    "GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM", "ReleaseAck", "ProbeS", "ProbeI",
    "ProbeData", "ProbeDone", "FwdData", "Commit", "CommitAck", "MemRead", "MemWrite", "MemData", "MemAck",
    "ReadNC", "WriteNC", "DataNC", "AckNC"};
constexpr std::array<const char*, traffic_cause_count> traffic_cause_names{
    "coherence", "cache_replacement", "directory_replacement", "split_replacement", "software", "prefetch"};
constexpr std::array<const char*, link_count> link_names{
    "cache_to_directory", "directory_to_cache", "cache_to_cache", "directory_to_memory",
    "memory_to_directory"};

// The message an event is, or none for local outcomes and directory bookkeeping.
std::optional<Opcode> message_opcode(EventKind);
// The message's payload: a line of data (line_bytes), a WriteNC's record size, or none.
std::uint64_t payload_bytes(Opcode, const Event&, std::uint64_t line_bytes);

struct TrafficCounts {
    std::uint64_t messages{}, control_bytes{}, payload_bytes{}, logical_bytes{};
};

// Where the directory and memory sit: on the CPU's side (CXL.cache) or the
// device's (CXL.mem with back-invalidation). Events cross the link when their
// cache participant is on the other side (docs/metrics.md, Modeled CXL.cache traffic).
enum class CxlHome { Host, Device };

// Logical model events on the host-to-accelerator link.
struct CxlTraffic {
    CxlHome home{};
    std::array<std::array<std::uint64_t, traffic_cause_count>, opcode_count> events_by_opcode{};
    std::uint64_t host_to_device_payload_bytes{};
    std::uint64_t device_to_host_payload_bytes{};

    void observe(const StepResult&, const Config&);
};

// The diagnostics_v4 additions to Counters, in result-JSON order. They are
// kept apart from Counters, whose fields are the diagnostics_v3 set. The first two
// are the software cause of the nested invalidated_lines and
// dirty_writeback_lines objects (the HANDOFF invalidations and flushes).
struct V4Counters {
    std::uint64_t invalidated_lines_software{};
    std::uint64_t dirty_writeback_lines_software{};
    std::uint64_t forwarded_lines{};
    std::uint64_t permission_only_grants{};
    std::uint64_t silent_evictions{};
    std::uint64_t empty_probe_targets{};
    std::array<std::array<TrafficCounts, traffic_cause_count>, opcode_count> traffic_by_opcode{};
    std::array<TrafficCounts, link_count> traffic_by_link{};
};

// Flat result-JSON paths of the additions, such as invalidated_lines.software
// and traffic_by_opcode.GetS.coherence.messages.
std::vector<std::pair<std::string, std::uint64_t>> v4_counter_values(const V4Counters&);

// Counters that only the model keeps, outside counter_values() and
// v4_counter_values(), so the DPI never compares them with the RTL. Every cache
// miss has exactly one cause (docs/metrics.md, Model-only counters).
struct DataMissCauses {
    std::uint64_t cold{}, cache_replacement{}, coherence{}, false_invalidation{}, directory_replacement{},
        split_replacement{}, software{}, self_invalidation{}, mode_switch{};
};
struct PermissionMissCauses {
    std::uint64_t shared_grant{}, coherence{}, collateral_downgrade{}, sharer_present{}, region_sharer{};
};
// The owner bypass counters (docs/metrics.md, Owner bypass counters), in
// result-JSON order; all 0 with the bypass off.
struct BypassRevocations {
    std::uint64_t split{}, region_replacement{};
};
struct BypassCounters {
    std::uint64_t bypassed_misses{}, bypass_grants{}, bypass_grants_refused{};
    BypassRevocations bypass_revocations;
    std::uint64_t bypass_stale_probes{}, bypass_sweep_probes{}, bypass_unseen_releases{}, bypass_table_evictions{};
    // The probe filters' (docs/metrics.md, Probe filter counters): skips and
    // clears are the bypassed-line filter's, filtered grants the recently-split
    // filter's; each is 0 with its filter off.
    std::uint64_t bypass_filter_skips{}, bypass_grants_filtered{}, bypass_filter_clears{};
};
// The dual variant counters (docs/metrics.md, Dual variant counters), in
// result-JSON order; all 0 with lazy merge and the pool off.
struct DualVariantCounters {
    std::uint64_t line_entry_merges{}, unmerged_single_sharer_victims{}, merged_line_upgrades{},
        pool_peak_entries_live{}, region_entries_evicted_by_splits{}, line_entries_evicted_by_region_allocations{};
};
// The non-inclusive filter counters (docs/metrics.md, Non-inclusive filter
// counters), in result-JSON order; all 0 with the filter off.
struct HiddenFilterCounters {
    std::uint64_t hidden_victims{}, hidden_victim_copies{}, hidden_overflow_victims{}, hidden_releases{},
        hidden_searches{}, hidden_search_holders{}, hidden_requester_copies{}, hidden_empty_searches{},
        hidden_line_allocations{}, peak_hidden_copies{};
};
// Replaced entries of each type with no cached line, and replaced region
// entries by their cached lines (docs/metrics.md, Occupancy, allocation and
// requester-role counters).
struct VictimsEmpty {
    std::uint64_t line{}, region{};
};
struct RegionVictimCachedLines {
    std::uint64_t zero{}, one{}, two{}, three_or_more{};
};
// The records of one requester role, and their misses and demand lookups.
struct RoleCounters {
    std::uint64_t read_ops{}, write_ops{}, cache_data_misses{}, cache_permission_misses{},
        directory_demand_lookups{};
    DataMissCauses data_miss_causes;
    PermissionMissCauses permission_miss_causes;
};
struct DemandByRole {
    RoleCounters cpu, accelerator;
};
// The messages crossing the accelerator link on one link class, once per
// accelerator endpoint (docs/metrics.md, Accelerator link counters).
struct LinkCrossings {
    std::uint64_t messages{}, payload_bytes{}, logical_bytes{};
};
struct AcceleratorLinkByRole {
    std::array<LinkCrossings, link_count> cpu{}, accelerator{};
};
// Replacement ProbeIs sent to an accelerator, by requester role.
struct BackInvalidationsByRole {
    std::uint64_t cpu{}, accelerator{};
};
// Dual region entries by their owner's role, and splits by the requester's role
// and then the region owner's (docs/metrics.md, Region owner role counters).
struct RegionAllocationsByRole {
    std::uint64_t cpu{}, accelerator{};
};
struct SplitsByOwnerRole {
    std::uint64_t cpu_owner{}, accelerator_owner{};
};
struct SplitsByRole {
    SplitsByOwnerRole cpu, accelerator;
};
// The counts of the records whose target line has one declared policy
// (docs/metrics.md, Range policy counters); messages and logical_bytes also
// take a HANDOFF's messages by the line each carries.
struct PolicyCounters {
    std::uint64_t read_ops{}, write_ops{}, cache_data_misses{}, cache_permission_misses{},
        directory_demand_lookups{}, messages{}, logical_bytes{}, cached_lines_live_sum{};
};
struct ByDeclaredPolicy {
    PolicyCounters hardware, software, uncached;
    std::uint64_t software_handoff_ops{};
};
// The recalls of mode switching (docs/metrics.md, Mode switch counters), each
// a share of a directory_replacement count; all 0 without mode switching.
struct RecalledEntries {
    std::uint64_t line{}, region{};
};
struct ModeSwitchCounters {
    std::uint64_t switches{};
    RecalledEntries recalled_entries;
    std::uint64_t invalidated_lines{}, dirty_writeback_lines{}, empty_probe_targets{};
    std::array<LinkCrossings, link_count> traffic_by_link{}; // Each message once.
};
struct ModelOnlyCounters {
    DataMissCauses data_miss_causes;
    PermissionMissCauses permission_miss_causes;
    std::uint64_t bypass_eligible_lookups{};
    std::uint64_t owner_region_lookups{};
    BypassCounters bypass;
    DualVariantCounters dual_variant;
    TableSearches directory_line_probes;
    TableSearches directory_region_probes;
    // Region fill lines that left the cache before their first use (docs/metrics.md,
    // Region fill counters); 0 with the fill off.
    std::uint64_t unused_prefetched_lines{};
    HiddenFilterCounters hidden_filter;
    // Untracked accelerator counters (docs/metrics.md): ReadNCs and WriteNCs
    // (with software mode's direct accelerator reads and writes), and the lines a
    // HANDOFF dropped under self_invalidate; all 0 with tracked.
    std::uint64_t uncached_reads{};
    std::uint64_t uncached_writes{};
    std::uint64_t self_invalidated_lines{};
    // Misses where no other agent's cache held a valid copy of the target line,
    // or of any line of its region, when the record issued (docs/metrics.md,
    // Oracle counters).
    std::uint64_t oracle_line_private_misses{};
    std::uint64_t oracle_region_private_misses{};
    // Levels after each measured record, summed: live entries by type, the
    // lines some cache holds, and the regions holding one of them.
    std::uint64_t line_entries_live_sum{};
    std::uint64_t region_entries_live_sum{};
    std::uint64_t cached_lines_live_sum{};
    std::uint64_t cached_regions_live_sum{};
    std::uint64_t line_entry_allocations{};
    std::uint64_t region_entry_allocations{};
    VictimsEmpty directory_victims_empty;
    RegionVictimCachedLines region_victim_cached_lines;
    DemandByRole demand_by_role;
    AcceleratorLinkByRole accelerator_link;
    BackInvalidationsByRole accelerator_back_invalidations;
    RegionAllocationsByRole region_entry_allocations_by_role;
    SplitsByRole splits_by_role;
    // Only the splits whose target's presence bit was set.
    SplitsByRole split_owner_transfers_by_role;
    // Region victims the region victim choice took in place of the replacement
    // policy's (docs/metrics.md, Region victim choice counters).
    std::uint64_t region_victims_changed{};
    // Counts split by the trace's declared policies, whatever range_policy says.
    ByDeclaredPolicy by_declared_policy;
    // A skewed pool's walks; all 0 with any other pool index.
    PoolWalk pool_walk;
    ModeSwitchCounters mode_switch;
};

// Flat result-JSON paths, such as data_miss_causes.cold, in result-JSON order.
std::vector<std::pair<std::string, std::uint64_t>> model_only_counter_values(const ModelOnlyCounters&);

// Accumulates counters from completed steps; kept outside the protocol core.
// The configuration's agent count sets the message header size, and the
// trace's policy declarations split by_declared_policy.
class Metrics {
public:
    explicit Metrics(const Config&, const std::vector<PolicyDeclaration>& policies = {});
    void reset();
    void observe(const StepResult&);
    // Ends the warm-up (docs/metrics.md, Warm-up): every counter restarts from
    // 0, except that the peaks restart from the entries (and hidden copies)
    // live now. The history
    // behind the miss causes, the stale-owner marks and the unused-fill marks
    // carries on.
    void start_measurement();
    const Counters& counters() const;
    const V4Counters& v4_counters() const;
    const ModelOnlyCounters& model_only_counters() const;
    // Valid entries of each type after the last observed step.
    std::uint64_t line_entries_live() const;
    std::uint64_t region_entries_live() const;
    // Lines some cache holds a valid copy of after the last observed step, and
    // the regions holding at least one of them.
    std::uint64_t cached_lines_live() const;
    std::uint64_t cached_regions_live() const;
    // The miss-cause key of the last observed step's miss, or null without one.
    const char* miss_cause() const;

private:
    // The latest change to a line in one agent's cache: filled by the agent's
    // own miss (in M, or in S for one of the reasons named by the permission-miss
    // causes), downgraded to S (on the target or collaterally), or removed,
    // named by the removal's cause.
    enum class LineChange {
        FilledM, FilledSharedGrant, FilledSharerPresent, FilledRegionSharer, Downgraded, CollateralDowngraded,
        CacheReplacement, Coherence, FalseInvalidation, DirectoryReplacement, SplitReplacement, Software,
        SelfInvalidation, ModeSwitch
    };
    bool holds(std::uint32_t agent, std::uint64_t line) const;
    // Records a line's latest change in an agent's cache, keeping the cached
    // line and region levels current.
    void set_change(std::uint32_t agent, std::uint64_t line, LineChange);
    void count_miss(const Event&, RoleCounters&);
    void count_oracle(const Event&);
    LineChange shared_fill(const Event&) const;
    bool bypass_eligible(const Event&) const;
    bool owner_region(const Event&) const;

    Config config_; // Its mode_switch_window and mode_schedule give each record's mode.
    Mode mode_; // The current record's window's mode.
    bool sectored_; // Region mode with sectored entries: miss causes follow the line-entry rules.
    bool pool_; // The dual shared pool: its peak counts both entry types together.
    bool resync_; // The owner bypass's resync: a split never leaves a stale owner registered.
    // The owner bypass: a masked ProbeI is its sweep. Without it, one is the region
    // victim probe, which the bypass counters leave out.
    bool bypass_;
    ReadGrant read_grant_;
    std::uint64_t header_bytes_;
    // The header plus R mask bits: a masked ProbeI's exclusion mask, the resync's
    // held mask, or the dual region fill's GrantM and Commit masks.
    std::uint64_t sweep_header_bytes_;
    // The header plus a WriteNC's 2-bit size code.
    std::uint64_t write_nc_header_bytes_;
    std::uint64_t line_bytes_;
    std::uint64_t region_lines_;
    std::uint32_t cpu_agents_;
    std::vector<PolicyDeclaration> policies_;
    // The cached lines of each declared policy, in LinePolicy order; they sum
    // to cached_lines_live().
    std::array<std::uint64_t, 3> policy_lines_live_{};
    Counters counters_;
    V4Counters v4_;
    ModelOnlyCounters model_only_;
    std::uint64_t line_entries_live_{};
    std::uint64_t region_entries_live_{};
    // The sum of the non-inclusive filter's counters after the last observed step.
    std::uint64_t hidden_copies_live_{};
    const char* miss_cause_{};
    // Per agent, by line address; a line the agent never held has no entry.
    std::vector<std::unordered_map<std::uint64_t, LineChange>> line_changes_;
    // The caches holding each cached line, and the cached lines of each region
    // holding one, by line and region address; their sizes are the levels.
    std::unordered_map<std::uint64_t, std::uint32_t> line_holders_;
    std::unordered_map<std::uint64_t, std::uint64_t> region_cached_lines_;
    // Per agent, the lines whose line entry names it only because a bypass
    // split of a GetS started M, {owner} while it held nothing. The value is
    // true while a lazy merge has moved that registration into the presence
    // bit of the agent's region entry, until a split moves it back.
    std::vector<std::unordered_map<std::uint64_t, bool>> stale_owner_lines_;
    // Per agent, the region fill lines it holds and has not yet read or written.
    std::vector<std::unordered_set<std::uint64_t>> unused_fill_lines_;
};

} // namespace dgc
