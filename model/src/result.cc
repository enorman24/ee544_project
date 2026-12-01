#include "dgc/result.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace dgc {
namespace {

// Values are preformatted JSON: integers, nested objects, or fixed words, so no
// string escaping is needed.
using Members = std::vector<std::pair<const char*, std::string>>;

std::string word(const std::string& text) { return '"' + text + '"'; }

std::string object(const Members& members, const std::string& indent) {
    std::string text = "{\n";
    for (std::size_t i = 0; i < members.size(); ++i) {
        text += indent + "  \"" + members[i].first + "\": " + members[i].second;
        text += i + 1 == members.size() ? "\n" : ",\n";
    }
    return text + indent + "}";
}

// The four causes of Counters, then software from V4Counters.
std::string causes(const CauseCounts& c, std::uint64_t software) {
    return object({{"coherence", std::to_string(c.coherence)},
                   {"cache_replacement", std::to_string(c.cache_replacement)},
                   {"directory_replacement", std::to_string(c.directory_replacement)},
                   {"split_replacement", std::to_string(c.split_replacement)},
                   {"software", std::to_string(software)}}, "    ");
}

std::string traffic(const TrafficCounts& t, const std::string& indent) {
    return object({{"messages", std::to_string(t.messages)},
                   {"control_bytes", std::to_string(t.control_bytes)},
                   {"payload_bytes", std::to_string(t.payload_bytes)},
                   {"logical_bytes", std::to_string(t.logical_bytes)}}, indent);
}

void add_v4_counters(Members& counters, const V4Counters& c) {
    counters.insert(counters.end(), {{"forwarded_lines", std::to_string(c.forwarded_lines)},
                                     {"permission_only_grants", std::to_string(c.permission_only_grants)},
                                     {"silent_evictions", std::to_string(c.silent_evictions)},
                                     {"empty_probe_targets", std::to_string(c.empty_probe_targets)}});
    Members opcodes;
    for (std::size_t op = 0; op < opcode_count; ++op) {
        Members causes;
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause)
            causes.emplace_back(traffic_cause_names[cause], traffic(c.traffic_by_opcode[op][cause], "        "));
        opcodes.emplace_back(opcode_names[op], object(causes, "      "));
    }
    counters.emplace_back("traffic_by_opcode", object(opcodes, "    "));
    Members links;
    for (std::size_t link = 0; link < link_count; ++link)
        links.emplace_back(link_names[link], traffic(c.traffic_by_link[link], "      "));
    counters.emplace_back("traffic_by_link", object(links, "    "));
}

std::string searches(const TableSearches& s) {
    return object({{"demand", std::to_string(s.demand)},
                   {"release", std::to_string(s.release)},
                   {"internal", std::to_string(s.internal)}}, "    ");
}

std::string model_only(const ModelOnlyCounters& c) {
    const auto& data = c.data_miss_causes;
    const auto& permission = c.permission_miss_causes;
    const auto& b = c.bypass;
    const auto& v = c.dual_variant;
    const auto& h = c.hidden_filter;
    return object({{"data_miss_causes", object({
                       {"cold", std::to_string(data.cold)},
                       {"cache_replacement", std::to_string(data.cache_replacement)},
                       {"coherence", std::to_string(data.coherence)},
                       {"false_invalidation", std::to_string(data.false_invalidation)},
                       {"directory_replacement", std::to_string(data.directory_replacement)},
                       {"split_replacement", std::to_string(data.split_replacement)},
                       {"software", std::to_string(data.software)}}, "    ")},
                   {"permission_miss_causes", object({
                       {"shared_grant", std::to_string(permission.shared_grant)},
                       {"coherence", std::to_string(permission.coherence)},
                       {"collateral_downgrade", std::to_string(permission.collateral_downgrade)},
                       {"sharer_present", std::to_string(permission.sharer_present)},
                       {"region_sharer", std::to_string(permission.region_sharer)}}, "    ")},
                   {"bypass_eligible_lookups", std::to_string(c.bypass_eligible_lookups)},
                   {"owner_region_lookups", std::to_string(c.owner_region_lookups)},
                   {"bypass", object({
                       {"bypassed_misses", std::to_string(b.bypassed_misses)},
                       {"bypass_grants", std::to_string(b.bypass_grants)},
                       {"bypass_grants_refused", std::to_string(b.bypass_grants_refused)},
                       {"bypass_revocations", object({
                           {"split", std::to_string(b.bypass_revocations.split)},
                           {"region_replacement", std::to_string(b.bypass_revocations.region_replacement)}},
                           "      ")},
                       {"bypass_stale_probes", std::to_string(b.bypass_stale_probes)},
                       {"bypass_sweep_probes", std::to_string(b.bypass_sweep_probes)},
                       {"bypass_unseen_releases", std::to_string(b.bypass_unseen_releases)},
                       {"bypass_table_evictions", std::to_string(b.bypass_table_evictions)},
                       {"bypass_filter_skips", std::to_string(b.bypass_filter_skips)},
                       {"bypass_grants_filtered", std::to_string(b.bypass_grants_filtered)},
                       {"bypass_filter_clears", std::to_string(b.bypass_filter_clears)}}, "    ")},
                   {"dual_variant", object({
                       {"line_entry_merges", std::to_string(v.line_entry_merges)},
                       {"unmerged_single_sharer_victims", std::to_string(v.unmerged_single_sharer_victims)},
                       {"merged_line_upgrades", std::to_string(v.merged_line_upgrades)},
                       {"pool_peak_entries_live", std::to_string(v.pool_peak_entries_live)},
                       {"region_entries_evicted_by_splits", std::to_string(v.region_entries_evicted_by_splits)},
                       {"line_entries_evicted_by_region_allocations",
                        std::to_string(v.line_entries_evicted_by_region_allocations)}}, "    ")},
                   {"directory_line_probes", searches(c.directory_line_probes)},
                   {"directory_region_probes", searches(c.directory_region_probes)},
                   {"unused_prefetched_lines", std::to_string(c.unused_prefetched_lines)},
                   {"hidden_filter", object({
                       {"hidden_victims", std::to_string(h.hidden_victims)},
                       {"hidden_victim_copies", std::to_string(h.hidden_victim_copies)},
                       {"hidden_overflow_victims", std::to_string(h.hidden_overflow_victims)},
                       {"hidden_releases", std::to_string(h.hidden_releases)},
                       {"hidden_searches", std::to_string(h.hidden_searches)},
                       {"hidden_search_holders", std::to_string(h.hidden_search_holders)},
                       {"hidden_requester_copies", std::to_string(h.hidden_requester_copies)},
                       {"hidden_empty_searches", std::to_string(h.hidden_empty_searches)},
                       {"hidden_line_allocations", std::to_string(h.hidden_line_allocations)},
                       {"peak_hidden_copies", std::to_string(h.peak_hidden_copies)}}, "    ")},
                   {"oracle_line_private_misses", std::to_string(c.oracle_line_private_misses)},
                   {"oracle_region_private_misses", std::to_string(c.oracle_region_private_misses)}},
                  "  ");
}

