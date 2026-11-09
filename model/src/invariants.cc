#include "dgc/coherence_model.hpp"

#include <set>

namespace dgc {
namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw ModelError("invariant: " + message);
}

void check_line(const Config& c, std::uint64_t line) {
    require(line < c.memory_bytes && line % c.line_bytes == 0, "invalid aligned line address");
}

} // namespace

void validate_snapshot(const Config& c, const ModelSnapshot& s) {
    const auto unit_bytes = c.line_bytes * (c.mode == Mode::Line ? 1 : c.region_lines);
    const auto unit_base = [=](std::uint64_t line) { return line - line % unit_bytes; };
    const auto capacity = c.mode == Mode::Line ? c.directory_line_entries : c.directory_region_entries;
    require(s.directory.size() == capacity, "directory capacity mismatch");
    require(s.directory_next_slot < s.directory.size(), "directory pointer out of bounds");
    const auto valid_mask = (std::uint32_t{1} << agent_count) - 1;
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
            require(found != directory.end(), "cache line has no directory coverage");
            const auto& entry = *found->second;
            require((entry.mask & bit) != 0, "cached agent is not registered");
            if (line.state == CacheState::M) {
                require(entry.state == DirectoryState::M && entry.mask == bit, "M copy has conflicting directory permissions");
                require(exclusive.insert(line.line).second, "multiple M copies");
            } else {
                require(!line.dirty && entry.state == DirectoryState::S, "S copy is dirty or has incompatible permissions");
            }
            if (line.dirty) require(dirty.insert(line.line).second, "multiple dirty holders");
            else {
                const auto memory = s.memory.find(line.line);
                for (std::size_t byte = 0; byte < line.data.size(); ++byte)
                    require(line.data[byte] == (memory == s.memory.end() ? 0 : memory->second[byte]),
                            "clean cached data differs from memory");
            }
        }
    }
    for (const auto line : exclusive)
        require((residents.at(line) & (residents.at(line) - 1)) == 0, "M copy coexists with another valid copy");
    for (const auto& item : directory)
        require(item.second->mask == unit_residents[item.first], "registered agent has no cached line");
}

} // namespace dgc
