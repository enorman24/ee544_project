#include "dgc/coherence_model.hpp"

#include <algorithm>
#include <array>
#include <bitset>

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

// tree_plru's touch points are in the protocol; round_robin has none. A skewed
// pool's tree_plru stamps the slot instead.
void touch(ReplacementState& state, Replacement policy, std::size_t slot, std::size_t ways) {
    if (!state.stamps.empty()) state.stamps[slot] = state.touch_counter++;
    else if (policy == Replacement::TreePlru) plru_touch(state.tree, slot / ways, ways, slot % ways);
}

ReplacementState initial_replacement(Replacement policy, std::size_t slots, std::size_t ways) {
    ReplacementState state;
    if (policy == Replacement::RoundRobin) state.next_way.assign(slots / ways, 0);
    else state.tree.assign(slots / ways * (ways - 1), false);
    return state;
}

std::uint32_t bit(std::uint32_t agent) { return std::uint32_t{1} << agent; }

// The H3 row Q[h][j] (docs/protocol.md, Filter hash): the low 32 bits of output
// 32h + j + 1 of splitmix64 started at seed 0, whose state after n steps is n
// times its increment. Decision 0012 lists hashes 0 and 1.
constexpr std::uint32_t h3_row(std::uint64_t hash, std::uint64_t j) {
    auto z = (32 * hash + j + 1) * 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return static_cast<std::uint32_t>(z ^ (z >> 31));
}
// The rows of the first eight hashes, looked up rather than computed: the probe
// filters use two, and a skewed pool of up to eight ways (DgD8way) one per way.
using H3Rows = std::array<std::array<std::uint32_t, 32>, 8>;
constexpr H3Rows h3_rows() {
    H3Rows rows{};
    for (std::size_t h = 0; h < rows.size(); ++h)
        for (std::size_t j = 0; j < rows[h].size(); ++j) rows[h][j] = h3_row(h, j);
    return rows;
}
constexpr H3Rows h3 = h3_rows();

std::string context(const TraceRecord& r) {
    return "seq " + std::to_string(r.seq) + " agent " + std::to_string(r.agent) +
           " address " + std::to_string(r.address) + ": ";
}

} // namespace

CoherenceModel::CoherenceModel(const Config& config, std::vector<PolicyDeclaration> policies)
    : run_config_(config), config_(config), policies_(std::move(policies)) {
    validate_config(config_);
    validate_policies(policies_, config_);
    reset();
}

