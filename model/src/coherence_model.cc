#include "dgc/coherence_model.hpp"

#include <algorithm>

namespace dgc {
namespace {

std::size_t following(std::size_t way, std::size_t ways) { return way + 1 == ways ? 0 : way + 1; }

// The way a new allocation takes in set. round_robin scans the set cyclically
// from its pointer for an invalid way, else takes the pointed-to way; tree_plru
// takes the first invalid way in way order, else the way the tree points to.
template<class Slot, class Invalid>
std::size_t choose_way(const std::vector<Slot>& slots, const ReplacementState& state, Replacement policy,
                       std::size_t set, std::size_t ways, Invalid invalid) {
    const auto first = set * ways;
    if (policy == Replacement::RoundRobin) {
        const auto next = state.next_way[set];
        auto way = next;
        for (std::size_t examined = 0; examined < ways; ++examined) {
            if (invalid(slots[first + way])) return way;
            way = following(way, ways);
        }
        return next;
    }
    for (std::size_t way = 0; way < ways; ++way)
        if (invalid(slots[first + way])) return way;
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
        // Software mode has no directory.
        const auto directory_entries = config_.mode == Mode::Software ? 0
            : config_.mode == Mode::Region ? config_.directory_region_entries : config_.directory_line_entries;
        const auto region_entries = config_.mode == Mode::Dual ? config_.directory_region_entries : 0;
        if (config_.cpu_cache_lines > std::vector<CacheLine>{}.max_size() ||
            config_.accel_cache_lines > std::vector<CacheLine>{}.max_size() ||
            directory_entries > fresh.directory.max_size() ||
            region_entries > fresh.dual_regions.max_size() ||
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
            fresh.dual_region_replacement = initial_replacement(
                policy, fresh.dual_regions.size(), static_cast<std::size_t>(config_.directory_region_ways));
        }
        fresh.next_transaction_id.assign(config_.agent_count, 0);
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

std::uint64_t CoherenceModel::region_base(std::uint64_t line) const {
    return line - line % (config_.line_bytes * config_.region_lines);
}

// Region mode's one table is its region table.
std::size_t CoherenceModel::directory_ways() const {
    return static_cast<std::size_t>(config_.mode == Mode::Region ? config_.directory_region_ways
                                                                 : config_.directory_line_ways);
}

std::size_t CoherenceModel::directory_set(std::uint64_t unit) const {
    const auto unit_bytes = config_.mode == Mode::Region ? config_.line_bytes * config_.region_lines
                                                         : config_.line_bytes;
    return static_cast<std::size_t>(unit / unit_bytes % (state_.directory.size() / directory_ways()));
}

std::size_t CoherenceModel::region_set(std::uint64_t base) const {
    const auto sets = state_.dual_regions.size() / config_.directory_region_ways;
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
    const auto ways = static_cast<std::size_t>(config_.directory_region_ways);
    const auto first = region_set(base) * ways;
    for (auto i = first; i < first + ways; ++i)
        if (state_.dual_regions[i].valid && state_.dual_regions[i].base == base) return i;
    return state_.dual_regions.size();
}

// The agent's valid slots holding lines of unit, in address order. A unit's
// consecutive lines fall in consecutive sets, so they all lie in the first
// min(lines per unit, sets) sets from the unit's first line.
std::vector<std::size_t> CoherenceModel::unit_slots(std::uint32_t agent, std::uint64_t unit) const {
    const auto& slots = state_.caches[agent].slots;
    const auto ways = static_cast<std::size_t>(config_.cache_ways);
    const std::uint64_t sets = slots.size() / ways;
    const auto unit_lines = config_.mode == Mode::Region ? config_.region_lines : 1;
    const auto first_line = unit / config_.line_bytes;
    std::vector<std::size_t> found;
    for (std::uint64_t i = 0; i < std::min(unit_lines, sets); ++i) {
        const auto first = static_cast<std::size_t>((first_line + i) % sets) * ways;
        for (auto slot = first; slot < first + ways; ++slot)
            if (slots[slot].state != CacheState::I && unit_base(slots[slot].line) == unit) found.push_back(slot);
    }
    std::sort(found.begin(), found.end(), [&](std::size_t a, std::size_t b) {
        return slots[a].line < slots[b].line;
    });
    return found;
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

// Returns the target line's bytes if the holder forwarded them to the requester.
std::optional<Bytes> CoherenceModel::probe(std::uint32_t agent, std::uint64_t unit, bool invalidate,
                                           const Transaction& tx, StepResult& result) {
    emit(result, invalidate ? EventKind::ProbeI : EventKind::ProbeS, agent, unit, tx);
    auto& cache = state_.caches[agent];
    const auto matching = unit_slots(agent, unit);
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
    emit(result, EventKind::ProbeDone, agent, unit, tx);
    result.events.back().empty_probe = matching.empty();
    result.events.back().forwarded = forwarded.has_value();
    return forwarded;
}

// A region entry with no present line tracks nothing, so it is freed at once.
void CoherenceModel::clear_presence(RegionEntry& region, std::uint64_t line,
                                    const Transaction& tx, StepResult& result) {
    region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)] = false;
    if (std::find(region.presence.begin(), region.presence.end(), true) != region.presence.end()) return;
    const auto base = region.base;
    region.valid = false;
    region.base = 0;
    region.owner = 0;
    emit(result, EventKind::DirectoryFree, tx.key.requester, base, tx, DataSource::None, DirectoryTable::Region);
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
    if (dir_index != state_.directory.size()) {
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
        // Without a line entry, only the owner's presence bit can cover the line;
        // dual_regions is empty outside dual mode, so this always throws there.
        const auto region_index = find_region(region_base(line));
        if (region_index == state_.dual_regions.size()) throw ModelError("release has no directory coverage");
        auto& region = state_.dual_regions[region_index];
        const auto offset = static_cast<std::size_t>((line - region.base) / config_.line_bytes);
        if (region.owner != agent || !region.presence[offset]) throw ModelError("releasing agent is not registered");
        if (slot.dirty) writeback(slot, agent, tx, result);
        clear_presence(region, line, tx, result);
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
    const auto index = set * ways + choose_way(cache.slots, cache.replacement, config_.replacement, set, ways,
                                               [](const CacheLine& slot) { return slot.state == CacheState::I; });
    if (cache.slots[index].state != CacheState::I) {
        if (config_.mode == Mode::Software) software_evict(agent, index, result);
        else release(agent, index, result);
    }
    advance(cache.replacement, config_.replacement, index, ways);
    return index;
}

// Called only when no entry tracks tx.unit.
std::size_t CoherenceModel::allocate_directory(const Transaction& tx, StepResult& result) {
    const auto ways = directory_ways();
    const auto set = directory_set(tx.unit);
    const auto index = set * ways + choose_way(state_.directory, state_.directory_replacement,
                                               config_.replacement, set, ways,
                                               [](const DirectoryEntry& entry) { return !entry.valid; });
    auto& entry = state_.directory[index];
    const auto table = config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line;
    if (entry.valid) {
        // Dual mode allocates line entries only for splits.
        const Transaction victim_tx{tx.key, entry.base, tx.line,
            config_.mode == Mode::Dual ? Cause::SplitReplacement : Cause::DirectoryReplacement};
        for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent)
            if (entry.mask & bit(agent)) probe(agent, entry.base, true, victim_tx, result);
        emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None, table);
    }
    entry = {true, tx.unit, DirectoryState::U, 0};
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, tx.unit, tx, DataSource::None, table);
    advance(state_.directory_replacement, config_.replacement, index, ways);
    touch(state_.directory_replacement, config_.replacement, index, ways);
    return index;
}

