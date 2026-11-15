#include "dgc/config.hpp"
#include "input.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>

namespace dgc {
namespace {

bool power_of_two(std::uint64_t n) { return n != 0 && (n & (n - 1)) == 0; }

const std::array<std::string, 9> fields{
    "mode", "memory_bytes", "line_bytes", "region_lines", "cache_lines_per_agent",
    "directory_line_entries", "directory_region_entries", "read_grant", "seed"};

struct Field {
    std::string value;
    std::size_t line;
};

} // namespace

void validate_config(const Config& c) {
    switch (c.mode) {
    case Mode::Line: case Mode::Region: case Mode::Dual: case Mode::Software: break;
    default: throw InputError("mode: unsupported value");
    }
    switch (c.read_grant) {
    case ReadGrant::Shared: case ReadGrant::Exclusive: break;
    default: throw InputError("read_grant: unsupported value");
    }
    // At most 2^31, so addresses and HANDOFF byte counts both fit 32 bits.
    if (!power_of_two(c.memory_bytes) || c.memory_bytes > (std::uint64_t{1} << 31))
        throw InputError("memory_bytes: expected power of two at most 2^31");
    if (!power_of_two(c.line_bytes) || c.line_bytes < 8 || c.line_bytes > c.memory_bytes)
        throw InputError("line_bytes: expected power of two in [8, memory_bytes]");
    // Division before multiplication prevents overflow for enormous region_lines.
    if (!power_of_two(c.region_lines) || c.region_lines > c.memory_bytes / c.line_bytes)
        throw InputError("region_lines: expected power of two with region size <= memory_bytes");
    if (c.cache_lines_per_agent == 0) throw InputError("cache_lines_per_agent: must be positive");
    if (c.directory_line_entries == 0) throw InputError("directory_line_entries: must be positive");
    if (c.directory_region_entries == 0) throw InputError("directory_region_entries: must be positive");
}

Config parse_config(std::istream& input) {
    using namespace input_detail;
    std::map<std::string, Field> values;
    std::string line;
    std::size_t line_no = 0;
    while (next_line(input, line)) {
        ++line_no;
        try {
            if (ignored(line)) {
                validate_utf8_line(line);
                continue;
            }
            // Keys/values have a stricter ASCII grammar below; retaining their
            // field-specific diagnostics is more useful than a generic UTF-8 error.
            const auto colon = line.find(':');
            const auto key = line.substr(0, colon);
            if (colon == std::string::npos || key.empty() ||
                !std::all_of(key.begin(), key.end(), [](char c) { return lower(c) || digit(c) || c == '_'; }))
                throw InputError("expected unindented key: value");
            if (std::find(fields.begin(), fields.end(), key) == fields.end())
                throw InputError(key + ": unknown key");
            if (colon + 1 >= line.size() || line[colon + 1] != ' ')
                throw InputError(key + ": colon must be followed by spaces");
            const auto start = line.find_first_not_of(' ', colon + 1);
            if (start == std::string::npos) throw InputError(key + ": missing value");
            const auto value = line.substr(start);
            if (digit(value[0])) {
                if (!std::all_of(value.begin(), value.end(), digit) || (value.size() > 1 && value[0] == '0'))
                    throw InputError(key + ": expected decimal integer without leading zeros");
            } else {
                if (!lower(value[0]) || !std::all_of(value.begin(), value.end(),
                        [](char c) { return lower(c) || digit(c) || c == '_'; }))
                    throw InputError(key + ": expected bare word or decimal integer");
                const std::array<std::string, 9> forbidden{"yes", "no", "on", "off", "true", "false", "null", "y", "n"};
                if (std::find(forbidden.begin(), forbidden.end(), value) != forbidden.end())
                    throw InputError(key + ": YAML boolean/null words are forbidden");
            }
            if (!values.emplace(key, Field{value, line_no}).second)
                throw InputError(key + ": duplicate key");
        } catch (const InputError& error) {
            throw InputError("configuration line " + std::to_string(line_no) + ": " + error.what());
        }
    }
    for (const auto& key : fields)
        if (values.count(key) == 0) throw InputError("configuration: missing field " + key);

    const auto integer = [&](const std::string& key, std::uint64_t max = std::numeric_limits<std::uint64_t>::max()) {
        const auto& f = values.at(key);
        try { return number(f.value, 10, key, max); }
        catch (const InputError& e) {
            throw InputError("configuration line " + std::to_string(f.line) + ": " + e.what());
        }
    };
    Config c;
    c.memory_bytes = integer("memory_bytes");
    c.line_bytes = integer("line_bytes");
    c.region_lines = integer("region_lines");
    c.cache_lines_per_agent = integer("cache_lines_per_agent");
    c.directory_line_entries = integer("directory_line_entries");
    c.directory_region_entries = integer("directory_region_entries");
    c.seed = static_cast<std::uint32_t>(integer("seed", std::numeric_limits<std::uint32_t>::max()));
    try {
        const auto& mode = values.at("mode").value;
        if (mode == "line") c.mode = Mode::Line;
        else if (mode == "region") c.mode = Mode::Region;
        else if (mode == "dual") c.mode = Mode::Dual;
        else if (mode == "software") c.mode = Mode::Software;
        else throw InputError("mode: expected line, region, dual, or software");
        const auto& grant = values.at("read_grant").value;
        if (grant == "shared") c.read_grant = ReadGrant::Shared;
        else if (grant == "exclusive") c.read_grant = ReadGrant::Exclusive;
        else throw InputError("read_grant: expected shared or exclusive");
        validate_config(c);
    } catch (const InputError& e) {
        const std::string message(e.what());
        const auto key = message.substr(0, message.find(':'));
        throw InputError("configuration line " + std::to_string(values.at(key).line) + ": " + message);
    }
    return c;
}

} // namespace dgc
