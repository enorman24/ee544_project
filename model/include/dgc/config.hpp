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

enum class Mode { Line, Region, Dual, Software };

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
    // Each agent's owner-bypass table; 0 entries is off. Active only in dual mode.
    std::uint64_t owner_bypass_entries{};
    std::uint64_t owner_bypass_ways{1};
    RegionEntryFormat region_entry{RegionEntryFormat::Coarse}; // Active only in region mode.
    // The MGD-style dual variant; active only in dual mode. 0 pool entries is
    // off: a line table and a region table.
    DualMerge dual_merge{DualMerge::None};
    std::uint64_t dual_pool_entries{};
    std::uint64_t dual_pool_ways{1};
    std::uint32_t seed{};
};

// Whether the dual-mode owner bypass runs (docs/protocol.md, Owner bypass).
inline bool owner_bypass(const Config& config) {
    return config.mode == Mode::Dual && config.owner_bypass_entries != 0;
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
