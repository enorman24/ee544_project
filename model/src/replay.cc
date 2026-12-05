#include "dgc/replay.hpp"
#include "dgc/run_log.hpp"
#include "dgc/scoreboard.hpp"

namespace dgc {

void check_replay_options(const Config& config, std::uint64_t warmup_records, bool event_log,
                          std::size_t records) {
    // The log's slots assume one table layout for the whole run (decision 0025 row 9).
    if (event_log && config.mode_switch_window != 0)
        throw InputError("event log: rejected with mode_switch_window above 0");
    if (warmup_records != 0 && warmup_records >= records)
        throw InputError("warmup_records: " + std::to_string(warmup_records) + " is not below the trace's " +
                         std::to_string(records) + " records");
    if (event_log && records > event_log_record_limit)
        throw InputError("event log: the trace has " + std::to_string(records) + " records, more than " +
                         std::to_string(event_log_record_limit));
}

ReplayResult replay(const Config& config, const std::vector<TraceRecord>& records,
                    std::uint64_t full_check_every, const ReplayOptions& options,
                    const std::vector<PolicyDeclaration>& policies) {
    if (full_check_every == 0) throw InputError("full_check_every: must be at least 1");
    std::optional<CxlTraffic> link;
    if (options.cxl_traffic) {
        // Its identities assume one table layout for the whole run (decision 0025 row 9).
        if (config.mode_switch_window != 0)
            throw InputError("mode_switch_window: CXL traffic is rejected with mode switching");
        // A bypassed miss reads memory without crossing the directory, which this count misses.
        if ((config.mode != Mode::Line && config.mode != Mode::Dual) || owner_bypass(config) ||
            config.agent_count != 2 || config.cpu_agents != 1 || config.line_bytes != 64 ||
            config.dirty_transfer != DirtyTransfer::Memory ||
            config.upgrade_grant != UpgradeGrant::Data ||
            config.clean_eviction != CleanEviction::Notify) {
            throw InputError("CXL traffic requires line or dual mode without the owner bypass, one CPU "
                             "and one accelerator, "
                             "64-byte lines, dirty_transfer: memory, upgrade_grant: data, and "
                             "clean_eviction: notify");
        }
        // Rejected with untracked accelerators (decision 0017 row 2).
        if (config.accel_coherence != AccelCoherence::Tracked)
            throw InputError("accel_coherence: CXL traffic requires tracked");
        // A fill line's read, like a bypassed miss's, skips the directory, so an
        // accelerator's would cross the link uncounted (decision 0020 row 9).
        if (config.mode == Mode::Dual && config.region_fill == RegionFill::Region)
            throw InputError("region_fill: CXL traffic is rejected with the region fill in dual mode");
        // A software-range fill reads memory without crossing the directory
        // (decision 0021 row 10).
        if (config.range_policy == RangePolicy::Trace)
            throw InputError("range_policy: CXL traffic is rejected with range_policy trace");
        // No experiment asks for it, and its identities would need a new test
        // (decision 0024 row 7).
        if (accelerator_regions(config))
            throw InputError("dual_region_owner: CXL traffic is rejected with accelerator");
        link.emplace(CxlTraffic{options.cxl_home});
    } else if (options.cxl_home != CxlHome::Host) {
        throw InputError("cxl_home: needs the CXL traffic count");
    }
    CoherenceModel model(config, policies); // Validates the configuration, mode and declarations.
    // Typed callers get the same all-or-nothing guarantee as the trace parser.
    for (std::size_t i = 0; i < records.size(); ++i) {
        try {
            validate_record(records[i], config);
            if (records[i].seq != i) throw InputError("seq: expected " + std::to_string(i));
        } catch (const InputError& e) {
            throw InputError("record " + std::to_string(i) + " seq " +
                             std::to_string(records[i].seq) + ": " + e.what());
        }
    }
    check_replay_options(config, options.warmup_records, options.event_log != nullptr, records.size());
    if (options.timeseries_every != 0 && !options.timeseries)
        throw InputError("timeseries_every: no time-series output");

    ByteScoreboard board(config);
    Metrics metrics(config, policies);
    std::optional<TimeSeries> series;
    if (options.timeseries_every != 0) series.emplace(*options.timeseries, config, options.timeseries_every);
    std::optional<EventLog> log;
    if (options.event_log) log.emplace(*options.event_log, config, model.snapshot());
    WarmupCounts warmup;
    for (std::size_t i = 0; i < records.size(); ++i) {
        const bool full_check = (i + 1) % full_check_every == 0 || i + 1 == records.size();
        // The scoreboard's full check validates the invariants, so apply need not.
        const auto result = model.apply(records[i], false);
        board.observe(records[i], result, model.snapshot(), full_check);
        metrics.observe(result);
        if (link) link->observe(result, config);
        if (series) series->observe(result);
        if (log) log->write(records[i], result, model.snapshot(), metrics.miss_cause());
        if (i + 1 == options.warmup_records) {
            const auto& c = metrics.counters();
            warmup = {options.warmup_records, c.read_ops, c.write_ops, c.handoff_ops};
            metrics.start_measurement();
            if (link) link.emplace(CxlTraffic{options.cxl_home}); // Like every counter, link traffic skips the warm-up.
        }
    }
    if (series) series->finish();
    return {metrics.counters(), metrics.v4_counters(), records.size(), model.snapshot(),
            metrics.model_only_counters(), warmup, link};
}

} // namespace dgc
