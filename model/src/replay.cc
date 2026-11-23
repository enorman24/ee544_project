#include "dgc/replay.hpp"
#include "dgc/scoreboard.hpp"

namespace dgc {

ReplayResult replay(const Config& config, const std::vector<TraceRecord>& records,
                    std::uint64_t full_check_every, bool cxl_traffic) {
    if (full_check_every == 0) throw InputError("full_check_every: must be at least 1");
    std::optional<CxlTraffic> link;
    if (cxl_traffic) {
        if ((config.mode != Mode::Line && config.mode != Mode::Dual) ||
            config.agent_count != 2 || config.cpu_agents != 1 || config.line_bytes != 64 ||
            config.dirty_transfer != DirtyTransfer::Memory ||
            config.upgrade_grant != UpgradeGrant::Data ||
            config.clean_eviction != CleanEviction::Notify) {
            throw InputError("CXL traffic requires line or dual mode, one CPU and one accelerator, "
                             "64-byte lines, dirty_transfer: memory, upgrade_grant: data, and "
                             "clean_eviction: notify");
        }
        link.emplace();
    }
    CoherenceModel model(config); // Validates the configuration and mode.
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

    ByteScoreboard board(config);
    Metrics metrics(config);
    for (std::size_t i = 0; i < records.size(); ++i) {
        const bool full_check = (i + 1) % full_check_every == 0 || i + 1 == records.size();
        // The scoreboard's full check validates the invariants, so apply need not.
        const auto result = model.apply(records[i], false);
        board.observe(records[i], result, model.snapshot(), full_check);
        metrics.observe(result);
        if (link) link->observe(result, config);
    }
    return {metrics.counters(), metrics.v4_counters(), records.size(), model.snapshot(), link};
}

} // namespace dgc
