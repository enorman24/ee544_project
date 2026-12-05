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

// The configured policy's per-set state is sized and in range; the others are empty.
void check_replacement(const Config& c, const ReplacementState& state, std::size_t slots, std::uint64_t ways,
                       const char* size_message, const char* pointer_message) {
    const auto sets = slots / ways;
    require(state.stamps.empty() && state.touch_counter == 0, size_message);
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
    const bool broadcast = c.mode == Mode::Broadcast;
    // Software and broadcast modes have no directory. The dual pool's slots
    // back both entry types, with one replacement state.
    const bool pool = dual_pool(c);
    const auto capacity = software || broadcast ? 0
        : c.mode == Mode::Region ? c.directory_region_entries
        : pool ? c.dual_pool_entries : c.directory_line_entries;
    const auto directory_ways = c.mode == Mode::Region ? c.directory_region_ways
        : pool ? c.dual_pool_ways : c.directory_line_ways;
    const auto directory_sets = capacity / directory_ways;
    const auto region_entries = pool ? c.dual_pool_entries : c.directory_region_entries;
    const auto region_ways = pool ? c.dual_pool_ways : c.directory_region_ways;
    const auto region_sets = region_entries / region_ways;
    require(s.directory.size() == capacity, "directory capacity mismatch");
    // A skewed pool's valid slot is in its unit's row of its way, and its
    // replacement state is a stamp per slot (docs/protocol.md, Variant invariants).
    const bool skewed = skewed_pool(c);
    const auto in_place = [&](std::size_t index, std::uint64_t u, std::uint64_t ways, std::uint64_t sets) {
        return index / ways == (skewed ? pool_row(u, sets, index % ways) : table_set(directory_index(c), u, sets));
    };
    if (skewed)
        require(s.directory_replacement.next_way.empty() && s.directory_replacement.tree.empty() &&
                s.directory_replacement.stamps.size() == capacity, "skewed pool replacement state size mismatch");
    else
        check_replacement(c, s.directory_replacement, s.directory.size(), directory_ways,
                          "directory replacement state size mismatch", "directory pointer out of bounds");
    if (c.mode == Mode::Dual) {
        require(s.dual_regions.size() == region_entries, "region table capacity mismatch");
        if (pool) {
            require(s.dual_region_replacement.next_way.empty() && s.dual_region_replacement.tree.empty() &&
                    s.dual_region_replacement.stamps.empty(), "region table replacement state with the pool");
            for (std::size_t index = 0; index < s.directory.size(); ++index)
                require(!(s.directory[index].valid && s.dual_regions[index].valid), "pool slot holds two entries");
            // Distinct stamps make the victim unique.
            std::vector<std::uint64_t> stamps;
            for (std::size_t index = 0; skewed && index < capacity; ++index)
                if (s.directory[index].valid || s.dual_regions[index].valid)
                    stamps.push_back(s.directory_replacement.stamps[index]);
            std::sort(stamps.begin(), stamps.end());
            require(std::adjacent_find(stamps.begin(), stamps.end()) == stamps.end() &&
                    (stamps.empty() || stamps.back() < s.directory_replacement.touch_counter),
                    "skewed pool stamps are not distinct and below the counter");
        } else {
            check_replacement(c, s.dual_region_replacement, s.dual_regions.size(), c.directory_region_ways,
                              "region table replacement state size mismatch", "region table pointer out of bounds");
        }
    } else {
        require(s.dual_regions.empty() && s.dual_region_replacement.next_way.empty() &&
                s.dual_region_replacement.tree.empty(), "region table outside dual mode");
    }
    require(s.caches.size() == c.agent_count && s.next_transaction_id.size() == c.agent_count,
            "agent count mismatch");
    const auto valid_mask = (std::uint32_t{1} << c.agent_count) - 1;
    // Accelerator invariants: no mask bit, owner or presence bit names an
    // untracked accelerator, and under uncached its cache stays empty.
    const auto accelerator_mask = valid_mask & ~((std::uint32_t{1} << c.cpu_agents) - 1);
    const auto tracked_agents = std::uint64_t{c.cpu_agents} + c.tracked_accel_agents;
    const auto untracked_mask = c.accel_coherence == AccelCoherence::Tracked || tracked_agents >= c.agent_count
                                    ? 0 : valid_mask & ~((std::uint32_t{1} << tracked_agents) - 1);
    // Range policy invariants (docs/protocol.md): no entry tracks a software
    // range, and none registers an accelerator for an uncached range's line.
    const auto policy = [&](std::uint64_t line) { return line_policy(c, s.policies, line); };
    const auto unregistered = [&](std::uint64_t line) {
        return untracked_mask | (policy(line) == LinePolicy::Uncached ? accelerator_mask : 0);
    };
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
        require(!bypass_resync(c) || entry.bypass != BypassState::Revoked, "revoked region entry with the resync");
        check_line(c, entry.base);
        require(entry.base % region_bytes == 0, "invalid aligned region address");
        require(in_place(index, entry.base / region_bytes, region_ways, region_sets),
                "region entry is in the wrong set");
        require(regions.emplace(entry.base, &entry).second, "duplicate region tag");
        require(entry.owner < c.agent_count, "region owner names nonexistent agent");
        require(!untracked(c, entry.owner), "region entry owned by an untracked accelerator");
        require(!accelerator_regions(c) || entry.owner >= c.cpu_agents, "region entry owned by a CPU");
        require(policy(entry.base) != LinePolicy::Software, "region entry covers a software range");
        require(((unregistered(entry.base) >> entry.owner) & 1) == 0,
                "uncached range's region entry owned by an accelerator");
        // A granted or revoked entry may cover only unseen lines.
        require(any_present || entry.bypass != BypassState::None, "region entry has no present lines");
    }
    // Owner bypass: a tag implies its region entry is valid, owned by the tag's
    // agent, and granted. The region buffer's tags are checked against the
    // directory below.
    const bool buffer = region_buffer(c);
    if (bypass || buffer) {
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
                if (buffer) continue;
                const auto region = regions.find(tag.base);
                require(region != regions.end() && region->second->owner == agent &&
                        region->second->bypass == BypassState::Granted, "bypass tag without its granted region entry");
            }
        }
    } else {
        require(s.bypass_tables.empty(), "bypass tables with the owner bypass and region buffer off");
    }
    // Bypassed-line filter: a filter fills only by bypass fills, which need a
    // granted entry, and clears when its agent comes to own no granted or
    // revoked entry, so such an agent's filter is empty.
    const bool line_filter = bypass_filter(c);
    if (line_filter) {
        require(s.bypass_filters.size() == c.agent_count, "bypassed-line filter count mismatch");
        std::uint32_t owners = 0;
        for (const auto& item : regions)
            if (item.second->bypass != BypassState::None) owners |= std::uint32_t{1} << item.second->owner;
        for (std::uint32_t agent = 0; agent < c.agent_count; ++agent) {
            const auto& filter = s.bypass_filters[agent];
            require(filter.size() == c.bypass_filter_bits, "bypassed-line filter size mismatch");
            require(((owners >> agent) & 1) || std::find(filter.begin(), filter.end(), true) == filter.end(),
                    "bypassed-line filter not cleared with no granted or revoked entry");
        }
    } else {
        require(s.bypass_filters.empty(), "bypassed-line filters with the filter off");
    }
    // Recently-split filter: the Commit whose count reaches the period clears
    // the filter and resets the count, so a count is always below the period.
    if (split_filter(c)) {
        require(s.split_filter.size() == c.split_filter_bits, "recently-split filter size mismatch");
        require(s.split_filter_commits < c.split_filter_period, "recently-split filter count reached its period");
    } else {
        require(s.split_filter.empty() && s.split_filter_commits == 0, "recently-split filter with the filter off");
    }
    // Non-inclusive filter (docs/protocol.md, Non-inclusive invariants): its H
    // counters, each within c bits; every copy below that neither a line entry
    // nor its owner's set bit covers is hidden, and counts in its line's counter.
    const bool hiding = non_inclusive(c);
    require(s.hidden_counters.size() == (hiding ? c.hidden_filter_buckets : 0), "hidden counter count mismatch");
    std::vector<std::uint32_t> hidden_copies(s.hidden_counters.size());
    // Sectored entries hold per-line bits instead of a state and mask
    // (docs/protocol.md, Sectored invariants).
    const bool sectored = sectored_region(c);
    std::unordered_map<std::uint64_t, const DirectoryEntry*> directory(s.directory.size());
    for (std::size_t index = 0; index < s.directory.size(); ++index) {
        const auto& entry = s.directory[index];
        if (!entry.valid) {
            require(entry.state == DirectoryState::U && entry.mask == 0 && entry.lines.empty(),
                    "invalid directory slot has permissions");
            continue;
        }
        check_line(c, entry.base);
        require(entry.base % unit_bytes == 0, "invalid aligned unit address");
        require(in_place(index, entry.base / unit_bytes, directory_ways, directory_sets),
                "directory entry is in the wrong set");
        require(directory.emplace(entry.base, &entry).second, "duplicate directory tag");
        require((entry.mask & ~valid_mask) == 0, "directory mask names nonexistent agent");
        require((entry.mask & untracked_mask) == 0, "directory mask names an untracked accelerator");
        // Every region is wholly one policy, so its base gives a region entry's.
        require(policy(entry.base) != LinePolicy::Software, "directory entry tracks a software range");
        require((entry.mask & unregistered(entry.base)) == 0,
                "directory mask names an accelerator for an uncached range");
        if (sectored) {
            require(entry.state == DirectoryState::U && entry.mask == 0 && entry.lines.size() == c.region_lines,
                    "sectored entry is not one mask and M bit per line");
            bool tracks_a_line = false;
            for (const auto& bits : entry.lines) {
                require((bits.mask & ~valid_mask) == 0, "sectored line mask names nonexistent agent");
                require(!bits.m || (bits.mask != 0 && (bits.mask & (bits.mask - 1)) == 0),
                        "sectored M line needs one owner");
                tracks_a_line = tracks_a_line || bits.mask != 0;
            }
            require(tracks_a_line, "sectored entry tracks no line");
            continue;
        }
        require(entry.lines.empty(), "per-line bits outside a sectored entry");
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
    // Region buffer: a tag with permission P implies the entry registers its
    // agent with at least P (docs/protocol.md, Buffer invariant).
    if (buffer)
        for (std::uint32_t agent = 0; agent < c.agent_count; ++agent)
            for (const auto& tag : s.bypass_tables[agent].slots) {
                if (!tag.valid) continue;
                const auto found = directory.find(tag.base);
                require(found != directory.end() && (found->second->mask & (std::uint32_t{1} << agent)) != 0,
                        "region buffer tag without its agent in the region's mask");
                if (tag.m)
                    require(found->second->state == DirectoryState::M, "region buffer M tag in a region that is not M");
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
    // Copies outside coverage, kept apart for the duplicate-tag check only: a
    // self-invalidating accelerator's, and software lines'. The checks that use
    // residents read "any other valid copy" as any other covered copy.
    std::unordered_map<std::uint64_t, std::uint32_t> uncovered_residents;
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
            require(c.accel_coherence != AccelCoherence::Uncached || !untracked(c, agent),
                    "uncached accelerator holds a line");
            require(line.state == CacheState::S || line.state == CacheState::M, "invalid cache state");
            check_line(c, line.line);
            require(agent < c.cpu_agents || policy(line.line) != LinePolicy::Uncached,
                    "accelerator holds an uncached-range line");
            require(index / c.cache_ways == line.line / c.line_bytes % cache_sets, "cache line is in the wrong set");
            require(line.data.size() == c.line_bytes, "cache payload is not one line");
            const auto bit = std::uint32_t{1} << agent;
            const bool software_line = software || policy(line.line) == LinePolicy::Software;
            auto& holders = (untracked(c, agent) || software_line ? uncovered_residents : residents)[line.line];
            require((holders & bit) == 0, "duplicate cache tag");
            holders |= bit;
            if (untracked(c, agent)) {
                // Outside coverage, M exclusion and S equals memory, as a
                // software cache is: a valid copy may be stale, and may sit
                // beside a CPU's M copy. It is never dirty, so memory holds
                // every write it saw.
                require(line.state == CacheState::S && !line.dirty, "self-invalidating accelerator line is not clean S");
                continue;
            }
            if (software_line) {
                // No permissions or coverage, and a retained clean copy may be
                // stale; two dirty copies mean the trace lacks a handoff. A
                // software-range line never meets a hardware copy of itself.
                require(line.state == CacheState::M, "software line is not valid M");
                if (line.dirty) require(dirty.insert(line.line).second, "multiple dirty holders");
                continue;
            }
            unit_residents[unit_base(line.line)] |= bit;
            const auto found = directory.find(unit_base(line.line));
            if (found != directory.end()) {
                const auto& entry = *found->second;
                // A sectored copy is covered by its own line's bits.
                auto state = entry.state;
                auto mask = entry.mask;
                if (sectored) {
                    const auto& bits = entry.lines[(line.line - entry.base) / c.line_bytes];
                    state = line_state(bits);
                    mask = bits.mask;
                }
                require((mask & bit) != 0, "cached agent is not registered");
                if (line.state == CacheState::M)
                    require(state == DirectoryState::M && mask == bit, "M copy has conflicting directory permissions");
                else
                    require(!line.dirty && state == DirectoryState::S, "S copy is dirty or has incompatible permissions");
            } else if (!broadcast) {
                // Broadcast mode registers nothing, so it has no coverage to check.
                // Without a line entry, the line must be its owner's present line, or
                // any owner's line of a granted or revoked entry (dual mode), or a hidden
                // copy (non-inclusive filter); regions is empty outside dual mode.
                const auto region = regions.find(line.line - line.line % region_bytes);
                const auto present = region != regions.end() &&
                                     region->second->presence[(line.line - region->first) / c.line_bytes];
                if (hiding && !(present && region->second->owner == agent)) {
                    // N4: a set bit covers its owner's copy only, so another
                    // agent's copy beside it was missed, not hidden. N2: only S
                    // line entries hide, and a hidden copy cannot be written.
                    require(!present, "hidden copy of a line with a set presence bit");
                    require(line.state == CacheState::S && !line.dirty, "hidden copy is not clean S");
                    ++hidden_copies[hidden_bucket(c, line.line)];
                } else {
                    require(region != regions.end() && region->second->owner == agent &&
                            (present || region->second->bypass != BypassState::None),
                            "cache line has no directory coverage");
                    // With lazy merge or after a ReadNC a set bit may cover the
                    // owner's S copy, clean as under a line entry; an unseen line
                    // is always M.
                    require(line.state == CacheState::M || (present && shared_presence(c, s.policies, line.line)),
                            "present line is not M");
                    require(line.state == CacheState::M || !line.dirty, "S copy under a presence bit is dirty");
                    // The skip relies on this (docs/protocol.md, Filter invariants).
                    require(present || !line_filter ||
                            filter_maybe_present(s.bypass_filters[agent], line.line / c.line_bytes, c.filter_hashes),
                            "unseen line is absent from its owner's bypassed-line filter");
                }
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
    // N3: an undercount would let a miss skip the search and grant M beside a hidden copy.
    for (std::size_t bucket = 0; bucket < s.hidden_counters.size(); ++bucket) {
        require(s.hidden_counters[bucket] == hidden_copies[bucket], "hidden counter differs from its hidden copies");
        require(s.hidden_counters[bucket] < (std::uint32_t{1} << c.hidden_filter_counter_bits),
                "hidden counter above its maximum");
    }
    // Registration is exact with notify. A silent clean eviction leaves the
    // agent registered, so with silent it is only covering, checked above. With
    // the owner bypass, a split's line entry may name an owner that holds
    // nothing, so line entries are only covering too. Presence bits stay exact,
    // since the owner's release, a split, or a sweep clears each one, unless
    // lazy merge is also on (below).
    // A sectored entry's registration is exact per line, not per region.
    const bool exact = c.clean_eviction == CleanEviction::Notify;
    if (exact && sectored) {
        for (const auto& item : directory)
            for (std::size_t offset = 0; offset < item.second->lines.size(); ++offset)
                require(item.second->lines[offset].mask == residents[item.first + offset * c.line_bytes],
                        "registered agent does not hold the line");
    } else if (exact && !bypass) {
        for (const auto& item : directory)
            require(item.second->mask == unit_residents[item.first], "registered agent has no cached line");
    }
    for (const auto& item : regions)
        for (std::size_t offset = 0; offset < item.second->presence.size(); ++offset) {
            const auto line = item.first + offset * c.line_bytes;
            // Only splits create line entries in a region, and every split revokes.
            if (item.second->bypass == BypassState::Granted)
                require(directory.count(line) == 0, "granted region has a line entry");
            if (!item.second->presence[offset]) continue;
            require(directory.count(line) == 0, "line has both a line entry and a presence bit");
            // With the bypass, a merge can move a split's registration of an
            // owner that holds nothing into a presence bit.
            if (exact && !(bypass && lazy_merge(c)))
                require((residents[line] >> item.second->owner) & 1, "present line is not held by its owner");
        }
}

} // namespace dgc
