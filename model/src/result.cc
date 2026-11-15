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

std::string causes(const CauseCounts& c) {
    return object({{"coherence", std::to_string(c.coherence)},
                   {"cache_replacement", std::to_string(c.cache_replacement)},
                   {"directory_replacement", std::to_string(c.directory_replacement)},
                   {"split_replacement", std::to_string(c.split_replacement)}}, "    ");
}

} // namespace

void write_result_json(std::ostream& out, const Config& config, const ReplayResult& result,
                       const RtlRun* rtl) {
    if (config.mode == Mode::Software)
        throw InputError("result JSON supports only line, region, and dual modes");
    const auto mode = config.mode == Mode::Line ? "line" : config.mode == Mode::Region ? "region" : "dual";
    const auto& c = result.counters;
    const auto configuration = object({
        {"mode", word(mode)},
        {"memory_bytes", std::to_string(config.memory_bytes)},
        {"line_bytes", std::to_string(config.line_bytes)},
        {"region_lines", std::to_string(config.region_lines)},
        {"cache_lines_per_agent", std::to_string(config.cache_lines_per_agent)},
        {"directory_line_entries", std::to_string(config.directory_line_entries)},
        {"directory_region_entries", std::to_string(config.directory_region_entries)},
        {"read_grant", word(config.read_grant == ReadGrant::Exclusive ? "exclusive" : "shared")},
        {"seed", std::to_string(config.seed)}}, "  ");
#define DGC_SCALAR_JSON(name) {#name, std::to_string(c.name)},
#define DGC_CAUSED_JSON(name) {#name, causes(c.name)},
    const auto counters = object({DGC_COUNTER_FIELDS(DGC_SCALAR_JSON, DGC_CAUSED_JSON)}, "  ");
#undef DGC_SCALAR_JSON
#undef DGC_CAUSED_JSON
    Members fields{{"schema_version", "1"},
                     {"status", word("success")},
                     {"backend", word(rtl ? "rtl" : "model")},
                     {"mode", word(mode)},
                     {"measurement_scope", word("diagnostics_v3")},
                     {"completed_records", std::to_string(result.completed_records)},
                     {"configuration", configuration},
                     {"counters", counters}};
    if (rtl)
        fields.emplace_back("rtl", object({
            {"fairness_bound_cycles", std::to_string(rtl->fairness_bound_cycles)},
            {"watchdog_cycles", std::to_string(rtl->watchdog_cycles)},
            {"simulation_seed", std::to_string(rtl->simulation_seed)}}, "  "));
    out << object(fields, "") << '\n';
}

} // namespace dgc