void CoherenceModel::reset() {
    try {
        config_ = window_config(run_config_, 0);
        ModelSnapshot fresh;
        if (config_.cpu_cache_lines > std::vector<CacheLine>{}.max_size() ||
            config_.accel_cache_lines > std::vector<CacheLine>{}.max_size() ||
            config_.owner_bypass_entries > std::vector<BypassTag>{}.max_size() ||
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
        reset_directory(fresh);
        fresh.next_transaction_id.assign(config_.agent_count, 0);
        if (split_filter(config_)) fresh.split_filter.resize(static_cast<std::size_t>(config_.split_filter_bits));
        if (non_inclusive(config_))
            fresh.hidden_counters.assign(static_cast<std::size_t>(config_.hidden_filter_buckets), 0);
        if (bypass_filter(config_))
            fresh.bypass_filters.assign(config_.agent_count,
                                        std::vector<bool>(static_cast<std::size_t>(config_.bypass_filter_bits)));
        if (owner_bypass(config_) || region_buffer(config_)) {
            fresh.bypass_tables.resize(config_.agent_count);
            for (auto& table : fresh.bypass_tables) {
                table.slots.resize(static_cast<std::size_t>(config_.owner_bypass_entries));
                table.replacement = initial_replacement(policy, table.slots.size(),
                                                        static_cast<std::size_t>(config_.owner_bypass_ways));
            }
        }
        fresh.policies = policies_;
        state_ = std::move(fresh);
        lost_bypass_entry_ = 0;
        move_.reset();
    } catch (const std::exception& e) {
        throw ModelError(std::string("cold reset failed: ") + e.what());
    }
}

// The directory tables of config_'s mode, empty and with their replacement
// state as at cold reset: at reset, and after a mode switch's recall.
void CoherenceModel::reset_directory(ModelSnapshot& s) const {
    // Software and broadcast modes have no directory. The dual pool's slots back both entry types.
    const bool pool = dual_pool(config_);
    const auto directory_entries = config_.mode == Mode::Software || config_.mode == Mode::Broadcast ? 0
        : config_.mode == Mode::Region ? config_.directory_region_entries
        : pool ? config_.dual_pool_entries : config_.directory_line_entries;
    const auto region_entries = config_.mode != Mode::Dual ? 0
        : pool ? config_.dual_pool_entries : config_.directory_region_entries;
    if (directory_entries > s.directory.max_size() || region_entries > s.dual_regions.max_size() ||
        config_.region_lines > std::vector<bool>{}.max_size())
        throw ModelError("configured geometry exceeds host container capacity");
    const auto policy = config_.replacement;
    s.directory.assign(static_cast<std::size_t>(directory_entries), DirectoryEntry{});
    s.directory_replacement = ReplacementState{};
    if (skewed_pool(config_)) s.directory_replacement.stamps.assign(s.directory.size(), 0);
    else s.directory_replacement = initial_replacement(policy, s.directory.size(), directory_ways());
    s.dual_regions.clear();
    s.dual_region_replacement = ReplacementState{};
    if (region_entries != 0) {
        s.dual_regions.assign(static_cast<std::size_t>(region_entries),
            {false, 0, 0, std::vector<bool>(static_cast<std::size_t>(config_.region_lines))});
        if (!pool)
            s.dual_region_replacement = initial_replacement(
                policy, s.dual_regions.size(), static_cast<std::size_t>(config_.directory_region_ways));
    }
}

// A mode switch's recall (docs/protocol.md, Mode switching): every valid entry
// of config_'s mode, line table first and in slot order, removed as a
// replacement victim is but with nothing allocated after it, so no eviction.
// Its probes never forward, since their cause is not coherence. agent is the
// window's first record's, which the memory events name, as a replacement's
// name the requester; then every event of the recall loses its transaction key.
void CoherenceModel::recall(std::uint32_t agent, StepResult& result) {
    const auto first = result.events.size();
    const auto table = config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line;
    for (auto& entry : state_.directory) {
        if (!entry.valid) continue;
        const Transaction tx{{agent, 0}, entry.base, entry.base, Cause::DirectoryReplacement};
        for (std::uint32_t holder = 0; holder < config_.agent_count; ++holder)
            if (entry.mask & bit(holder)) probe(holder, entry.base, unit_lines(), true, tx, result);
        emit(result, EventKind::DirectoryFree, agent, entry.base, tx, DataSource::None, table);
        entry = DirectoryEntry{};
    }
    for (auto& region : state_.dual_regions) {
        if (!region.valid) continue;
        const Transaction tx{{agent, 0}, region.base, region.base, Cause::DirectoryReplacement};
        for (std::size_t offset = 0; offset < region.presence.size(); ++offset)
            if (region.presence[offset])
                probe(region.owner, region.base + offset * config_.line_bytes, 1, true, tx, result);
        free_region(region, tx, result);
    }
    for (auto i = first; i < result.events.size(); ++i) {
        result.events[i].transaction.reset();
        result.events[i].recall = true;
    }
    result.mode_switch = true;
}

const ModelSnapshot& CoherenceModel::snapshot() const { return state_; }

std::uint64_t filter_bucket(std::uint64_t x, std::size_t hash, std::uint64_t bits) {
    std::uint32_t value = 0;
    for (std::size_t j = 0; j < 32; ++j)
        if ((x >> j) & 1) value ^= hash < h3.size() ? h3[hash][j] : h3_row(hash, j);
    return value & (bits - 1);
}

std::uint64_t table_set(PoolIndex index, std::uint64_t u, std::uint64_t sets) {
    return index == PoolIndex::Modulo ? u % sets : pool_row(u, sets, 0);
}

std::uint64_t pool_row(std::uint64_t u, std::uint64_t sets, std::size_t way) {
    // One row: no hash is computed, which matters for a one-set pool of many ways.
    if (sets == 1) return 0;
    // For one tag, XOR with a constant is a bijection on u mod sets, so the row
    // and the tag give back u and tags keep their modulo width.
    return (u & (sets - 1)) ^ filter_bucket(u / sets, way, sets);
}

bool filter_maybe_present(const std::vector<bool>& filter, std::uint64_t x, std::uint64_t hashes) {
    for (std::size_t hash = 0; hash < hashes; ++hash)
        if (!filter[filter_bucket(x, hash, filter.size())]) return false;
    return true;
}

namespace {

void filter_insert(std::vector<bool>& filter, std::uint64_t x, std::uint64_t hashes) {
    for (std::size_t hash = 0; hash < hashes; ++hash) filter[filter_bucket(x, hash, filter.size())] = true;
}

} // namespace

std::size_t plru_victim(const std::vector<bool>& tree, std::size_t set, std::size_t ways) {
    const auto first = set * (ways - 1);
    std::size_t node = 0;
    while (node < ways - 1) node = 2 * node + 1 + tree[first + node];
    return node - (ways - 1);
}

std::size_t victim_among(const ReplacementState& state, Replacement policy, std::size_t set, std::size_t ways,
                         const std::vector<bool>& eligible) {
    if (policy == Replacement::RoundRobin) {
        auto way = state.next_way[set];
        while (!eligible[way]) way = following(way, ways);
        return way;
    }
    const auto first = set * (ways - 1);
    // Node n covers the ways [low, low + span); its lower child the first half.
    std::size_t node = 0, low = 0, span = ways;
    while (span > 1) {
        span /= 2;
        bool upper = state.tree[first + node];
        const auto half = eligible.begin() + static_cast<std::ptrdiff_t>(low + (upper ? span : 0));
        if (std::none_of(half, half + static_cast<std::ptrdiff_t>(span), [](bool b) { return b; }))
            upper = !upper;
        if (upper) low += span;
        node = 2 * node + 1 + upper;
    }
    return low;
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

LinePolicy CoherenceModel::policy(std::uint64_t line) const { return line_policy(config_, policies_, line); }

// Whether every cache holds line as a software cache does: in software mode, or
// as a software-range line.
bool CoherenceModel::software_line(std::uint64_t line) const {
    return config_.mode == Mode::Software || policy(line) == LinePolicy::Software;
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
    return static_cast<std::size_t>(
        table_set(directory_index(config_), unit / unit_bytes, state_.directory.size() / directory_ways()));
}

std::size_t CoherenceModel::region_set(std::uint64_t base) const {
    const auto sets = state_.dual_regions.size() / region_ways();
    return static_cast<std::size_t>(
        table_set(directory_index(config_), base / (config_.line_bytes * config_.region_lines), sets));
}

// A skewed pool's slot for unit number unit_number (a line or region number) in way.
std::size_t CoherenceModel::pool_slot(std::uint64_t unit_number, std::size_t way) const {
    const auto ways = directory_ways();
    return static_cast<std::size_t>(pool_row(unit_number, state_.directory.size() / ways, way)) * ways + way;
}

// A skewed pool's lookup reads the unit's slot in each way.
std::size_t CoherenceModel::find_directory(std::uint64_t unit) const {
    const auto ways = directory_ways();
    if (skewed_pool(config_)) {
        for (std::size_t way = 0; way < ways; ++way) {
            const auto i = pool_slot(unit / config_.line_bytes, way);
            if (state_.directory[i].valid && state_.directory[i].base == unit) return i;
        }
        return state_.directory.size();
    }
    const auto first = directory_set(unit) * ways;
    for (auto i = first; i < first + ways; ++i)
        if (state_.directory[i].valid && state_.directory[i].base == unit) return i;
    return state_.directory.size();
}

std::size_t CoherenceModel::find_region(std::uint64_t base) const {
    if (state_.dual_regions.empty()) return 0; // Outside dual mode; 0 is the empty size, not found.
    const auto ways = region_ways();
    if (skewed_pool(config_)) {
        for (std::size_t way = 0; way < ways; ++way) {
            const auto i = pool_slot(base / (config_.line_bytes * config_.region_lines), way);
            if (state_.dual_regions[i].valid && state_.dual_regions[i].base == base) return i;
        }
        return state_.dual_regions.size();
    }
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
// line-table searches, one per line.
// They serve the owner bypass's own checks and the dual region fill's exclusion
// mask, so they are internal searches.
std::vector<bool> CoherenceModel::tracked_lines(std::uint64_t region, StepResult& result) const {
    result.line_searches.internal += config_.region_lines;
    std::vector<bool> tracked(static_cast<std::size_t>(config_.region_lines));
    for (std::size_t offset = 0; offset < tracked.size(); ++offset)
        tracked[offset] = find_directory(region + offset * config_.line_bytes) != state_.directory.size();
    return tracked;
}

// Whether an agent in the mask agents holds a valid copy of line. Reporting
// only: it reads the caches, not the directory, and counts no search.
bool CoherenceModel::held_by(std::uint32_t agents, std::uint64_t line) const {
    for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent)
        if ((agents & bit(agent)) &&
            find_cache_slot(config_, state_.caches[agent], line) != state_.caches[agent].slots.size())
            return true;
    return false;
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
// agent's misses to the directory, which grants again. m is the region
// buffer's permission; a region buffer GrantM finding the S tag upgrades it in
// place, taking no way. The owner bypass never installs over a held tag: a
// directory miss on a granted entry proves the tag is gone.
void CoherenceModel::install_tag(std::uint32_t agent, std::uint64_t region, const Transaction& tx,
                                 StepResult& result, bool m) {
    auto& table = state_.bypass_tables[agent];
    const auto ways = static_cast<std::size_t>(config_.owner_bypass_ways);
    if (const auto held = find_tag(agent, region)) {
        table.slots[*held].m = m;
        touch(table.replacement, config_.replacement, *held, ways);
        return;
    }
    const auto set = static_cast<std::size_t>(region / (config_.line_bytes * config_.region_lines) %
                                              (table.slots.size() / ways));
    const auto index = set * ways + choose_way(table.replacement, config_.replacement, set, ways,
                                               [&](std::size_t slot) { return !table.slots[slot].valid; });
    if (table.slots[index].valid) emit(result, EventKind::BypassTableEvict, agent, table.slots[index].base, tx);
    table.slots[index] = {true, region, m};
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
    // An accelerator's request for an uncached-range line is always a ReadNC or WriteNC.
    const bool nc_request = untracked(config_, tx.key.requester) ||
                            (tx.key.requester >= config_.cpu_agents && policy(tx.line) == LinePolicy::Uncached);
    std::optional<Bytes> forwarded;
    for (const auto index : matching) {
        auto& slot = cache.slots[index];
        const auto line = slot.line;
        // Only a demand's own probe forwards, and only its dirty target line;
        // a replacement probe's scope never covers the target. A ReadNC's or
        // WriteNC's probe names no requester, so its data goes through memory.
        const bool forward = slot.dirty && config_.dirty_transfer == DirtyTransfer::Forward &&
                             tx.cause == Cause::Coherence && line == tx.line && !nc_request;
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
    // Every region-mode probe has REGION scope. A ProbeS leaves the target in
    // the S mask, so its tag becomes S; a ProbeI removes it, so the tag goes.
    // Both apply even when the probe found nothing (a stale registration).
    if (region_buffer(config_)) {
        if (invalidate) drop_tag(agent, base);
        else if (const auto slot = find_tag(agent, base)) state_.bypass_tables[agent].slots[*slot].m = false;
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

// One REGION-scope ProbeI to a region victim's owner that skips the masked
// lines: the owner bypass's sweep of a granted or revoked victim, or the region
// victim probe. An unmasked copy can only be the owner's, covered by the victim
// alone, so it goes; a masked copy stays covered by its line entry (or hidden).
// The owner answers ProbeDone even if it held nothing unmasked.
void CoherenceModel::sweep(const RegionEntry& victim, const std::vector<bool>& masked, const Transaction& tx,
                           StepResult& result) {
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
    const bool broadcast = config_.mode == Mode::Broadcast;
    if (!slot.dirty && (config_.clean_eviction == CleanEviction::Silent || broadcast)) {
        // No message and no transaction: the directory keeps the agent
        // registered, so registration becomes covering rather than exact.
        // Broadcast mode has no entry to update, whatever clean_eviction says.
        result.events.push_back({EventKind::SilentEviction, Cause::CacheReplacement, agent, line, std::nullopt,
                                 DataSource::None, line});
        slot = CacheLine{};
        result.events.push_back({EventKind::Invalidate, Cause::CacheReplacement, agent, line, std::nullopt,
                                 DataSource::None, line});
        return;
    }
    const auto tx = request(agent, line, slot.dirty ? EventKind::PutM : EventKind::PutS,
                            Cause::CacheReplacement, result);
    if (broadcast) {
        // A dirty victim: the ordering point writes it back and acknowledges,
        // searching nothing.
        writeback(slot, agent, tx, result);
        emit(result, EventKind::ReleaseAck, agent, line, tx);
        slot = CacheLine{};
        emit(result, EventKind::Invalidate, agent, line, tx);
        return;
    }
    if (config_.mode == Mode::Region || owner_bypass(config_))
        result.events.back().last_line =
            span_slots(agent, region_base(line), config_.region_lines).size() == 1; // Only the victim.
    ++(config_.mode == Mode::Region ? result.region_searches : result.line_searches).release;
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
            // The release ends the agent's region permission, so its region
            // buffer tag goes as the release is sent. The tag is checked only
            // after this, so the miss that caused the release then goes to the directory.
            if (region_buffer(config_)) drop_tag(agent, tx.unit);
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
        // dual_regions is empty outside dual mode, so only the filter's hidden
        // release can pass there.
        if (config_.mode == Mode::Dual) ++result.region_searches.release;
        const auto region_index = find_region(region_base(line));
        const bool region_found = region_index != state_.dual_regions.size();
        const auto offset = static_cast<std::size_t>((line - region_base(line)) / config_.line_bytes);
        const bool owned = region_found && state_.dual_regions[region_index].owner == agent;
        const bool unseen = owned && state_.dual_regions[region_index].bypass != BypassState::None &&
                            !state_.dual_regions[region_index].presence[offset];
        const bool covered = owned && (state_.dual_regions[region_index].presence[offset] || unseen);
        if (!covered && non_inclusive(config_) && !slot.dirty) {
            // The copy was hidden: its counter holds it, and hidden copies are clean.
            auto& counter = state_.hidden_counters[hidden_bucket(config_, line)];
            if (counter == 0) throw ModelError("hidden release with its counter at 0");
            --counter;
            emit(result, EventKind::HiddenRelease, agent, line, tx);
        } else {
            if (!region_found) throw ModelError("release has no directory coverage");
            if (!covered) throw ModelError("releasing agent is not registered");
            auto& region = state_.dual_regions[region_index];
            if (unseen) emit(result, EventKind::BypassUnseenRelease, agent, line, tx);
            if (slot.dirty) writeback(slot, agent, tx, result);
            clear_presence(region, line, tx, result);
            // A granted or revoked entry is freed only by the last-line bit, region
            // mode's rule computed over the region: the owner holds nothing else in
            // it, and drops its tag as it sends the release.
            if (region.bypass != BypassState::None &&
                span_slots(agent, region.base, config_.region_lines).size() == 1) {
                drop_tag(agent, region.base);
                free_region(region, tx, result);
                lose_bypass_entry(agent);
            }
        }
    }
    publish_bypass_filters(tx, result);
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
    // A victim leaves by its own line's policy, not the requester's.
    if (cache.slots[index].state != CacheState::I) {
        if (software_line(cache.slots[index].line)) software_evict(agent, index, result);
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
// is sent and o's cache is unchanged. With the non-inclusive filter, an S
// victim that does not merge may be hidden instead. In the pool, a region entry this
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
    // Read before any probe changes a cache; every DirectoryEvict below carries it.
    std::uint64_t cached_lines = 0;
    for (std::uint64_t offset = 0; offset < unit_lines(); ++offset)
        cached_lines += held_by(holders, entry.base + offset * config_.line_bytes);
    if (lazy_merge(config_) && holders != 0 && (holders & (holders - 1)) == 0) {
        std::uint32_t sharer = 0;
        while (holders != bit(sharer)) ++sharer;
        // A victim with two or more sharers is never merged, so only this one
        // searches the region table.
        ++result.region_searches.internal;
        const auto region_index = find_region(region_base(entry.base));
        if (region_index != state_.dual_regions.size() && state_.dual_regions[region_index].owner == sharer) {
            auto& region = state_.dual_regions[region_index];
            region.presence[static_cast<std::size_t>((entry.base - region.base) / config_.line_bytes)] = true;
            emit(result, EventKind::LineMerge, sharer, entry.base, victim_tx);
            emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None, table);
            result.events.back().cached_lines = cached_lines;
            entry = DirectoryEntry{};
            return;
        }
        emit(result, EventKind::UnmergedVictim, sharer, entry.base, victim_tx);
    }
    // Non-inclusive: an S victim whose copies fit in its counter, as the counter
    // stands before this transaction's Commit decrements, leaves them hidden.
    // Its holders are exact under notify, so the counter grows by exactly them.
    if (non_inclusive(config_) && entry.state == DirectoryState::S) {
        auto& counter = state_.hidden_counters[hidden_bucket(config_, entry.base)];
        const auto copies = static_cast<std::uint32_t>(std::bitset<32>(holders).count());
        if (counter + copies <= (std::uint32_t{1} << config_.hidden_filter_counter_bits) - 1) {
            counter += copies;
            emit(result, EventKind::HiddenVictim, tx.key.requester, entry.base, victim_tx);
            result.events.back().holders = holders;
            emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None, table);
            result.events.back().cached_lines = cached_lines;
            entry = DirectoryEntry{};
            return;
        }
        emit(result, EventKind::HiddenOverflow, tx.key.requester, entry.base, victim_tx);
        result.events.back().holders = holders;
    }
    for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent)
        if (holders & bit(agent)) probe(agent, entry.base, unit_lines(), true, victim_tx, result);
    emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None, table);
    result.events.back().cached_lines = cached_lines;
    entry = DirectoryEntry{};
}

// Removes the valid dual region entry in slot index for an allocation whose
// victims have the given cause. Line entries of the region stay. A none victim
// gets one line-scope probe per present line; each names its own line, so the
// transaction keeps the target's unit. With the region victim probe it gets one
// masked REGION probe instead, whose unmasked lines are exactly the present
// ones, so it invalidates the same copies. A granted or revoked victim is swept.
void CoherenceModel::evict_region_entry(std::size_t index, Cause cause, const Transaction& tx,
                                        StepResult& result) {
    auto& entry = state_.dual_regions[index];
    auto victim_tx = tx;
    victim_tx.cause = cause;
    // The owner's copies of the lines the entry tracks, those without a line
    // entry, read before any probe.
    std::uint64_t cached_lines = 0;
    for (std::uint64_t offset = 0; offset < config_.region_lines; ++offset) {
        const auto line = entry.base + offset * config_.line_bytes;
        cached_lines += find_directory(line) == state_.directory.size() && held_by(bit(entry.owner), line);
    }
    if (entry.bypass != BypassState::None) {
        if (entry.bypass == BypassState::Granted)
            emit(result, EventKind::BypassRevoke, entry.owner, entry.base, victim_tx);
        // A granted region has no line entries to mask.
        sweep(entry, entry.bypass == BypassState::Revoked ? tracked_lines(entry.base, result)
                                                          : std::vector<bool>(entry.presence.size()),
              victim_tx, result);
        lose_bypass_entry(entry.owner);
    } else if (region_victim_probe(config_) &&
               std::find(entry.presence.begin(), entry.presence.end(), true) != entry.presence.end()) {
        // An empty present vector sends nothing, as per_line does; without the
        // bypass a valid region entry always has a set bit, so it does not arise.
        auto masked = entry.presence;
        masked.flip();
        sweep(entry, masked, victim_tx, result);
    } else {
        for (std::size_t offset = 0; offset < entry.presence.size(); ++offset)
            if (entry.presence[offset])
                probe(entry.owner, entry.base + offset * config_.line_bytes, 1, true, victim_tx, result);
    }
    emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx, DataSource::None,
         DirectoryTable::Region);
    result.events.back().cached_lines = cached_lines;
    entry = RegionEntry{false, 0, 0, std::vector<bool>(entry.presence.size())};
}

// The line count of the region entry in slot (docs/protocol.md, Region victim
// choice): a dual entry's set presence bits, or a sectored entry's lines with a
// nonempty mask; no_slot if the slot holds no valid region entry.
std::size_t CoherenceModel::region_line_count(std::size_t slot) const {
    if (config_.mode == Mode::Dual) {
        const auto& region = state_.dual_regions[slot];
        if (!region.valid) return no_slot;
        return static_cast<std::size_t>(std::count(region.presence.begin(), region.presence.end(), true));
    }
    const auto& entry = state_.directory[slot];
    if (!entry.valid) return no_slot;
    return static_cast<std::size_t>(
        std::count_if(entry.lines.begin(), entry.lines.end(), [](const LineBits& bits) { return bits.mask != 0; }));
}

// With the region victim choice, the way to evict in place of way, the one the
// replacement policy named in set: way itself unless it holds a region entry,
// else the policy's choice among the set's region entries with the fewest
// lines. keep, a split's own region entry, is never a candidate. Every
// candidate is a valid entry, since the policy names a valid way only when
// none is free.
std::size_t CoherenceModel::fewest_lines_way(const ReplacementState& state, std::size_t set, std::size_t ways,
                                             std::size_t way, std::size_t keep, StepResult& result) const {
    const auto first = set * ways;
    if (region_line_count(first + way) == no_slot) return way;
    std::vector<std::size_t> counts(ways);
    for (std::size_t w = 0; w < ways; ++w) counts[w] = first + w == keep ? no_slot : region_line_count(first + w);
    const auto fewest = *std::min_element(counts.begin(), counts.end());
    std::vector<bool> eligible(ways);
    for (std::size_t w = 0; w < ways; ++w) eligible[w] = counts[w] == fewest;
    const auto chosen = victim_among(state, config_.replacement, set, ways, eligible);
    if (chosen != way) result.region_victim_changed = true;
    return chosen;
}

// A skewed pool's walk for an allocation of unit_number (docs/protocol.md,
// Skewed pool): it removes the victim, if any, with cause, makes the walk's one
// move, and returns the slot the new entry takes. keep, a split's own region
// entry, is never listed, so it never moves and the split's index stays valid.
std::size_t CoherenceModel::allocate_skewed(std::uint64_t unit_number, std::size_t keep, Cause cause,
                                            const Transaction& tx, StepResult& result) {
    const auto ways = directory_ways();
    const auto invalid = [&](std::size_t slot) {
        return !state_.directory[slot].valid && !state_.dual_regions[slot].valid;
    };
    const auto listed = [&](std::size_t slot) {
        return std::any_of(walk_.begin(), walk_.end(), [&](const auto& item) { return item.first == slot; });
    };
    walk_.clear();
    for (std::size_t way = 0; way < ways; ++way)
        if (const auto slot = pool_slot(unit_number, way); slot != keep) walk_.emplace_back(slot, no_slot);
    if (walk_.empty()) throw ModelError("a skewed pool allocation has no candidate");
    auto taken = no_slot; // The walk's index of the slot taken.
    const auto candidates = walk_.size();
    for (std::size_t i = 0; i < candidates && taken == no_slot; ++i)
        if (invalid(walk_[i].first)) taken = i;
    // Each expansion reads the candidate's slots in the other ways, as a lookup
    // of its unit would: one internal search of its entry's table.
    for (std::size_t i = 0; i < candidates && taken == no_slot &&
                            config_.dual_pool_index == PoolIndex::SkewRelocate; ++i) {
        const auto slot = walk_[i].first;
        const bool line = state_.directory[slot].valid;
        const auto unit = line ? state_.directory[slot].base / config_.line_bytes
                               : state_.dual_regions[slot].base / (config_.line_bytes * config_.region_lines);
        ++(line ? result.line_searches : result.region_searches).internal;
        ++result.pool_walk.expansions;
        for (std::size_t way = 0; way < ways && taken == no_slot; ++way) {
            const auto other = pool_slot(unit, way);
            if (way == slot % ways || other == keep || listed(other)) continue;
            walk_.emplace_back(other, i);
            if (invalid(other)) taken = walk_.size() - 1;
        }
    }
    const bool found_free = taken != no_slot;
    if (!found_free) {
        // Valid slots' stamps are distinct, so the oldest is unique.
        const auto& stamps = state_.directory_replacement.stamps;
        taken = static_cast<std::size_t>(
            std::min_element(walk_.begin(), walk_.end(), [&](const auto& a, const auto& b) {
                return stamps[a.first] < stamps[b.first];
            }) - walk_.begin());
    }
    const auto [slot, parent] = walk_[taken];
    auto& counts = result.pool_walk;
    ++(found_free ? (parent == no_slot ? counts.free_slot : counts.free_slot_after_move)
                  : (parent == no_slot ? counts.victim : counts.victim_after_move));
    if (state_.directory[slot].valid) evict_line_entry(slot, cause, tx, result);
    else if (state_.dual_regions[slot].valid) evict_region_entry(slot, cause, tx, result);
    if (parent == no_slot) return slot;
    // The move comes after the victim's removal, so a merge's bit in the moving
    // region entry moves with it. The whole slot moves, stamp included, and the
    // now invalid destination's entries leave the source invalid for the new one.
    const auto source = walk_[parent].first;
    if (!invalid(slot)) throw ModelError("a move's destination is still valid");
    auto& stamps = state_.directory_replacement.stamps;
    move_ = Move{source, slot, state_.directory[source], state_.dual_regions[source], stamps[source]};
    std::swap(state_.directory[slot], state_.directory[source]);
    std::swap(state_.dual_regions[slot], state_.dual_regions[source]);
    stamps[slot] = stamps[source];
    return source;
}

// Once the new entry is in slot placed: a move's destination holds the source
// slot as it was before the move, bit for bit, and the source holds the new entry.
void CoherenceModel::check_move(std::size_t placed) {
    if (!move_) return;
    const auto& m = *move_;
    const auto& line = state_.directory[m.destination];
    const auto& region = state_.dual_regions[m.destination];
    const bool whole = line.valid == m.line.valid && line.base == m.line.base && line.state == m.line.state &&
                       line.mask == m.line.mask && line.lines.empty() && m.line.lines.empty() &&
                       region.valid == m.region.valid && region.base == m.region.base &&
                       region.owner == m.region.owner && region.presence == m.region.presence &&
                       region.bypass == m.region.bypass &&
                       state_.directory_replacement.stamps[m.destination] == m.stamp;
    if (!whole || placed != m.source) throw ModelError("a move did not carry its slot whole to its destination");
    move_.reset();
}

// Called only when no entry tracks tx.unit; its victims take cause. keep is the
// pool slot of the region entry a split is splitting, or no_slot: a split never
// evicts it, so under round_robin the victim is the next way instead and the
// pointer moves past the way taken, as always. tree_plru never points at it,
// since the split has just touched it.
std::size_t CoherenceModel::allocate_directory(const Transaction& tx, std::size_t keep, Cause cause,
                                               StepResult& result) {
    const bool pool = dual_pool(config_);
    const auto ways = directory_ways();
    std::size_t index;
    if (skewed_pool(config_)) {
        index = allocate_skewed(tx.unit / config_.line_bytes, keep, cause, tx, result);
    } else {
        const auto set = directory_set(tx.unit);
        auto way = choose_way(state_.directory_replacement, config_.replacement, set, ways, [&](std::size_t slot) {
            return !state_.directory[slot].valid && !(pool && state_.dual_regions[slot].valid);
        });
        if (set * ways + way == keep) {
            if (config_.replacement != Replacement::RoundRobin) throw ModelError("a split chose its own region entry");
            way = following(way, ways);
        }
        // The two-table line table holds no region entries.
        if (fewest_lines(config_) && (pool || sectored_region(config_)))
            way = fewest_lines_way(state_.directory_replacement, set, ways, way, keep, result);
        index = set * ways + way;
        if (state_.directory[index].valid) evict_line_entry(index, cause, tx, result);
        else if (pool && state_.dual_regions[index].valid) evict_region_entry(index, cause, tx, result);
    }
    state_.directory[index] = {true, tx.unit, DirectoryState::U, 0,
        std::vector<LineBits>(sectored_region(config_) ? static_cast<std::size_t>(config_.region_lines) : 0)};
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, tx.unit, tx, DataSource::None,
         config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line);
    advance(state_.directory_replacement, config_.replacement, index, ways);
    touch(state_.directory_replacement, config_.replacement, index, ways);
    check_move(index);
    return index;
}