struct CycleStats {
    std::uint64_t count{};
    std::uint64_t sum{};
    std::uint64_t max{};

    void add(std::uint64_t cycles) {
        ++count;
        sum += cycles;
        max = std::max(max, cycles);
    }

    std::string json() const {
        return "{\"count\": " + std::to_string(count) + ", \"sum\": " + std::to_string(sum) +
               ", \"max\": " + std::to_string(max) + "}";
    }
};

// The measured-cycle members of the rtl object (docs/metrics.md, RTL results).
// Types with no records, and gaps with one record, get no member rather than zeros.
void add_cycle_members(Members& members, const std::vector<RecordCycles>& records) {
    const char* op_names[] = {"read", "write", "handoff"}; // dgc::Op order
    std::array<CycleStats, 3> latency{};
    CycleStats gaps;
    for (std::size_t i = 0; i < records.size(); ++i) {
        latency[static_cast<std::size_t>(records[i].op)].add(records[i].completion - records[i].issue);
        if (i > 0) gaps.add(records[i].issue - records[i - 1].completion);
    }
    Members types;
    for (std::size_t op = 0; op < latency.size(); ++op)
        if (latency[op].count != 0) types.emplace_back(op_names[op], latency[op].json());
    members.emplace_back("latency_cycles", object(types, "    "));
    members.emplace_back("trace_cycles", std::to_string(records.back().completion - records.front().issue));
    if (gaps.count != 0) members.emplace_back("driver_gap_cycles", gaps.json());
}

std::string cxl_traffic(const CxlTraffic& traffic) {
    Members opcodes;
    for (const auto opcode : {Opcode::GetS, Opcode::GetM, Opcode::PutS, Opcode::PutM,
                              Opcode::GrantS, Opcode::GrantM, Opcode::ReleaseAck,
                              Opcode::ProbeS, Opcode::ProbeI, Opcode::ProbeData,
                              Opcode::ProbeDone}) {
        const auto op = static_cast<std::size_t>(opcode);
        Members causes;
        for (std::size_t cause = 0; cause < traffic_cause_count; ++cause)
            causes.emplace_back(traffic_cause_names[cause],
                                std::to_string(traffic.events_by_opcode[op][cause]));
        opcodes.emplace_back(opcode_names[op], object(causes, "      "));
    }
    return object({
        {"events_by_opcode", object(opcodes, "    ")},
        {"host_to_device_payload_bytes", std::to_string(traffic.host_to_device_payload_bytes)},
        {"device_to_host_payload_bytes", std::to_string(traffic.device_to_host_payload_bytes)}}, "  ");
}

} // namespace

