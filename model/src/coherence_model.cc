#include "dgc/coherence_model.hpp"

#include <algorithm>

namespace dgc {
namespace {

std::size_t following(std::size_t way, std::size_t ways) { return way + 1 == ways ? 0 : way + 1; }

constexpr auto no_slot = static_cast<std::size_t>(-1);

// The way a new allocation takes in set. round_robin scans the set cyclically
// from its pointer for an invalid way, else takes the pointed-to way; tree_plru
// takes the first invalid way in way order, else the way the tree points to.
// invalid takes a slot index.
template<class Invalid>
std::size_t choose_way(const ReplacementState& state, Replacement policy, std::size_t set, std::size_t ways,
                       Invalid invalid) {
    const auto first = set * ways;
    if (policy == Replacement::RoundRobin) {
        const auto next = state.next_way[set];
        auto way = next;
        for (std::size_t examined = 0; examined < ways; ++examined) {
            if (invalid(first + way)) return way;
            way = following(way, ways);
        }
        return next;
    }
    for (std::size_t way = 0; way < ways; ++way)
        if (invalid(first + way)) return way;
    return plru_victim(state.tree, set, ways);
}

// A round_robin pointer moves past a newly allocated way and at no other time.
void advance(ReplacementState& state, Replacement policy, std::size_t slot, std::size_t ways) {
    if (policy == Replacement::RoundRobin) state.next_way[slot / ways] = following(slot % ways, ways);
}

// tree_plru's touch points are in the protocol; round_robin has none.
void touch(ReplacementState& state, Replacement policy, std::size_t slot, std::size_t ways) {
    if (policy == Replacement::TreePlru) plru_touch(state.tree, slot / ways, ways, slot % ways);
}

ReplacementState initial_replacement(Replacement policy, std::size_t slots, std::size_t ways) {
    ReplacementState state;
    if (policy == Replacement::RoundRobin) state.next_way.assign(slots / ways, 0);
    else state.tree.assign(slots / ways * (ways - 1), false);
    return state;
}

std::uint32_t bit(std::uint32_t agent) { return std::uint32_t{1} << agent; }

std::string context(const TraceRecord& r) {
    return "seq " + std::to_string(r.seq) + " agent " + std::to_string(r.agent) +
           " address " + std::to_string(r.address) + ": ";
}

} // namespace

CoherenceModel::CoherenceModel(const Config& config) : config_(config) {
    validate_config(config_);
    reset();
}

void CoherenceModel::reset() {
    failed_ = true;
    try {
        ModelSnapshot fresh;
        // Software mode has no directory. The dual pool's slots back both entry types.
        const bool pool = dual_pool(config_);
        const auto directory_entries = config_.mode == Mode::Software ? 0
            : config_.mode == Mode::Region ? config_.directory_region_entries
            : pool ? config_.dual_pool_entries : config_.directory_line_entries;
        const auto region_entries = config_.mode != Mode::Dual ? 0
            : pool ? config_.dual_pool_entries : config_.directory_region_entries;
        if (config_.cpu_cache_lines > std::vector<CacheLine>{}.max_size() ||
            config_.accel_cache_lines > std::vector<CacheLine>{}.max_size() ||
            directory_entries > fresh.directory.max_size() ||
            region_entries > fresh.dual_regions.max_size() ||
            config_.owner_bypass_entries > std::vector<BypassTag>{}.max_size() ||
            config_.region_lines > std::vector<bool>{}.max_size() ||
            config_.line_bytes > Bytes{}.max_size())
            throw ModelError("configured geometry exceeds host container capacity");
        const auto policy = config_.replacement;
        const auto cache_ways = static_cast<std::size_t>(config_.cache_ways);
        fresh.caches.resize(config_.agent_count);
        for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent) {
            auto& cache = fresh.caches[agent];
            cache.slots.resize(static_cast<std::size_t>(cache_lines(config_, agent)));
            cache.replacement = initial_replacement(policy, cache.slots.size(), cache_ways);
        }
        fresh.directory.resize(static_cast<std::size_t>(directory_entries));
        fresh.directory_replacement = initial_replacement(policy, fresh.directory.size(), directory_ways());
        if (region_entries != 0) {
            fresh.dual_regions.assign(static_cast<std::size_t>(region_entries),
                {false, 0, 0, std::vector<bool>(static_cast<std::size_t>(config_.region_lines))});
            if (!pool)
                fresh.dual_region_replacement = initial_replacement(
                    policy, fresh.dual_regions.size(), static_cast<std::size_t>(config_.directory_region_ways));
        }
        fresh.next_transaction_id.assign(config_.agent_count, 0);
        if (owner_bypass(config_)) {
            fresh.bypass_tables.resize(config_.agent_count);
            for (auto& table : fresh.bypass_tables) {
                table.slots.resize(static_cast<std::size_t>(config_.owner_bypass_entries));
                table.replacement = initial_replacement(policy, table.slots.size(),
                                                        static_cast<std::size_t>(config_.owner_bypass_ways));
            }
        }
        state_ = std::move(fresh);
        failed_ = false;
    } catch (const std::exception& e) {
        throw ModelError(std::string("cold reset failed: ") + e.what());
    }
}

const ModelSnapshot& CoherenceModel::snapshot() const {
    if (failed_) throw ModelError("run aborted; cold reset required before snapshot");
    return state_;
}

std::size_t plru_victim(const std::vector<bool>& tree, std::size_t set, std::size_t ways) {
    const auto first = set * (ways - 1);
    std::size_t node = 0;
    while (node < ways - 1) node = 2 * node + 1 + tree[first + node];
    return node - (ways - 1);
}

void plru_touch(std::vector<bool>& tree, std::size_t set, std::size_t ways, std::size_t way) {
    const auto first = set * (ways - 1);
    // Leaves follow the ways-1 internal nodes, so way w is node ways - 1 + w.
    for (auto node = ways - 1 + way; node != 0; node = (node - 1) / 2) {
        const auto parent = (node - 1) / 2;
        const bool upper = node == 2 * parent + 2;
        tree[first + parent] = !upper;
    }
}

