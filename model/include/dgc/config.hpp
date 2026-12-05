#pragma once

#include <cstdint>
#include <istream>
#include <stdexcept>
#include <string>

namespace dgc {

class InputError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Software and broadcast modes have no directory; a broadcast demand probes
// every other agent (docs/protocol.md, Broadcast mode).
enum class Mode { Line, Region, Dual, Software, Broadcast };

// What a GetS that finds its entry U or absent receives: GrantS or GrantM (MESI's E).
enum class ReadGrant { Shared, Exclusive };

// Victim choice inside a set, for every cache and directory table.
enum class Replacement { RoundRobin, TreePlru };

// How dirty data reaches a requester: through memory, or straight from the holder.
enum class DirtyTransfer { Memory, Forward };

// What a write to an S line receives: a full line (GetM) or permission only (Upgrade).
enum class UpgradeGrant { Data, Permission };

// Whether replacing a clean line sends PutS (notify) or nothing (silent).
enum class CleanEviction { Notify, Silent };

// A region-mode entry's state: one state and mask for the region (coarse), or
// a sharer mask and an M bit for each line (sectored).
enum class RegionEntryFormat { Coarse, Sectored };

// Whether a dual line-entry victim whose only sharer owns its region folds
// back into the region entry (lazy) or is always probed (none).
enum class DualMerge { None, Lazy };

// How the dual pool picks a unit's set: unit number mod sets, the hashed index
// of docs/protocol.md, Pool index, or a skewed pool's row in each way, without
// or with the relocation walk (Skewed pool).
enum class PoolIndex { Modulo, Hash, Skew, SkewRelocate };

// What a dual region entry's replacement sends its owner: one LINE ProbeI per
// present line (per_line), or one masked REGION ProbeI (region).
enum class RegionVictimProbe { PerLine, Region };

// Which region entry a dual or sectored region replacement evicts: the one the
// replacement policy names, or the set's region entry with the fewest lines,
// the policy breaking ties (docs/protocol.md, Region victim choice).
enum class RegionVictimChoice { Replacement, FewestLines };

// Whether a coarse region grant also brings the region's other lines the
// requester lacks into its cache (region) or not (none).
enum class RegionFill { None, Region };

// Whether the owner's answer to a dual split's revoke probe carries a held mask
// that makes the region entry's presence exact (held_mask) or not (none).
enum class BypassResync { None, HeldMask };

// How the accelerator agents' caches relate to the directory: tracked like the
// CPUs', absent (uncached: ReadNC and WriteNC), or untracked write-through
// caches (self_invalidate). See docs/protocol.md, Untracked accelerators.
enum class AccelCoherence { Tracked, Uncached, SelfInvalidate };

// Whether the trace's POLICY declarations apply (trace) or are validated and
// ignored (none). See docs/protocol.md, Coherence policy per address range.
enum class RangePolicy { None, Trace };

// Which agents may own a dual region entry: any agent, or accelerators only,
// so that a CPU's lines always take line entries. See docs/protocol.md,
// Accelerator-owned regions.
enum class DualRegionOwner { Any, Accelerator };

// No implicit configuration defaults: parsed files must supply every field.
// Fields are in docs/configuration.md order.
struct Config {
    Mode mode{Mode::Line};
    std::uint64_t memory_bytes{};
    std::uint64_t line_bytes{};
    std::uint64_t region_lines{};
    std::uint32_t agent_count{};
    std::uint32_t cpu_agents{};
    std::uint64_t cpu_cache_lines{};
    std::uint64_t accel_cache_lines{};
    std::uint64_t cache_ways{};
    std::uint64_t directory_line_entries{};
    std::uint64_t directory_line_ways{};
    std::uint64_t directory_region_entries{};
    std::uint64_t directory_region_ways{};
    Replacement replacement{Replacement::RoundRobin};
    ReadGrant read_grant{ReadGrant::Shared};
    DirtyTransfer dirty_transfer{DirtyTransfer::Memory};
    UpgradeGrant upgrade_grant{UpgradeGrant::Data};
    CleanEviction clean_eviction{CleanEviction::Notify};
    // Each agent's table of the dual-mode owner bypass or the coarse region
    // mode's region buffer; 0 entries is off. Inactive in other modes.
    std::uint64_t owner_bypass_entries{};
    std::uint64_t owner_bypass_ways{1};
    RegionEntryFormat region_entry{RegionEntryFormat::Coarse}; // Active only in region mode.
    // The MGD-style dual variant; active only in dual mode. 0 pool entries is
    // off: a line table and a region table.
    DualMerge dual_merge{DualMerge::None};
    std::uint64_t dual_pool_entries{};
    std::uint64_t dual_pool_ways{1};
    PoolIndex dual_pool_index{PoolIndex::Modulo}; // Active only with the pool on.
    DualRegionOwner dual_region_owner{DualRegionOwner::Any}; // Active only in dual mode.
    RegionVictimProbe region_victim_probe{RegionVictimProbe::PerLine}; // Active only in dual mode.
    // Active only in dual mode and with sectored region entries.
    RegionVictimChoice region_victim_choice{RegionVictimChoice::Replacement};
    // Active only in coarse region mode and in dual mode.
    RegionFill region_fill{RegionFill::None};
    // The owner-bypass probe filters; active only in dual mode with the owner
    // bypass. The defaults are the off values of the configuration files.
    BypassResync bypass_resync{BypassResync::None};
    std::uint64_t bypass_filter_bits{};
    std::uint64_t split_filter_bits{};
    std::uint64_t split_filter_period{1};
    std::uint64_t filter_hashes{2};
    // The non-inclusive line directory's filter: buckets counters of
    // counter_bits bits; 0 buckets is off. Active only in line and dual mode.
    std::uint64_t hidden_filter_buckets{};
    std::uint64_t hidden_filter_counter_bits{4};
    // Applies to the accelerators after the first tracked_accel_agents, which
    // keep tracked caches (docs/protocol.md, Tracked and untracked accelerators
    // together); 0 applies it to every accelerator.
    AccelCoherence accel_coherence{AccelCoherence::Tracked};
    std::uint32_t tracked_accel_agents{};
    RangePolicy range_policy{RangePolicy::None};
    // Mode switching (docs/protocol.md, Mode switching): windows of
    // mode_switch_window records, 0 off; letter i of mode_schedule (l, r, d)
    // names window i's mode, "none" off. Dual windows use the switch_dual_*
    // tables; line and region windows use directory_*_entries.
    std::uint64_t mode_switch_window{};
    std::string mode_schedule{"none"};
    std::uint64_t switch_dual_line_entries{};
    std::uint64_t switch_dual_region_entries{};
    std::uint32_t seed{};
};

// Whether agent is an accelerator the directory never registers.
inline bool untracked(const Config& config, std::uint32_t agent) {
    return config.accel_coherence != AccelCoherence::Tracked &&
           std::uint64_t{agent} >= std::uint64_t{config.cpu_agents} + config.tracked_accel_agents;
}

// Whether a dual presence bit may cover its owner's S copy: after a lazy merge,
// or with untracked accelerators, whose ReadNC leaves the owner S under its bit
// (docs/protocol.md, Accelerator requests).
inline bool shared_presence(const Config& config) {
    return config.mode == Mode::Dual &&
           (config.dual_merge == DualMerge::Lazy || config.accel_coherence != AccelCoherence::Tracked);
}

// Whether the dual-mode owner bypass runs (docs/protocol.md, Owner bypass).
inline bool owner_bypass(const Config& config) {
    return config.mode == Mode::Dual && config.owner_bypass_entries != 0;
}

// Whether the owner bypass resyncs presence at a revocation (docs/protocol.md,
// Resync at revocation).
inline bool bypass_resync(const Config& config) {
    return owner_bypass(config) && config.bypass_resync == BypassResync::HeldMask;
}

// Whether the bypassed-line filter can skip split probes (docs/protocol.md,
// Bypassed-line filter).
inline bool bypass_filter(const Config& config) {
    return owner_bypass(config) && config.bypass_filter_bits != 0;
}

// Whether the recently-split filter refuses grants (docs/protocol.md,
// Recently-split filter).
inline bool split_filter(const Config& config) {
    return owner_bypass(config) && config.split_filter_bits != 0;
}

// Whether coarse region mode's region buffer runs (docs/protocol.md, Region
// buffer). It shares the owner bypass's table fields but none of its directory state.
inline bool region_buffer(const Config& config) {
    return config.mode == Mode::Region && config.region_entry == RegionEntryFormat::Coarse &&
           config.owner_bypass_entries != 0;
}

// Whether the region fill runs: in coarse region mode (docs/protocol.md, Region
// fill) or in dual mode (Dual region fill).
inline bool region_fill(const Config& config) {
    return (config.mode == Mode::Dual ||
            (config.mode == Mode::Region && config.region_entry == RegionEntryFormat::Coarse)) &&
           config.region_fill == RegionFill::Region;
}

// Whether line entries may be replaced without probing their S copies
// (docs/protocol.md, Non-inclusive line directory).
inline bool non_inclusive(const Config& config) {
    return (config.mode == Mode::Line || config.mode == Mode::Dual) && config.hidden_filter_buckets != 0;
}

// Whether region entries are sectored (docs/protocol.md, Sectored region entries).
inline bool sectored_region(const Config& config) {
    return config.mode == Mode::Region && config.region_entry == RegionEntryFormat::Sectored;
}

// Whether dual mode merges line-entry victims (docs/protocol.md, Lazy merge).
inline bool lazy_merge(const Config& config) {
    return config.mode == Mode::Dual && config.dual_merge == DualMerge::Lazy;
}

// Whether one shared pool replaces dual mode's two tables (docs/protocol.md, Shared pool).
inline bool dual_pool(const Config& config) {
    return config.mode == Mode::Dual && config.dual_pool_entries != 0;
}

// Whether a dual region victim gets one masked REGION ProbeI (docs/protocol.md,
// Dual region victim probe).
inline bool region_victim_probe(const Config& config) {
    return config.mode == Mode::Dual && config.region_victim_probe == RegionVictimProbe::Region;
}

// Whether a region victim is the set's region entry with the fewest lines
// (docs/protocol.md, Region victim choice).
inline bool fewest_lines(const Config& config) {
    return (config.mode == Mode::Dual || sectored_region(config)) &&
           config.region_victim_choice == RegionVictimChoice::FewestLines;
}

// Whether only accelerators own dual region entries (docs/protocol.md,
// Accelerator-owned regions).
inline bool accelerator_regions(const Config& config) {
    return config.mode == Mode::Dual && config.dual_region_owner == DualRegionOwner::Accelerator;
}

// The set index of the directory tables: the pool's configured one, and
// modulo for every other table (docs/protocol.md, Pool index).
inline PoolIndex directory_index(const Config& config) {
    return dual_pool(config) ? config.dual_pool_index : PoolIndex::Modulo;
}

// Whether the pool is skewed (docs/protocol.md, Skewed pool): a row in each way
// per unit, least-recent touch, and with skew_relocate the one-move walk.
inline bool skewed_pool(const Config& config) {
    const auto index = directory_index(config);
    return index == PoolIndex::Skew || index == PoolIndex::SkewRelocate;
}

// The mode of the window holding record seq: with mode switching, letter
// seq / mode_switch_window of mode_schedule, or its last letter past the
// word's end; otherwise mode.
Mode window_mode(const Config&, std::uint64_t seq);
// The configuration record seq runs under: its window's mode, and in a dual
// window of a switched run the switch_dual_* tables as directory_*_entries.
// Without mode switching, the configuration itself.
Config window_config(const Config&, std::uint64_t seq);

// Lines in agent's cache: CPUs are agents 0..cpu_agents-1, the rest accelerators.
inline std::uint64_t cache_lines(const Config& config, std::uint32_t agent) {
    return agent < config.cpu_agents ? config.cpu_cache_lines : config.accel_cache_lines;
}

// The parser accepts every value the specification allows, and CoherenceModel
// runs all of them. Throws InputError. Stream diagnostics include the physical source line.
// parse_config validates what it returns. For a Config built in code, CoherenceModel's
// constructor validates it; nothing downstream checks it again.
Config parse_config(std::istream& input);
void validate_config(const Config& config);
// Rejects, naming the field, a valid config the RTL cannot run
// (docs/configuration.md, "RTL subset"). Shared by dgc_cfg_sv and the DPI adapter.
void validate_rtl_subset(const Config& config);

} // namespace dgc