// The new entry's owner is the requester; its presence bit is set at Commit.
// In the pool the victim may be a line entry, also with cause directory_replacement.
std::size_t CoherenceModel::allocate_region(const Transaction& tx, StepResult& result) {
    const bool pool = dual_pool(config_);
    const auto ways = region_ways();
    const auto first_event = result.events.size();
    std::size_t index;
    if (skewed_pool(config_)) {
        index = allocate_skewed(region_base(tx.line) / (config_.line_bytes * config_.region_lines), no_slot,
                                Cause::DirectoryReplacement, tx, result);
    } else {
        const auto set = region_set(region_base(tx.line));
        auto way = choose_way(region_replacement(), config_.replacement, set, ways,
            [&](std::size_t slot) { return !state_.dual_regions[slot].valid && !(pool && state_.directory[slot].valid); });
        if (fewest_lines(config_)) way = fewest_lines_way(region_replacement(), set, ways, way, no_slot, result);
        index = set * ways + way;
        if (state_.dual_regions[index].valid) evict_region_entry(index, Cause::DirectoryReplacement, tx, result);
        else if (pool && state_.directory[index].valid) evict_line_entry(index, Cause::DirectoryReplacement, tx, result);
    }
    for (auto i = first_event; i < result.events.size(); ++i)
        if (result.events[i].kind == EventKind::DirectoryEvict) result.events[i].region_allocation_victim = true;
    auto& entry = state_.dual_regions[index];
    entry.valid = true;
    entry.base = region_base(tx.line);
    entry.owner = tx.key.requester;
    entry.bypass = BypassState::None; // The caller decides the grant.
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, entry.base, tx, DataSource::None,
         DirectoryTable::Region);
    advance(region_replacement(), config_.replacement, index, ways);
    touch(region_replacement(), config_.replacement, index, ways);
    check_move(index);
    return index;
}