std::size_t find_cache_slot(const Config& c, const CacheSnapshot& cache, std::uint64_t line) {
    const auto ways = static_cast<std::size_t>(c.cache_ways);
    const auto first = static_cast<std::size_t>(line / c.line_bytes % (cache.slots.size() / ways)) * ways;
    for (auto slot = first; slot < first + ways; ++slot)
        if (cache.slots[slot].state != CacheState::I && cache.slots[slot].line == line) return slot;
    return cache.slots.size();
}

std::uint64_t CoherenceModel::unit_base(std::uint64_t line) const {
    // Dual-mode line entries and probes are per line; only region entries are coarse.
    return config_.mode == Mode::Region ? region_base(line) : line;
}

std::uint64_t CoherenceModel::unit_lines() const {
    return config_.mode == Mode::Region ? config_.region_lines : 1;
}

std::uint64_t CoherenceModel::region_base(std::uint64_t line) const {
    return line - line % (config_.line_bytes * config_.region_lines);
}

// Region mode's one table is its region table; the dual pool holds line entries too.
std::size_t CoherenceModel::directory_ways() const {
    return static_cast<std::size_t>(config_.mode == Mode::Region ? config_.directory_region_ways
                                    : dual_pool(config_) ? config_.dual_pool_ways : config_.directory_line_ways);
}

// The dual region entries' ways and replacement state: the pool's with the pool on.
std::size_t CoherenceModel::region_ways() const {
    return static_cast<std::size_t>(dual_pool(config_) ? config_.dual_pool_ways : config_.directory_region_ways);
}

ReplacementState& CoherenceModel::region_replacement() {
    return dual_pool(config_) ? state_.directory_replacement : state_.dual_region_replacement;
}

std::size_t CoherenceModel::directory_set(std::uint64_t unit) const {
    const auto unit_bytes = config_.mode == Mode::Region ? config_.line_bytes * config_.region_lines
                                                         : config_.line_bytes;
    return static_cast<std::size_t>(unit / unit_bytes % (state_.directory.size() / directory_ways()));
}

std::size_t CoherenceModel::region_set(std::uint64_t base) const {
    const auto sets = state_.dual_regions.size() / region_ways();
    return static_cast<std::size_t>(base / (config_.line_bytes * config_.region_lines) % sets);
}

std::size_t CoherenceModel::find_directory(std::uint64_t unit) const {
    const auto ways = directory_ways();
    const auto first = directory_set(unit) * ways;
    for (auto i = first; i < first + ways; ++i)
        if (state_.directory[i].valid && state_.directory[i].base == unit) return i;
    return state_.directory.size();
}

std::size_t CoherenceModel::find_region(std::uint64_t base) const {
    if (state_.dual_regions.empty()) return 0; // Outside dual mode; 0 is the empty size, not found.
    const auto ways = region_ways();
    const auto first = region_set(base) * ways;
    for (auto i = first; i < first + ways; ++i)
        if (state_.dual_regions[i].valid && state_.dual_regions[i].base == base) return i;
    return state_.dual_regions.size();
}

// The agent's valid slots holding lines of unit, in address order.
std::vector<std::size_t> CoherenceModel::unit_slots(std::uint32_t agent, std::uint64_t unit) const {
    return span_slots(agent, unit, unit_lines());
}

// The agent's valid slots holding the lines from base, in address order. The
// consecutive lines fall in consecutive sets, so they all lie in the first
// min(lines, sets) sets from base's line.
std::vector<std::size_t> CoherenceModel::span_slots(std::uint32_t agent, std::uint64_t base,
                                                    std::uint64_t lines) const {
    const auto& slots = state_.caches[agent].slots;
    const auto ways = static_cast<std::size_t>(config_.cache_ways);
    const std::uint64_t sets = slots.size() / ways;
    const auto first_line = base / config_.line_bytes;
    const auto end = base + lines * config_.line_bytes;
    std::vector<std::size_t> found;
    for (std::uint64_t i = 0; i < std::min(lines, sets); ++i) {
        const auto first = static_cast<std::size_t>((first_line + i) % sets) * ways;
        for (auto slot = first; slot < first + ways; ++slot)
            if (slots[slot].state != CacheState::I && slots[slot].line >= base && slots[slot].line < end)
                found.push_back(slot);
    }
    std::sort(found.begin(), found.end(), [&](std::size_t a, std::size_t b) {
        return slots[a].line < slots[b].line;
    });
    return found;
}

// One bit per line of the region, set where a line entry tracks the line: R
// line-table searches, one per set, since consecutive lines map to consecutive sets.
std::vector<bool> CoherenceModel::tracked_lines(std::uint64_t region) const {
    std::vector<bool> tracked(static_cast<std::size_t>(config_.region_lines));
    for (std::size_t offset = 0; offset < tracked.size(); ++offset)
        tracked[offset] = find_directory(region + offset * config_.line_bytes) != state_.directory.size();
    return tracked;
}

// The slot of agent's bypass table holding region's tag, if any; none with the bypass off.
std::optional<std::size_t> CoherenceModel::find_tag(std::uint32_t agent, std::uint64_t region) const {
    if (state_.bypass_tables.empty()) return std::nullopt;
    const auto& slots = state_.bypass_tables[agent].slots;
    const auto ways = static_cast<std::size_t>(config_.owner_bypass_ways);
    const auto set = region / (config_.line_bytes * config_.region_lines) % (slots.size() / ways);
    for (auto slot = static_cast<std::size_t>(set) * ways; slot < (set + 1) * ways; ++slot)
        if (slots[slot].valid && slots[slot].base == region) return slot;
    return std::nullopt;
}

