#pragma once

#include "dgc/coherence_model.hpp"

#include <map>

namespace dgc {

// Architectural byte history derived only from completed trace stores, never
// from model state. observe() checks one completed record: completion metadata,
// stable invariants, returned read bytes, the trace's literal READ expectation,
// and then all architectural memory (dirty cache bytes over backing memory).
// Mismatches throw ModelError; the run aborts and reset() is required for reuse.
class ByteScoreboard {
public:
    explicit ByteScoreboard(const Config&);
    void reset();
    void observe(const TraceRecord&, const StepResult&, const ModelSnapshot&);

private:
    Config config_;
    std::uint64_t next_seq_{};
    // Keyed by line address, so compare_memory can check a line in one
    // comparison. Absent lines are zero.
    std::map<std::uint64_t, Bytes> expected_;

    std::uint8_t expected(std::uint64_t address) const;
    void compare_memory(const TraceRecord&, const ModelSnapshot&) const;
};

} // namespace dgc
