#include "dgc/scoreboard.hpp"

#include <set>
#include <sstream>

namespace dgc {
namespace {

std::string hex(std::uint64_t value) {
    std::ostringstream text;
    text << "0x" << std::hex << value;
    return text.str();
}

[[noreturn]] void mismatch(const TraceRecord& r, const std::string& check, const std::string& detail) {
    throw ModelError("scoreboard: seq " + std::to_string(r.seq) + " " + check + ": " + detail);
}

[[noreturn]] void byte_mismatch(const TraceRecord& r, const std::string& check, std::uint64_t address,
                                std::uint8_t expected, std::uint8_t actual) {
    mismatch(r, check, "byte " + hex(address) + " expected " + hex(expected) + " actual " + hex(actual));
}

} // namespace

ByteScoreboard::ByteScoreboard(const Config& config) : config_(config) {}

void ByteScoreboard::reset() {
    next_seq_ = 0;
    expected_.clear();
}

std::uint8_t ByteScoreboard::expected(std::uint64_t address) const {
    const auto offset = address % config_.line_bytes;
    const auto found = expected_.find(address - offset);
    return found == expected_.end() ? 0 : found->second[static_cast<std::size_t>(offset)];
}

void ByteScoreboard::observe(const TraceRecord& r, const StepResult& result,
                             const ModelSnapshot& snapshot) {
    validate_record(r, config_);
    if (r.seq != next_seq_) mismatch(r, "sequence", "expected seq " + std::to_string(next_seq_));
    if (result.seq != r.seq || result.agent != r.agent || result.op != r.op)
        mismatch(r, "completion", "result does not match the issued record");
    if (snapshot.next_seq != std::uint64_t{r.seq} + 1)
        mismatch(r, "completion", "snapshot next_seq is " + std::to_string(snapshot.next_seq));
    const auto length = r.op == Op::Read ? r.size : 0;
    if (result.read_bytes.size() != length)
        mismatch(r, "read length", std::to_string(result.read_bytes.size()) + " bytes returned");
    try {
        validate_snapshot(config_, snapshot);
    } catch (const ModelError& e) {
        mismatch(r, "snapshot", e.what());
    }

    if (r.op == Op::Read) {
        for (std::uint64_t i = 0; i < r.size; ++i) {
            const auto actual = result.read_bytes[static_cast<std::size_t>(i)];
            if (actual != expected(r.address + i))
                byte_mismatch(r, "read data", r.address + i, expected(r.address + i), actual);
        }
        // The trace's literal is checked separately: a wrong literal is a failed run
        // even though the model agrees with the store history.
        if (r.value)
            for (std::uint64_t i = 0; i < r.size; ++i) {
                const auto literal = static_cast<std::uint8_t>(*r.value >> (8 * i));
                const auto actual = result.read_bytes[static_cast<std::size_t>(i)];
                if (actual != literal) byte_mismatch(r, "read expectation", r.address + i, literal, actual);
            }
    } else if (r.op == Op::Write) {
        // A line stays in expected_ even if its bytes return to zero; checking
        // it against zero is still correct.
        for (std::uint64_t i = 0; i < r.size; ++i) {
            const auto address = r.address + i;
            auto& line = expected_[address - address % config_.line_bytes];
            if (line.empty()) line.assign(config_.line_bytes, 0);
            line[static_cast<std::size_t>(address % config_.line_bytes)] =
                static_cast<std::uint8_t>(*r.value >> (8 * i));
        }
    }
    compare_memory(r, snapshot);
    ++next_seq_;
}

// Architectural memory is each byte's dirty cache copy if one exists, otherwise
// backing memory (zero when absent). EOF never drains caches, so raw backing
// memory alone would be stale. Checking every model-resident or scoreboard-
// touched line catches lost stores and writes outside a store's footprint.
void ByteScoreboard::compare_memory(const TraceRecord& r, const ModelSnapshot& snapshot) const {
    std::map<std::uint64_t, const Bytes*> dirty;
    std::set<std::uint64_t> lines;
    for (const auto& item : snapshot.memory) lines.insert(item.first);
    for (std::uint32_t agent = 0; agent < agent_count; ++agent)
        for (const auto& slot : snapshot.caches[agent].slots)
            if (slot.state != CacheState::I) {
                lines.insert(slot.line);
                if (slot.dirty) dirty[slot.line] = &slot.data;
            }
    for (const auto& item : expected_) lines.insert(item.first);

    for (const auto line : lines) {
        const auto cached = dirty.find(line);
        const auto memory = snapshot.memory.find(line);
        const Bytes* data = cached != dirty.end() ? cached->second
                          : memory != snapshot.memory.end() ? &memory->second : nullptr;
        const auto found = expected_.find(line);
        const Bytes* wanted = found != expected_.end() ? &found->second : nullptr;
        if (data && wanted && *data == *wanted) continue;
        // Find the lowest differing byte, treating a missing line as zeros.
        for (std::size_t i = 0; i < config_.line_bytes; ++i) {
            const auto actual = data ? (*data)[i] : std::uint8_t{0};
            const auto want = wanted ? (*wanted)[i] : std::uint8_t{0};
            if (actual != want) byte_mismatch(r, "architectural memory", line + i, want, actual);
        }
    }
}

} // namespace dgc
