// model_runner --config PATH --trace PATH [--full-check-every N] [--warmup-records N]
//              [--timeseries-every N --timeseries PATH] [--event-log PATH]
//              [--cxl-traffic [--cxl-home host|device]]
// Parses both complete inputs, replays them through the model in the
// configuration's mode with the byte scoreboard, and prints one success JSON
// object only after every record passes. The time series and event log
// (docs/metrics.md) go to their own files. Diagnostics go to stderr: exit 2 for
// usage, 1 for any other failure.
#include "dgc/coherence_model.hpp"
#include "dgc/result.hpp"

#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace {

const char* const usage =
    "usage: model_runner --config PATH --trace PATH [--full-check-every N] [--warmup-records N]\n"
    "                    [--timeseries-every N --timeseries PATH] [--event-log PATH]\n"
    "                    [--cxl-traffic [--cxl-home host|device]]\n";

template<class Parse> auto parse_file(const std::string& path, Parse parse) {
    std::ifstream input(path, std::ios::binary); // Parsers handle LF/CRLF themselves.
    if (!input.is_open()) throw dgc::InputError(path + ": cannot open");
    try {
        return parse(input);
    } catch (const dgc::InputError& e) {
        throw dgc::InputError(path + ": " + e.what());
    }
}

// A decimal integer argument, or nothing if the text is not one.
std::optional<std::uint64_t> parse_count(const std::string& text) {
    std::size_t used = 0;
    std::uint64_t value = 0;
    try {
        if (text.empty() || text[0] < '0' || text[0] > '9') return std::nullopt;
        value = std::stoull(text, &used);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (used != text.size()) return std::nullopt;
    return value;
}

std::ofstream open_output(const std::string& path) {
    std::ofstream output(path, std::ios::binary);
    if (!output.is_open()) throw dgc::InputError(path + ": cannot open for writing");
    return output;
}

} // namespace

int main(int argc, char** argv) {
    const std::set<std::string> options{"--config", "--trace", "--full-check-every", "--warmup-records",
                                        "--timeseries-every", "--timeseries", "--event-log", "--cxl-home"};
    std::map<std::string, std::string> arguments;
    dgc::ReplayOptions replay_options;
    for (int i = 1; i < argc;) {
        const std::string option = argv[i];
        if (option == "--cxl-traffic" && !replay_options.cxl_traffic) { // The only option without a value.
            replay_options.cxl_traffic = true;
            ++i;
            continue;
        }
        if (!options.count(option) || i + 1 == argc || !arguments.emplace(option, argv[i + 1]).second) {
            std::cerr << "model_runner: invalid or duplicate argument '" << option << "'\n" << usage;
            return 2;
        }
        i += 2;
    }
    if (arguments.count("--config") == 0 || arguments.count("--trace") == 0) {
        std::cerr << "model_runner: --config and --trace are required\n" << usage;
        return 2;
    }
    if (arguments.count("--timeseries-every") != arguments.count("--timeseries")) {
        std::cerr << "model_runner: --timeseries-every and --timeseries go together\n" << usage;
        return 2;
    }
    if (arguments.count("--cxl-home")) {
        const auto& home = arguments.at("--cxl-home");
        if (!replay_options.cxl_traffic || (home != "host" && home != "device")) {
            std::cerr << "model_runner: --cxl-home takes host or device, with --cxl-traffic\n" << usage;
            return 2;
        }
        replay_options.cxl_home = home == "device" ? dgc::CxlHome::Device : dgc::CxlHome::Host;
    }
    std::uint64_t full_check_every = 1;
    for (const auto& [option, value, positive] :
         {std::tuple{"--full-check-every", &full_check_every, true},
          std::tuple{"--warmup-records", &replay_options.warmup_records, false},
          std::tuple{"--timeseries-every", &replay_options.timeseries_every, true}}) {
        if (!arguments.count(option)) continue;
        const auto count = parse_count(arguments.at(option));
        if (!count || (positive && *count == 0)) {
            std::cerr << "model_runner: " << option << " needs a " << (positive ? "positive" : "nonnegative")
                      << " integer\n" << usage;
            return 2;
        }
        *value = *count;
    }
    const auto& config_path = arguments.at("--config");
    const auto& trace_path = arguments.at("--trace");
    try {
        const auto config = parse_file(config_path, [](std::istream& in) { return dgc::parse_config(in); });
        std::vector<dgc::PolicyDeclaration> policies;
        const auto records =
            parse_file(trace_path, [&](std::istream& in) { return dgc::parse_trace(in, config, &policies); });
        // Before any output file exists, so a refused run leaves none.
        try {
            dgc::check_replay_options(config, replay_options.warmup_records, arguments.count("--event-log") != 0,
                                      records.size());
        } catch (const dgc::InputError& e) {
            throw dgc::InputError(trace_path + ": " + e.what());
        }
        std::ofstream timeseries, event_log;
        if (arguments.count("--timeseries")) {
            timeseries = open_output(arguments.at("--timeseries"));
            replay_options.timeseries = &timeseries;
        }
        if (arguments.count("--event-log")) {
            event_log = open_output(arguments.at("--event-log"));
            replay_options.event_log = &event_log;
        }
        dgc::ReplayResult result;
        try {
            result = dgc::replay(config, records, full_check_every, replay_options, policies);
        } catch (const dgc::InputError& e) {
            throw dgc::InputError(trace_path + ": " + e.what());
        } catch (const dgc::ModelError& e) {
            throw dgc::ModelError(trace_path + ": " + e.what());
        }
        for (auto* output : {&timeseries, &event_log})
            if (output->is_open() && !output->flush()) {
                std::cerr << "model_runner: failed to write the time series or event log\n";
                return 1;
            }
        std::ostringstream json;
        dgc::write_result_json(json, config, result);
        std::cout << json.str() << std::flush;
        if (!std::cout) {
            std::cerr << "model_runner: failed to write result to stdout\n";
            return 1;
        }
        return 0;
    } catch (const dgc::InputError& e) {
        std::cerr << "model_runner: input error: " << e.what() << '\n';
    } catch (const dgc::ModelError& e) {
        std::cerr << "model_runner: run failed: " << e.what() << '\n';
    } catch (const std::exception& e) {
        std::cerr << "model_runner: internal error: " << e.what() << '\n';
    }
    return 1;
}
