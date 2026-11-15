#pragma once

#include "dgc/coherence_model.hpp"

#include <map>

namespace dgc {

// Architectural byte history derived only from completed trace stores, never
// from model state. observe() checks one completed record: completion metadata,
// returned read bytes, the trace's literal READ expectation, and then
// architectural memory (dirty cache bytes over backing memory).
// With full_check (the default) it also validates the stable invariants and
// compares all of memory. Without it, only the lines the record could have
// changed are compared, so a corruption elsewhere waits for the next full check.
// Mismatches throw ModelError; the run aborts and reset() is required for reuse.
class ByteScoreboard {
public:
    explicit ByteScoreboard(const Config&);
    void reset();
    void observe(const TraceRecord&, const StepResult&, const ModelSnapshot&, bool full_check = true);

private:
    Config config_;
    std::uint64_t next_seq_{};
    // Keyed by line address, so compare_memory can check a line in one
    // comparison. Absent lines are zero.
    std::map<std::uint64_t, Bytes> expected_;

    std::uint8_t expected(std::uint64_t address) const;
    static std::map<std::uint64_t, const Bytes*> dirty_lines(const ModelSnapshot&);
    void compare_line(const TraceRecord&, const ModelSnapshot&,
                      const std::map<std::uint64_t, const Bytes*>& dirty, std::uint64_t line) const;
    void compare_all_memory(const TraceRecord&, const ModelSnapshot&) const;
};

} // namespace dgc
