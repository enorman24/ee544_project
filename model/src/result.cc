#include "dgc/result.hpp"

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
                    : config.mode == Mode::Dual ? "dual" : "software";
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
                     {"completed_records", std::to_string(result.completed_records)},
                     {"configuration", configuration},
                     {"counters", object(counters, "  ")}};
    if (result.cxl_traffic)
        fields.emplace_back("cxl_traffic", cxl_traffic(*result.cxl_traffic));
    if (rtl)
        fields.emplace_back("rtl", object({
            {"fairness_bound_cycles", std::to_string(rtl->fairness_bound_cycles)},
            {"watchdog_cycles", std::to_string(rtl->watchdog_cycles)},
            {"simulation_seed", std::to_string(rtl->simulation_seed)}}, "  "));
    out << object(fields, "") << '\n';
}

} // namespace dgc
