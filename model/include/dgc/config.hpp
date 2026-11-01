#pragma once

#include <cstdint>
#include <istream>
#include <stdexcept>
#include <string>

namespace dgc {

class InputError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class Mode { Line, Region, Dual, Software };

// No implicit configuration defaults: parsed files must supply every field.
struct Config {
    std::uint32_t schema_version{};
    Mode mode{Mode::Line};
    std::uint32_t agent_count{};
    std::uint32_t address_bits{};
    std::uint64_t memory_bytes{};
    std::uint64_t line_bytes{};
    std::uint64_t region_lines{};
    std::uint64_t cache_lines_per_agent{};
    std::uint64_t directory_line_entries{};
    std::uint64_t directory_region_entries{};
    std::string scheduling;
    std::string replacement;
    std::string initial_memory;
    std::uint32_t seed{};
};

// Schema validation accepts all four mode names; backend support is separate.
// Throws InputError. Stream diagnostics include the physical source line.
Config parse_config(std::istream& input);
void validate_config(const Config& config);

} // namespace dgc
