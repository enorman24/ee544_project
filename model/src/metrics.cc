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
    case Opcode::ProbeData: case Opcode::ProbeDone: case Opcode::Commit: case Opcode::ReadNC: case Opcode::WriteNC:
        return Link::CacheToDirectory;
    case Opcode::GrantS: case Opcode::GrantM: case Opcode::ReleaseAck: case Opcode::ProbeS:
    case Opcode::ProbeI: case Opcode::CommitAck: case Opcode::DataNC: case Opcode::AckNC:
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

PolicyCounters& by_policy(ByDeclaredPolicy& counts, LinePolicy policy) {
    switch (policy) {
    case LinePolicy::Hardware: return counts.hardware;
    case LinePolicy::Software: return counts.software;
    case LinePolicy::Uncached: return counts.uncached;
    }
    throw ModelError("metrics: invalid line policy");
}

std::uint64_t ceil_log2(std::uint64_t n) {
    std::uint64_t bits = 0;
    while ((std::uint64_t{1} << bits) < n) ++bits;
    return bits;
}

// A message's accelerator endpoints, the times it crosses the accelerator link
// (docs/metrics.md, Accelerator link counters). A memory event names the
// requester, which is the agent it serves when it belongs to no directory
// transaction (direct_memory); inside one it has no endpoint.
std::uint64_t accelerator_endpoints(const Event& e, Link link, std::uint32_t cpu_agents, bool direct_memory) {
    const auto accelerator = [&](std::uint32_t agent) -> std::uint64_t { return agent >= cpu_agents ? 1 : 0; };
    switch (link) {
    case Link::CacheToDirectory: case Link::DirectoryToCache: return accelerator(e.agent);
    case Link::CacheToCache: return accelerator(e.agent) + accelerator(e.transaction->requester);
    case Link::DirectoryToMemory: case Link::MemoryToDirectory: return direct_memory ? accelerator(e.agent) : 0;
    }
    throw ModelError("metrics: invalid link");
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
    case EventKind::ReadNC: return Opcode::ReadNC;
    case EventKind::WriteNC: return Opcode::WriteNC;
    case EventKind::DataNC: return Opcode::DataNC;
    case EventKind::AckNC: return Opcode::AckNC;
    default: return std::nullopt;
    }
}

std::uint64_t payload_bytes(Opcode opcode, const Event& e, std::uint64_t line_bytes) {
    switch (opcode) {
    case Opcode::PutM: case Opcode::GrantS: case Opcode::ProbeData: case Opcode::FwdData:
    case Opcode::MemWrite: case Opcode::MemData: case Opcode::DataNC:
        return line_bytes;
    // A GrantM without data answers an Upgrade.
    case Opcode::GrantM: return e.data_source != DataSource::None ? line_bytes : 0;
    case Opcode::WriteNC: return e.write_size;
    default: return 0;
    }
}