// Whether the recently-split filter may hold the region at base region: all of
// its buckets set.
bool CoherenceModel::split_filter_hit(std::uint64_t region) const {
    return filter_maybe_present(state_.split_filter, region / (config_.line_bytes * config_.region_lines),
                                config_.filter_hashes);
}

// The recently-split filter ages by demand Commits (a bypassed miss has none).
// The clear comes before the Commit's own insert, and after its grant check.
void CoherenceModel::count_demand_commit() {
    if (!split_filter(config_) || ++state_.split_filter_commits < config_.split_filter_period) return;
    state_.split_filter.assign(state_.split_filter.size(), false);
    state_.split_filter_commits = 0;
}

// owner's granted or revoked entry was freed, swept, or made none by the resync.
void CoherenceModel::lose_bypass_entry(std::uint32_t owner) {
    if (bypass_filter(config_)) lost_bypass_entry_ |= bit(owner);
}

// At a Commit or ReleaseAck, after every state change it publishes: an agent
// that lost a granted or revoked entry and now owns none has no unseen line, so
// its bypassed-line filter is cleared. An agent whose same Commit grants it a
// new entry still owns one, so its filter stays.
void CoherenceModel::publish_bypass_filters(const Transaction& tx, StepResult& result) {
    for (std::uint32_t agent = 0; lost_bypass_entry_ != 0; ++agent) {
        if ((lost_bypass_entry_ & bit(agent)) == 0) continue;
        lost_bypass_entry_ &= ~bit(agent);
        const bool owns = std::any_of(state_.dual_regions.begin(), state_.dual_regions.end(), [&](const RegionEntry& e) {
            return e.valid && e.owner == agent && e.bypass != BypassState::None;
        });
        if (owns) continue;
        auto& filter = state_.bypass_filters[agent];
        filter.assign(filter.size(), false);
        emit(result, EventKind::BypassFilterClear, agent, tx.line, tx);
    }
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
// and completes with no directory message.
// - Owner bypass: memory is current because a granted region has no line
//   entries, so any other agent's access is a split, which revokes first, and
//   the only agent that can hold a line of the region is the owner, which is
//   missing this one. The line is installed M and clean, as for a region GrantM.
// - Region buffer: the tag's permission equals the agent's region permission,
//   so the skipped lookup would have changed nothing: an S region has no M
//   copy, and in M, {agent} only the agent may hold lines. The line is
//   installed at the tag's permission, clean.
void CoherenceModel::bypass_fill(const TraceRecord& r, std::size_t index, std::size_t tag, StepResult& result) {
    auto& table = state_.bypass_tables[r.agent];
    touch(table.replacement, config_.replacement, tag, static_cast<std::size_t>(config_.owner_bypass_ways));
    const auto line = r.address - r.address % config_.line_bytes;
    const Transaction tx{{r.agent, state_.next_transaction_id[r.agent]++}, line, line, Cause::Coherence};
    auto& cache = state_.caches[r.agent];
    const bool buffer = region_buffer(config_);
    const auto state = !buffer || table.slots[tag].m ? CacheState::M : CacheState::S;
    cache.slots[index] = {state, false, line, memory_read(tx, result)};
    touch(cache.replacement, config_.replacement, index, static_cast<std::size_t>(config_.cache_ways));
    access(cache.slots[index], r, result);
    emit(result, EventKind::BypassFill, r.agent, line, tx);
    // An unseen line comes only from a bypass fill, so the filter over-states them.
    if (bypass_filter(config_)) filter_insert(state_.bypass_filters[r.agent], line / config_.line_bytes,
                                              config_.filter_hashes);
    // The metrics classify the fill from the entry the lookup would have found.
    // The tag invariant guarantees the entry; at() turns a broken one into an error.
    if (buffer) result.events.back().found_entry = state_.directory.at(find_directory(region_base(line)));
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
    // With the non-inclusive filter a GetM says whether its requester holds the
    // target in S, as an Upgrade does by its opcode: a search must count that copy.
    const bool held_getm = non_inclusive(config_) && present && writing && !upgrade;
    result.events[demand_event].held = held_getm;
    // Dual mode looks up both tables. A demand touches the entry it finds in
    // each table, even a region entry that a line entry overrides; allocations
    // touch their new entries. The region entry is touched first, so in a pool
    // set holding both, the line entry that serves the demand is the more recent.
    // Every later step of the demand uses what these searches found.
    ++(config_.mode == Mode::Region ? result.region_searches : result.line_searches).demand;
    if (config_.mode == Mode::Dual) ++result.region_searches.demand;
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
    // Non-inclusive: with no line entry and no set bit for the target, its
    // counter, read after the victim's release and before any allocation,
    // decides. Above 0 another copy may be hidden, so the demand searches; at 0
    // nobody holds one, and today's rows apply.
    const bool search = non_inclusive(config_) && !line_found && !result.events[demand_event].found_region_present &&
                        state_.hidden_counters[hidden_bucket(config_, line)] != 0;
    // One operation is active at a time, so nothing can remove the requester's
    // S copy, or its registration, before this Upgrade (or GetM with its held
    // bit). After a lazy merge or a ReadNC that registration may be a set bit in
    // the requester's own region entry; with the filter, a copy that neither
    // covers was hidden, and its counter is above 0.
    if (upgrade || held_getm) {
        const auto& event = result.events[demand_event];
        const auto& found = event.found_entry;
        const bool sharer = found && found->state == DirectoryState::S && (found->mask & bit(r.agent)) != 0;
        const bool merged = !found && shared_presence(config_, policies_, line) && event.found_region_owner == r.agent &&
                            event.found_region_present;
        if (!sharer && !merged && !search)
            throw ModelError(upgrade ? "Upgrade requester is not a registered sharer"
                                     : "GetM requester's S copy has no coverage");
    }
    const bool region_routed = config_.mode == Mode::Dual && !line_found;
    // A non-owner's demand on a line no line entry tracks splits the line out
    // of the owner's region into the line table. A search by the owner, or with
    // no region entry, is a hidden-line allocation instead: a line entry, with
    // no region entry changed or allocated.
    const bool split = region_routed && region_found && state_.dual_regions[region_index].owner != r.agent;
    // With accelerator-owned regions a CPU's demand that finds neither entry
    // allocates a line entry and takes line mode's "U / absent" rows: every
    // copy is covered by a line entry or a set bit, so nobody holds the target.
    const bool cpu_line = region_routed && !region_found && accelerator_regions(config_) &&
                          r.agent < config_.cpu_agents;
    if (region_routed && !split && !search && !cpu_line) {
        // The line is private to its region's owner, so even a read gets M and
        // a later write hits.
        bool grant_bypass = false;
        if (!region_found) {
            region_index = allocate_region(tx, result);
            // Line entries outlive region entries, so a grant needs every line
            // of the region untracked: a line another agent holds would let the
            // owner bypass to M beside that copy. Where they pass, a region the
            // recently-split filter may hold starts in none instead, as in
            // plain dual mode.
            if (owner_bypass(config_)) {
                const auto tracked = tracked_lines(region_base(line), result);
                grant_bypass = std::find(tracked.begin(), tracked.end(), true) == tracked.end();
                if (!grant_bypass) {
                    emit(result, EventKind::BypassGrantRefused, r.agent, region_base(line), tx);
                } else if (split_filter(config_) && split_filter_hit(region_base(line))) {
                    grant_bypass = false;
                    emit(result, EventKind::BypassGrantFiltered, r.agent, region_base(line), tx);
                }
            }
        } else {
            // A directory miss on the owner's granted entry proves its tag is
            // gone (a tag would have served the miss), so it is re-granted.
            grant_bypass = state_.dual_regions[region_index].bypass == BypassState::Granted;
        }
        // The dual fill's exclusion mask: line entries outlive region entries, so
        // a line of the region may be tracked, perhaps dirty elsewhere, and is not
        // the requester's to fill. In the pool the searches come after the
        // allocation's victim is removed, so a line entry it evicted is not masked.
        const bool fill = region_fill(config_);
        std::vector<bool> excluded;
        if (fill) excluded = tracked_lines(region_base(line), result);
        // An Upgrade here is the owner's write to an S copy under its set bit
        // (merged, or left by a ReadNC), which is clean: it keeps its own bytes
        // and the GrantM has no data.
        auto data = upgrade ? cache.slots[index].data : memory_read(tx, result);
        emit(result, EventKind::GrantM, r.agent, line, tx, upgrade ? DataSource::None : DataSource::Memory);
        result.events.back().region_mask = excluded;
        if (grant_bypass) {
            emit(result, EventKind::BypassGrant, r.agent, region_base(line), tx);
            install_tag(r.agent, region_base(line), tx, result);
        }
        cache.slots[index] = {CacheState::M, false, line, std::move(data)};
        touch(cache.replacement, config_.replacement, index, cache_ways);
        access(cache.slots[index], r, result);
        // The requester plans the fill at the grant's install, and its Commit
        // names the lines planned: the directory cannot see which lines it holds.
        std::vector<bool> planned;
        if (fill) planned = plan_fill(r.agent, line, excluded);
        emit(result, EventKind::Commit, r.agent, line, tx);
        result.events.back().region_mask = planned;
        count_demand_commit();
        auto& region = state_.dual_regions[region_index];
        for (std::size_t i = 0; i < planned.size(); ++i) {
            if (!planned[i]) continue;
            if (i == offset || excluded[i]) throw ModelError("fill mask names the target or a masked line");
            // Under silent the bit may be stale; under notify the owner held the line.
            if (region.presence[i] && config_.clean_eviction == CleanEviction::Notify)
                throw ModelError("fill mask names a line whose presence bit is set");
            region.presence[i] = true;
        }
        region.presence[offset] = true;
        if (grant_bypass) region.bypass = BypassState::Granted;
        publish_bypass_filters(tx, result);
        emit(result, EventKind::CommitAck, r.agent, line, tx);
        if (fill) fill_region(r.agent, line, CacheState::M, result.events[demand_event].found_entry, excluded, result);
        return;
    }
    const auto keep = split && dual_pool(config_) ? region_index : no_slot;
    // Dual mode's other line allocations, a split's and a hidden-line one's, are split_replacement.
    const auto cause = config_.mode == Mode::Dual && !cpu_line ? Cause::SplitReplacement : Cause::DirectoryReplacement;
    auto& stored = state_.directory[line_found ? line_index : allocate_directory(tx, keep, cause, result)];
    auto entry = as_line_entry(stored);
    // A sectored demand probe has LINE scope: the target alone.
    const auto scope = sectored ? line : tx.unit;
    const auto scope_lines = sectored ? 1 : unit_lines();
    bool transferred = false;
    bool unseen = false;
    bool skipped = false; // The bypassed-line filter proved the owner lacks the target.
    // With the resync, the lines of the region the owner held when it accepted
    // the revoke probe, before processing it; empty otherwise. Operations are
    // serialized, so only the probe changes the owner's cache before Commit,
    // and a granted region has no line entries, so the mask is exact.
    std::vector<bool> held;
    if (split) {
        // A present line is the owner's copy (M, or S after a lazy merge), so
        // the new entry starts as M, {owner} and the line transition probes it;
        // a ProbeS leaves an S copy as it is. A granted or revoked
        // owner may hold the target unseen, even dirty, with its bit clear, so
        // that split starts the same way.
        const auto& region = state_.dual_regions[region_index];
        transferred = region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)];
        unseen = !transferred && region.bypass != BypassState::None;
        // An absent line is not the owner's: an unseen copy comes only from a
        // bypass fill, which set its bits, and the filter clears only when no
        // unseen line can exist. No line entry tracks it, so nobody holds it and
        // the line entry starts in U. A granted entry always sends its revoke probe.
        if (unseen && region.bypass == BypassState::Revoked && bypass_filter(config_) &&
            !filter_maybe_present(state_.bypass_filters[region.owner], line / config_.line_bytes,
                                  config_.filter_hashes)) {
            unseen = false;
            skipped = true;
        }
        if (transferred || unseen) entry = {true, tx.unit, DirectoryState::M, bit(region.owner), {}};
        if (region.bypass == BypassState::Granted && bypass_resync(config_)) {
            held.assign(static_cast<std::size_t>(config_.region_lines), false);
            for (const auto slot : span_slots(region.owner, region.base, config_.region_lines)) {
                const auto held_line = state_.caches[region.owner].slots[slot].line;
                if (held_line != line && find_directory(held_line) != state_.directory.size())
                    throw ModelError("held mask covers a line a line entry tracks");
                held[static_cast<std::size_t>((held_line - region.base) / config_.line_bytes)] = true;
            }
        }
        // The probe to a granted owner carries the revoke bit: the owner drops
        // its tag as it handles the probe.
        if (region.bypass == BypassState::Granted) drop_tag(region.owner, region.base);
    }
    auto proposed = entry; // Publish the new permissions only at Commit.
    CacheState grant = CacheState::S;
    std::optional<Bytes> forwarded; // At most one holder has the target dirty.
    std::uint32_t holders = 0; // A search's Q: the agents that answered held.
    if (search) {
        // The new entry starts U. Asking every other agent makes its mask name
        // every holder: a GetS registers them, a write invalidates them. Each
        // copy found is hidden, so clean S: no probe returns data or forwards.
        for (std::uint32_t other = 0; other < config_.agent_count; ++other) {
            if (other == r.agent) continue;
            const auto& other_cache = state_.caches[other];
            const auto slot = find_cache_slot(config_, other_cache, line);
            const bool holds = slot != other_cache.slots.size();
            if (holds && (other_cache.slots[slot].state != CacheState::S || other_cache.slots[slot].dirty))
                throw ModelError("a search found a copy that is not clean S");
            probe(other, line, 1, writing, tx, result);
            result.events.back().held = holds;
            if (holds) holders |= bit(other);
        }
        // With nobody else holding the target, a GetS takes the U row's grant.
        const bool alone = writing || (holders == 0 && config_.read_grant == ReadGrant::Exclusive);
        proposed.state = alone ? DirectoryState::M : DirectoryState::S;
        proposed.mask = alone ? bit(r.agent) : holders | bit(r.agent);
        grant = alone ? CacheState::M : CacheState::S;
    } else if (writing) {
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
    if (!held.empty()) {
        // The line entry M, {owner} probed only the owner, so its ProbeDone is the last one.
        const auto done = std::find_if(result.events.rbegin(), result.events.rend(),
                                       [](const Event& e) { return e.kind == EventKind::ProbeDone; });
        const auto owner = state_.dual_regions[region_index].owner;
        if (done == result.events.rend() || done->agent != owner) throw ModelError("revoke probe has no ProbeDone");
        done->held_mask = true;
        // An owner that did not hold the target leaves the line entry; the grant stands.
        if (!held[offset]) proposed.mask &= ~bit(owner);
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
    // The grant's type (or the FwdData's in its place) is the region
    // permission the entry publishes at Commit, so the tag records it.
    if (region_buffer(config_)) install_tag(r.agent, tx.unit, tx, result, grant == CacheState::M);
    access(cache.slots[index], r, result);
    emit(result, EventKind::Commit, r.agent, line, tx);
    count_demand_commit();
    if (sectored) stored.lines[offset] = {proposed.mask, proposed.state == DirectoryState::M};
    else stored = proposed;
    if (search) {
        // The confirmed removals: each holder's copy, now registered or
        // invalidated, and the requester's own hidden copy.
        auto& counter = state_.hidden_counters[hidden_bucket(config_, line)];
        const auto removed = std::bitset<32>(holders).count() + (upgrade || held_getm ? 1 : 0);
        if (removed > counter) throw ModelError("a search takes its counter below 0");
        counter -= static_cast<std::uint32_t>(removed);
        emit(result, EventKind::HiddenSearch, r.agent, line, tx);
        result.events.back().holders = holders;
        result.events.back().held = upgrade || held_getm;
        if (config_.mode == Mode::Dual && !split) emit(result, EventKind::HiddenLineAllocation, r.agent, line, tx);
    }
    if (split) {
        emit(result, EventKind::Split, r.agent, line, tx);
        auto& region = state_.dual_regions[region_index];
        if (transferred) {
            emit(result, EventKind::PresenceTransfer, region.owner, line, tx);
            clear_presence(region, line, tx, result); // Never frees a granted or revoked entry.
        } else if (unseen) {
            emit(result, EventKind::BypassSplitProbe, region.owner, line, tx);
        } else if (skipped) {
            emit(result, EventKind::BypassFilterSkip, region.owner, line, tx);
        }
        if (region.bypass == BypassState::Granted) {
            emit(result, EventKind::BypassRevoke, region.owner, region.base, tx);
            region.bypass = BypassState::Revoked;
            // With the resync too, which then publishes the entry none.
            if (split_filter(config_))
                filter_insert(state_.split_filter, region.base / (config_.line_bytes * config_.region_lines),
                              config_.filter_hashes);
        }
        if (!held.empty()) {
            // The resync: presence becomes exact, the held lines but the target,
            // which its line entry now tracks, and the entry follows plain dual
            // rules. With no bit left it is freed, as split step 4 frees one.
            region.presence = held;
            region.presence[offset] = false;
            region.bypass = BypassState::None;
            lose_bypass_entry(region.owner);
            if (std::find(region.presence.begin(), region.presence.end(), true) == region.presence.end())
                free_region(region, tx, result);
        }
    }
    publish_bypass_filters(tx, result);
    emit(result, EventKind::CommitAck, r.agent, line, tx);
    // Dual mode fills only after its region rows, above.
    if (config_.mode == Mode::Region && region_fill(config_))
        fill_region(r.agent, line, grant, result.events[demand_event].found_entry, {}, result);
}

// A broadcast-mode demand (docs/protocol.md, Broadcast mode): there is no entry
// to search, so every other agent gets the demand's line-mode probe, and the
// agents that answer held stand for the entry's holders in the grant. A GetS
// that finds a holder gets S, as line mode's S and M rows give; with none held
// it takes the U row's grant. Holders end as line mode's probes leave them.
void CoherenceModel::broadcast_demand(const TraceRecord& r, std::size_t index, bool present, StepResult& result) {
    const auto line = r.address - r.address % config_.line_bytes;
    auto& cache = state_.caches[r.agent];
    const bool writing = r.op == Op::Write;
    const bool upgrade = present && writing && config_.upgrade_grant == UpgradeGrant::Permission;
    const auto tx = request(r.agent, line, upgrade ? EventKind::Upgrade : writing ? EventKind::GetM : EventKind::GetS,
                            Cause::Coherence, result);
    bool held = false;
    std::optional<Bytes> forwarded; // At most one holder has the target dirty.
    for (std::uint32_t other = 0; other < config_.agent_count; ++other) {
        if (other == r.agent) continue;
        if (auto data = probe(other, line, 1, writing, tx, result)) forwarded = std::move(data);
        // The forwarded bit already means held, and the two never combine in one ProbeDone.
        auto& done = result.events.back();
        done.held = !done.empty_probe && !done.forwarded;
        held = held || !done.empty_probe;
    }
    const auto grant = writing || (!held && config_.read_grant == ReadGrant::Exclusive) ? CacheState::M
                                                                                        : CacheState::S;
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
    cache.slots[index] = {grant, forwarded && writing, line, std::move(data)};
    touch(cache.replacement, config_.replacement, index, static_cast<std::size_t>(config_.cache_ways));
    access(cache.slots[index], r, result);
    emit(result, EventKind::Commit, r.agent, line, tx);
    emit(result, EventKind::CommitAck, r.agent, line, tx);
}

// The region fill after a coarse region grant (docs/protocol.md, Region fill),
// in the same operation, after CommitAck: the directory accepts one request at a
// time, so a victim's release cannot go during the demand. The protocol plans
// every line at the grant's install and only then releases and fetches. Nothing
// between that install and CommitAck touches this cache, and each victim lies
// outside the region, so its release changes nothing a later line's choice reads;
// choosing each line's way just before filling it therefore gives the same plan,
// with every earlier fill line already in its way. Memory is current for each
// fill line: the grant followed the demand's probes, an S region has no M copy,
// and in M, {agent} only the agent may hold the line, which it lacks. A dual
// fill (Dual region fill) skips the masked lines, and its Commit has already set
// the bits of the lines plan_fill named, which these installs must match.
void CoherenceModel::fill_region(std::uint32_t agent, std::uint64_t target, CacheState grant,
                                 std::optional<DirectoryEntry> found, const std::vector<bool>& excluded,
                                 StepResult& result) {
    auto& cache = state_.caches[agent];
    const auto ways = static_cast<std::size_t>(config_.cache_ways);
    const auto sets = cache.slots.size() / ways;
    const auto base = region_base(target);
    for (std::uint64_t offset = 0; offset < config_.region_lines; ++offset) {
        const auto line = base + offset * config_.line_bytes;
        if (line == target || (!excluded.empty() && excluded[offset]) ||
            find_cache_slot(config_, cache, line) != cache.slots.size())
            continue;
        const auto set = static_cast<std::size_t>(line / config_.line_bytes % sets);
        const auto index = set * ways + choose_way(cache.replacement, config_.replacement, set, ways,
            [&](std::size_t slot) { return cache.slots[slot].state == CacheState::I; });
        // A victim inside the region is the agent's own line of it, perhaps
        // its last: that release would remove the agent from the region's mask
        // just before the fill line arrived. The line is skipped instead.
        if (cache.slots[index].state != CacheState::I && region_base(cache.slots[index].line) == base) continue;
        if (cache.slots[index].state != CacheState::I) release(agent, index, result);
        advance(cache.replacement, config_.replacement, index, ways);
        const Transaction tx{{agent, state_.next_transaction_id[agent]++}, line, line, Cause::Prefetch};
        cache.slots[index] = {grant, false, line, memory_read(tx, result)};
        touch(cache.replacement, config_.replacement, index, ways);
        emit(result, EventKind::PrefetchFill, agent, line, tx);
        result.events.back().target_line = target;
        result.events.back().found_entry = found;
    }
}

// The dual fill's plan at the grant's install, before any release (bit i: line
// i of the region is planned). It applies fill_region's choices to a copy of the
// cache's replacement state, with each planned way taken as holding its fill
// line, and changes nothing. The plan is made separately so that the Commit's
// mask is not read off the installs.
std::vector<bool> CoherenceModel::plan_fill(std::uint32_t agent, std::uint64_t target,
                                            const std::vector<bool>& excluded) const {
    const auto& cache = state_.caches[agent];
    const auto ways = static_cast<std::size_t>(config_.cache_ways);
    const auto sets = cache.slots.size() / ways;
    const auto base = region_base(target);
    auto replacement = cache.replacement;
    std::vector<std::size_t> planned_slots;
    const auto planned_slot = [&](std::size_t slot) {
        return std::find(planned_slots.begin(), planned_slots.end(), slot) != planned_slots.end();
    };
    std::vector<bool> planned(static_cast<std::size_t>(config_.region_lines));
    for (std::size_t offset = 0; offset < planned.size(); ++offset) {
        const auto line = base + offset * config_.line_bytes;
        if (line == target || excluded[offset] || find_cache_slot(config_, cache, line) != cache.slots.size())
            continue;
        const auto set = static_cast<std::size_t>(line / config_.line_bytes % sets);
        const auto index = set * ways + choose_way(replacement, config_.replacement, set, ways, [&](std::size_t slot) {
            return !planned_slot(slot) && cache.slots[slot].state == CacheState::I;
        });
        // The skip rule: a way holding a line of the region, planned or held, stays.
        if (planned_slot(index) ||
            (cache.slots[index].state != CacheState::I && region_base(cache.slots[index].line) == base))
            continue;
        advance(replacement, config_.replacement, index, ways);
        touch(replacement, config_.replacement, index, ways);
        planned_slots.push_back(index);
        planned[offset] = true;
    }
    return planned;
}

// An untracked accelerator's ReadNC or WriteNC (docs/protocol.md, Accelerator
// requests): it probes as a GetS or GetM from an agent holding nothing would,
// registers nobody and allocates no entry, so it causes no replacement. There
// is no grant or Commit: the directory's changes are published with the DataNC
// or AckNC. Returns the DataNC's line for a read, nothing for a write.
Bytes CoherenceModel::uncached_request(const TraceRecord& r, StepResult& result) {
    const auto line = r.address - r.address % config_.line_bytes;
    const bool writing = r.op == Op::Write;
    const auto tx = request(r.agent, line, writing ? EventKind::WriteNC : EventKind::ReadNC, Cause::Coherence, result);
    if (writing) result.events.back().write_size = r.size;
    // The searches and touches of a GetS or GetM in this mode (demand()).
    ++(config_.mode == Mode::Region ? result.region_searches : result.line_searches).demand;
    if (config_.mode == Mode::Dual) ++result.region_searches.demand;
    const auto line_index = find_directory(tx.unit);
    const auto region_index = find_region(region_base(line));
    const bool line_found = line_index != state_.directory.size();
    const bool region_found = region_index != state_.dual_regions.size();
    if (region_found) touch(region_replacement(), config_.replacement, region_index, region_ways());
    if (line_found) touch(state_.directory_replacement, config_.replacement, line_index, directory_ways());
    if (line_found) {
        // The line or region rules: a read probes only an M holder, which ends
        // S; a write invalidates every holder, so the entry's mask empties.
        auto& entry = state_.directory[line_index];
        if (writing || entry.state == DirectoryState::M)
            for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent)
                if (entry.mask & bit(agent)) probe(agent, tx.unit, unit_lines(), writing, tx, result);
        if (writing) {
            entry = DirectoryEntry{};
            emit(result, EventKind::DirectoryFree, r.agent, tx.unit, tx, DataSource::None,
                 config_.mode == Mode::Region ? DirectoryTable::Region : DirectoryTable::Line);
        } else if (entry.state == DirectoryState::M) {
            entry.state = DirectoryState::S;
        }
    } else if (region_found) {
        // Dual mode: only the owner may hold a line of its region, and only
        // where its bit is set. The directory cannot tell S from M under a bit,
        // so a read probes even an S copy, which stays under the bit; a write
        // clears the bit, which may free the entry. Neither is a split.
        auto& region = state_.dual_regions[region_index];
        if (region.presence[static_cast<std::size_t>((line - region.base) / config_.line_bytes)]) {
            probe(region.owner, line, 1, writing, tx, result);
            if (writing) clear_presence(region, line, tx, result);
        }
    }
    if (writing) {
        // Any dirty holder was written back first, so the accelerator's bytes
        // land over the CPU's, in trace order.
        merge_write(r, tx, result);
        emit(result, EventKind::AckNC, r.agent, line, tx);
        return {};
    }
    auto data = memory_read(tx, result);
    emit(result, EventKind::DataNC, r.agent, line, tx, DataSource::Memory);
    const auto offset = static_cast<std::size_t>(r.address - line);
    result.read_bytes.assign(data.begin() + offset, data.begin() + offset + static_cast<std::size_t>(r.size));
    return data;
}