// A full set drops its victim tag silently: a missing tag only sends the
// owner's misses to the directory, which re-grants.
void CoherenceModel::install_tag(std::uint32_t agent, std::uint64_t region, const Transaction& tx,
                                 StepResult& result) {
    auto& table = state_.bypass_tables[agent];
    const auto ways = static_cast<std::size_t>(config_.owner_bypass_ways);
    const auto set = static_cast<std::size_t>(region / (config_.line_bytes * config_.region_lines) %
                                              (table.slots.size() / ways));
    const auto index = set * ways + choose_way(table.replacement, config_.replacement, set, ways,
                                               [&](std::size_t slot) { return !table.slots[slot].valid; });
    if (table.slots[index].valid) emit(result, EventKind::BypassTableEvict, agent, table.slots[index].base, tx);
    table.slots[index] = {true, region};
    advance(table.replacement, config_.replacement, index, ways);
    touch(table.replacement, config_.replacement, index, ways);
}

// Like freeing a directory entry, dropping a tag moves no replacement state.
void CoherenceModel::drop_tag(std::uint32_t agent, std::uint64_t region) {
    if (const auto slot = find_tag(agent, region)) state_.bypass_tables[agent].slots[*slot] = BypassTag{};
}

void CoherenceModel::emit(StepResult& result, EventKind kind, std::uint32_t agent, std::uint64_t line,
                          const Transaction& tx, DataSource source, DirectoryTable table) const {
    result.events.push_back({kind, tx.cause, agent, line, tx.key, source, tx.line, table});
}

CoherenceModel::Transaction CoherenceModel::request(std::uint32_t agent, std::uint64_t line,
                                                    EventKind kind, Cause cause, StepResult& result) {
    Transaction tx{{agent, state_.next_transaction_id[agent]++}, unit_base(line), line, cause};
    emit(result, kind, agent, line, tx, kind == EventKind::PutM ? DataSource::Cache : DataSource::None);
    return tx;
}

Bytes CoherenceModel::memory_read(const Transaction& tx, StepResult& result) {
    emit(result, EventKind::MemRead, tx.key.requester, tx.line, tx);
    const auto found = state_.memory.find(tx.line);
    Bytes data = found == state_.memory.end()
        ? Bytes(static_cast<std::size_t>(config_.line_bytes), 0) : found->second;
    emit(result, EventKind::MemData, tx.key.requester, tx.line, tx, DataSource::Memory);
    return data;
}

void CoherenceModel::writeback(const CacheLine& line, std::uint32_t agent,
                               const Transaction& tx, StepResult& result) {
    emit(result, EventKind::DirtyWriteback, agent, line.line, tx, DataSource::Cache);
    emit(result, EventKind::MemWrite, tx.key.requester, line.line, tx, DataSource::Cache);
    state_.memory[line.line] = line.data;
    emit(result, EventKind::MemAck, tx.key.requester, line.line, tx);
}

// A probe of the lines from base, its scope. Returns the target line's bytes if
// the holder forwarded them to the requester.
std::optional<Bytes> CoherenceModel::probe(std::uint32_t agent, std::uint64_t base, std::uint64_t lines,
                                           bool invalidate, const Transaction& tx, StepResult& result) {
    emit(result, invalidate ? EventKind::ProbeI : EventKind::ProbeS, agent, base, tx);
    auto& cache = state_.caches[agent];
    const auto matching = span_slots(agent, base, lines);
    std::optional<Bytes> forwarded;
    for (const auto index : matching) {
        auto& slot = cache.slots[index];
        const auto line = slot.line;
        // Only a demand's own probe forwards, and only its dirty target line;
        // a replacement probe's scope never covers the target.
        const bool forward = slot.dirty && config_.dirty_transfer == DirtyTransfer::Forward &&
                             tx.cause == Cause::Coherence && line == tx.line;
        if (forward) {
            emit(result, EventKind::FwdData, agent, line, tx, DataSource::Cache);
            forwarded = slot.data;
        }
        // A forwarded GetM's line moves to the requester and skips memory. For a
        // GetS the holder keeps a clean S copy, so memory must be written too:
        // there is no O state to leave the dirty copy with the holder.
        if (slot.dirty && !(forward && invalidate)) {
            emit(result, EventKind::ProbeData, agent, line, tx, DataSource::Cache);
            writeback(slot, agent, tx, result);
        }
        if (invalidate) {
            slot = CacheLine{};
            emit(result, EventKind::Invalidate, agent, line, tx);
        } else {
            if (slot.state == CacheState::M) emit(result, EventKind::Downgrade, agent, line, tx);
            slot.state = CacheState::S;
            slot.dirty = false;
        }
    }
    // Even an absent copy responds; the requester's transaction key is echoed.
    emit(result, EventKind::ProbeDone, agent, base, tx);
    result.events.back().empty_probe = matching.empty();
    result.events.back().forwarded = forwarded.has_value();
    return forwarded;
}

// A none entry with no present line tracks nothing, so it is freed at once. A
// granted or revoked entry stays: its owner may still hold unseen lines.
void CoherenceModel::clear_presence(RegionEntry& region, std::uint64_t line,
                                    const Transaction& tx, StepResult& result) {
    region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)] = false;
    if (region.bypass != BypassState::None ||
        std::find(region.presence.begin(), region.presence.end(), true) != region.presence.end())
        return;
    free_region(region, tx, result);
}

void CoherenceModel::free_region(RegionEntry& region, const Transaction& tx, StepResult& result) {
    const auto base = region.base;
    region.valid = false;
    region.base = 0;
    region.owner = 0;
    region.presence.assign(region.presence.size(), false);
    region.bypass = BypassState::None;
    emit(result, EventKind::DirectoryFree, tx.key.requester, base, tx, DataSource::None, DirectoryTable::Region);
}

