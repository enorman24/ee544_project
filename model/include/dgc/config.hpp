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

// Fixed by the protocol, not configurable: two agents (CPU 0, accelerator 1).
constexpr std::uint32_t agent_count = 2;

// No implicit configuration defaults: parsed files must supply every field.
struct Config {
    Mode mode{Mode::Line};
    std::uint64_t memory_bytes{};
    std::uint64_t line_bytes{};
    std::uint64_t region_lines{};
    std::uint64_t cache_lines_per_agent{};
    std::uint64_t directory_line_entries{};
    std::uint64_t directory_region_entries{};
    std::uint32_t seed{};
};

// The parser accepts all four mode names; the model runs line and region modes.
// Throws InputError. Stream diagnostics include the physical source line.
// parse_config validates what it returns. For a Config built in code, CoherenceModel's
// constructor validates it; nothing downstream checks it again.
Config parse_config(std::istream& input);
void validate_config(const Config& config);

} // namespace dgc
