#include "dgc/coherence_model.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace dgc {
namespace {

// A C string, not std::string: this runs billions of times on the success path.
void require(bool condition, const char* message) {
    if (!condition) throw ModelError(std::string("invariant: ") + message);
}

void check_line(const Config& c, std::uint64_t line) {
    require(line < c.memory_bytes && line % c.line_bytes == 0, "invalid aligned line address");
}

// The configured policy's per-set state is sized and in range; the other is empty.
void check_replacement(const Config& c, const ReplacementState& state, std::size_t slots, std::uint64_t ways,
                       const char* size_message, const char* pointer_message) {
    const auto sets = slots / ways;
    if (c.replacement == Replacement::RoundRobin) {
        require(state.next_way.size() == sets && state.tree.empty(), size_message);
        for (const auto way : state.next_way) require(way < ways, pointer_message);
    } else {
        require(state.next_way.empty() && state.tree.size() == sets * (ways - 1), size_message);
    }
}

} // namespace

void validate_snapshot(const Config& c, const ModelSnapshot& s) {
    const auto region_bytes = c.line_bytes * c.region_lines;
    const auto unit_bytes = c.mode == Mode::Region ? region_bytes : c.line_bytes;
    const auto unit_base = [=](std::uint64_t line) { return line - line % unit_bytes; };
    const bool software = c.mode == Mode::Software;
    // Software mode has no directory.
    const auto capacity = software ? 0
        : c.mode == Mode::Region ? c.directory_region_entries : c.directory_line_entries;
    const auto directory_ways = c.mode == Mode::Region ? c.directory_region_ways : c.directory_line_ways;
    const auto directory_sets = capacity / directory_ways;
    const auto region_sets = c.directory_region_entries / c.directory_region_ways;
    require(s.directory.size() == capacity, "directory capacity mismatch");
    check_replacement(c, s.directory_replacement, s.directory.size(), directory_ways,
                      "directory replacement state size mismatch", "directory pointer out of bounds");
    if (c.mode == Mode::Dual) {
        require(s.dual_regions.size() == c.directory_region_entries, "region table capacity mismatch");
        check_replacement(c, s.dual_region_replacement, s.dual_regions.size(), c.directory_region_ways,
                          "region table replacement state size mismatch", "region table pointer out of bounds");
    } else {
        require(s.dual_regions.empty() && s.dual_region_replacement.next_way.empty() &&
                s.dual_region_replacement.tree.empty(), "region table outside dual mode");
    }
    require(s.caches.size() == c.agent_count && s.next_transaction_id.size() == c.agent_count,
            "agent count mismatch");
    const auto valid_mask = (std::uint32_t{1} << c.agent_count) - 1;
    const bool bypass = owner_bypass(c);
    std::unordered_map<std::uint64_t, const RegionEntry*> regions(s.dual_regions.size());
    for (std::size_t index = 0; index < s.dual_regions.size(); ++index) {
        const auto& entry = s.dual_regions[index];
        require(entry.presence.size() == c.region_lines, "presence vector is not one bit per line");
        const bool any_present = std::find(entry.presence.begin(), entry.presence.end(), true) != entry.presence.end();
        if (!entry.valid) {
            require(!any_present && entry.bypass == BypassState::None, "invalid region slot has presence bits");
            continue;
        }
        require(bypass || entry.bypass == BypassState::None, "bypass state with the owner bypass off");
        check_line(c, entry.base);
        require(entry.base % region_bytes == 0, "invalid aligned region address");
        require(index / c.directory_region_ways == entry.base / region_bytes % region_sets,
                "region entry is in the wrong set");
        require(regions.emplace(entry.base, &entry).second, "duplicate region tag");
        require(entry.owner < c.agent_count, "region owner names nonexistent agent");
        // A granted or revoked entry may cover only unseen lines.
        require(any_present || entry.bypass != BypassState::None, "region entry has no present lines");
    }
    // A tag implies its region entry is valid, owned by the tag's agent, and granted.
    if (bypass) {
        require(s.bypass_tables.size() == c.agent_count, "bypass table count mismatch");
        const auto sets = c.owner_bypass_entries / c.owner_bypass_ways;
        for (std::uint32_t agent = 0; agent < c.agent_count; ++agent) {
            const auto& table = s.bypass_tables[agent];
            require(table.slots.size() == c.owner_bypass_entries, "bypass table capacity mismatch");
            check_replacement(c, table.replacement, table.slots.size(), c.owner_bypass_ways,
                              "bypass table replacement state size mismatch", "bypass table pointer out of bounds");
            std::unordered_set<std::uint64_t> tags(table.slots.size());
            for (std::size_t index = 0; index < table.slots.size(); ++index) {
                const auto& tag = table.slots[index];
                if (!tag.valid) continue;
                require(index / c.owner_bypass_ways == tag.base / region_bytes % sets, "bypass tag is in the wrong set");
                require(tags.insert(tag.base).second, "duplicate bypass tag");
                const auto region = regions.find(tag.base);
                require(region != regions.end() && region->second->owner == agent &&
                        region->second->bypass == BypassState::Granted, "bypass tag without its granted region entry");
            }
        }
    } else {
        require(s.bypass_tables.empty(), "bypass tables with the owner bypass off");
    }
    std::unordered_map<std::uint64_t, const DirectoryEntry*> directory(s.directory.size());
    for (std::size_t index = 0; index < s.directory.size(); ++index) {
        const auto& entry = s.directory[index];
        if (!entry.valid) {
            require(entry.state == DirectoryState::U && entry.mask == 0, "invalid directory slot has permissions");
            continue;
        }
        check_line(c, entry.base);
        require(entry.base % unit_bytes == 0, "invalid aligned unit address");
        require(index / directory_ways == entry.base / unit_bytes % directory_sets,
                "directory entry is in the wrong set");
        require(directory.emplace(entry.base, &entry).second, "duplicate directory tag");
        require((entry.mask & ~valid_mask) == 0, "directory mask names nonexistent agent");
        if (c.mode == Mode::Region)
            require(entry.mask != 0, "region entry has no registered agents");
        switch (entry.state) {
        case DirectoryState::U: require(entry.mask == 0, "U entry has permissions"); break;
        case DirectoryState::S: require(entry.mask != 0, "S entry has no sharers"); break;
        case DirectoryState::M:
            require(entry.mask != 0 && (entry.mask & (entry.mask - 1)) == 0, "M entry needs one owner");
            break;
        default: throw ModelError("invariant: invalid directory state");
        }
    }
    for (const auto& item : s.memory) {
        check_line(c, item.first);
        require(item.second.size() == c.line_bytes, "memory payload is not one line");
    }
    // Unordered: a full check at 64K cache lines builds these after every checked record.
    std::size_t cached_lines = 0;
    for (const auto& cache : s.caches) cached_lines += cache.slots.size();
    std::unordered_map<std::uint64_t, std::uint32_t> residents(cached_lines);
    std::unordered_map<std::uint64_t, std::uint32_t> unit_residents(cached_lines);
    std::unordered_set<std::uint64_t> exclusive(cached_lines);
    std::unordered_set<std::uint64_t> dirty(cached_lines);
    for (std::uint32_t agent = 0; agent < c.agent_count; ++agent) {
        const auto& cache = s.caches[agent];
        require(cache.slots.size() == cache_lines(c, agent), "cache capacity mismatch");
        check_replacement(c, cache.replacement, cache.slots.size(), c.cache_ways,
                          "cache replacement state size mismatch", "cache pointer out of bounds");
        const auto cache_sets = cache.slots.size() / c.cache_ways;
        for (std::size_t index = 0; index < cache.slots.size(); ++index) {
            const auto& line = cache.slots[index];
            if (line.state == CacheState::I) {
                require(!line.dirty, "invalid cache line is dirty");
                continue;
            }
            require(line.state == CacheState::S || line.state == CacheState::M, "invalid cache state");
            check_line(c, line.line);
            require(index / c.cache_ways == line.line / c.line_bytes % cache_sets, "cache line is in the wrong set");
            require(line.data.size() == c.line_bytes, "cache payload is not one line");
            const auto bit = std::uint32_t{1} << agent;
            require((residents[line.line] & bit) == 0, "duplicate cache tag");
            residents[line.line] |= bit;
            if (software) {
                // No permissions or coverage, and a retained clean copy may be
                // stale; two dirty copies mean the trace lacks a handoff.
                require(line.state == CacheState::M, "software line is not valid M");
                if (line.dirty) require(dirty.insert(line.line).second, "multiple dirty holders");
                continue;
            }
            unit_residents[unit_base(line.line)] |= bit;
            const auto found = directory.find(unit_base(line.line));
            if (found != directory.end()) {
                const auto& entry = *found->second;
                require((entry.mask & bit) != 0, "cached agent is not registered");
                if (line.state == CacheState::M)
                    require(entry.state == DirectoryState::M && entry.mask == bit, "M copy has conflicting directory permissions");
                else
                    require(!line.dirty && entry.state == DirectoryState::S, "S copy is dirty or has incompatible permissions");
            } else {
                // Dual mode: without a line entry, the line must be its owner's present
                // line, or any owner's line of a granted or revoked entry. regions is
                // empty in the other modes, so this always fails there.
                const auto region = regions.find(line.line - line.line % region_bytes);
                require(region != regions.end() && region->second->owner == agent &&
                        (region->second->presence[(line.line - region->first) / c.line_bytes] ||
                         region->second->bypass != BypassState::None),
                        "cache line has no directory coverage");
                require(line.state == CacheState::M, "present line is not M");
            }
            if (line.state == CacheState::M) require(exclusive.insert(line.line).second, "multiple M copies");
            if (line.dirty) require(dirty.insert(line.line).second, "multiple dirty holders");
            else {
                const auto memory = s.memory.find(line.line);
                const bool same = memory == s.memory.end()
                    ? std::all_of(line.data.begin(), line.data.end(), [](std::uint8_t b) { return b == 0; })
                    : line.data == memory->second;
                require(same, "clean cached data differs from memory");
            }
        }
    }
    for (const auto line : exclusive)
        require((residents.at(line) & (residents.at(line) - 1)) == 0, "M copy coexists with another valid copy");
    // Registration is exact with notify. A silent clean eviction leaves the
    // agent registered, so with silent it is only covering, checked above. With
    // the owner bypass, a split's line entry may name an owner that holds
    // nothing, so line entries are only covering too; presence bits stay exact,
    // since the owner's release, a split, or a sweep clears each one.
    const bool exact = c.clean_eviction == CleanEviction::Notify;
    if (exact && !bypass)
        for (const auto& item : directory)
            require(item.second->mask == unit_residents[item.first], "registered agent has no cached line");
    for (const auto& item : regions)
        for (std::size_t offset = 0; offset < item.second->presence.size(); ++offset) {
            const auto line = item.first + offset * c.line_bytes;
            // Only splits create line entries in a region, and every split revokes.
            if (item.second->bypass == BypassState::Granted)
                require(directory.count(line) == 0, "granted region has a line entry");
            if (!item.second->presence[offset]) continue;
            require(directory.count(line) == 0, "line has both a line entry and a presence bit");
            if (exact) require((residents[line] >> item.second->owner) & 1, "present line is not held by its owner");
        }
}

} // namespace dgc
