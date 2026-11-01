#include "dgc/trace.hpp"
#include "input.hpp"

#include <limits>
#include <string_view>

namespace dgc {

void validate_record(const TraceRecord& r, const Config& c) {
    if (r.agent >= c.agent_count) throw InputError("agent: outside configured agents");
    // Subtraction avoids endpoint overflow, including full-memory HANDOFF.
    if (r.size == 0 || r.address >= c.memory_bytes || r.size > c.memory_bytes - r.address)
        throw InputError("address/size: nonempty range must fit memory_bytes");
    if (r.op == Op::Handoff) {
        if (!r.peer || *r.peer >= c.agent_count || *r.peer == r.agent)
            throw InputError("peer: HANDOFF requires the other agent");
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

std::vector<TraceRecord> parse_trace(std::istream& input, const Config& config) {
    using namespace input_detail;
    validate_config(config);
    std::vector<TraceRecord> records;
    bool header = false;
    std::uint64_t expected_seq = 0;
    std::size_t line_no = 0;
    std::string line;
    while (next_line(input, line)) {
        ++line_no;
        try {
            for (const unsigned char c : line)
                if ((c < 0x20 && c != '\t') || c > 0x7e)
                    throw InputError("expected ASCII text with spaces/tabs");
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
    return records;
}

} // namespace dgc