// The owner bypass's replacement of a granted or revoked victim: one
// REGION-scope ProbeI to the owner, masking the lines a line entry tracks
// (none in a granted region). An unmasked copy can only be the owner's, covered
// by the victim alone, so it goes; a masked copy stays covered by its line
// entry. The owner answers ProbeDone even if it held nothing unmasked.
void CoherenceModel::sweep(const RegionEntry& victim, const Transaction& tx, StepResult& result) {
    const auto masked = victim.bypass == BypassState::Revoked
        ? tracked_lines(victim.base) : std::vector<bool>(static_cast<std::size_t>(config_.region_lines));
    emit(result, EventKind::ProbeI, victim.owner, victim.base, tx);
    result.events.back().sweep = true;
    auto& cache = state_.caches[victim.owner];
    bool held = false;
    for (const auto index : span_slots(victim.owner, victim.base, config_.region_lines)) {
        auto& slot = cache.slots[index];
        const auto line = slot.line;
        if (masked[static_cast<std::size_t>((line - victim.base) / config_.line_bytes)]) continue;
        held = true;
        if (slot.dirty) {
            emit(result, EventKind::ProbeData, victim.owner, line, tx, DataSource::Cache);
            writeback(slot, victim.owner, tx, result);
        }
        slot = CacheLine{};
        emit(result, EventKind::Invalidate, victim.owner, line, tx);
    }
    drop_tag(victim.owner, victim.base);
    emit(result, EventKind::ProbeDone, victim.owner, victim.base, tx);
    result.events.back().empty_probe = !held;
}

void CoherenceModel::release(std::uint32_t agent, std::size_t index, StepResult& result) {
    auto& slot = state_.caches[agent].slots[index];
    const auto line = slot.line;
    if (!slot.dirty && config_.clean_eviction == CleanEviction::Silent) {
        // No message and no transaction: the directory keeps the agent
        // registered, so registration becomes covering rather than exact.
        result.events.push_back({EventKind::SilentEviction, Cause::CacheReplacement, agent, line, std::nullopt,
                                 DataSource::None, line});
        slot = CacheLine{};
        result.events.push_back({EventKind::Invalidate, Cause::CacheReplacement, agent, line, std::nullopt,
                                 DataSource::None, line});
        return;
    }
    const auto tx = request(agent, line, slot.dirty ? EventKind::PutM : EventKind::PutS,
                            Cause::CacheReplacement, result);
    const auto dir_index = find_directory(tx.unit);
    if (dir_index != state_.directory.size() && sectored_region(config_)) {
        // The entry knows which lines each agent holds, so the last-line bit
        // tells it nothing: the release clears the victim line's bits alone.
        auto& entry = state_.directory[dir_index];
        auto& bits = entry.lines[static_cast<std::size_t>((line - entry.base) / config_.line_bytes)];
        if ((bits.mask & bit(agent)) == 0) throw ModelError("releasing agent is not registered");
        if (slot.dirty) writeback(slot, agent, tx, result);
        bits.mask &= ~bit(agent);
        bits.m = false;
        if (std::all_of(entry.lines.begin(), entry.lines.end(), [](const LineBits& b) { return b.mask == 0; })) {
            entry = DirectoryEntry{};
            emit(result, EventKind::DirectoryFree, agent, tx.unit, tx, DataSource::None, DirectoryTable::Region);
        }
    } else if (dir_index != state_.directory.size()) {
        auto& entry = state_.directory[dir_index];
        if ((entry.mask & bit(agent)) == 0) throw ModelError("releasing agent is not registered");
        if (slot.dirty) writeback(slot, agent, tx, result);
        const bool last_line = unit_slots(agent, tx.unit).size() == 1; // Only the victim.
        if (last_line) {
            entry.mask &= ~bit(agent);
            if (entry.mask == 0) {
                entry = DirectoryEntry{};
                emit(result, EventKind::DirectoryFree, agent, tx.unit, tx, DataSource::None,
                     config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line);
            }
        }
    } else {
        // Without a line entry, only the owner's region entry can cover the line:
        // its presence bit, or a granted or revoked entry whatever the bit.
        // dual_regions is empty outside dual mode, so this always throws there.
        const auto region_index = find_region(region_base(line));
        if (region_index == state_.dual_regions.size()) throw ModelError("release has no directory coverage");
        auto& region = state_.dual_regions[region_index];
        const auto offset = static_cast<std::size_t>((line - region.base) / config_.line_bytes);
        const bool unseen = region.bypass != BypassState::None && !region.presence[offset];
        if (region.owner != agent || !(region.presence[offset] || unseen))
            throw ModelError("releasing agent is not registered");
        if (unseen) emit(result, EventKind::BypassUnseenRelease, agent, line, tx);
        if (slot.dirty) writeback(slot, agent, tx, result);
        clear_presence(region, line, tx, result);
        // A granted or revoked entry is freed only by the last-line bit, region
        // mode's rule computed over the region: the owner holds nothing else in
        // it, and drops its tag as it sends the release.
        if (region.bypass != BypassState::None && span_slots(agent, region.base, config_.region_lines).size() == 1) {
            drop_tag(agent, region.base);
            free_region(region, tx, result);
        }
    }
    emit(result, EventKind::ReleaseAck, agent, line, tx);
    // Keep victim bytes until the release is acknowledged.
    slot = CacheLine{};
    emit(result, EventKind::Invalidate, agent, line, tx);
}

std::size_t CoherenceModel::allocate_cache(std::uint32_t agent, std::uint64_t line, StepResult& result) {
    auto& cache = state_.caches[agent];
    const auto ways = static_cast<std::size_t>(config_.cache_ways);
    const auto set = static_cast<std::size_t>(line / config_.line_bytes % (cache.slots.size() / ways));
    const auto index = set * ways + choose_way(cache.replacement, config_.replacement, set, ways,
        [&](std::size_t slot) { return cache.slots[slot].state == CacheState::I; });
    if (cache.slots[index].state != CacheState::I) {
        if (config_.mode == Mode::Software) software_evict(agent, index, result);
        else release(agent, index, result);
    }
    advance(cache.replacement, config_.replacement, index, ways);
    return index;
}

