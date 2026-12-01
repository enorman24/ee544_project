#include "dgc/metrics.hpp"

#include <algorithm>
#include <bitset>
#include <iterator>

namespace dgc {
namespace {

std::uint64_t& by_cause(CauseCounts& counts, Cause cause) {
    switch (cause) {
    case Cause::Coherence: return counts.coherence;
    case Cause::CacheReplacement: return counts.cache_replacement;
    case Cause::DirectoryReplacement: return counts.directory_replacement;
    case Cause::SplitReplacement: return counts.split_replacement;
    case Cause::Software: break; // Counted in V4Counters, not in the RTL's four causes.
    case Cause::Prefetch: break; // Traffic only: a fill invalidates and writes back nothing.
    }
    throw ModelError("metrics: invalid event cause");
}

Link link_of(Opcode opcode) {
    switch (opcode) {
    case Opcode::GetS: case Opcode::GetM: case Opcode::Upgrade: case Opcode::PutS: case Opcode::PutM:
    case Opcode::ProbeData: case Opcode::ProbeDone: case Opcode::Commit:
        return Link::CacheToDirectory;
    case Opcode::GrantS: case Opcode::GrantM: case Opcode::ReleaseAck: case Opcode::ProbeS:
    case Opcode::ProbeI: case Opcode::CommitAck:
        return Link::DirectoryToCache;
    case Opcode::FwdData: return Link::CacheToCache;
    case Opcode::MemRead: case Opcode::MemWrite: return Link::DirectoryToMemory;
    case Opcode::MemData: case Opcode::MemAck: return Link::MemoryToDirectory;
    }
    throw ModelError("metrics: invalid opcode");
}

void add(TrafficCounts& counts, std::uint64_t control_bytes, std::uint64_t payload_bytes) {
    ++counts.messages;
    counts.control_bytes += control_bytes;
    counts.payload_bytes += payload_bytes;
    counts.logical_bytes += control_bytes + payload_bytes;
}

std::uint64_t ceil_log2(std::uint64_t n) {
    std::uint64_t bits = 0;
    while ((std::uint64_t{1} << bits) < n) ++bits;
    return bits;
}

void add(TableSearches& total, const TableSearches& step) {
    total.demand += step.demand;
    total.release += step.release;
    total.internal += step.internal;
}

} // namespace

std::optional<Opcode> message_opcode(EventKind kind) {
    switch (kind) {
    case EventKind::GetS: return Opcode::GetS;
    case EventKind::GetM: return Opcode::GetM;
    case EventKind::Upgrade: return Opcode::Upgrade;
    case EventKind::PutS: return Opcode::PutS;
    case EventKind::PutM: return Opcode::PutM;
    case EventKind::GrantS: return Opcode::GrantS;
    case EventKind::GrantM: return Opcode::GrantM;
    case EventKind::ReleaseAck: return Opcode::ReleaseAck;
    case EventKind::ProbeS: return Opcode::ProbeS;
    case EventKind::ProbeI: return Opcode::ProbeI;
    case EventKind::ProbeData: return Opcode::ProbeData;
    case EventKind::ProbeDone: return Opcode::ProbeDone;
    case EventKind::FwdData: return Opcode::FwdData;
    case EventKind::Commit: return Opcode::Commit;
    case EventKind::CommitAck: return Opcode::CommitAck;
    case EventKind::MemRead: return Opcode::MemRead;
    case EventKind::MemWrite: return Opcode::MemWrite;
    case EventKind::MemData: return Opcode::MemData;
    case EventKind::MemAck: return Opcode::MemAck;
    default: return std::nullopt;
    }
}

bool carries_line(Opcode opcode, const Event& e) {
    switch (opcode) {
    case Opcode::PutM: case Opcode::GrantS: case Opcode::ProbeData: case Opcode::FwdData:
    case Opcode::MemWrite: case Opcode::MemData:
        return true;
    case Opcode::GrantM: return e.data_source != DataSource::None; // Without data, it answers an Upgrade.
    default: return false;
    }
}

void CxlTraffic::observe(const StepResult& result, const Config& config) {
    for (const auto& event : result.events) {
        if (event.agent < config.cpu_agents) continue;
        const auto opcode = message_opcode(event.kind);
        if (!opcode || *opcode == Opcode::Commit || *opcode == Opcode::CommitAck) continue;
        const auto link = link_of(*opcode);
        if (link != Link::CacheToDirectory && link != Link::DirectoryToCache) continue;

        ++events_by_opcode[static_cast<std::size_t>(*opcode)][static_cast<std::size_t>(event.cause)];
        if (carries_line(*opcode, event)) {
            auto& bytes = link == Link::DirectoryToCache ? host_to_device_payload_bytes
                                                       : device_to_host_payload_bytes;
            bytes += config.line_bytes;
        }
    }
}

std::vector<std::pair<std::string, std::uint64_t>> counter_values(const Counters& c) {
#define DGC_SCALAR_VALUE(name) {#name, c.name},
#define DGC_CAUSED_VALUE(name) {#name ".coherence", c.name.coherence}, \
    {#name ".cache_replacement", c.name.cache_replacement}, \
    {#name ".directory_replacement", c.name.directory_replacement}, \
    {#name ".split_replacement", c.name.split_replacement},
    return {DGC_COUNTER_FIELDS(DGC_SCALAR_VALUE, DGC_CAUSED_VALUE)};
#undef DGC_SCALAR_VALUE
#undef DGC_CAUSED_VALUE
}

std::vector<std::pair<std::string, std::uint64_t>> v4_counter_values(const V4Counters& c) {
    std::vector<std::pair<std::string, std::uint64_t>> values{
        {"invalidated_lines.software", c.invalidated_lines_software},
        {"dirty_writeback_lines.software", c.dirty_writeback_lines_software},
        {"forwarded_lines", c.forwarded_lines},
        {"permission_only_grants", c.permission_only_grants},
        {"silent_evictions", c.silent_evictions},
        {"empty_probe_targets", c.empty_probe_targets}};
    const auto add_counts = [&](const std::string& path, const TrafficCounts& t) {
        values.emplace_back(path + ".messages", t.messages);
        values.emplace_back(path + ".control_bytes", t.control_bytes);
        values.emplace_back(path + ".payload_bytes", t.payload_bytes);
        values.emplace_back(path + ".logical_bytes", t.logical_bytes);
    };
    for (std::size_t op = 0; op < opcode_count; ++op)
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause)
            add_counts(std::string("traffic_by_opcode.") + opcode_names[op] + "." + traffic_cause_names[cause],
                       c.traffic_by_opcode[op][cause]);
    for (std::size_t link = 0; link < link_count; ++link)
        add_counts(std::string("traffic_by_link.") + link_names[link], c.traffic_by_link[link]);
    return values;
}

std::vector<std::pair<std::string, std::uint64_t>> model_only_counter_values(const ModelOnlyCounters& c) {
    const auto& data = c.data_miss_causes;
    const auto& permission = c.permission_miss_causes;
    const auto& hidden = c.hidden_filter;
    return {{"data_miss_causes.cold", data.cold},
            {"data_miss_causes.cache_replacement", data.cache_replacement},
            {"data_miss_causes.coherence", data.coherence},
            {"data_miss_causes.false_invalidation", data.false_invalidation},
            {"data_miss_causes.directory_replacement", data.directory_replacement},
            {"data_miss_causes.split_replacement", data.split_replacement},
            {"data_miss_causes.software", data.software},
            {"permission_miss_causes.shared_grant", permission.shared_grant},
            {"permission_miss_causes.coherence", permission.coherence},
            {"permission_miss_causes.collateral_downgrade", permission.collateral_downgrade},
            {"permission_miss_causes.sharer_present", permission.sharer_present},
            {"permission_miss_causes.region_sharer", permission.region_sharer},
            {"bypass_eligible_lookups", c.bypass_eligible_lookups},
            {"owner_region_lookups", c.owner_region_lookups},
            {"bypass.bypassed_misses", c.bypass.bypassed_misses},
            {"bypass.bypass_grants", c.bypass.bypass_grants},
            {"bypass.bypass_grants_refused", c.bypass.bypass_grants_refused},
            {"bypass.bypass_revocations.split", c.bypass.bypass_revocations.split},
            {"bypass.bypass_revocations.region_replacement", c.bypass.bypass_revocations.region_replacement},
            {"bypass.bypass_stale_probes", c.bypass.bypass_stale_probes},
            {"bypass.bypass_sweep_probes", c.bypass.bypass_sweep_probes},
            {"bypass.bypass_unseen_releases", c.bypass.bypass_unseen_releases},
            {"bypass.bypass_table_evictions", c.bypass.bypass_table_evictions},
            {"bypass.bypass_filter_skips", c.bypass.bypass_filter_skips},
            {"bypass.bypass_grants_filtered", c.bypass.bypass_grants_filtered},
            {"bypass.bypass_filter_clears", c.bypass.bypass_filter_clears},
            {"dual_variant.line_entry_merges", c.dual_variant.line_entry_merges},
            {"dual_variant.unmerged_single_sharer_victims", c.dual_variant.unmerged_single_sharer_victims},
            {"dual_variant.merged_line_upgrades", c.dual_variant.merged_line_upgrades},
            {"dual_variant.pool_peak_entries_live", c.dual_variant.pool_peak_entries_live},
            {"dual_variant.region_entries_evicted_by_splits", c.dual_variant.region_entries_evicted_by_splits},
            {"dual_variant.line_entries_evicted_by_region_allocations",
             c.dual_variant.line_entries_evicted_by_region_allocations},
            {"directory_line_probes.demand", c.directory_line_probes.demand},
            {"directory_line_probes.release", c.directory_line_probes.release},
            {"directory_line_probes.internal", c.directory_line_probes.internal},
            {"directory_region_probes.demand", c.directory_region_probes.demand},
            {"directory_region_probes.release", c.directory_region_probes.release},
            {"directory_region_probes.internal", c.directory_region_probes.internal},
            {"unused_prefetched_lines", c.unused_prefetched_lines},
            {"hidden_filter.hidden_victims", hidden.hidden_victims},
            {"hidden_filter.hidden_victim_copies", hidden.hidden_victim_copies},
            {"hidden_filter.hidden_overflow_victims", hidden.hidden_overflow_victims},
            {"hidden_filter.hidden_releases", hidden.hidden_releases},
            {"hidden_filter.hidden_searches", hidden.hidden_searches},
            {"hidden_filter.hidden_search_holders", hidden.hidden_search_holders},
            {"hidden_filter.hidden_requester_copies", hidden.hidden_requester_copies},
            {"hidden_filter.hidden_empty_searches", hidden.hidden_empty_searches},
            {"hidden_filter.hidden_line_allocations", hidden.hidden_line_allocations},
            {"hidden_filter.peak_hidden_copies", hidden.peak_hidden_copies},
            {"oracle_line_private_misses", c.oracle_line_private_misses},
            {"oracle_region_private_misses", c.oracle_region_private_misses}};
}

// The reference header: 5-bit opcode, 32-bit ID, source and destination of
// ceil(log2(A + 2)) bits each (A agents, the directory and memory), 32-bit
// address and 1-bit scope, rounded up to whole bytes. A masked ProbeI (a sweep or
// a region victim probe), and a ProbeDone with the resync's held mask, adds its R
// mask bits before rounding.
Metrics::Metrics(const Config& config)
    : mode_(config.mode),
      sectored_(sectored_region(config)),
      pool_(dual_pool(config)),
      resync_(bypass_resync(config)),
      bypass_(owner_bypass(config)),
      read_grant_(config.read_grant),
      header_bytes_((5 + 32 + 2 * ceil_log2(config.agent_count + std::uint64_t{2}) + 32 + 1 + 7) / 8),
      sweep_header_bytes_((5 + 32 + 2 * ceil_log2(config.agent_count + std::uint64_t{2}) + 32 + 1 +
                           config.region_lines + 7) / 8),
      line_bytes_(config.line_bytes),
      region_lines_(config.region_lines),
      line_changes_(config.agent_count),
      stale_owner_lines_(config.agent_count),
      unused_fill_lines_(config.agent_count) {}

void Metrics::reset() {
    counters_ = Counters{};
    v4_ = V4Counters{};
    model_only_ = ModelOnlyCounters{};
    line_entries_live_ = 0;
    region_entries_live_ = 0;
    hidden_copies_live_ = 0;
    miss_cause_ = nullptr;
    for (auto& changes : line_changes_) changes.clear();
    for (auto& lines : stale_owner_lines_) lines.clear();
    for (auto& lines : unused_fill_lines_) lines.clear();
}

void Metrics::start_measurement() {
    counters_ = Counters{};
    v4_ = V4Counters{};
    model_only_ = ModelOnlyCounters{};
    counters_.peak_line_entries_live = line_entries_live_;
    counters_.peak_region_entries_live = region_entries_live_;
    if (pool_) model_only_.dual_variant.pool_peak_entries_live = line_entries_live_ + region_entries_live_;
    model_only_.hidden_filter.peak_hidden_copies = hidden_copies_live_;
}

const Counters& Metrics::counters() const { return counters_; }
const V4Counters& Metrics::v4_counters() const { return v4_; }
const ModelOnlyCounters& Metrics::model_only_counters() const { return model_only_; }
std::uint64_t Metrics::line_entries_live() const { return line_entries_live_; }
std::uint64_t Metrics::region_entries_live() const { return region_entries_live_; }
const char* Metrics::miss_cause() const { return miss_cause_; }

// Whether the agent's cache holds the line: its latest change is a fill or a
// downgrade, not a removal.
bool Metrics::holds(std::uint32_t agent, std::uint64_t line) const {
    const auto& changes = line_changes_.at(agent);
    const auto found = changes.find(line);
    if (found == changes.end()) return false;
    switch (found->second) {
    case LineChange::FilledM: case LineChange::FilledSharedGrant: case LineChange::FilledSharerPresent:
    case LineChange::FilledRegionSharer: case LineChange::Downgraded: case LineChange::CollateralDowngraded:
        return true;
    default: return false;
    }
}

// A miss takes its cause from the line's latest change in the requester's
// cache, then records the fill as the agent's own S grant until the step's
// demand event classifies it (see observe). A data miss follows a removal (or
// none: cold); a permission miss follows an S fill or a downgrade, as the line
// is still held.
void Metrics::count_miss(const Event& e) {
    auto& changes = line_changes_.at(e.agent);
    const auto found = changes.find(e.line);
    if (holds(e.agent, e.line) != (e.kind == EventKind::PermissionMiss))
        throw ModelError("metrics: miss does not match the line's latest change");
    auto& data = model_only_.data_miss_causes;
    auto& permission = model_only_.permission_miss_causes;
    // The key is the cause's result-JSON name, which the event log reports.
    const auto count = [&](std::uint64_t& cause, const char* key) {
        ++cause;
        miss_cause_ = key;
    };
    if (found == changes.end()) {
        count(data.cold, "cold");
    } else {
        switch (found->second) {
        case LineChange::FilledM: throw ModelError("metrics: permission miss on a line filled in M");
        case LineChange::FilledSharedGrant: count(permission.shared_grant, "shared_grant"); break;
        case LineChange::FilledSharerPresent: count(permission.sharer_present, "sharer_present"); break;
        case LineChange::FilledRegionSharer: count(permission.region_sharer, "region_sharer"); break;
        case LineChange::Downgraded: count(permission.coherence, "coherence"); break;
        case LineChange::CollateralDowngraded:
            count(permission.collateral_downgrade, "collateral_downgrade");
            break;
        case LineChange::CacheReplacement: count(data.cache_replacement, "cache_replacement"); break;
        case LineChange::Coherence: count(data.coherence, "coherence"); break;
        case LineChange::FalseInvalidation: count(data.false_invalidation, "false_invalidation"); break;
        case LineChange::DirectoryReplacement: count(data.directory_replacement, "directory_replacement"); break;
        case LineChange::SplitReplacement: count(data.split_replacement, "split_replacement"); break;
        case LineChange::Software: count(data.software, "software"); break;
        }
    }
    changes[e.line] = LineChange::FilledSharedGrant;
}

// The miss is a step's first event, so the other caches are still as the record
// found them at issue: before the requester's victim release and any probe.
// Every valid line counts, stale or not, and R is region_lines in every mode. A
// region-private miss is line-private, so the region is read only after the line.
void Metrics::count_oracle(const Event& e) {
    const auto other_holds = [&](std::uint64_t line) {
        for (std::uint32_t agent = 0; agent < line_changes_.size(); ++agent)
            if (agent != e.agent && holds(agent, line)) return true;
        return false;
    };
    if (other_holds(e.line)) return;
    ++model_only_.oracle_line_private_misses;
    const auto region_bytes = region_lines_ * line_bytes_;
    const auto base = e.line - e.line % region_bytes;
    for (auto line = base; line < base + region_bytes; line += line_bytes_)
        if (other_holds(line)) return;
    ++model_only_.oracle_region_private_misses;
}

// Why a GetS granted S (docs/metrics.md, Miss causes). With read_grant: shared
// every read gets S. With exclusive, a reader that finds no other agent
// registered gets M, so S means another agent was registered: in the line
// entry, as the owner of a present line that a dual split moves to a line
// entry, or in the region entry. A coarse region entry does not record lines,
// so the other agents' caches tell whether one holds this line; a sectored
// entry's found_entry is the line's own bits, read as a line entry's.
Metrics::LineChange Metrics::shared_fill(const Event& e) const {
    if (read_grant_ == ReadGrant::Shared) return LineChange::FilledSharedGrant;
    // Broadcast mode has no entry: an S fill under exclusive means some cache
    // answered held, and a GrantM that follows overrides this.
    if (mode_ == Mode::Broadcast) return LineChange::FilledSharerPresent;
    const auto others = e.found_entry ? e.found_entry->mask & ~(std::uint32_t{1} << e.agent) : 0;
    if (mode_ == Mode::Region && !sectored_ && others != 0) {
        for (std::uint32_t agent = 0; agent < line_changes_.size(); ++agent)
            if (((others >> agent) & 1) && holds(agent, e.line)) return LineChange::FilledSharerPresent;
        return LineChange::FilledRegionSharer;
    }
    // A split of a granted or revoked entry starts M, {owner} whatever the bit.
    const bool split_of_present = !e.found_entry && e.found_region_owner && *e.found_region_owner != e.agent &&
                                  (e.found_region_present || e.found_region_bypassed);
    // An S grant with no other agent registered: the requester alone was in a
    // region-mode S entry, which grants S.
    return others != 0 || split_of_present ? LineChange::FilledSharerPresent : LineChange::FilledSharedGrant;
}

// The requester's registration already allows the access and the lookup would
// change no directory state, so a region permission buffer at the cache could
// have skipped it. A dual owner's miss on a line whose presence bit is clear
// sets the bit, which a later split uses, so it is not eligible. Line mode and
// sectored entries have no region permission, and software mode no lookups.
bool Metrics::bypass_eligible(const Event& e) const {
    const auto requester = std::uint32_t{1} << e.agent;
    if (sectored_) return false;
    if (mode_ == Mode::Region) {
        if (!e.found_entry) return false;
        const auto& entry = *e.found_entry;
        const bool owner = entry.state == DirectoryState::M && entry.mask == requester;
        const bool sharer = entry.state == DirectoryState::S && (entry.mask & requester) != 0;
        return owner || (e.kind == EventKind::GetS && sharer);
    }
    return owner_region(e) && e.found_region_present;
}

// A dual demand that takes the "Region entry owned by a" row, whatever the
// target's presence bit says: what an owner bypass with conservative presence
// could skip. An Upgrade finds a line entry, so it counts only after a lazy
// merge moved its S copy under a presence bit.
bool Metrics::owner_region(const Event& e) const {
    return mode_ == Mode::Dual && !e.found_entry && e.found_region_owner == e.agent;
}

void Metrics::observe(const StepResult& result) {
    auto& c = counters_;
    auto& bypass = model_only_.bypass;
    auto& variant = model_only_.dual_variant;
    auto& hidden = model_only_.hidden_filter;
    // A hardware step's first event is its cache outcome.
    const bool permission_miss = !result.events.empty() && result.events.front().kind == EventKind::PermissionMiss;
    miss_cause_ = nullptr;
    switch (result.op) {
    case Op::Read: ++c.read_ops; break;
    case Op::Write: ++c.write_ops; break;
    case Op::Handoff: ++c.handoff_ops; break;
    }
    add(model_only_.directory_line_probes, result.line_searches);
    add(model_only_.directory_region_probes, result.region_searches);
    // MemData/MemAck and ProbeData/PutM are responses or carriers of an already
    // counted memory access or dirty line, so they count only as traffic.
    for (const auto& e : result.events) {
        if (const auto opcode = message_opcode(e.kind)) {
            const auto payload_bytes = carries_line(*opcode, e) ? line_bytes_ : 0;
            const auto control_bytes = e.sweep || e.held_mask ? sweep_header_bytes_ : header_bytes_;
            add(v4_.traffic_by_opcode[static_cast<std::size_t>(*opcode)][static_cast<std::size_t>(e.cause)],
                control_bytes, payload_bytes);
            add(v4_.traffic_by_link[static_cast<std::size_t>(link_of(*opcode))], control_bytes, payload_bytes);
            if (*opcode == Opcode::GrantM && payload_bytes == 0) ++v4_.permission_only_grants;
        }
        // A READ or WRITE that finds a fill line valid is its first use.
        if (e.kind == EventKind::ReadHit || e.kind == EventKind::WriteHit || e.kind == EventKind::PermissionMiss)
            unused_fill_lines_.at(e.agent).erase(e.line);
        switch (e.kind) {
        case EventKind::ReadHit: ++c.cache_read_hits; break;
        case EventKind::WriteHit: ++c.cache_write_hits; break;
        case EventKind::DataMiss: ++c.cache_data_misses; count_oracle(e); count_miss(e); break;
        case EventKind::PermissionMiss: ++c.cache_permission_misses; count_oracle(e); count_miss(e); break;
        case EventKind::GetS: case EventKind::GetM: case EventKind::Upgrade:
            // Broadcast mode searches nothing; its requests count only by opcode.
            if (mode_ != Mode::Broadcast) ++c.directory_demand_lookups;
            if (bypass_eligible(e)) ++model_only_.bypass_eligible_lookups;
            if (owner_region(e)) ++model_only_.owner_region_lookups;
            // Only a lazy merge leaves an S copy under its owner's presence bit;
            // with the bit clear it is a hidden copy, whose write searches.
            if (e.kind != EventKind::GetS && permission_miss && owner_region(e) && e.found_region_present)
                ++variant.merged_line_upgrades;
            // The requester's own demand makes its registration real.
            stale_owner_lines_.at(e.agent).erase(e.line);
            // A GetM or Upgrade always installs M. A GetS installs S unless a
            // GrantM follows; a forwarded GetS gets S in FwdData.
            line_changes_.at(e.agent)[e.line] = e.kind == EventKind::GetS ? shared_fill(e) : LineChange::FilledM;
            break;
        case EventKind::GrantM: line_changes_.at(e.agent)[e.line] = LineChange::FilledM; break;
        case EventKind::PutS: case EventKind::PutM:
            if (mode_ != Mode::Broadcast) ++c.directory_release_lookups;
            break;
        case EventKind::MemRead: ++c.memory_line_reads; break;
        case EventKind::MemWrite: ++c.memory_line_writes; break;
        case EventKind::Downgrade: {
            ++c.downgraded_lines;
            const bool collateral = e.cause == Cause::Coherence && e.line != e.target_line;
            if (collateral) ++c.collateral_downgraded_lines;
            line_changes_.at(e.agent)[e.line] = collateral ? LineChange::CollateralDowngraded : LineChange::Downgraded;
            break;
        }
        case EventKind::Invalidate: {
            if (e.cause == Cause::Software) ++v4_.invalidated_lines_software;
            else ++by_cause(c.invalidated_lines, e.cause);
            // Whatever removes it: a release, a silent drop, or any ProbeI.
            if (unused_fill_lines_.at(e.agent).erase(e.line)) ++model_only_.unused_prefetched_lines;
            const bool false_invalidation = e.cause == Cause::Coherence && e.line != e.target_line;
            if (false_invalidation) ++c.false_invalidated_lines;
            line_changes_.at(e.agent)[e.line] = false_invalidation ? LineChange::FalseInvalidation
                : e.cause == Cause::Coherence ? LineChange::Coherence
                : e.cause == Cause::CacheReplacement ? LineChange::CacheReplacement
                : e.cause == Cause::DirectoryReplacement ? LineChange::DirectoryReplacement
                : e.cause == Cause::SplitReplacement ? LineChange::SplitReplacement
                : LineChange::Software;
            break;
        }
        case EventKind::DirtyWriteback:
            if (e.cause == Cause::Software) ++v4_.dirty_writeback_lines_software;
            else ++by_cause(c.dirty_writeback_lines, e.cause);
            break;
        case EventKind::DirectoryAllocate: {
            const bool line = e.table == DirectoryTable::Line;
            auto& live = line ? line_entries_live_ : region_entries_live_;
            auto& peak = line ? c.peak_line_entries_live : c.peak_region_entries_live;
            if (++live > peak) peak = live;
            break;
        }
        case EventKind::DirectoryEvict:
            ++(e.table == DirectoryTable::Line ? c.line_directory_evictions
                                               : c.region_directory_evictions);
            // The victim takes the allocation's cause; only the pool lets a
            // dual allocation evict the other entry type.
            if (mode_ == Mode::Dual && e.table == DirectoryTable::Region && e.cause == Cause::SplitReplacement)
                ++variant.region_entries_evicted_by_splits;
            if (mode_ == Mode::Dual && e.table == DirectoryTable::Line && e.cause == Cause::DirectoryReplacement)
                ++variant.line_entries_evicted_by_region_allocations;
            [[fallthrough]];
        case EventKind::DirectoryFree: {
            auto& live = e.table == DirectoryTable::Line ? line_entries_live_ : region_entries_live_;
            if (live == 0) throw ModelError("metrics: freeing an empty directory");
            --live;
            // A merged stale registration is a presence bit, so it ends with
            // its dual region entry.
            if (mode_ == Mode::Dual && e.table == DirectoryTable::Region)
                for (auto& lines : stale_owner_lines_)
                    for (auto mark = lines.begin(); mark != lines.end();) {
                        const bool in_region = mark->first - e.line < region_lines_ * line_bytes_;
                        mark = mark->second && in_region ? lines.erase(mark) : std::next(mark);
                    }
            break;
        }
        case EventKind::ProbeS: case EventKind::ProbeI:
            if (e.sweep) {
                if (bypass_) ++bypass.bypass_sweep_probes;
            } else if (stale_owner_lines_.at(e.agent).count(e.line)) {
                ++bypass.bypass_stale_probes;
                // A ProbeI removes the stale owner from the line entry.
                if (e.kind == EventKind::ProbeI) stale_owner_lines_.at(e.agent).erase(e.line);
            }
            break;
        case EventKind::ProbeDone: if (e.empty_probe) ++v4_.empty_probe_targets; break;
        case EventKind::FwdData: ++v4_.forwarded_lines; break;
        case EventKind::SilentEviction: ++v4_.silent_evictions; break;
        case EventKind::Split: ++c.split_line_allocations; break;
        case EventKind::PresenceTransfer: {
            ++c.split_owner_transfers;
            // The split moves a merged stale registration back into a line entry.
            const auto mark = stale_owner_lines_.at(e.agent).find(e.line);
            if (mark != stale_owner_lines_.at(e.agent).end()) mark->second = false;
            break;
        }
        case EventKind::LineMerge: {
            ++variant.line_entry_merges;
            // The owner stays registered, now by the presence bit.
            const auto mark = stale_owner_lines_.at(e.agent).find(e.line);
            if (mark != stale_owner_lines_.at(e.agent).end()) mark->second = true;
            break;
        }
        case EventKind::UnmergedVictim: ++variant.unmerged_single_sharer_victims; break;
        case EventKind::CommitAck:
            // Published entries: a split's freed region entry and its new line
            // entry never count together.
            if (pool_)
                variant.pool_peak_entries_live =
                    std::max(variant.pool_peak_entries_live, line_entries_live_ + region_entries_live_);
            break;
        case EventKind::BypassFill:
            // A bypass fill is the line's latest change, like a grant install.
            // A region buffer S fill (its region is S) is classified as the
            // GetS it skipped would be; every other bypass fill is M.
            ++bypass.bypassed_misses;
            line_changes_.at(e.agent)[e.line] = e.found_entry && e.found_entry->state == DirectoryState::S
                ? shared_fill(e) : LineChange::FilledM;
            break;
        case EventKind::BypassGrant: ++bypass.bypass_grants; break;
        case EventKind::BypassGrantRefused: ++bypass.bypass_grants_refused; break;
        case EventKind::BypassGrantFiltered: ++bypass.bypass_grants_filtered; break;
        case EventKind::BypassFilterSkip: ++bypass.bypass_filter_skips; break;
        case EventKind::BypassFilterClear: ++bypass.bypass_filter_clears; break;
        case EventKind::BypassRevoke:
            ++(e.cause == Cause::Coherence ? bypass.bypass_revocations.split
                                           : bypass.bypass_revocations.region_replacement);
            break;
        case EventKind::BypassSplitProbe:
            ++bypass.bypass_stale_probes;
            // A GetS split leaves the owner in the line entry; if it held
            // nothing, the bypass alone keeps it there (at Commit, after the
            // probe). The resync removes such an owner instead.
            if (!resync_ && result.op == Op::Read && !holds(e.agent, e.line))
                stale_owner_lines_.at(e.agent)[e.line] = false;
            break;
        case EventKind::BypassUnseenRelease: ++bypass.bypass_unseen_releases; break;
        case EventKind::BypassTableEvict: ++bypass.bypass_table_evictions; break;
        case EventKind::PrefetchFill: {
            // A fill line is the line's latest change, installed at the grant's
            // permission, which the step's target fill recorded (its event's
            // target_line). An S fill line is classified as the GetS lookup
            // classified the target, with the fill line in its place.
            auto& changes = line_changes_.at(e.agent);
            changes[e.line] = changes.at(e.target_line) == LineChange::FilledM ? LineChange::FilledM : shared_fill(e);
            unused_fill_lines_.at(e.agent).insert(e.line);
            break;
        }
        case EventKind::HiddenVictim: {
            const auto copies = std::bitset<32>(e.holders).count();
            ++hidden.hidden_victims;
            hidden.hidden_victim_copies += copies;
            hidden_copies_live_ += copies;
            break;
        }
        case EventKind::HiddenOverflow: ++hidden.hidden_overflow_victims; break;
        case EventKind::HiddenRelease:
            ++hidden.hidden_releases;
            --hidden_copies_live_;
            break;
        case EventKind::HiddenSearch: {
            const auto holders = std::bitset<32>(e.holders).count();
            ++hidden.hidden_searches;
            hidden.hidden_search_holders += holders;
            hidden.hidden_requester_copies += e.held;
            if (holders == 0 && !e.held) ++hidden.hidden_empty_searches;
            hidden_copies_live_ -= holders + e.held;
            // The GetS lookup found no entry to classify its fill by. Under
            // exclusive an S fill means some agent answered held; with none, a
            // GrantM made it M.
            if (read_grant_ == ReadGrant::Exclusive && result.op == Op::Read && holders != 0)
                line_changes_.at(e.agent)[e.line] = LineChange::FilledSharerPresent;
            break;
        }
        case EventKind::HiddenLineAllocation: ++hidden.hidden_line_allocations; break;
        default: break;
        }
    }
    hidden.peak_hidden_copies = std::max(hidden.peak_hidden_copies, hidden_copies_live_);
}

} // namespace dgc
