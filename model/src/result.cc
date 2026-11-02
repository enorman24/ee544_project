#include "dgc/result.hpp"

#include <utility>
#include <vector>

namespace dgc {
namespace {

// Values are preformatted JSON: integers, nested objects, or fixed words that
// validate_config restricts to [a-z_], so no string escaping is needed.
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

std::string causes(const CauseCounts& c) {
    return object({{"coherence", std::to_string(c.coherence)},
                   {"cache_replacement", std::to_string(c.cache_replacement)},
                   {"directory_replacement", std::to_string(c.directory_replacement)}}, "    ");
}

} // namespace

void write_result_json(std::ostream& out, const Config& config, const ReplayResult& result,
                       const RtlRun* rtl) {
    validate_config(config);
    if (config.mode != Mode::Line) throw InputError("mode: model results support only line mode");
    const auto& c = result.counters;
    const auto configuration = object({
        {"schema_version", std::to_string(config.schema_version)},
        {"mode", word("line")},
        {"agent_count", std::to_string(config.agent_count)},
        {"address_bits", std::to_string(config.address_bits)},
        {"memory_bytes", std::to_string(config.memory_bytes)},
        {"line_bytes", std::to_string(config.line_bytes)},
        {"region_lines", std::to_string(config.region_lines)},
        {"cache_lines_per_agent", std::to_string(config.cache_lines_per_agent)},
        {"directory_line_entries", std::to_string(config.directory_line_entries)},
        {"directory_region_entries", std::to_string(config.directory_region_entries)},
        {"scheduling", word(config.scheduling)},
        {"replacement", word(config.replacement)},
        {"initial_memory", word(config.initial_memory)},
        {"seed", std::to_string(config.seed)}}, "  ");
    const auto counters = object({
        {"read_ops", std::to_string(c.read_ops)},
        {"write_ops", std::to_string(c.write_ops)},
        {"handoff_ops", std::to_string(c.handoff_ops)},
        {"cache_read_hits", std::to_string(c.cache_read_hits)},
        {"cache_write_hits", std::to_string(c.cache_write_hits)},
        {"cache_data_misses", std::to_string(c.cache_data_misses)},
        {"cache_permission_misses", std::to_string(c.cache_permission_misses)},
        {"directory_demand_lookups", std::to_string(c.directory_demand_lookups)},
        {"directory_release_lookups", std::to_string(c.directory_release_lookups)},
        {"memory_line_reads", std::to_string(c.memory_line_reads)},
        {"memory_line_writes", std::to_string(c.memory_line_writes)},
        {"downgraded_lines", std::to_string(c.downgraded_lines)},
        {"invalidated_lines", causes(c.invalidated_lines)},
        {"dirty_writeback_lines", causes(c.dirty_writeback_lines)}}, "  ");
    Members envelope{{"schema_version", "1"},
                     {"status", word("success")},
                     {"backend", word(rtl ? "rtl" : "model")},
                     {"mode", word("line")},
                     {"measurement_scope", word("line_diagnostics_v1")},
                     {"completed_records", std::to_string(result.completed_records)},
                     {"configuration", configuration},
                     {"counters", counters}};
    if (rtl)
        envelope.emplace_back("rtl", object({
            {"fairness_bound_cycles", std::to_string(rtl->fairness_bound_cycles)},
            {"watchdog_cycles", std::to_string(rtl->watchdog_cycles)},
            {"simulation_seed", std::to_string(rtl->simulation_seed)}}, "  "));
    out << object(envelope, "") << '\n';
}

} // namespace dgc