// Removes the valid line entry (in region mode, region entry) in slot index to
// make room for an allocation whose victims have the given cause: ProbeI every
// registered holder. With lazy merge, a victim whose mask names one agent that
// owns its region's published entry is folded into that entry instead: the
// mask {o} and the set bit both say that only o may hold the line, so nothing
// is sent and o's cache is unchanged. In the pool, a region entry this
// transaction allocates is written only after its victim is gone, so it is
// never found here.
void CoherenceModel::evict_line_entry(std::size_t index, Cause cause, const Transaction& tx,
                                      StepResult& result) {
    auto& entry = state_.directory[index];
    const auto table = config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line;
    const Transaction victim_tx{tx.key, entry.base, tx.line, cause};
    // A sectored victim's holders are the agents in any line's mask; each
    // gets one probe over the whole region, as a coarse victim's do.
    auto holders = entry.mask;
    for (const auto& bits : entry.lines) holders |= bits.mask;
    if (lazy_merge(config_) && holders != 0 && (holders & (holders - 1)) == 0) {
        std::uint32_t sharer = 0;
        while (holders != bit(sharer)) ++sharer;
        const auto region_index = find_region(region_base(entry.base));
        if (region_index != state_.dual_regions.size() && state_.dual_regions[region_index].owner == sharer) {
            auto& region = state_.dual_regions[region_index];
            region.presence[static_cast<std::size_t>((entry.base - region.base) / config_.line_bytes)] = true;
            emit(result, EventKind::LineMerge, sharer, entry.base, victim_tx);
            emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None, table);
            entry = DirectoryEntry{};
            return;
        }
        emit(result, EventKind::UnmergedVictim, sharer, entry.base, victim_tx);
    }
    for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent)
        if (holders & bit(agent)) probe(agent, entry.base, unit_lines(), true, victim_tx, result);
    emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None, table);
    entry = DirectoryEntry{};
}

// Removes the valid dual region entry in slot index for an allocation whose
// victims have the given cause. Line entries of the region stay. A none victim
// gets one line-scope probe per present line; each names its own line, so the
// transaction keeps the target's unit. A granted or revoked victim is swept.
void CoherenceModel::evict_region_entry(std::size_t index, Cause cause, const Transaction& tx,
                                        StepResult& result) {
    auto& entry = state_.dual_regions[index];
    auto victim_tx = tx;
    victim_tx.cause = cause;
    if (entry.bypass == BypassState::None) {
        for (std::size_t offset = 0; offset < entry.presence.size(); ++offset)
            if (entry.presence[offset])
                probe(entry.owner, entry.base + offset * config_.line_bytes, 1, true, victim_tx, result);
    } else {
        if (entry.bypass == BypassState::Granted)
            emit(result, EventKind::BypassRevoke, entry.owner, entry.base, victim_tx);
        sweep(entry, victim_tx, result);
    }
    emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None,
         DirectoryTable::Region);
    entry = RegionEntry{false, 0, 0, std::vector<bool>(entry.presence.size())};
}

// Called only when no entry tracks tx.unit. keep is the pool slot of the
// region entry a split is splitting, or no_slot: a split never evicts it, so under
// round_robin the victim is the next way instead and the pointer moves past
// the way taken, as always. tree_plru never points at it, since the split has
// just touched it.
std::size_t CoherenceModel::allocate_directory(const Transaction& tx, std::size_t keep, StepResult& result) {
    const bool pool = dual_pool(config_);
    const auto ways = directory_ways();
    const auto set = directory_set(tx.unit);
    auto way = choose_way(state_.directory_replacement, config_.replacement, set, ways, [&](std::size_t slot) {
        return !state_.directory[slot].valid && !(pool && state_.dual_regions[slot].valid);
    });
    if (set * ways + way == keep) {
        if (config_.replacement != Replacement::RoundRobin) throw ModelError("a split chose its own region entry");
        way = following(way, ways);
    }
    const auto index = set * ways + way;
    // Dual mode allocates line entries only for splits.
    const auto cause = config_.mode == Mode::Dual ? Cause::SplitReplacement : Cause::DirectoryReplacement;
    if (state_.directory[index].valid) evict_line_entry(index, cause, tx, result);
    else if (pool && state_.dual_regions[index].valid) evict_region_entry(index, cause, tx, result);
    state_.directory[index] = {true, tx.unit, DirectoryState::U, 0,
        std::vector<LineBits>(sectored_region(config_) ? static_cast<std::size_t>(config_.region_lines) : 0)};
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, tx.unit, tx, DataSource::None,
         config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line);
    advance(state_.directory_replacement, config_.replacement, index, ways);
    touch(state_.directory_replacement, config_.replacement, index, ways);
    return index;
}

// The new entry's owner is the requester; its presence bit is set at Commit.
// In the pool the victim may be a line entry, also with cause directory_replacement.
std::size_t CoherenceModel::allocate_region(const Transaction& tx, StepResult& result) {
    const bool pool = dual_pool(config_);
    const auto ways = region_ways();
    const auto set = region_set(region_base(tx.line));
    const auto index = set * ways + choose_way(region_replacement(), config_.replacement, set, ways,
        [&](std::size_t slot) { return !state_.dual_regions[slot].valid && !(pool && state_.directory[slot].valid); });
    if (state_.dual_regions[index].valid) evict_region_entry(index, Cause::DirectoryReplacement, tx, result);
    else if (pool && state_.directory[index].valid) evict_line_entry(index, Cause::DirectoryReplacement, tx, result);
    auto& entry = state_.dual_regions[index];
    entry.valid = true;
    entry.base = region_base(tx.line);
    entry.owner = tx.key.requester;
    entry.bypass = BypassState::None; // The caller decides the grant.
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, entry.base, tx, DataSource::None,
         DirectoryTable::Region);
    advance(region_replacement(), config_.replacement, index, ways);
    touch(region_replacement(), config_.replacement, index, ways);
    return index;
}

void CoherenceModel::access(CacheLine& slot, const TraceRecord& r, StepResult& result) {
    const auto offset = static_cast<std::size_t>(r.address - slot.line);
    const auto size = static_cast<std::size_t>(r.size);
    if (r.op == Op::Read) {
        result.read_bytes.assign(slot.data.begin() + offset, slot.data.begin() + offset + size);
    } else {
        if (slot.state != CacheState::M) throw ModelError("store lacks M permission");
        for (std::size_t i = 0; i < size; ++i)
            slot.data[offset + i] = static_cast<std::uint8_t>(*r.value >> (8 * i));
        slot.dirty = true;
    }
}