// The new entry's owner is the requester; its presence bit is set at Commit.
std::size_t CoherenceModel::allocate_region(const Transaction& tx, StepResult& result) {
    const auto ways = static_cast<std::size_t>(config_.directory_region_ways);
    const auto set = region_set(region_base(tx.line));
    const auto index = set * ways + choose_way(state_.dual_regions, state_.dual_region_replacement,
                                               config_.replacement, set, ways,
                                               [](const RegionEntry& entry) { return !entry.valid; });
    auto& entry = state_.dual_regions[index];
    if (entry.valid) {
        // One line-scope probe per present line; line entries of the region stay.
        // Each probe names its own line, so the transaction keeps the target's unit.
        auto victim_tx = tx;
        victim_tx.cause = Cause::DirectoryReplacement;
        for (std::size_t offset = 0; offset < entry.presence.size(); ++offset)
            if (entry.presence[offset])
                probe(entry.owner, entry.base + offset * config_.line_bytes, true, victim_tx, result);
        emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None,
             DirectoryTable::Region);
    }
    entry.valid = true;
    entry.base = region_base(tx.line);
    entry.owner = tx.key.requester;
    entry.presence.assign(entry.presence.size(), false);
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, entry.base, tx, DataSource::None,
         DirectoryTable::Region);
    advance(state_.dual_region_replacement, config_.replacement, index, ways);
    touch(state_.dual_region_replacement, config_.replacement, index, ways);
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
            const auto cache_ways = static_cast<std::size_t>(config_.cache_ways);
            if (hit) {
                touch(cache.replacement, config_.replacement, index, cache_ways);
                access(cache.slots[index], r, result);
            } else {
                if (!present) index = allocate_cache(r.agent, line, result);
                const bool writing = r.op == Op::Write;
                // A write to an S copy asks for permission only; it keeps its bytes.
                const bool upgrade = present && writing && config_.upgrade_grant == UpgradeGrant::Permission;
                const auto tx = request(r.agent, line,
                                        upgrade ? EventKind::Upgrade : writing ? EventKind::GetM : EventKind::GetS,
                                        Cause::Coherence, result);
                const auto demand = result.events.size() - 1;
                // Dual mode looks up both tables. A demand touches the entry it
                // finds in each table, even a region entry that a line entry
                // overrides; allocations touch their new entries.
                const auto line_index = find_directory(tx.unit);
                const bool line_found = line_index != state_.directory.size();
                auto region_index = find_region(region_base(line));
                const bool region_found = region_index != state_.dual_regions.size();
                if (line_found)
                    touch(state_.directory_replacement, config_.replacement, line_index, directory_ways());
                if (region_found)
                    touch(state_.dual_region_replacement, config_.replacement, region_index,
                          static_cast<std::size_t>(config_.directory_region_ways));
                if (line_found) result.events[demand].found_entry = state_.directory[line_index];
                if (region_found) {
                    const auto& region = state_.dual_regions[region_index];
                    result.events[demand].found_region_owner = region.owner;
                    result.events[demand].found_region_present =
                        region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)];
                }
                // One operation is active at a time, so nothing can remove the
                // requester's S copy, or its registration, before this Upgrade.
                if (upgrade && (!line_found || state_.directory[line_index].state != DirectoryState::S ||
                                (state_.directory[line_index].mask & bit(r.agent)) == 0))
                    throw ModelError("Upgrade requester is not a registered sharer");
                const bool region_routed = config_.mode == Mode::Dual && !line_found;
                // A non-owner's demand on a line no line entry tracks splits the
                // line out of the owner's region into the line table.
                const bool split = region_routed && region_found &&
                                   state_.dual_regions[region_index].owner != r.agent;
                if (region_routed && !split) {
                    // The line is private to its region's owner, so even a read
                    // gets M and a later write hits.
                    if (!region_found) region_index = allocate_region(tx, result);
                    auto data = memory_read(tx, result);
                    emit(result, EventKind::GrantM, r.agent, line, tx, DataSource::Memory);
                    cache.slots[index] = {CacheState::M, false, line, std::move(data)};
                    touch(cache.replacement, config_.replacement, index, cache_ways);
                    access(cache.slots[index], r, result);
                    emit(result, EventKind::Commit, r.agent, line, tx);
                    auto& region = state_.dual_regions[region_index];
                    region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)] = true;
                    emit(result, EventKind::CommitAck, r.agent, line, tx);
                } else {
                    auto& entry = state_.directory[line_found ? line_index : allocate_directory(tx, result)];
                    bool transferred = false;
                    if (split) {
                        // A present line is the owner's M copy, so the new entry
                        // starts as M, {owner} and the line transition probes it.
                        const auto& region = state_.dual_regions[region_index];
                        transferred = region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)];
                        if (transferred) entry = {true, tx.unit, DirectoryState::M, bit(region.owner)};
                    }
                    auto proposed = entry; // Publish the new permissions only at Commit.
                    CacheState grant = CacheState::S;
                    std::optional<Bytes> forwarded; // At most one holder has the target dirty.
                    if (writing) {
                        for (std::uint32_t other = 0; other < config_.agent_count; ++other)
                            if (other != r.agent && (entry.mask & bit(other)))
                                if (auto data = probe(other, tx.unit, true, tx, result)) forwarded = std::move(data);
                        proposed.state = DirectoryState::M;
                        proposed.mask = bit(r.agent);
                        grant = CacheState::M;
                    } else if (entry.state == DirectoryState::M && entry.mask == bit(r.agent)) {
                        // Conservative owner without data: its prior release/writeback
                        // already completed, so memory supplies a missing line.
                        grant = CacheState::M;
                    } else if (entry.state == DirectoryState::U && config_.read_grant == ReadGrant::Exclusive) {
                        // A lone reader gets a clean writable copy (MESI's E), so its
                        // later store needs no request.
                        proposed.state = DirectoryState::M;
                        proposed.mask = bit(r.agent);
                        grant = CacheState::M;
                    } else {
                        if (entry.state == DirectoryState::M)
                            for (std::uint32_t other = 0; other < config_.agent_count; ++other)
                                if (entry.mask & bit(other))
                                    if (auto data = probe(other, tx.unit, false, tx, result)) forwarded = std::move(data);
                        proposed.state = DirectoryState::S;
                        proposed.mask |= bit(r.agent);
                    }
                    // FwdData takes the grant's place: dirty for a GetM, clean S for
                    // a GetS. Otherwise all dirty probes finished first, so memory
                    // is current; an Upgrade's own S copy already equals it.
                    Bytes data;
                    if (forwarded) {
                        data = std::move(*forwarded);
                    } else if (upgrade) {
                        data = cache.slots[index].data;
                        emit(result, EventKind::GrantM, r.agent, line, tx); // No data source: no payload.
                    } else {
                        data = memory_read(tx, result);
                        emit(result, grant == CacheState::M ? EventKind::GrantM : EventKind::GrantS,
                             r.agent, line, tx, DataSource::Memory);
                    }
                    if (writing && entry.state == DirectoryState::S && (entry.mask & bit(r.agent))) {
                        // The coarse GrantM covers the requester's existing clean
                        // copies too; they must agree with the new exclusive unit.
                        for (const auto slot : unit_slots(r.agent, tx.unit))
                            if (cache.slots[slot].state == CacheState::S) cache.slots[slot].state = CacheState::M;
                    }
                    cache.slots[index] = {grant, forwarded && writing, line, std::move(data)};
                    touch(cache.replacement, config_.replacement, index, cache_ways);
                    access(cache.slots[index], r, result);
                    emit(result, EventKind::Commit, r.agent, line, tx);
                    entry = proposed;
                    if (split) {
                        emit(result, EventKind::Split, r.agent, line, tx);
                        auto& region = state_.dual_regions[region_index];
                        if (transferred) {
                            emit(result, EventKind::PresenceTransfer, region.owner, line, tx);
                            clear_presence(region, line, tx, result);
                        }
                    }
                    emit(result, EventKind::CommitAck, r.agent, line, tx);
                }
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
