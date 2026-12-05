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

// A line's coherence policy (docs/protocol.md, Coherence policy per address range).
enum class LinePolicy { Hardware, Software, Uncached };

// One POLICY declaration (docs/trace-format.md, Policy declarations): the lines
// of [address, address + size) have policy, which is never Hardware, since
// every undeclared line is hardware.
struct PolicyDeclaration {
    std::uint64_t address{};
    std::uint64_t size{};
    LinePolicy policy{LinePolicy::Software};
};

// Returns only after validating the entire input, including sequence order.
// No record callback: callers cannot accidentally execute a valid prefix.
// The trace's policy declarations, validated like the records
// (validate_policies), go to policies if it is given.
std::vector<TraceRecord> parse_trace(std::istream& input, const Config& config,
                                     std::vector<PolicyDeclaration>* policies = nullptr);

// Reusable semantic validation for future programmatic/DPI callers.
// Configuration must already be validated; sequence order belongs to the runner.
void validate_record(const TraceRecord& record, const Config& config);

// Every declaration line aligned, nonempty, inside memory, in ascending address
// order and disjoint, and with range_policy: trace in region and dual mode,
// region aligned (decision 0021 rows 2 and 4). Configuration must already be validated.
void validate_policies(const std::vector<PolicyDeclaration>& policies, const Config& config);

// The declared policy of the line holding address: its declaration's, or
// Hardware. Declarations are sorted and disjoint, so a binary search finds it.
LinePolicy declared_policy(const std::vector<PolicyDeclaration>& policies, std::uint64_t address);

// The policy a line runs under: its declared one with range_policy: trace,
// Hardware with none.
inline LinePolicy line_policy(const Config& config, const std::vector<PolicyDeclaration>& policies,
                              std::uint64_t address) {
    return config.range_policy == RangePolicy::Trace ? declared_policy(policies, address) : LinePolicy::Hardware;
}

} // namespace dgc