// A data miss in a region whose tag the requester holds reads memory directly
// and completes with no directory message. Memory is current: a granted region
// has no line entries, so any other agent's access is a split, which revokes
// first, and the only agent that can hold a line of the region is the owner,
// which is missing this one. The line is installed M and clean, as for a
// region GrantM.
void CoherenceModel::bypass_fill(const TraceRecord& r, std::size_t index, std::size_t tag, StepResult& result) {
    auto& table = state_.bypass_tables[r.agent];
    touch(table.replacement, config_.replacement, tag, static_cast<std::size_t>(config_.owner_bypass_ways));
    const auto line = r.address - r.address % config_.line_bytes;
    const Transaction tx{{r.agent, state_.next_transaction_id[r.agent]++}, line, line, Cause::Coherence};
    auto& cache = state_.caches[r.agent];
    cache.slots[index] = {CacheState::M, false, line, memory_read(tx, result)};
    touch(cache.replacement, config_.replacement, index, static_cast<std::size_t>(config_.cache_ways));
    access(cache.slots[index], r, result);
    emit(result, EventKind::BypassFill, r.agent, line, tx);
}

// A directory demand (GetS, GetM or Upgrade) for the record's line, filling
// slot index of the requester's cache; its victim is already released.
void CoherenceModel::demand(const TraceRecord& r, std::size_t index, bool present, StepResult& result) {
    const auto line = r.address - r.address % config_.line_bytes;
    auto& cache = state_.caches[r.agent];
    const auto cache_ways = static_cast<std::size_t>(config_.cache_ways);
    const bool writing = r.op == Op::Write;
    // A write to an S copy asks for permission only; it keeps its bytes.
    const bool upgrade = present && writing && config_.upgrade_grant == UpgradeGrant::Permission;
    const auto tx = request(r.agent, line, upgrade ? EventKind::Upgrade : writing ? EventKind::GetM : EventKind::GetS,
                            Cause::Coherence, result);
    const auto demand_event = result.events.size() - 1;
    // Dual mode looks up both tables. A demand touches the entry it finds in
    // each table, even a region entry that a line entry overrides; allocations
    // touch their new entries. The region entry is touched first, so in a pool
    // set holding both, the line entry that serves the demand is the more recent.
    const auto line_index = find_directory(tx.unit);
    const bool line_found = line_index != state_.directory.size();
    auto region_index = find_region(region_base(line));
    const bool region_found = region_index != state_.dual_regions.size();
    if (region_found) touch(region_replacement(), config_.replacement, region_index, region_ways());
    if (line_found) touch(state_.directory_replacement, config_.replacement, line_index, directory_ways());
    // A sectored entry's transition reads and writes the target line's bits
    // alone, as the line entry that line would have in line mode.
    const bool sectored = sectored_region(config_);
    const auto offset = static_cast<std::size_t>((line - region_base(line)) / config_.line_bytes);
    const auto as_line_entry = [&](const DirectoryEntry& entry) {
        if (!sectored) return entry;
        const auto& bits = entry.lines[offset];
        return DirectoryEntry{true, line, line_state(bits), bits.mask, {}};
    };
    if (line_found) result.events[demand_event].found_entry = as_line_entry(state_.directory[line_index]);
    if (region_found) {
        const auto& region = state_.dual_regions[region_index];
        result.events[demand_event].found_region_owner = region.owner;
        result.events[demand_event].found_region_present =
            region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)];
        result.events[demand_event].found_region_bypassed = region.bypass != BypassState::None;
    }
    // One operation is active at a time, so nothing can remove the requester's
    // S copy, or its registration, before this Upgrade. After a lazy merge
    // that registration may be a set bit in the requester's own region entry.
    if (upgrade) {
        const auto& event = result.events[demand_event];
        const auto& found = event.found_entry;
        const bool sharer = found && found->state == DirectoryState::S && (found->mask & bit(r.agent)) != 0;
        const bool merged = !found && lazy_merge(config_) && event.found_region_owner == r.agent &&
                            event.found_region_present;
        if (!sharer && !merged) throw ModelError("Upgrade requester is not a registered sharer");
    }
    const bool region_routed = config_.mode == Mode::Dual && !line_found;
    // A non-owner's demand on a line no line entry tracks splits the line out
    // of the owner's region into the line table.
    const bool split = region_routed && region_found && state_.dual_regions[region_index].owner != r.agent;
    if (region_routed && !split) {
        // The line is private to its region's owner, so even a read gets M and
        // a later write hits.
        bool grant_bypass = false;
        if (!region_found) {
            region_index = allocate_region(tx, result);
            // Line entries outlive region entries, so a grant needs every line
            // of the region untracked: a line another agent holds would let the
            // owner bypass to M beside that copy.
            if (owner_bypass(config_)) {
                const auto tracked = tracked_lines(region_base(line));
                grant_bypass = std::find(tracked.begin(), tracked.end(), true) == tracked.end();
                if (!grant_bypass) emit(result, EventKind::BypassGrantRefused, r.agent, region_base(line), tx);
            }
        } else {
            // A directory miss on the owner's granted entry proves its tag is
            // gone (a tag would have served the miss), so it is re-granted.
            grant_bypass = state_.dual_regions[region_index].bypass == BypassState::Granted;
        }
        // An Upgrade here is the owner's write to a merged S copy, which is
        // clean: it keeps its own bytes and the GrantM has no data.
        auto data = upgrade ? cache.slots[index].data : memory_read(tx, result);
        emit(result, EventKind::GrantM, r.agent, line, tx, upgrade ? DataSource::None : DataSource::Memory);
        if (grant_bypass) {
            emit(result, EventKind::BypassGrant, r.agent, region_base(line), tx);
            install_tag(r.agent, region_base(line), tx, result);
        }
        cache.slots[index] = {CacheState::M, false, line, std::move(data)};
        touch(cache.replacement, config_.replacement, index, cache_ways);
        access(cache.slots[index], r, result);
        emit(result, EventKind::Commit, r.agent, line, tx);
        auto& region = state_.dual_regions[region_index];
        region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)] = true;
        if (grant_bypass) region.bypass = BypassState::Granted;
        emit(result, EventKind::CommitAck, r.agent, line, tx);
        return;
    }
    const auto keep = split && dual_pool(config_) ? region_index : no_slot;
    auto& stored = state_.directory[line_found ? line_index : allocate_directory(tx, keep, result)];
    auto entry = as_line_entry(stored);
    // A sectored demand probe has LINE scope: the target alone.
    const auto scope = sectored ? line : tx.unit;
    const auto scope_lines = sectored ? 1 : unit_lines();
    bool transferred = false;
    bool unseen = false;
    if (split) {
        // A present line is the owner's copy (M, or S after a lazy merge), so
        // the new entry starts as M, {owner} and the line transition probes it;
        // a ProbeS leaves an S copy as it is. A granted or revoked
        // owner may hold the target unseen, even dirty, with its bit clear, so
        // that split starts the same way.
        const auto& region = state_.dual_regions[region_index];
        transferred = region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)];
        unseen = !transferred && region.bypass != BypassState::None;
        if (transferred || unseen) entry = {true, tx.unit, DirectoryState::M, bit(region.owner), {}};
        // The probe to a granted owner carries the revoke bit: the owner drops
        // its tag as it handles the probe.
        if (region.bypass == BypassState::Granted) drop_tag(region.owner, region.base);
    }
    auto proposed = entry; // Publish the new permissions only at Commit.
    CacheState grant = CacheState::S;
    std::optional<Bytes> forwarded; // At most one holder has the target dirty.
    if (writing) {
        for (std::uint32_t other = 0; other < config_.agent_count; ++other)
            if (other != r.agent && (entry.mask & bit(other)))
                if (auto data = probe(other, scope, scope_lines, true, tx, result)) forwarded = std::move(data);
        proposed.state = DirectoryState::M;
        proposed.mask = bit(r.agent);
        grant = CacheState::M;
    } else if (entry.state == DirectoryState::M && entry.mask == bit(r.agent)) {
        // Conservative owner without data: its prior release/writeback already
        // completed, so memory supplies a missing line.
        grant = CacheState::M;
    } else if (entry.state == DirectoryState::U && config_.read_grant == ReadGrant::Exclusive) {
        // A lone reader gets a clean writable copy (MESI's E), so its later
        // store needs no request.
        proposed.state = DirectoryState::M;
        proposed.mask = bit(r.agent);
        grant = CacheState::M;
    } else {
        if (entry.state == DirectoryState::M)
            for (std::uint32_t other = 0; other < config_.agent_count; ++other)
                if (entry.mask & bit(other))
                    if (auto data = probe(other, scope, scope_lines, false, tx, result)) forwarded = std::move(data);
        proposed.state = DirectoryState::S;
        proposed.mask |= bit(r.agent);
    }
    // FwdData takes the grant's place: dirty for a GetM, clean S for a GetS.
    // Otherwise all dirty probes finished first, so memory is current; an
    // Upgrade's own S copy already equals it.
    Bytes data;
    if (forwarded) {
        data = std::move(*forwarded);
    } else if (upgrade) {
        data = cache.slots[index].data;
        emit(result, EventKind::GrantM, r.agent, line, tx); // No data source: no payload.
    } else {
        data = memory_read(tx, result);
        emit(result, grant == CacheState::M ? EventKind::GrantM : EventKind::GrantS, r.agent, line, tx,
             DataSource::Memory);
    }
    if (!sectored && writing && entry.state == DirectoryState::S && (entry.mask & bit(r.agent))) {
        // The coarse GrantM covers the requester's existing clean copies too;
        // they must agree with the new exclusive unit. A sectored GrantM covers
        // its target alone.
        for (const auto slot : unit_slots(r.agent, tx.unit))
            if (cache.slots[slot].state == CacheState::S) cache.slots[slot].state = CacheState::M;
    }
    cache.slots[index] = {grant, forwarded && writing, line, std::move(data)};
    touch(cache.replacement, config_.replacement, index, cache_ways);
    access(cache.slots[index], r, result);
    emit(result, EventKind::Commit, r.agent, line, tx);
    if (sectored) stored.lines[offset] = {proposed.mask, proposed.state == DirectoryState::M};
    else stored = proposed;
    if (split) {
        emit(result, EventKind::Split, r.agent, line, tx);
        auto& region = state_.dual_regions[region_index];
        if (transferred) {
            emit(result, EventKind::PresenceTransfer, region.owner, line, tx);
            clear_presence(region, line, tx, result); // Never frees a granted or revoked entry.
        } else if (unseen) {
            emit(result, EventKind::BypassSplitProbe, region.owner, line, tx);
        }
        if (region.bypass == BypassState::Granted) {
            emit(result, EventKind::BypassRevoke, region.owner, region.base, tx);
            region.bypass = BypassState::Revoked;
        }
    }
    emit(result, EventKind::CommitAck, r.agent, line, tx);
}