// A self-invalidating accelerator's READ or WRITE (docs/protocol.md,
// self_invalidate): a write-through, no-write-allocate cache the directory never
// tracks. No probe reaches it, so a copy may go stale; the handoffs drop it
// before the accelerator may read newer data. A WRITE is never a hit: it updates
// a valid copy in place and always goes to memory as a WriteNC.
void CoherenceModel::self_invalidating_access(const TraceRecord& r, StepResult& result) {
    const auto line = r.address - r.address % config_.line_bytes;
    auto& cache = state_.caches[r.agent];
    const auto ways = static_cast<std::size_t>(config_.cache_ways);
    auto index = find_cache_slot(config_, cache, line);
    const bool held = index != cache.slots.size();
    if (r.op == Op::Write) {
        result.events.push_back({EventKind::Uncached, Cause::Coherence, r.agent, line, std::nullopt, DataSource::None});
        if (held) {
            auto& slot = cache.slots[index];
            const auto offset = static_cast<std::size_t>(r.address - line);
            for (std::size_t i = 0; i < r.size; ++i)
                slot.data[offset + i] = static_cast<std::uint8_t>(*r.value >> (8 * i));
            touch(cache.replacement, config_.replacement, index, ways);
        }
        uncached_request(r, result);
        return;
    }
    result.events.push_back({held ? EventKind::ReadHit : EventKind::DataMiss, Cause::Coherence, r.agent, line,
                             std::nullopt, DataSource::None});
    if (!held) {
        // The victim is never dirty and nothing tracks it, so it is dropped
        // with no message, as a software cache drops a clean victim.
        const auto set = static_cast<std::size_t>(line / config_.line_bytes % (cache.slots.size() / ways));
        index = set * ways + choose_way(cache.replacement, config_.replacement, set, ways,
            [&](std::size_t slot) { return cache.slots[slot].state == CacheState::I; });
        if (cache.slots[index].state != CacheState::I) {
            const auto victim = cache.slots[index].line;
            cache.slots[index] = CacheLine{};
            result.events.push_back({EventKind::Invalidate, Cause::CacheReplacement, r.agent, victim, std::nullopt,
                                     DataSource::None, victim});
        }
        advance(cache.replacement, config_.replacement, index, ways);
        cache.slots[index] = {CacheState::S, false, line, uncached_request(r, result)};
    }
    touch(cache.replacement, config_.replacement, index, ways);
    access(cache.slots[index], r, result);
}

