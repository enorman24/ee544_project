#include "dgc/replay.hpp"
#include "dgc/scoreboard.hpp"

namespace dgc {

ReplayResult replay(const Config& config, const std::vector<TraceRecord>& records) {
    validate_config(config);
    if (config.mode != Mode::Line) throw InputError("mode: model replay supports only line mode");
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

    LineModel model(config);
    ByteScoreboard board(config);
    Metrics metrics;
    for (const auto& record : records) {
        const auto result = model.apply(record);
        board.observe(record, result, model.snapshot());
        metrics.observe(result);
    }
    return {metrics.counters(), records.size(), model.snapshot()};
}

} // namespace dgc