// Valid slots of agent's cache whose lines lie in [address, address + size),
// in address order. A range longer than the cache is found by scanning the
// cache instead of looking up every line.
std::vector<std::size_t> CoherenceModel::range_slots(std::uint32_t agent, std::uint64_t address,
                                                     std::uint64_t size) const {
    const auto& cache = state_.caches[agent];
    std::vector<std::size_t> found;
    if (size / config_.line_bytes <= cache.slots.size()) {
        for (auto line = address; line < address + size; line += config_.line_bytes) {
            const auto slot = find_cache_slot(config_, cache, line);
            if (slot != cache.slots.size()) found.push_back(slot);
        }
        return found;
    }
    for (std::size_t slot = 0; slot < cache.slots.size(); ++slot)
        if (cache.slots[slot].state != CacheState::I && cache.slots[slot].line >= address &&
            cache.slots[slot].line < address + size)
            found.push_back(slot);
    std::sort(found.begin(), found.end(), [&](std::size_t a, std::size_t b) {
        return cache.slots[a].line < cache.slots[b].line;
    });
    return found;
}

// A software cache hits any valid line; a miss reads memory into a clean line.
void CoherenceModel::software_access(const TraceRecord& r, StepResult& result) {
    const auto line = r.address - r.address % config_.line_bytes;
    auto& cache = state_.caches[r.agent];
    auto index = find_cache_slot(config_, cache, line);
    const bool hit = index != cache.slots.size();
    const auto outcome = hit ? (r.op == Op::Read ? EventKind::ReadHit : EventKind::WriteHit) : EventKind::DataMiss;
    result.events.push_back({outcome, Cause::Software, r.agent, line, std::nullopt, DataSource::None});
    if (!hit) {
        index = allocate_cache(r.agent, line, result);
        const Transaction tx{{r.agent, state_.next_transaction_id[r.agent]++}, line, line, Cause::Software};
        cache.slots[index] = {CacheState::M, false, line, memory_read(tx, result)};
    }
    touch(cache.replacement, config_.replacement, index, static_cast<std::size_t>(config_.cache_ways));
    access(cache.slots[index], r, result);
}