// A HANDOFF to a self-invalidating accelerator drops its copies of the range,
// in address order, with no message, before it completes.
void CoherenceModel::self_invalidate(const TraceRecord& r, StepResult& result) {
    for (const auto index : range_slots(*r.peer, r.address, r.size)) {
        auto& slot = state_.caches[*r.peer].slots[index];
        const auto line = slot.line;
        slot = CacheLine{};
        result.events.push_back({EventKind::SelfInvalidation, Cause::Coherence, *r.peer, line, std::nullopt,
                                 DataSource::None, line});
    }
}

// The record's bytes merged into memory as a read-modify-write of their line:
// a WriteNC's merge, or a non-coherent DMA write. Neither is a writeback.
void CoherenceModel::merge_write(const TraceRecord& r, const Transaction& tx, StepResult& result) {
    auto data = memory_read(tx, result);
    const auto offset = static_cast<std::size_t>(r.address - tx.line);
    for (std::size_t i = 0; i < r.size; ++i) data[offset + i] = static_cast<std::uint8_t>(*r.value >> (8 * i));
    emit(result, EventKind::MemWrite, tx.key.requester, tx.line, tx);
    state_.memory[tx.line] = std::move(data);
    emit(result, EventKind::MemAck, tx.key.requester, tx.line, tx);
}