void write_result_json(std::ostream& out, const Config& config, const ReplayResult& result,
                       const RtlRun* rtl) {
    const auto mode = config.mode == Mode::Line ? "line" : config.mode == Mode::Region ? "region"
                    : config.mode == Mode::Dual ? "dual" : config.mode == Mode::Software ? "software" : "broadcast";
    const auto& c = result.counters;
    const auto configuration = object({
        {"mode", word(mode)},
        {"memory_bytes", std::to_string(config.memory_bytes)},
        {"line_bytes", std::to_string(config.line_bytes)},
        {"region_lines", std::to_string(config.region_lines)},
        {"agent_count", std::to_string(config.agent_count)},
        {"cpu_agents", std::to_string(config.cpu_agents)},
        {"cpu_cache_lines", std::to_string(config.cpu_cache_lines)},
        {"accel_cache_lines", std::to_string(config.accel_cache_lines)},
        {"cache_ways", std::to_string(config.cache_ways)},
        {"directory_line_entries", std::to_string(config.directory_line_entries)},
        {"directory_line_ways", std::to_string(config.directory_line_ways)},
        {"directory_region_entries", std::to_string(config.directory_region_entries)},
        {"directory_region_ways", std::to_string(config.directory_region_ways)},
        {"replacement", word(config.replacement == Replacement::TreePlru ? "tree_plru" : "round_robin")},
        {"read_grant", word(config.read_grant == ReadGrant::Exclusive ? "exclusive" : "shared")},
        {"dirty_transfer", word(config.dirty_transfer == DirtyTransfer::Forward ? "forward" : "memory")},
        {"upgrade_grant", word(config.upgrade_grant == UpgradeGrant::Permission ? "permission" : "data")},
        {"clean_eviction", word(config.clean_eviction == CleanEviction::Silent ? "silent" : "notify")},
        {"owner_bypass_entries", std::to_string(config.owner_bypass_entries)},
        {"owner_bypass_ways", std::to_string(config.owner_bypass_ways)},
        {"region_entry", word(config.region_entry == RegionEntryFormat::Sectored ? "sectored" : "coarse")},
        {"dual_merge", word(config.dual_merge == DualMerge::Lazy ? "lazy" : "none")},
        {"dual_pool_entries", std::to_string(config.dual_pool_entries)},
        {"dual_pool_ways", std::to_string(config.dual_pool_ways)},
        {"dual_pool_index", word(config.dual_pool_index == PoolIndex::Hash ? "hash" : "modulo")},
        {"region_victim_probe",
         word(config.region_victim_probe == RegionVictimProbe::Region ? "region" : "per_line")},
        {"region_fill", word(config.region_fill == RegionFill::Region ? "region" : "none")},
        {"bypass_resync", word(config.bypass_resync == BypassResync::HeldMask ? "held_mask" : "none")},
        {"bypass_filter_bits", std::to_string(config.bypass_filter_bits)},
        {"split_filter_bits", std::to_string(config.split_filter_bits)},
        {"split_filter_period", std::to_string(config.split_filter_period)},
        {"filter_hashes", std::to_string(config.filter_hashes)},
        {"hidden_filter_buckets", std::to_string(config.hidden_filter_buckets)},
        {"hidden_filter_counter_bits", std::to_string(config.hidden_filter_counter_bits)},
        {"seed", std::to_string(config.seed)}}, "  ");
#define DGC_SCALAR_JSON(name) {#name, std::to_string(c.name)},
#define DGC_CAUSED_JSON(name) {#name, causes(c.name, result.v4_counters.name##_software)},
    Members counters{DGC_COUNTER_FIELDS(DGC_SCALAR_JSON, DGC_CAUSED_JSON)};
#undef DGC_SCALAR_JSON
#undef DGC_CAUSED_JSON
    add_v4_counters(counters, result.v4_counters);
    Members fields{{"schema_version", "1"},
                     {"status", word("success")},
                     {"backend", word(rtl ? "rtl" : "model")},
                     {"mode", word(mode)},
                     {"measurement_scope", word("diagnostics_v4")},
                     {"completed_records", std::to_string(result.completed_records)}};
    // The warm-up, like the model-only counters, exists only in model runs.
    const bool model_run = result.model_only_counters && !rtl;
    if (model_run) {
        const auto& w = result.warmup;
        fields.emplace_back("warmup", object({{"records", std::to_string(w.records)},
                                              {"read_ops", std::to_string(w.read_ops)},
                                              {"write_ops", std::to_string(w.write_ops)},
                                              {"handoff_ops", std::to_string(w.handoff_ops)}}, "  "));
    }
    fields.emplace_back("configuration", configuration);
    fields.emplace_back("counters", object(counters, "  "));
    if (model_run)
        fields.emplace_back("model_only_counters", model_only(*result.model_only_counters));
    if (result.cxl_traffic)
        fields.emplace_back("cxl_traffic", cxl_traffic(*result.cxl_traffic));
    if (rtl) {
        Members members{{"fairness_bound_cycles", std::to_string(rtl->fairness_bound_cycles)},
                        {"watchdog_cycles", std::to_string(rtl->watchdog_cycles)},
                        {"simulation_seed", std::to_string(rtl->simulation_seed)}};
        if (!rtl->record_cycles.empty()) add_cycle_members(members, rtl->record_cycles);
        fields.emplace_back("rtl", object(members, "  "));
    }
    out << object(fields, "") << '\n';
}

} // namespace dgc
