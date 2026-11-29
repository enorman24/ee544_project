#pragma once

#include "dgc/metrics.hpp"

#include <ostream>

namespace dgc {

// Writes the time series of docs/metrics.md (Time series and event log): a header
// row, then one row per window of `every` records from seq 0. It counts with its
// own Metrics, which the warm-up never restarts, so each column sums to the
// counter of a run without warm-up.
class TimeSeries {
public:
    TimeSeries(std::ostream&, const Config&, std::uint64_t every);
    void observe(const StepResult&);
    void finish(); // Writes the last, shorter window, if any.

private:
    void write_window();

    std::ostream& out_;
    std::uint64_t every_;
    Metrics metrics_;
    std::vector<std::uint64_t> window_start_; // The count columns at the window's first record.
    std::uint64_t window_{};
    std::uint64_t first_seq_{};
    std::uint64_t records_{}; // Records in the current window.
    std::uint64_t last_seq_{};
};

// Writes the event log of docs/metrics.md: one JSON line per record, with its
// messages and the directory slots it changed, found by comparing the
// directory with its copy from the record before.
class EventLog {
public:
    // initial is the model's state before the first record: cold reset.
    EventLog(std::ostream&, const Config&, const ModelSnapshot& initial);
    // miss_cause is the record's miss-cause key, or null.
    void write(const TraceRecord&, const StepResult&, const ModelSnapshot& after, const char* miss_cause);

private:
    std::string line_entry_json(const DirectoryEntry&) const;
    std::string region_entry_json(const RegionEntry&) const;

    std::ostream& out_;
    Config config_;
    std::vector<DirectoryEntry> directory_;
    std::vector<RegionEntry> regions_;
};

} // namespace dgc