// Every software message has cause software; the replaced line itself counts
// as a cache replacement. A clean victim is dropped without a message.
void CoherenceModel::software_evict(std::uint32_t agent, std::size_t index, StepResult& result) {
    auto& slot = state_.caches[agent].slots[index];
    const auto line = slot.line;
    if (slot.dirty) {
        const Transaction tx{{agent, state_.next_transaction_id[agent]++}, line, line, Cause::Software};
        result.events.push_back({EventKind::DirtyWriteback, Cause::CacheReplacement, agent, line, tx.key,
                                 DataSource::Cache, line});
        emit(result, EventKind::MemWrite, agent, line, tx, DataSource::Cache);
        state_.memory[line] = slot.data;
        emit(result, EventKind::MemAck, agent, line, tx);
    }
    slot = CacheLine{};
    result.events.push_back({EventKind::Invalidate, Cause::CacheReplacement, agent, line, std::nullopt,
                             DataSource::None, line});
}

// Rules 2 and 3 of the software handoff; apply() checked rule 1 before any change.
void CoherenceModel::software_handoff(const TraceRecord& r, StepResult& result) {
    const Transaction tx{{r.agent, state_.next_transaction_id[r.agent]++}, r.address, r.address, Cause::Software};
    for (const auto index : range_slots(r.agent, r.address, r.size)) {
        auto& slot = state_.caches[r.agent].slots[index];
        if (!slot.dirty) continue;
        writeback(slot, r.agent, tx, result);
        slot.dirty = false; // The producer keeps its copy, now clean.
    }
    for (const auto index : range_slots(*r.peer, r.address, r.size)) {
        auto& slot = state_.caches[*r.peer].slots[index];
        const auto line = slot.line;
        slot = CacheLine{};
        emit(result, EventKind::Invalidate, *r.peer, line, tx);
    }
}

StepResult CoherenceModel::apply(const TraceRecord& r, bool validate_state) {
    if (failed_) throw ModelError(context(r) + "run aborted; cold reset required");
    try {
        validate_record(r, config_);
        if (r.seq != state_.next_seq) throw InputError("seq: expected " + std::to_string(state_.next_seq));
        // Software handoff rule 1: conflicting writers are outside the handoff
        // contract, so the run stops before the handoff changes anything.
        if (config_.mode == Mode::Software && r.op == Op::Handoff)
            for (const auto index : range_slots(*r.peer, r.address, r.size)) {
                const auto& slot = state_.caches[*r.peer].slots[index];
                if (slot.dirty)
                    throw InputError("HANDOFF: consumer " + std::to_string(*r.peer) + " holds dirty line " +
                                     std::to_string(slot.line) + " in the range");
            }
    } catch (const InputError& e) {
        throw InputError(context(r) + e.what());
    }

    StepResult result{r.seq, r.agent, r.op, {}, {}};
    try {
        if (config_.mode == Mode::Software) {
            if (r.op == Op::Handoff) software_handoff(r, result);
            else software_access(r, result);
        } else if (r.op != Op::Handoff) {
            const auto line = r.address - r.address % config_.line_bytes;
            auto& cache = state_.caches[r.agent];
            auto index = find_cache_slot(config_, cache, line);
            const bool present = index != cache.slots.size();
            const bool hit = present && (r.op == Op::Read || cache.slots[index].state == CacheState::M);
            const auto outcome = hit ? (r.op == Op::Read ? EventKind::ReadHit : EventKind::WriteHit)
                                     : (present ? EventKind::PermissionMiss : EventKind::DataMiss);
            result.events.push_back({outcome, Cause::Coherence, r.agent, line, std::nullopt, DataSource::None});
            if (hit) {
                touch(cache.replacement, config_.replacement, index, static_cast<std::size_t>(config_.cache_ways));
                access(cache.slots[index], r, result);
            } else {
                if (!present) index = allocate_cache(r.agent, line, result);
                // The tag is checked after the victim's release, which can free
                // the region entry and drop the tag. Permission misses never
                // bypass: an S copy has a line entry, or after a lazy merge a
                // set bit in an entry whose owner holds no tag.
                const auto tag = present ? std::nullopt : find_tag(r.agent, region_base(line));
                if (tag) bypass_fill(r, index, *tag, result);
                else demand(r, index, present, result);
            }
        }
        ++state_.next_seq;
        if (validate_state) validate_snapshot(config_, state_);
        return result;
    } catch (const std::exception& e) {
        failed_ = true;
        std::string transaction;
        for (auto it = result.events.rbegin(); it != result.events.rend(); ++it)
            if (it->transaction) {
                transaction = "transaction " + std::to_string(it->transaction->requester) + ":" +
                              std::to_string(it->transaction->id) + ": ";
                break;
            }
        throw ModelError(context(r) + transaction + e.what());
    }
}

} // namespace dgc
