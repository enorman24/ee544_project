#include "dgc/config.hpp"
#include "input.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <vector>

namespace dgc {
namespace {

bool power_of_two(std::uint64_t n) { return n != 0 && (n & (n - 1)) == 0; }

const std::array<std::string, 44> fields{
    "mode", "memory_bytes", "line_bytes", "region_lines", "agent_count", "cpu_agents",
    "cpu_cache_lines", "accel_cache_lines", "cache_ways", "directory_line_entries",
    "directory_line_ways", "directory_region_entries", "directory_region_ways", "replacement",
    "read_grant", "dirty_transfer", "upgrade_grant", "clean_eviction", "owner_bypass_entries",
    "owner_bypass_ways", "region_entry", "dual_merge", "dual_pool_entries", "dual_pool_ways",
    "dual_pool_index", "dual_region_owner", "region_victim_probe", "region_victim_choice", "region_fill", "bypass_resync", "bypass_filter_bits", "split_filter_bits",
    "split_filter_period", "filter_hashes", "hidden_filter_buckets", "hidden_filter_counter_bits",
    "accel_coherence", "tracked_accel_agents", "range_policy", "mode_switch_window", "mode_schedule",
    "switch_dual_line_entries", "switch_dual_region_entries", "seed"};

Mode letter_mode(char letter) {
    return letter == 'l' ? Mode::Line : letter == 'r' ? Mode::Region : Mode::Dual;
}

// A probe filter's size: 0 (off) or a power of two up to 2^24.
void check_filter_bits(const std::string& field, std::uint64_t bits) {
    if (bits != 0 && (!power_of_two(bits) || bits > (std::uint64_t{1} << 24)))
        throw InputError(field + ": expected 0 or a power of two at most 2^24");
}

// Each entry count is a positive multiple of its ways; tree_plru needs power-of-two ways.
void check_ways(const Config& c, const std::string& ways_field, std::uint64_t ways,
                const std::string& entries_field, std::uint64_t entries) {
    if (ways == 0) throw InputError(ways_field + ": must be positive");
    if (entries % ways != 0) throw InputError(entries_field + ": must be a multiple of " + ways_field);
    if (c.replacement == Replacement::TreePlru && !power_of_two(ways))
        throw InputError(ways_field + ": tree_plru needs a power of two");
}

struct Field {
    std::string value;
    std::size_t line;
};

} // namespace

void validate_config(const Config& c) {
    switch (c.mode) {
    case Mode::Line: case Mode::Region: case Mode::Dual: case Mode::Software: case Mode::Broadcast: break;
    default: throw InputError("mode: unsupported value");
    }
    switch (c.read_grant) {
    case ReadGrant::Shared: case ReadGrant::Exclusive: break;
    default: throw InputError("read_grant: unsupported value");
    }
    switch (c.replacement) {
    case Replacement::RoundRobin: case Replacement::TreePlru: break;
    default: throw InputError("replacement: unsupported value");
    }
    switch (c.dirty_transfer) {
    case DirtyTransfer::Memory: case DirtyTransfer::Forward: break;
    default: throw InputError("dirty_transfer: unsupported value");
    }
    switch (c.upgrade_grant) {
    case UpgradeGrant::Data: case UpgradeGrant::Permission: break;
    default: throw InputError("upgrade_grant: unsupported value");
    }
    switch (c.clean_eviction) {
    case CleanEviction::Notify: case CleanEviction::Silent: break;
    default: throw InputError("clean_eviction: unsupported value");
    }
    switch (c.region_entry) {
    case RegionEntryFormat::Coarse: case RegionEntryFormat::Sectored: break;
    default: throw InputError("region_entry: unsupported value");
    }
    switch (c.dual_merge) {
    case DualMerge::None: case DualMerge::Lazy: break;
    default: throw InputError("dual_merge: unsupported value");
    }
    switch (c.region_fill) {
    case RegionFill::None: case RegionFill::Region: break;
    default: throw InputError("region_fill: unsupported value");
    }
    // The dual fill's exclusion mask names only lines a line entry tracks, so a
    // hidden copy would get an M fill beside it; the owner bypass answers the
    // same cost as the fill (decision 0020 rows 8 and 9).
    if (c.mode == Mode::Dual && c.region_fill == RegionFill::Region && c.owner_bypass_entries != 0)
        throw InputError("region_fill: region is rejected with the owner bypass in dual mode "
                         "(owner_bypass_entries above 0)");
    if (c.mode == Mode::Dual && c.region_fill == RegionFill::Region && c.hidden_filter_buckets != 0)
        throw InputError("region_fill: region is rejected with the non-inclusive filter "
                         "(hidden_filter_buckets above 0)");
    switch (c.bypass_resync) {
    case BypassResync::None: case BypassResync::HeldMask: break;
    default: throw InputError("bypass_resync: unsupported value");
    }
    // The probe filters' fields are validated in every mode, active or not.
    check_filter_bits("bypass_filter_bits", c.bypass_filter_bits);
    check_filter_bits("split_filter_bits", c.split_filter_bits);
    if (c.split_filter_period == 0 || c.split_filter_period > std::numeric_limits<std::uint32_t>::max())
        throw InputError("split_filter_period: expected 1 through 2^32 - 1");
    if (c.filter_hashes != 1 && c.filter_hashes != 2) throw InputError("filter_hashes: expected 1 or 2");
    // The non-inclusive filter's fields are validated in every mode, active or not.
    if (c.hidden_filter_buckets != 0 &&
        (!power_of_two(c.hidden_filter_buckets) || c.hidden_filter_buckets > (std::uint64_t{1} << 16)))
        throw InputError("hidden_filter_buckets: expected 0 or a power of two at most 65,536");
    if (c.hidden_filter_counter_bits < 1 || c.hidden_filter_counter_bits > 8)
        throw InputError("hidden_filter_counter_bits: expected 1 through 8");
    // Counters fall only on confirmed removals, so a silent drop would leave one
    // above 0 for good. With the owner bypass, the owner's release of a clear-bit
    // line could be an unseen copy's rather than a hidden one's (decision 0013,
    // Questions the review answered).
    if (non_inclusive(c) && c.clean_eviction == CleanEviction::Silent)
        throw InputError("clean_eviction: silent is rejected with the non-inclusive filter "
                         "(hidden_filter_buckets above 0)");
    if (non_inclusive(c) && c.mode == Mode::Dual && c.owner_bypass_entries != 0)
        throw InputError("owner_bypass_entries: the owner bypass is rejected with the non-inclusive filter "
                         "(hidden_filter_buckets above 0)");
    // At most 2^31, so addresses and HANDOFF byte counts both fit 32 bits.
    if (!power_of_two(c.memory_bytes) || c.memory_bytes > (std::uint64_t{1} << 31))
        throw InputError("memory_bytes: expected power of two at most 2^31");
    if (!power_of_two(c.line_bytes) || c.line_bytes < 8 || c.line_bytes > c.memory_bytes)
        throw InputError("line_bytes: expected power of two in [8, memory_bytes]");
    // Division before multiplication prevents overflow for enormous region_lines.
    if (!power_of_two(c.region_lines) || c.region_lines > c.memory_bytes / c.line_bytes)
        throw InputError("region_lines: expected power of two with region size <= memory_bytes");
    if (c.agent_count < 2 || c.agent_count > 16) throw InputError("agent_count: expected 2 through 16");
    if (c.cpu_agents < 1 || c.cpu_agents > c.agent_count)
        throw InputError("cpu_agents: expected 1 through agent_count");
    // Inactive fields (accel_cache_lines with no accelerators, the table a mode
    // does not use) are validated too.
    if (c.cpu_cache_lines == 0) throw InputError("cpu_cache_lines: must be positive");
    if (c.accel_cache_lines == 0) throw InputError("accel_cache_lines: must be positive");
    if (c.directory_line_entries == 0) throw InputError("directory_line_entries: must be positive");
    if (c.directory_region_entries == 0) throw InputError("directory_region_entries: must be positive");
    check_ways(c, "cache_ways", c.cache_ways, "cpu_cache_lines", c.cpu_cache_lines);
    check_ways(c, "cache_ways", c.cache_ways, "accel_cache_lines", c.accel_cache_lines);
    check_ways(c, "directory_line_ways", c.directory_line_ways, "directory_line_entries",
               c.directory_line_entries);
    check_ways(c, "directory_region_ways", c.directory_region_ways, "directory_region_entries",
               c.directory_region_entries);
    // 0 entries (off) is a multiple of any ways.
    check_ways(c, "owner_bypass_ways", c.owner_bypass_ways, "owner_bypass_entries", c.owner_bypass_entries);
    check_ways(c, "dual_pool_ways", c.dual_pool_ways, "dual_pool_entries", c.dual_pool_entries);
    // A split keeps the region entry it splits and needs another slot in its set.
    if (c.dual_pool_entries != 0 && c.dual_pool_ways < 2)
        throw InputError("dual_pool_ways: must be at least 2 with the pool on");
    switch (c.dual_pool_index) {
    case PoolIndex::Modulo: case PoolIndex::Hash: case PoolIndex::Skew: case PoolIndex::SkewRelocate: break;
    default: throw InputError("dual_pool_index: unsupported value");
    }
    // The hashed index recovers u mod S from the set and the stored tag
    // u >> log2(S), which needs S = 2^n. The rule applies only where the pool is on.
    if (directory_index(c) == PoolIndex::Hash && !power_of_two(c.dual_pool_entries / c.dual_pool_ways))
        throw InputError("dual_pool_index: hash needs a power-of-two set count "
                         "(dual_pool_entries / dual_pool_ways)");
    switch (c.region_victim_probe) {
    case RegionVictimProbe::PerLine: case RegionVictimProbe::Region: break;
    default: throw InputError("region_victim_probe: unsupported value");
    }
    // The bypass's sweep already sends its granted and revoked victims this
    // message (decision 0016 row 1). In region mode the bypass fields size the
    // region buffer, and the option is inactive there.
    if (region_victim_probe(c) && c.owner_bypass_entries != 0)
        throw InputError("region_victim_probe: region is rejected with the owner bypass "
                         "(owner_bypass_entries above 0)");
    switch (c.region_victim_choice) {
    case RegionVictimChoice::Replacement: case RegionVictimChoice::FewestLines: break;
    default: throw InputError("region_victim_choice: unsupported value");
    }
    // A granted or revoked entry's owner may hold lines under clear bits, so
    // its count would understate what its sweep invalidates (decision 0019 row
    // 7). In region mode the bypass fields size the coarse region buffer, which
    // sectored entries ignore.
    if (fewest_lines(c) && owner_bypass(c))
        throw InputError("region_victim_choice: fewest_lines is rejected with the owner bypass "
                         "(owner_bypass_entries above 0)");
    switch (c.accel_coherence) {
    case AccelCoherence::Tracked: case AccelCoherence::Uncached: case AccelCoherence::SelfInvalidate: break;
    default: throw InputError("accel_coherence: unsupported value");
    }
    // A mixed run has at least one tracked and one untracked accelerator, and
    // all-tracked has one spelling, accel_coherence: tracked (decision 0023 row 1).
    if (c.tracked_accel_agents != 0) {
        if (c.accel_coherence == AccelCoherence::Tracked)
            throw InputError("tracked_accel_agents: a positive value requires accel_coherence other than tracked");
        if (std::uint64_t{c.cpu_agents} + c.tracked_accel_agents >= c.agent_count)
            throw InputError("tracked_accel_agents: expected 0 or below agent_count - cpu_agents, "
                             "leaving an untracked accelerator");
    }
    // Each of these options would need its own rules for an agent the
    // directory never registers, so they are rejected in every mode, active or
    // not (decision 0017 row 2), with or without tracked accelerators beside it.
    if (c.accel_coherence != AccelCoherence::Tracked) {
        const std::string with = std::string(": rejected with accel_coherence ") +
                                 (c.accel_coherence == AccelCoherence::Uncached ? "uncached" : "self_invalidate");
        if (c.cpu_agents == c.agent_count) throw InputError("cpu_agents" + with + ", which needs an accelerator");
        const std::pair<bool, const char*> rejected[]{
            {c.owner_bypass_entries != 0, "owner_bypass_entries"},
            {c.bypass_resync == BypassResync::HeldMask, "bypass_resync"},
            {c.bypass_filter_bits != 0, "bypass_filter_bits"},
            {c.split_filter_bits != 0, "split_filter_bits"},
            {c.hidden_filter_buckets != 0, "hidden_filter_buckets"},
            {c.region_fill == RegionFill::Region, "region_fill"},
            {c.region_entry == RegionEntryFormat::Sectored, "region_entry"}};
        for (const auto& [set, field] : rejected)
            if (set) throw InputError(field + with);
        if (c.mode == Mode::Software && c.accel_coherence == AccelCoherence::SelfInvalidate)
            throw InputError("accel_coherence: self_invalidate is rejected in software mode");
    }
    switch (c.range_policy) {
    case RangePolicy::None: case RangePolicy::Trace: break;
    default: throw InputError("range_policy: unsupported value");
    }
    // An uncached range needs 0017's rules for agents the directory never
    // registers, so trace takes 0017's rejections whole, in every mode, active
    // or not (decision 0021 rows 3 and 10).
    if (c.range_policy == RangePolicy::Trace) {
        if (c.mode == Mode::Software)
            throw InputError("range_policy: trace is rejected in software mode, where every line is software");
        if (c.mode == Mode::Broadcast)
            throw InputError("range_policy: trace is rejected in broadcast mode, which has no directory");
        const std::pair<bool, const char*> rejected[]{
            {c.accel_coherence != AccelCoherence::Tracked, "accel_coherence"},
            {c.owner_bypass_entries != 0, "owner_bypass_entries"},
            {c.bypass_resync == BypassResync::HeldMask, "bypass_resync"},
            {c.bypass_filter_bits != 0, "bypass_filter_bits"},
            {c.split_filter_bits != 0, "split_filter_bits"},
            {c.hidden_filter_buckets != 0, "hidden_filter_buckets"},
            {c.region_fill == RegionFill::Region, "region_fill"},
            {c.region_entry == RegionEntryFormat::Sectored, "region_entry"}};
        for (const auto& [set, field] : rejected)
            if (set) throw InputError(std::string(field) + ": rejected with range_policy trace");
    }
    // Broadcast mode has no directory, so a directory option is an input error
    // there rather than inactive, which would let a typo run silently
    // (decision 0018 row 7).
    if (c.mode == Mode::Broadcast) {
        const std::pair<bool, const char*> rejected[]{
            {c.owner_bypass_entries != 0, "owner_bypass_entries"},
            {c.region_entry == RegionEntryFormat::Sectored, "region_entry"},
            {c.dual_merge == DualMerge::Lazy, "dual_merge"},
            {c.dual_pool_entries != 0, "dual_pool_entries"},
            {c.region_victim_probe == RegionVictimProbe::Region, "region_victim_probe"},
            {c.region_victim_choice == RegionVictimChoice::FewestLines, "region_victim_choice"},
            {c.region_fill == RegionFill::Region, "region_fill"},
            {c.bypass_resync == BypassResync::HeldMask, "bypass_resync"},
            {c.bypass_filter_bits != 0, "bypass_filter_bits"},
            {c.split_filter_bits != 0, "split_filter_bits"},
            {c.hidden_filter_buckets != 0, "hidden_filter_buckets"},
            {c.accel_coherence != AccelCoherence::Tracked, "accel_coherence"},
            {c.dual_region_owner == DualRegionOwner::Accelerator, "dual_region_owner"}};
        for (const auto& [set, field] : rejected)
            if (set) throw InputError(std::string(field) + ": rejected in broadcast mode, which has no directory");
    }
    // A skewed pool's rows keep the hashed index's tag, which needs S = 2^n. Its
    // tree_plru is least-recent touch, and round_robin has no meaning there. The
    // other options would each need their own relocation rules (decision 0022
    // row 12). Only where the pool is on.
    if (skewed_pool(c)) {
        const std::string name = c.dual_pool_index == PoolIndex::Skew ? "skew" : "skew_relocate";
        if (!power_of_two(c.dual_pool_entries / c.dual_pool_ways))
            throw InputError("dual_pool_index: " + name + " needs a power-of-two set count "
                             "(dual_pool_entries / dual_pool_ways)");
        const std::pair<bool, const char*> rejected[]{
            {c.replacement == Replacement::RoundRobin, "replacement"},
            {c.owner_bypass_entries != 0, "owner_bypass_entries"},
            {c.hidden_filter_buckets != 0, "hidden_filter_buckets"},
            {c.region_fill == RegionFill::Region, "region_fill"},
            {c.region_victim_choice == RegionVictimChoice::FewestLines, "region_victim_choice"},
            {c.accel_coherence != AccelCoherence::Tracked, "accel_coherence"},
            {c.range_policy == RangePolicy::Trace, "range_policy"}};
        for (const auto& [set, field] : rejected)
            if (set) throw InputError(std::string(field) + ": rejected with dual_pool_index " + name);
    }
    switch (c.dual_region_owner) {
    case DualRegionOwner::Any: case DualRegionOwner::Accelerator: break;
    default: throw InputError("dual_region_owner: unsupported value");
    }
    // Without an accelerator the region table could never hold an entry. Each
    // rejected option has rules that name the "Neither" row or a CPU-owned
    // region entry, and would need re-arguing (decision 0024 rows 6 and 7).
    // Only in dual mode, where the field is active.
    if (accelerator_regions(c)) {
        if (c.cpu_agents == c.agent_count)
            throw InputError("dual_region_owner: accelerator needs an accelerator (cpu_agents below agent_count)");
        const std::pair<bool, const char*> rejected[]{
            {c.owner_bypass_entries != 0, "owner_bypass_entries above 0"},
            {c.hidden_filter_buckets != 0, "hidden_filter_buckets above 0"},
            {c.region_fill == RegionFill::Region, "region_fill region"},
            {skewed_pool(c), c.dual_pool_index == PoolIndex::Skew ? "dual_pool_index skew"
                                                                   : "dual_pool_index skew_relocate"},
            {c.accel_coherence != AccelCoherence::Tracked, "accel_coherence other than tracked"},
            {c.range_policy == RangePolicy::Trace, "range_policy trace"}};
        for (const auto& [set, setting] : rejected)
            if (set) throw InputError(std::string("dual_region_owner: accelerator is rejected with ") + setting);
    }
    if (c.mode_switch_window > std::numeric_limits<std::uint32_t>::max())
        throw InputError("mode_switch_window: expected 0 through 2^32 - 1");
    if (c.mode_switch_window == 0) {
        if (c.mode_schedule != "none") throw InputError("mode_schedule: must be none with mode_switch_window 0");
        if (c.switch_dual_line_entries != 0)
            throw InputError("switch_dual_line_entries: must be 0 with mode_switch_window 0");
        if (c.switch_dual_region_entries != 0)
            throw InputError("switch_dual_region_entries: must be 0 with mode_switch_window 0");
    } else {
        if (c.mode == Mode::Software || c.mode == Mode::Broadcast)
            throw InputError(std::string("mode_switch_window: rejected in ") +
                             (c.mode == Mode::Software ? "software" : "broadcast") + " mode");
        if (c.mode_schedule.empty() || c.mode_schedule.find_first_not_of("lrd") != std::string::npos)
            throw InputError("mode_schedule: expected a word of the letters l, r and d with mode_switch_window above 0");
        if (letter_mode(c.mode_schedule[0]) != c.mode)
            throw InputError("mode_schedule: the first letter must name mode");
        if (c.switch_dual_line_entries == 0)
            throw InputError("switch_dual_line_entries: must be positive with mode_switch_window above 0");
        if (c.switch_dual_region_entries == 0)
            throw InputError("switch_dual_region_entries: must be positive with mode_switch_window above 0");
        check_ways(c, "directory_line_ways", c.directory_line_ways, "switch_dual_line_entries",
                   c.switch_dual_line_entries);
        check_ways(c, "directory_region_ways", c.directory_region_ways, "switch_dual_region_entries",
                   c.switch_dual_region_entries);
        // Each window runs a base mode, so the recall reaches every copy: each
        // of these leaves copies no entry registers, or makes a window's mode a
        // variant whose recall is not specified (decision 0025 row 9). In every
        // mode, since a field inactive in mode is active in another window.
        const std::pair<bool, const char*> rejected[]{
            {c.owner_bypass_entries != 0, "owner_bypass_entries"},
            {c.bypass_resync == BypassResync::HeldMask, "bypass_resync"},
            {c.bypass_filter_bits != 0, "bypass_filter_bits"},
            {c.split_filter_bits != 0, "split_filter_bits"},
            {c.hidden_filter_buckets != 0, "hidden_filter_buckets"},
            {c.accel_coherence != AccelCoherence::Tracked, "accel_coherence"},
            {c.range_policy == RangePolicy::Trace, "range_policy"},
            {c.dual_merge == DualMerge::Lazy, "dual_merge"},
            {c.dual_pool_entries != 0, "dual_pool_entries"},
            {c.region_victim_probe == RegionVictimProbe::Region, "region_victim_probe"},
            {c.region_victim_choice == RegionVictimChoice::FewestLines, "region_victim_choice"},
            {c.region_fill == RegionFill::Region, "region_fill"},
            {c.region_entry == RegionEntryFormat::Sectored, "region_entry"},
            {c.dual_region_owner == DualRegionOwner::Accelerator, "dual_region_owner"}};
        for (const auto& [set, field] : rejected)
            if (set) throw InputError(std::string(field) + ": rejected with mode_switch_window above 0");
    }
}

Mode window_mode(const Config& c, std::uint64_t seq) {
    if (c.mode_switch_window == 0) return c.mode;
    const auto window = std::min<std::uint64_t>(seq / c.mode_switch_window, c.mode_schedule.size() - 1);
    return letter_mode(c.mode_schedule[static_cast<std::size_t>(window)]);
}

Config window_config(const Config& c, std::uint64_t seq) {
    auto window = c;
    window.mode = window_mode(c, seq);
    if (c.mode_switch_window != 0 && window.mode == Mode::Dual) {
        window.directory_line_entries = c.switch_dual_line_entries;
        window.directory_region_entries = c.switch_dual_region_entries;
    }
    return window;
}

void validate_rtl_subset(const Config& c) {
    if (c.mode == Mode::Software || c.mode == Mode::Broadcast)
        throw InputError("mode: the RTL runs only line, region, and dual modes");
    // Rejected in every mode, so the generated package needs no fill constant.
    if (c.region_fill == RegionFill::Region) throw InputError("region_fill: the RTL does not run the region fill");
    // The bypassed-line filter is model only (decision 0012 row 9), rejected in
    // every mode.
    if (c.bypass_filter_bits != 0)
        throw InputError("bypass_filter_bits: the RTL does not run the bypassed-line filter");
    // Model only (decisions 0015 row 1 and 0022 row 14), rejected in every mode.
    if (c.dual_pool_index == PoolIndex::Hash)
        throw InputError("dual_pool_index: the RTL does not run the hashed pool index");
    if (c.dual_pool_index != PoolIndex::Modulo)
        throw InputError("dual_pool_index: the RTL does not run the skewed pool");
    // Model only (decision 0016 row 5), rejected in every mode.
    if (c.region_victim_probe == RegionVictimProbe::Region)
        throw InputError("region_victim_probe: the RTL does not run the region victim probe");
    // Model only (decision 0019 row 9), rejected in every mode.
    if (c.region_victim_choice == RegionVictimChoice::FewestLines)
        throw InputError("region_victim_choice: the RTL does not run the region victim choice");
    // Model only (decision 0017 row 12), rejected in every mode.
    if (c.accel_coherence != AccelCoherence::Tracked)
        throw InputError("accel_coherence: the RTL does not run untracked accelerators");
    // Model only (decision 0021 row 16). Declarations under none run: nothing reads them.
    if (c.range_policy == RangePolicy::Trace)
        throw InputError("range_policy: the RTL does not run range policies");
    // Model only (decision 0024 row 8), rejected in every mode.
    if (c.dual_region_owner == DualRegionOwner::Accelerator)
        throw InputError("dual_region_owner: the RTL does not run accelerator-owned regions");
    // Model only (decision 0025 row 10).
    if (c.mode_switch_window != 0)
        throw InputError("mode_switch_window: the RTL does not run mode switching");
}

Config parse_config(std::istream& input) {
    using namespace input_detail;
    std::map<std::string, Field> values;
    std::string line;
    std::size_t line_no = 0;
    while (next_line(input, line)) {
        ++line_no;
        try {
            if (ignored(line)) {
                require_ascii_line(line);
                continue;
            }
            // Keys/values have a stricter ASCII grammar below; retaining their
            // field-specific diagnostics is more useful than a generic ASCII error.
            const auto colon = line.find(':');
            const auto key = line.substr(0, colon);
            if (colon == std::string::npos || key.empty() ||
                !std::all_of(key.begin(), key.end(), [](char c) { return lower(c) || digit(c) || c == '_'; }))
                throw InputError("expected unindented key: value");
            if (std::find(fields.begin(), fields.end(), key) == fields.end())
                throw InputError(key + ": unknown key");
            if (colon + 1 >= line.size() || line[colon + 1] != ' ')
                throw InputError(key + ": colon must be followed by spaces");
            const auto start = line.find_first_not_of(' ', colon + 1);
            if (start == std::string::npos) throw InputError(key + ": missing value");
            const auto value = line.substr(start);
            if (digit(value[0])) {
                if (!std::all_of(value.begin(), value.end(), digit) || (value.size() > 1 && value[0] == '0'))
                    throw InputError(key + ": expected decimal integer without leading zeros");
            } else {
                if (!lower(value[0]) || !std::all_of(value.begin(), value.end(),
                        [](char c) { return lower(c) || digit(c) || c == '_'; }))
                    throw InputError(key + ": expected bare word or decimal integer");
                const std::array<std::string, 9> forbidden{"yes", "no", "on", "off", "true", "false", "null", "y", "n"};
                if (std::find(forbidden.begin(), forbidden.end(), value) != forbidden.end())
                    throw InputError(key + ": YAML boolean/null words are forbidden");
            }
            if (!values.emplace(key, Field{value, line_no}).second)
                throw InputError(key + ": duplicate key");
        } catch (const InputError& error) {
            throw InputError("configuration line " + std::to_string(line_no) + ": " + error.what());
        }
    }
    for (const auto& key : fields)
        if (values.count(key) == 0) throw InputError("configuration: missing field " + key);

    const auto integer = [&](const std::string& key, std::uint64_t max = std::numeric_limits<std::uint64_t>::max()) {
        const auto& f = values.at(key);
        try { return number(f.value, 10, key, max); }
        catch (const InputError& e) {
            throw InputError("configuration line " + std::to_string(f.line) + ": " + e.what());
        }
    };
    // Names are listed in enum order, so the index is the enum value.
    const auto choice = [&](const std::string& key, const std::vector<std::string>& names) {
        const auto& value = values.at(key).value;
        const auto found = std::find(names.begin(), names.end(), value);
        if (found != names.end()) return static_cast<int>(found - names.begin());
        std::string expected;
        for (std::size_t i = 0; i < names.size(); ++i)
            expected += (i == 0 ? "" : i + 1 < names.size() ? ", " : names.size() > 2 ? ", or " : " or ")
                        + names[i];
        throw InputError(key + ": expected " + expected);
    };
    constexpr auto max32 = std::numeric_limits<std::uint32_t>::max();
    Config c;
    c.memory_bytes = integer("memory_bytes");
    c.line_bytes = integer("line_bytes");
    c.region_lines = integer("region_lines");
    c.agent_count = static_cast<std::uint32_t>(integer("agent_count", max32));
    c.cpu_agents = static_cast<std::uint32_t>(integer("cpu_agents", max32));
    c.cpu_cache_lines = integer("cpu_cache_lines");
    c.accel_cache_lines = integer("accel_cache_lines");
    c.cache_ways = integer("cache_ways");
    c.directory_line_entries = integer("directory_line_entries");
    c.directory_line_ways = integer("directory_line_ways");
    c.directory_region_entries = integer("directory_region_entries");
    c.directory_region_ways = integer("directory_region_ways");
    c.owner_bypass_entries = integer("owner_bypass_entries");
    c.owner_bypass_ways = integer("owner_bypass_ways");
    c.dual_pool_entries = integer("dual_pool_entries");
    c.dual_pool_ways = integer("dual_pool_ways");
    c.bypass_filter_bits = integer("bypass_filter_bits");
    c.split_filter_bits = integer("split_filter_bits");
    c.split_filter_period = integer("split_filter_period");
    c.filter_hashes = integer("filter_hashes");
    c.hidden_filter_buckets = integer("hidden_filter_buckets");
    c.hidden_filter_counter_bits = integer("hidden_filter_counter_bits");
    c.tracked_accel_agents = static_cast<std::uint32_t>(integer("tracked_accel_agents", max32));
    c.mode_switch_window = integer("mode_switch_window", max32);
    c.mode_schedule = values.at("mode_schedule").value; // validate_config checks the word.
    c.switch_dual_line_entries = integer("switch_dual_line_entries");
    c.switch_dual_region_entries = integer("switch_dual_region_entries");
    c.seed = static_cast<std::uint32_t>(integer("seed", max32));
    try {
        c.mode = static_cast<Mode>(choice("mode", {"line", "region", "dual", "software", "broadcast"}));
        c.replacement = static_cast<Replacement>(choice("replacement", {"round_robin", "tree_plru"}));
        c.read_grant = static_cast<ReadGrant>(choice("read_grant", {"shared", "exclusive"}));
        c.dirty_transfer = static_cast<DirtyTransfer>(choice("dirty_transfer", {"memory", "forward"}));
        c.upgrade_grant = static_cast<UpgradeGrant>(choice("upgrade_grant", {"data", "permission"}));
        c.clean_eviction = static_cast<CleanEviction>(choice("clean_eviction", {"notify", "silent"}));
        c.region_entry = static_cast<RegionEntryFormat>(choice("region_entry", {"coarse", "sectored"}));
        c.dual_merge = static_cast<DualMerge>(choice("dual_merge", {"none", "lazy"}));
        c.dual_pool_index =
            static_cast<PoolIndex>(choice("dual_pool_index", {"modulo", "hash", "skew", "skew_relocate"}));
        c.dual_region_owner =
            static_cast<DualRegionOwner>(choice("dual_region_owner", {"any", "accelerator"}));
        c.region_victim_probe =
            static_cast<RegionVictimProbe>(choice("region_victim_probe", {"per_line", "region"}));
        c.region_victim_choice =
            static_cast<RegionVictimChoice>(choice("region_victim_choice", {"replacement", "fewest_lines"}));
        c.region_fill = static_cast<RegionFill>(choice("region_fill", {"none", "region"}));
        c.bypass_resync = static_cast<BypassResync>(choice("bypass_resync", {"none", "held_mask"}));
        c.accel_coherence =
            static_cast<AccelCoherence>(choice("accel_coherence", {"tracked", "uncached", "self_invalidate"}));
        c.range_policy = static_cast<RangePolicy>(choice("range_policy", {"none", "trace"}));
        validate_config(c);
    } catch (const InputError& e) {
        const std::string message(e.what());
        const auto key = message.substr(0, message.find(':'));
        throw InputError("configuration line " + std::to_string(values.at(key).line) + ": " + message);
    }
    return c;
}

} // namespace dgc