// Non-coherent DMA (docs/protocol.md, Software mode with uncached): an
// accelerator with no cache reads memory directly, and writes it by
// read-modify-write. The handoff contract keeps the CPUs' copies consistent.
void CoherenceModel::direct_access(const TraceRecord& r, StepResult& result) {
    const auto line = r.address - r.address % config_.line_bytes;
    const Transaction tx{{r.agent, state_.next_transaction_id[r.agent]++}, line, line, Cause::Software};
    if (r.op == Op::Write) {
        merge_write(r, tx, result);
        return;
    }
    const auto data = memory_read(tx, result);
    const auto offset = static_cast<std::size_t>(r.address - line);
    result.read_bytes.assign(data.begin() + offset, data.begin() + offset + static_cast<std::size_t>(r.size));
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

// Rules 2 and 3 of the software handoff, over the range's software lines (every
// line in software mode); apply() checked rule 1 before any change.
void CoherenceModel::software_handoff(const TraceRecord& r, StepResult& result) {
    const Transaction tx{{r.agent, state_.next_transaction_id[r.agent]++}, r.address, r.address, Cause::Software};
    for (const auto index : range_slots(r.agent, r.address, r.size)) {
        auto& slot = state_.caches[r.agent].slots[index];
        if (!slot.dirty || !software_line(slot.line)) continue;
        writeback(slot, r.agent, tx, result);
        slot.dirty = false; // The producer keeps its copy, now clean.
    }
    for (const auto index : range_slots(*r.peer, r.address, r.size)) {
        auto& slot = state_.caches[*r.peer].slots[index];
        const auto line = slot.line;
        if (!software_line(line)) continue;
        slot = CacheLine{};
        emit(result, EventKind::Invalidate, *r.peer, line, tx);
    }
}

StepResult CoherenceModel::apply(const TraceRecord& r, bool validate_state) {
    try {
        validate_record(r, config_);
        if (r.seq != state_.next_seq) throw InputError("seq: expected " + std::to_string(state_.next_seq));
        // Software handoff rule 1: conflicting writers are outside the handoff
        // contract, so the run stops before the handoff changes anything. With
        // range policies only software-range lines count: a consumer may hold
        // its own dirty hardware line in a range it is handed.
        if (r.op == Op::Handoff && (config_.mode == Mode::Software || config_.range_policy == RangePolicy::Trace))
            for (const auto index : range_slots(*r.peer, r.address, r.size)) {
                const auto& slot = state_.caches[*r.peer].slots[index];
                if (slot.dirty && software_line(slot.line))
                    throw InputError("HANDOFF: consumer " + std::to_string(*r.peer) + " holds dirty line " +
                                     std::to_string(slot.line) + " in the range");
            }
    } catch (const InputError& e) {
        throw InputError(context(r) + e.what());
    }

    StepResult result{r.seq, r.agent, r.op, {}, {}};
    result.address = r.address;
    result.size = r.size;
    try {
        // The first record of a window whose mode differs: recall every entry,
        // then the new mode's tables start as at cold reset. The caches keep
        // their replacement state.
        if (window_mode(run_config_, r.seq) != config_.mode) {
            recall(r.agent, result);
            config_ = window_config(run_config_, r.seq);
            reset_directory(state_);
            // Every cached copy was registered and probed; the tables are new.
            for (std::uint32_t agent = 0; agent < config_.agent_count; ++agent)
                for (const auto& slot : state_.caches[agent].slots)
                    if (slot.state != CacheState::I)
                        throw ModelError("the mode switch's recall left agent " + std::to_string(agent) +
                                         " holding line " + std::to_string(slot.line));
        }
        // An untracked accelerator's HANDOFFs take the usual paths: nothing in
        // hardware modes, and in software mode an uncached accelerator's empty
        // cache has nothing to flush or invalidate. Only a self-invalidating
        // consumer acts, below.
        const bool untracked_access = r.op != Op::Handoff && untracked(config_, r.agent);
        // With range policies, the target line's policy picks the path: an
        // accelerator reaches an uncached-range line only by ReadNC and WriteNC,
        // and every cache holds a software-range line as a software cache does.
        const auto target = r.op == Op::Handoff ? LinePolicy::Hardware : policy(r.address);
        const bool uncached_range = target == LinePolicy::Uncached && r.agent >= config_.cpu_agents;
        if ((untracked_access && config_.accel_coherence == AccelCoherence::Uncached) || uncached_range) {
            const bool software = config_.mode == Mode::Software;
            result.events.push_back({EventKind::Uncached, software ? Cause::Software : Cause::Coherence, r.agent,
                                     r.address - r.address % config_.line_bytes, std::nullopt, DataSource::None});
            if (software) direct_access(r, result);
            else uncached_request(r, result);
        } else if (untracked_access) {
            self_invalidating_access(r, result);
        } else if (config_.mode == Mode::Software) {
            if (r.op == Op::Handoff) software_handoff(r, result);
            else software_access(r, result);
        } else if (target == LinePolicy::Software) {
            software_access(r, result);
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
                // bypass: in dual mode an S copy has a line entry, or after a
                // lazy merge a set bit in an entry whose owner holds no tag; in
                // region mode the write must invalidate the other sharers. For
                // the same reason a region buffer S tag serves reads only.
                const auto tag = present ? std::nullopt : find_tag(r.agent, region_base(line));
                const bool serves = tag && (r.op == Op::Read || !region_buffer(config_) ||
                                            state_.bypass_tables[r.agent].slots[*tag].m);
                if (serves) bypass_fill(r, index, *tag, result);
                else if (config_.mode == Mode::Broadcast) broadcast_demand(r, index, present, result);
                else demand(r, index, present, result);
            }
        } else if (config_.accel_coherence == AccelCoherence::SelfInvalidate && untracked(config_, *r.peer)) {
            self_invalidate(r, result);
        } else if (config_.range_policy == RangePolicy::Trace &&
                   std::any_of(policies_.begin(), policies_.end(), [&](const PolicyDeclaration& p) {
                       return p.policy == LinePolicy::Software && p.address < r.address + r.size &&
                              r.address < p.address + p.size;
                   })) {
            // A HANDOFF whose range holds no software-range line does nothing.
            software_handoff(r, result);
        }
        if (lost_bypass_entry_ != 0) throw ModelError("a lost bypass entry was not published");
        ++state_.next_seq;
        if (validate_state) validate_snapshot(config_, state_);
        return result;
    } catch (const std::exception& e) {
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
