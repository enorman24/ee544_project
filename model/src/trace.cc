#include "dgc/trace.hpp"
#include "input.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <string_view>

namespace dgc {
namespace {

std::string declaration_text(const PolicyDeclaration& p) {
    char address[24];
    std::snprintf(address, sizeof address, "0x%llx", static_cast<unsigned long long>(p.address));
    return std::string("POLICY ") + address + " " + std::to_string(p.size) + " " +
           (p.policy == LinePolicy::Uncached ? "uncached" : "software");
}

// One declaration against the configuration and the declaration before it.
void validate_policy(const PolicyDeclaration& p, const PolicyDeclaration* previous, const Config& c) {
    if (p.policy != LinePolicy::Software && p.policy != LinePolicy::Uncached)
        throw InputError("POLICY: policy must be software or uncached");
    // Subtraction avoids endpoint overflow, as for HANDOFF.
    if (p.size == 0 || p.address >= c.memory_bytes || p.size > c.memory_bytes - p.address)
        throw InputError("POLICY: nonempty range must fit memory_bytes");
    if (p.address % c.line_bytes != 0 || p.size % c.line_bytes != 0)
        throw InputError("POLICY: address and size must be line aligned");
    if (previous && p.address < previous->address)
        throw InputError("POLICY: declarations must be in ascending address order");
    if (previous && p.address < previous->address + previous->size)
        throw InputError("POLICY: declarations must not overlap");
    // A region of two policies would need rules the protocol does not have
    // (decision 0021 row 4).
    const auto region_bytes = c.line_bytes * c.region_lines;
    if (c.range_policy == RangePolicy::Trace && (c.mode == Mode::Region || c.mode == Mode::Dual) &&
        (p.address % region_bytes != 0 || p.size % region_bytes != 0))
        throw InputError(declaration_text(p) + ": range_policy trace in region and dual mode needs ranges on "
                         "region boundaries (region_lines " + std::to_string(c.region_lines) + ")");
}

} // namespace

void validate_policies(const std::vector<PolicyDeclaration>& policies, const Config& c) {
    for (std::size_t i = 0; i < policies.size(); ++i)
        validate_policy(policies[i], i == 0 ? nullptr : &policies[i - 1], c);
}

LinePolicy declared_policy(const std::vector<PolicyDeclaration>& policies, std::uint64_t address) {
    // The last declaration starting at or below address is the only one that can hold it.
    const auto after = std::upper_bound(policies.begin(), policies.end(), address,
        [](std::uint64_t a, const PolicyDeclaration& p) { return a < p.address; });
    if (after == policies.begin()) return LinePolicy::Hardware;
    const auto& p = *(after - 1);
    return address - p.address < p.size ? p.policy : LinePolicy::Hardware;
}

void validate_record(const TraceRecord& r, const Config& c) {
    if (r.agent >= c.agent_count) throw InputError("agent: must be below agent_count");
    // Subtraction avoids endpoint overflow, including full-memory HANDOFF.
    if (r.size == 0 || r.address >= c.memory_bytes || r.size > c.memory_bytes - r.address)
        throw InputError("address/size: nonempty range must fit memory_bytes");
    if (r.op == Op::Handoff) {
        if (!r.peer || *r.peer >= c.agent_count || *r.peer == r.agent)
            throw InputError("peer: HANDOFF requires another agent below agent_count");
        if (r.value) throw InputError("value: HANDOFF requires -");
        if (r.address % c.line_bytes != 0 || r.size % c.line_bytes != 0)
            throw InputError("address/size: HANDOFF must be line aligned");
        return;
    }
    if (r.op != Op::Read && r.op != Op::Write) throw InputError("op: unsupported operation");
    if (r.peer) throw InputError("peer: READ/WRITE requires -");
    if (r.size != 1 && r.size != 2 && r.size != 4 && r.size != 8)
        throw InputError("size: READ/WRITE requires 1, 2, 4, or 8 bytes");
    if (r.address % r.size != 0 || r.size > c.line_bytes - r.address % c.line_bytes)
        throw InputError("address/size: access must be naturally aligned within one line");
    if (r.op == Op::Write && !r.value) throw InputError("value: WRITE requires hexadecimal data");
    if (r.value && r.size < 8 && *r.value >= (std::uint64_t{1} << (8 * r.size)))
        throw InputError("value: does not fit access size");
}

std::vector<TraceRecord> parse_trace(std::istream& input, const Config& config,
                                     std::vector<PolicyDeclaration>* policies) {
    using namespace input_detail;
    std::vector<TraceRecord> records;
    std::vector<PolicyDeclaration> declarations;
    bool header = false;
    std::uint64_t expected_seq = 0;
    std::size_t line_no = 0;
    std::string line;
    while (next_line(input, line)) {
        ++line_no;
        try {
            require_ascii_line(line);
            if (ignored(line)) continue;
            if (!header) {
                if (line != "DGTRACE 1") throw InputError("header: expected exactly DGTRACE 1");
                header = true;
                continue;
            }
            std::vector<std::string_view> tokens;
            std::size_t pos = 0;
            while (pos < line.size()) {
                if (space(line[pos])) { ++pos; continue; }
                const auto start = pos;
                while (pos < line.size() && !space(line[pos])) ++pos;
                tokens.emplace_back(line.data() + start, pos - start);
            }
            if (tokens[0] == "POLICY") {
                // Declarations precede every record, so a line's policy is fixed for the run.
                if (expected_seq != 0) throw InputError("POLICY: a declaration after the first record");
                if (tokens.size() != 4) throw InputError("POLICY: expected four fields");
                PolicyDeclaration p;
                p.address = number(tokens[1], 16, "POLICY address");
                p.size = number(tokens[2], 10, "POLICY size");
                if (tokens[3] == "software") p.policy = LinePolicy::Software;
                else if (tokens[3] == "uncached") p.policy = LinePolicy::Uncached;
                else throw InputError("POLICY: expected software or uncached");
                validate_policy(p, declarations.empty() ? nullptr : &declarations.back(), config);
                declarations.push_back(p);
                continue;
            }
            if (tokens.size() != 7) throw InputError("record: expected seven fields");
            constexpr auto u32max = std::numeric_limits<std::uint32_t>::max();
            TraceRecord r;
            r.seq = static_cast<std::uint32_t>(number(tokens[0], 10, "seq", u32max));
            if (r.seq != expected_seq) throw InputError("seq: expected " + std::to_string(expected_seq));
            r.agent = static_cast<std::uint32_t>(number(tokens[1], 10, "agent", u32max));
            if (tokens[2] == "READ") r.op = Op::Read;
            else if (tokens[2] == "WRITE") r.op = Op::Write;
            else if (tokens[2] == "HANDOFF") r.op = Op::Handoff;
            else throw InputError("op: expected READ, WRITE, or HANDOFF");
            r.address = number(tokens[3], 16, "address");
            r.size = number(tokens[4], 10, "size");
            if (tokens[5] != "-") r.value = number(tokens[5], 16, "value");
            if (tokens[6] != "-") r.peer = static_cast<std::uint32_t>(number(tokens[6], 10, "peer", u32max));
            validate_record(r, config);
            records.push_back(r);
            ++expected_seq;
        } catch (const InputError& e) {
            throw InputError("trace line " + std::to_string(line_no) + " (expected seq " +
                             std::to_string(expected_seq) + "): " + e.what());
        }
    }
    if (!header) throw InputError("trace header: missing DGTRACE 1");
    if (policies) *policies = std::move(declarations);
    return records;
}

} // namespace dgc
