#include "dgc/coherence_model.hpp"

#include <algorithm>
#include <set>

namespace dgc {
namespace {

// A C string, not std::string: this runs billions of times on the success path.
void require(bool condition, const char* message) {
    if (!condition) throw ModelError(std::string("invariant: ") + message);
}

void check_line(const Config& c, std::uint64_t line) {
    require(line < c.memory_bytes && line % c.line_bytes == 0, "invalid aligned line address");
}

} // namespace

void validate_snapshot(const Config& c, const ModelSnapshot& s) {
    const auto region_bytes = c.line_bytes * c.region_lines;
    const auto unit_bytes = c.mode == Mode::Region ? region_bytes : c.line_bytes;
    const auto unit_base = [=](std::uint64_t line) { return line - line % unit_bytes; };
    const auto capacity = c.mode == Mode::Region ? c.directory_region_entries : c.directory_line_entries;
    require(s.directory.size() == capacity, "directory capacity mismatch");
    require(s.directory_next_slot < s.directory.size(), "directory pointer out of bounds");
    if (c.mode == Mode::Dual) {
        require(s.dual_regions.size() == c.directory_region_entries, "region table capacity mismatch");
        require(s.dual_region_next_slot < s.dual_regions.size(), "region table pointer out of bounds");
    } else {
        require(s.dual_regions.empty() && s.dual_region_next_slot == 0, "region table outside dual mode");
    }
    const auto valid_mask = (std::uint32_t{1} << agent_count) - 1;
    std::map<std::uint64_t, const RegionEntry*> regions;
    for (const auto& entry : s.dual_regions) {
        require(entry.presence.size() == c.region_lines, "presence vector is not one bit per line");
        const bool any_present = std::find(entry.presence.begin(), entry.presence.end(), true) != entry.presence.end();
        if (!entry.valid) {
            require(!any_present, "invalid region slot has presence bits");
            continue;
        }
        check_line(c, entry.base);
        require(entry.base % region_bytes == 0, "invalid aligned region address");
        require(regions.emplace(entry.base, &entry).second, "duplicate region tag");
        require(entry.owner < agent_count, "region owner names nonexistent agent");
        require(any_present, "region entry has no present lines");
    }
    std::map<std::uint64_t, const DirectoryEntry*> directory;
    for (const auto& entry : s.directory) {
        if (!entry.valid) {
            require(entry.state == DirectoryState::U && entry.mask == 0, "invalid directory slot has permissions");
            continue;
        }
        check_line(c, entry.base);
        require(entry.base % unit_bytes == 0, "invalid aligned unit address");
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
    std::map<std::uint64_t, std::uint32_t> residents;
    std::map<std::uint64_t, std::uint32_t> unit_residents;
    std::set<std::uint64_t> exclusive;
    std::set<std::uint64_t> dirty;
    for (std::uint32_t agent = 0; agent < agent_count; ++agent) {
        const auto& cache = s.caches[agent];
        require(cache.slots.size() == c.cache_lines_per_agent, "cache capacity mismatch");
        require(cache.next_slot < cache.slots.size(), "cache pointer out of bounds");
        for (const auto& line : cache.slots) {
            if (line.state == CacheState::I) {
                require(!line.dirty, "invalid cache line is dirty");
                continue;
            }
            require(line.state == CacheState::S || line.state == CacheState::M, "invalid cache state");
            check_line(c, line.line);
            require(line.data.size() == c.line_bytes, "cache payload is not one line");
            const auto bit = std::uint32_t{1} << agent;
            require((residents[line.line] & bit) == 0, "duplicate cache tag");
            residents[line.line] |= bit;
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
                // Dual mode: without a line entry, the line must be its owner's present line.
                // regions is empty in the other modes, so this always fails there.
                const auto region = regions.find(line.line - line.line % region_bytes);
                require(region != regions.end() && region->second->owner == agent &&
                        region->second->presence[(line.line - region->first) / c.line_bytes],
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
    for (const auto& item : directory)
        require(item.second->mask == unit_residents[item.first], "registered agent has no cached line");
    for (const auto& item : regions)
        for (std::size_t offset = 0; offset < item.second->presence.size(); ++offset) {
            if (!item.second->presence[offset]) continue;
            const auto line = item.first + offset * c.line_bytes;
            require(directory.count(line) == 0, "line has both a line entry and a presence bit");
            require((residents[line] >> item.second->owner) & 1, "present line is not held by its owner");
        }
}

} // namespace dgc