void CxlTraffic::observe(const StepResult& result, const Config& config) {
    const bool device_home = home == CxlHome::Device;
    for (const auto& event : result.events) {
        // The participant on the directory's side is local; the other one's events cross.
        if ((event.agent < config.cpu_agents) != device_home) continue;
        const auto opcode = message_opcode(event.kind);
        if (!opcode || *opcode == Opcode::Commit || *opcode == Opcode::CommitAck) continue;
        const auto link = link_of(*opcode);
        if (link != Link::CacheToDirectory && link != Link::DirectoryToCache) continue;

        ++events_by_opcode[static_cast<std::size_t>(*opcode)][static_cast<std::size_t>(event.cause)];
        // Data the directory sends goes toward the device only when the directory is on the host.
        const bool to_device = (link == Link::DirectoryToCache) != device_home;
        auto& bytes = to_device ? host_to_device_payload_bytes : device_to_host_payload_bytes;
        bytes += payload_bytes(*opcode, event, config.line_bytes);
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
    const auto& victims = c.region_victim_cached_lines;
    std::vector<std::pair<std::string, std::uint64_t>> values{{"data_miss_causes.cold", data.cold},
            {"data_miss_causes.cache_replacement", data.cache_replacement},
            {"data_miss_causes.coherence", data.coherence},
            {"data_miss_causes.false_invalidation", data.false_invalidation},
            {"data_miss_causes.directory_replacement", data.directory_replacement},
            {"data_miss_causes.split_replacement", data.split_replacement},
            {"data_miss_causes.software", data.software},
            {"data_miss_causes.self_invalidation", data.self_invalidation},
            {"data_miss_causes.mode_switch", data.mode_switch},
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
            {"uncached_reads", c.uncached_reads},
            {"uncached_writes", c.uncached_writes},
            {"self_invalidated_lines", c.self_invalidated_lines},
            {"oracle_line_private_misses", c.oracle_line_private_misses},
            {"oracle_region_private_misses", c.oracle_region_private_misses},
            {"line_entries_live_sum", c.line_entries_live_sum},
            {"region_entries_live_sum", c.region_entries_live_sum},
            {"cached_lines_live_sum", c.cached_lines_live_sum},
            {"cached_regions_live_sum", c.cached_regions_live_sum},
            {"line_entry_allocations", c.line_entry_allocations},
            {"region_entry_allocations", c.region_entry_allocations},
            {"directory_victims_empty.line", c.directory_victims_empty.line},
            {"directory_victims_empty.region", c.directory_victims_empty.region},
            {"region_victim_cached_lines.zero", victims.zero},
            {"region_victim_cached_lines.one", victims.one},
            {"region_victim_cached_lines.two", victims.two},
            {"region_victim_cached_lines.three_or_more", victims.three_or_more}};
    const auto add_role = [&](const char* name, const RoleCounters& role) {
        const auto path = std::string("demand_by_role.") + name + ".";
        const auto& d = role.data_miss_causes;
        const auto& p = role.permission_miss_causes;
        const std::vector<std::pair<const char*, std::uint64_t>> keys{
            {"read_ops", role.read_ops}, {"write_ops", role.write_ops},
            {"cache_data_misses", role.cache_data_misses}, {"cache_permission_misses", role.cache_permission_misses},
            {"directory_demand_lookups", role.directory_demand_lookups},
            {"data_miss_causes.cold", d.cold}, {"data_miss_causes.cache_replacement", d.cache_replacement},
            {"data_miss_causes.coherence", d.coherence}, {"data_miss_causes.false_invalidation", d.false_invalidation},
            {"data_miss_causes.directory_replacement", d.directory_replacement},
            {"data_miss_causes.split_replacement", d.split_replacement}, {"data_miss_causes.software", d.software},
            {"data_miss_causes.self_invalidation", d.self_invalidation},
            {"data_miss_causes.mode_switch", d.mode_switch},
            {"permission_miss_causes.shared_grant", p.shared_grant}, {"permission_miss_causes.coherence", p.coherence},
            {"permission_miss_causes.collateral_downgrade", p.collateral_downgrade},
            {"permission_miss_causes.sharer_present", p.sharer_present},
            {"permission_miss_causes.region_sharer", p.region_sharer}};
        for (const auto& [key, value] : keys) values.emplace_back(path + key, value);
    };
    add_role("cpu", c.demand_by_role.cpu);
    add_role("accelerator", c.demand_by_role.accelerator);
    const auto add_link_role = [&](const char* name, const std::array<LinkCrossings, link_count>& links) {
        for (std::size_t link = 0; link < link_count; ++link) {
            const auto path = std::string("accelerator_link.") + name + "." + link_names[link] + ".";
            values.emplace_back(path + "messages", links[link].messages);
            values.emplace_back(path + "payload_bytes", links[link].payload_bytes);
            values.emplace_back(path + "logical_bytes", links[link].logical_bytes);
        }
    };
    add_link_role("cpu", c.accelerator_link.cpu);
    add_link_role("accelerator", c.accelerator_link.accelerator);
    values.emplace_back("accelerator_back_invalidations.cpu", c.accelerator_back_invalidations.cpu);
    values.emplace_back("accelerator_back_invalidations.accelerator", c.accelerator_back_invalidations.accelerator);
    values.emplace_back("region_entry_allocations_by_role.cpu", c.region_entry_allocations_by_role.cpu);
    values.emplace_back("region_entry_allocations_by_role.accelerator",
                        c.region_entry_allocations_by_role.accelerator);
    const auto add_splits = [&](const char* name, const SplitsByRole& splits) {
        const auto path = std::string(name) + ".";
        values.emplace_back(path + "cpu.cpu_owner", splits.cpu.cpu_owner);
        values.emplace_back(path + "cpu.accelerator_owner", splits.cpu.accelerator_owner);
        values.emplace_back(path + "accelerator.cpu_owner", splits.accelerator.cpu_owner);
        values.emplace_back(path + "accelerator.accelerator_owner", splits.accelerator.accelerator_owner);
    };
    add_splits("splits_by_role", c.splits_by_role);
    add_splits("split_owner_transfers_by_role", c.split_owner_transfers_by_role);
    values.emplace_back("region_victims_changed", c.region_victims_changed);
    const auto add_policy = [&](const char* name, const PolicyCounters& p) {
        const auto path = std::string("by_declared_policy.") + name + ".";
        const std::vector<std::pair<const char*, std::uint64_t>> keys{
            {"read_ops", p.read_ops}, {"write_ops", p.write_ops}, {"cache_data_misses", p.cache_data_misses},
            {"cache_permission_misses", p.cache_permission_misses},
            {"directory_demand_lookups", p.directory_demand_lookups}, {"messages", p.messages},
            {"logical_bytes", p.logical_bytes}, {"cached_lines_live_sum", p.cached_lines_live_sum}};
        for (const auto& [key, value] : keys) values.emplace_back(path + key, value);
    };
    add_policy("hardware", c.by_declared_policy.hardware);
    add_policy("software", c.by_declared_policy.software);
    add_policy("uncached", c.by_declared_policy.uncached);
    values.emplace_back("by_declared_policy.software_handoff_ops", c.by_declared_policy.software_handoff_ops);
    values.emplace_back("pool_walk.free_slot", c.pool_walk.free_slot);
    values.emplace_back("pool_walk.free_slot_after_move", c.pool_walk.free_slot_after_move);
    values.emplace_back("pool_walk.victim", c.pool_walk.victim);
    values.emplace_back("pool_walk.victim_after_move", c.pool_walk.victim_after_move);
    values.emplace_back("pool_walk.expansions", c.pool_walk.expansions);
    const auto& m = c.mode_switch;
    values.emplace_back("mode_switch.switches", m.switches);
    values.emplace_back("mode_switch.recalled_entries.line", m.recalled_entries.line);
    values.emplace_back("mode_switch.recalled_entries.region", m.recalled_entries.region);
    values.emplace_back("mode_switch.invalidated_lines", m.invalidated_lines);
    values.emplace_back("mode_switch.dirty_writeback_lines", m.dirty_writeback_lines);
    values.emplace_back("mode_switch.empty_probe_targets", m.empty_probe_targets);
    for (std::size_t link = 0; link < link_count; ++link) {
        const auto path = std::string("mode_switch.traffic_by_link.") + link_names[link] + ".";
        values.emplace_back(path + "messages", m.traffic_by_link[link].messages);
        values.emplace_back(path + "payload_bytes", m.traffic_by_link[link].payload_bytes);
        values.emplace_back(path + "logical_bytes", m.traffic_by_link[link].logical_bytes);
    }
    return values;
}

// The reference header: 5-bit opcode, 32-bit ID, source and destination of
// ceil(log2(A + 2)) bits each (A agents, the directory and memory), 32-bit
// address and 1-bit scope, rounded up to whole bytes. A masked ProbeI (a sweep or
// a region victim probe), a ProbeDone with the resync's held mask, and a dual
// region fill's GrantM and Commit add their R mask bits before rounding, and a
// WriteNC its 2-bit size code.
Metrics::Metrics(const Config& config, const std::vector<PolicyDeclaration>& policies)
    : config_(config),
      mode_(config.mode),
      sectored_(sectored_region(config)),
      pool_(dual_pool(config)),
      resync_(bypass_resync(config)),
      bypass_(owner_bypass(config)),
      read_grant_(config.read_grant),
      header_bytes_((5 + 32 + 2 * ceil_log2(config.agent_count + std::uint64_t{2}) + 32 + 1 + 7) / 8),
      sweep_header_bytes_((5 + 32 + 2 * ceil_log2(config.agent_count + std::uint64_t{2}) + 32 + 1 +
                           config.region_lines + 7) / 8),
      write_nc_header_bytes_((5 + 32 + 2 * ceil_log2(config.agent_count + std::uint64_t{2}) + 32 + 1 + 2 + 7) / 8),
      line_bytes_(config.line_bytes),
      region_lines_(config.region_lines),
      cpu_agents_(config.cpu_agents),
      policies_(policies),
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
    line_holders_.clear();
    region_cached_lines_.clear();
    policy_lines_live_ = {};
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
std::uint64_t Metrics::cached_lines_live() const { return line_holders_.size(); }
std::uint64_t Metrics::cached_regions_live() const { return region_cached_lines_.size(); }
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

void Metrics::set_change(std::uint32_t agent, std::uint64_t line, LineChange change) {
    const bool held_before = holds(agent, line);
    line_changes_.at(agent)[line] = change;
    const bool held_after = holds(agent, line);
    if (held_before == held_after) return;
    const auto region = line - line % (region_lines_ * line_bytes_);
    auto& policy_lines = policy_lines_live_[static_cast<std::size_t>(declared_policy(policies_, line))];
    if (held_after) {
        if (line_holders_[line]++ == 0) {
            ++region_cached_lines_[region];
            ++policy_lines;
        }
        return;
    }
    if (--line_holders_.at(line) != 0) return;
    line_holders_.erase(line);
    --policy_lines;
    if (--region_cached_lines_.at(region) == 0) region_cached_lines_.erase(region);
}

// A miss takes its cause from the line's latest change in the requester's
// cache, then records the fill as the agent's own S grant until the step's
// demand event classifies it (see observe). A data miss follows a removal (or
// none: cold); a permission miss follows an S fill or a downgrade, as the line
// is still held.
void Metrics::count_miss(const Event& e, RoleCounters& role) {
    const auto& changes = line_changes_.at(e.agent);
    const auto found = changes.find(e.line);
    if (holds(e.agent, e.line) != (e.kind == EventKind::PermissionMiss))
        throw ModelError("metrics: miss does not match the line's latest change");
    // Each cause counts in the totals and in the requester's role. The key is
    // the cause's result-JSON name, which the event log reports.
    const auto data = [&](std::uint64_t DataMissCauses::*cause, const char* key) {
        ++(model_only_.data_miss_causes.*cause);
        ++(role.data_miss_causes.*cause);
        miss_cause_ = key;
    };
    const auto permission = [&](std::uint64_t PermissionMissCauses::*cause, const char* key) {
        ++(model_only_.permission_miss_causes.*cause);
        ++(role.permission_miss_causes.*cause);
        miss_cause_ = key;
    };
    if (found == changes.end()) {
        data(&DataMissCauses::cold, "cold");
    } else {
        switch (found->second) {
        case LineChange::FilledM: throw ModelError("metrics: permission miss on a line filled in M");
        case LineChange::FilledSharedGrant: permission(&PermissionMissCauses::shared_grant, "shared_grant"); break;
        case LineChange::FilledSharerPresent:
            permission(&PermissionMissCauses::sharer_present, "sharer_present");
            break;
        case LineChange::FilledRegionSharer: permission(&PermissionMissCauses::region_sharer, "region_sharer"); break;
        case LineChange::Downgraded: permission(&PermissionMissCauses::coherence, "coherence"); break;
        case LineChange::CollateralDowngraded:
            permission(&PermissionMissCauses::collateral_downgrade, "collateral_downgrade");
            break;
        case LineChange::CacheReplacement: data(&DataMissCauses::cache_replacement, "cache_replacement"); break;
        case LineChange::Coherence: data(&DataMissCauses::coherence, "coherence"); break;
        case LineChange::FalseInvalidation: data(&DataMissCauses::false_invalidation, "false_invalidation"); break;
        case LineChange::DirectoryReplacement:
            data(&DataMissCauses::directory_replacement, "directory_replacement");
            break;
        case LineChange::SplitReplacement: data(&DataMissCauses::split_replacement, "split_replacement"); break;
        case LineChange::Software: data(&DataMissCauses::software, "software"); break;
        case LineChange::SelfInvalidation: data(&DataMissCauses::self_invalidation, "self_invalidation"); break;
        case LineChange::ModeSwitch: data(&DataMissCauses::mode_switch, "mode_switch"); break;
        }
    }
    set_change(e.agent, e.line, LineChange::FilledSharedGrant);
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
// merge or a ReadNC's ProbeS left its S copy under a presence bit.
bool Metrics::owner_region(const Event& e) const {
    return mode_ == Mode::Dual && !e.found_entry && e.found_region_owner == e.agent;
}

void Metrics::observe(const StepResult& result) {
    auto& c = counters_;
    auto& bypass = model_only_.bypass;
    auto& variant = model_only_.dual_variant;
    auto& hidden = model_only_.hidden_filter;
    auto& switched = model_only_.mode_switch;
    mode_ = window_mode(config_, result.seq);
    // A hardware step's first event after any recall is its cache outcome.
    const auto outcome = std::find_if(result.events.begin(), result.events.end(),
                                      [](const Event& e) { return !e.recall; });
    const bool permission_miss = outcome != result.events.end() && outcome->kind == EventKind::PermissionMiss;
    switched.switches += result.mode_switch;
    miss_cause_ = nullptr;
    // Every count of a record's own access belongs to the record agent's role.
    const bool cpu_record = result.agent < cpu_agents_;
    auto& role = cpu_record ? model_only_.demand_by_role.cpu : model_only_.demand_by_role.accelerator;
    auto& role_link = cpu_record ? model_only_.accelerator_link.cpu : model_only_.accelerator_link.accelerator;
    auto& role_back_invalidations = cpu_record ? model_only_.accelerator_back_invalidations.cpu
                                               : model_only_.accelerator_back_invalidations.accelerator;
    auto& role_splits = cpu_record ? model_only_.splits_by_role.cpu : model_only_.splits_by_role.accelerator;
    auto& role_transfers = cpu_record ? model_only_.split_owner_transfers_by_role.cpu
                                      : model_only_.split_owner_transfers_by_role.accelerator;
    // The owner of the region entry the step's demand found; a split splits it.
    std::optional<std::uint32_t> found_region_owner;
    // Memory messages outside any directory transaction: software mode's and the
    // region fill's (by cause), and a bypassed miss's, whose BypassFill follows them.
    std::vector<TransactionKey> bypass_fills;
    for (const auto& e : result.events)
        if (e.kind == EventKind::BypassFill) bypass_fills.push_back(*e.transaction);
    const auto direct_memory = [&](const Event& e) {
        if (e.cause == Cause::Software || e.cause == Cause::Prefetch) return true;
        if (e.recall) return false; // The directory's own, as a replacement's are.
        return std::any_of(bypass_fills.begin(), bypass_fills.end(), [&](const TransactionKey& key) {
            return key.requester == e.transaction->requester && key.id == e.transaction->id;
        });
    };
    // A READ or WRITE's counts, its victim's release and any replacement it
    // causes included, go to its target line's declared policy. A HANDOFF has
    // no target line, so its messages go by the line each carries.
    auto& declared = model_only_.by_declared_policy;
    auto& target = by_policy(declared, declared_policy(policies_, result.address));
    switch (result.op) {
    case Op::Read: ++c.read_ops; ++role.read_ops; ++target.read_ops; break;
    case Op::Write: ++c.write_ops; ++role.write_ops; ++target.write_ops; break;
    case Op::Handoff:
        ++c.handoff_ops;
        if (std::any_of(policies_.begin(), policies_.end(), [&](const PolicyDeclaration& p) {
                return p.policy == LinePolicy::Software && p.address < result.address + result.size &&
                       result.address < p.address + p.size;
            }))
            ++declared.software_handoff_ops;
        break;
    }
    add(model_only_.directory_line_probes, result.line_searches);
    add(model_only_.directory_region_probes, result.region_searches);
    model_only_.region_victims_changed += result.region_victim_changed;
    auto& walk = model_only_.pool_walk;
    walk.free_slot += result.pool_walk.free_slot;
    walk.free_slot_after_move += result.pool_walk.free_slot_after_move;
    walk.victim += result.pool_walk.victim;
    walk.victim_after_move += result.pool_walk.victim_after_move;
    walk.expansions += result.pool_walk.expansions;
    // MemData/MemAck and ProbeData/PutM are responses or carriers of an already
    // counted memory access or dirty line, so they count only as traffic.
    for (const auto& e : result.events) {
        if (const auto opcode = message_opcode(e.kind)) {
            const auto payload = payload_bytes(*opcode, e, line_bytes_);
            const auto control_bytes = e.sweep || e.held_mask || !e.region_mask.empty() ? sweep_header_bytes_
                                     : *opcode == Opcode::WriteNC ? write_nc_header_bytes_ : header_bytes_;
            add(v4_.traffic_by_opcode[static_cast<std::size_t>(*opcode)][static_cast<std::size_t>(e.cause)],
                control_bytes, payload);
            const auto link = link_of(*opcode);
            add(v4_.traffic_by_link[static_cast<std::size_t>(link)], control_bytes, payload);
            auto& owner = result.op == Op::Handoff ? by_policy(declared, declared_policy(policies_, e.line)) : target;
            ++owner.messages;
            owner.logical_bytes += control_bytes + payload;
            if (*opcode == Opcode::GrantM && payload == 0) ++v4_.permission_only_grants;
            const bool memory = link == Link::DirectoryToMemory || link == Link::MemoryToDirectory;
            const auto crossings = accelerator_endpoints(e, link, cpu_agents_, memory && direct_memory(e));
            auto& crossed = role_link[static_cast<std::size_t>(link)];
            crossed.messages += crossings;
            crossed.payload_bytes += crossings * payload;
            crossed.logical_bytes += crossings * (control_bytes + payload);
            if (*opcode == Opcode::ProbeI && e.agent >= cpu_agents_ &&
                (e.cause == Cause::DirectoryReplacement || e.cause == Cause::SplitReplacement))
                ++role_back_invalidations;
            if (e.recall) {
                auto& recalled = switched.traffic_by_link[static_cast<std::size_t>(link)];
                ++recalled.messages;
                recalled.payload_bytes += payload;
                recalled.logical_bytes += control_bytes + payload;
            }
        }
        // The recall's share of the counts below, which take it as directory_replacement.
        if (e.recall) {
            if (e.kind == EventKind::Invalidate) ++switched.invalidated_lines;
            if (e.kind == EventKind::DirtyWriteback) ++switched.dirty_writeback_lines;
            if (e.kind == EventKind::ProbeDone && e.empty_probe) ++switched.empty_probe_targets;
            if (e.kind == EventKind::DirectoryFree)
                ++(e.table == DirectoryTable::Line ? switched.recalled_entries.line : switched.recalled_entries.region);
        }
        // A READ or WRITE that finds a fill line valid is its first use.
        if (e.kind == EventKind::ReadHit || e.kind == EventKind::WriteHit || e.kind == EventKind::PermissionMiss)
            unused_fill_lines_.at(e.agent).erase(e.line);
        switch (e.kind) {
        case EventKind::ReadHit: ++c.cache_read_hits; break;
        case EventKind::WriteHit: ++c.cache_write_hits; break;
        case EventKind::DataMiss:
            ++c.cache_data_misses;
            ++role.cache_data_misses;
            ++target.cache_data_misses;
            count_oracle(e);
            count_miss(e, role);
            break;
        case EventKind::PermissionMiss:
            ++c.cache_permission_misses;
            ++role.cache_permission_misses;
            ++target.cache_permission_misses;
            count_oracle(e);
            count_miss(e, role);
            break;
        case EventKind::GetS: case EventKind::GetM: case EventKind::Upgrade:
            // Broadcast mode searches nothing; its requests count only by opcode.
            if (mode_ != Mode::Broadcast) {
                ++c.directory_demand_lookups;
                ++role.directory_demand_lookups;
                ++target.directory_demand_lookups;
            }
            if (bypass_eligible(e)) ++model_only_.bypass_eligible_lookups;
            if (owner_region(e)) ++model_only_.owner_region_lookups;
            // A lazy merge or a ReadNC's ProbeS leaves an S copy under its owner's presence bit;
            // with the bit clear it is a hidden copy, whose write searches.
            if (e.kind != EventKind::GetS && permission_miss && owner_region(e) && e.found_region_present)
                ++variant.merged_line_upgrades;
            found_region_owner = e.found_region_owner;
            // The requester's own demand makes its registration real.
            stale_owner_lines_.at(e.agent).erase(e.line);
            // A GetM or Upgrade always installs M. A GetS installs S unless a
            // GrantM follows; a forwarded GetS gets S in FwdData.
            set_change(e.agent, e.line, e.kind == EventKind::GetS ? shared_fill(e) : LineChange::FilledM);
            break;
        case EventKind::GrantM: set_change(e.agent, e.line, LineChange::FilledM); break;
        // An uncached request is a demand lookup that fills no cache, so it
        // records no line change (docs/metrics.md, Untracked accelerator counters).
        case EventKind::ReadNC:
            ++c.directory_demand_lookups;
            ++role.directory_demand_lookups;
            ++target.directory_demand_lookups;
            ++model_only_.uncached_reads;
            break;
        case EventKind::WriteNC:
            ++c.directory_demand_lookups;
            ++role.directory_demand_lookups;
            ++target.directory_demand_lookups;
            ++model_only_.uncached_writes;
            break;
        case EventKind::Uncached:
            // Software mode's direct accesses send no ReadNC or WriteNC.
            if (mode_ == Mode::Software)
                ++(result.op == Op::Read ? model_only_.uncached_reads : model_only_.uncached_writes);
            break;
        case EventKind::PutS: case EventKind::PutM:
            if (mode_ != Mode::Broadcast) ++c.directory_release_lookups;
            break;
        case EventKind::MemRead: ++c.memory_line_reads; break;
        case EventKind::MemWrite: ++c.memory_line_writes; break;
        case EventKind::Downgrade: {
            ++c.downgraded_lines;
            const bool collateral = e.cause == Cause::Coherence && e.line != e.target_line;
            if (collateral) ++c.collateral_downgraded_lines;
            set_change(e.agent, e.line, collateral ? LineChange::CollateralDowngraded : LineChange::Downgraded);
            break;
        }
        case EventKind::Invalidate: {
            if (e.cause == Cause::Software) ++v4_.invalidated_lines_software;
            else ++by_cause(c.invalidated_lines, e.cause);
            // Whatever removes it: a release, a silent drop, or any ProbeI.
            if (unused_fill_lines_.at(e.agent).erase(e.line)) ++model_only_.unused_prefetched_lines;
            const bool false_invalidation = e.cause == Cause::Coherence && e.line != e.target_line;
            if (false_invalidation) ++c.false_invalidated_lines;
            set_change(e.agent, e.line, e.recall ? LineChange::ModeSwitch
                : false_invalidation ? LineChange::FalseInvalidation
                : e.cause == Cause::Coherence ? LineChange::Coherence
                : e.cause == Cause::CacheReplacement ? LineChange::CacheReplacement
                : e.cause == Cause::DirectoryReplacement ? LineChange::DirectoryReplacement
                : e.cause == Cause::SplitReplacement ? LineChange::SplitReplacement
                : LineChange::Software);
            break;
        }
        // Not an invalidated_lines count: that counter's software cause is software mode's.
        case EventKind::SelfInvalidation:
            ++model_only_.self_invalidated_lines;
            set_change(e.agent, e.line, LineChange::SelfInvalidation);
            break;
        case EventKind::DirtyWriteback:
            if (e.cause == Cause::Software) ++v4_.dirty_writeback_lines_software;
            else ++by_cause(c.dirty_writeback_lines, e.cause);
            break;
        case EventKind::DirectoryAllocate: {
            const bool line = e.table == DirectoryTable::Line;
            auto& live = line ? line_entries_live_ : region_entries_live_;
            auto& peak = line ? c.peak_line_entries_live : c.peak_region_entries_live;
            if (++live > peak) peak = live;
            ++(line ? model_only_.line_entry_allocations : model_only_.region_entry_allocations);
            // A dual region entry's owner is the requester that allocated it.
            if (mode_ == Mode::Dual && !line) {
                auto& by_role = model_only_.region_entry_allocations_by_role;
                ++(e.agent < cpu_agents_ ? by_role.cpu : by_role.accelerator);
            }
            break;
        }
        case EventKind::DirectoryEvict: {
            const bool line = e.table == DirectoryTable::Line;
            ++(line ? c.line_directory_evictions : c.region_directory_evictions);
            if (e.cached_lines == 0)
                ++(line ? model_only_.directory_victims_empty.line : model_only_.directory_victims_empty.region);
            auto& victims = model_only_.region_victim_cached_lines;
            if (!line)
                ++(e.cached_lines == 0 ? victims.zero : e.cached_lines == 1 ? victims.one
                   : e.cached_lines == 2 ? victims.two : victims.three_or_more);
            // The victim takes the allocation's cause; only the pool lets a
            // dual allocation evict the other entry type.
            if (mode_ == Mode::Dual && !line && e.cause == Cause::SplitReplacement)
                ++variant.region_entries_evicted_by_splits;
            if (mode_ == Mode::Dual && line && e.region_allocation_victim)
                ++variant.line_entries_evicted_by_region_allocations;
        }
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
        case EventKind::Split:
            ++c.split_line_allocations;
            if (!found_region_owner) throw ModelError("metrics: a split found no region entry");
            ++(*found_region_owner < cpu_agents_ ? role_splits.cpu_owner : role_splits.accelerator_owner);
            break;
        case EventKind::PresenceTransfer: {
            ++c.split_owner_transfers;
            // Names the owner whose bit moved.
            ++(e.agent < cpu_agents_ ? role_transfers.cpu_owner : role_transfers.accelerator_owner);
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
            set_change(e.agent, e.line, e.found_entry && e.found_entry->state == DirectoryState::S
                ? shared_fill(e) : LineChange::FilledM);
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
            const bool target_m = line_changes_.at(e.agent).at(e.target_line) == LineChange::FilledM;
            set_change(e.agent, e.line, target_m ? LineChange::FilledM : shared_fill(e));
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
                set_change(e.agent, e.line, LineChange::FilledSharerPresent);
            break;
        }
        case EventKind::HiddenLineAllocation: ++hidden.hidden_line_allocations; break;
        default: break;
        }
    }
    hidden.peak_hidden_copies = std::max(hidden.peak_hidden_copies, hidden_copies_live_);
    model_only_.line_entries_live_sum += line_entries_live_;
    model_only_.region_entries_live_sum += region_entries_live_;
    model_only_.cached_lines_live_sum += cached_lines_live();
    model_only_.cached_regions_live_sum += cached_regions_live();
    declared.hardware.cached_lines_live_sum += policy_lines_live_[static_cast<std::size_t>(LinePolicy::Hardware)];
    declared.software.cached_lines_live_sum += policy_lines_live_[static_cast<std::size_t>(LinePolicy::Software)];
    declared.uncached.cached_lines_live_sum += policy_lines_live_[static_cast<std::size_t>(LinePolicy::Uncached)];
}

} // namespace dgc
