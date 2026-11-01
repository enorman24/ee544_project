#pragma once

#include "dgc/config.hpp"

#include <optional>
#include <vector>

namespace dgc {

enum class Op { Read, Write, Handoff };

struct TraceRecord {
    std::uint32_t seq{};
    std::uint32_t agent{};
    Op op{Op::Read};
    std::uint64_t address{};
    std::uint64_t size{};
    std::optional<std::uint64_t> value;
    std::optional<std::uint32_t> peer;
};

// Returns only after validating the entire input, including sequence order.
// No record callback: callers cannot accidentally execute a valid prefix.
std::vector<TraceRecord> parse_trace(std::istream& input, const Config& config);

// Reusable semantic validation for future programmatic/DPI callers.
// Configuration must already be validated; sequence order belongs to the runner.
void validate_record(const TraceRecord& record, const Config& config);

} // namespace dgc
