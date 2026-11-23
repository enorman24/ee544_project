// model_runner --config PATH --trace PATH
// Parses both complete inputs, replays them through the model in the
// configuration's mode with the byte scoreboard, and prints one success JSON
// object only after every record passes. Diagnostics go to stderr: exit 2 for usage, 1 for any other failure.
#include "dgc/coherence_model.hpp"
#include "dgc/result.hpp"

#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

namespace {

const char* const usage =
    "usage: model_runner --config PATH --trace PATH [--full-check-every N] [--cxl-traffic]\n";

template<class Parse> auto parse_file(const std::string& path, Parse parse) {
    std::ifstream input(path, std::ios::binary); // Parsers handle LF/CRLF themselves.
    if (!input.is_open()) throw dgc::InputError(path + ": cannot open");
    try {
        return parse(input);
    } catch (const dgc::InputError& e) {
        throw dgc::InputError(path + ": " + e.what());
    }
}

} // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> paths;
    bool cxl_traffic = false;
    for (int i = 1; i < argc;) {
        const std::string option = argv[i];
        if (option == "--cxl-traffic" && !cxl_traffic) {
            cxl_traffic = true;
            ++i;
            continue;
        }
        if ((option != "--config" && option != "--trace" && option != "--full-check-every") ||
            i + 1 == argc || !paths.emplace(option, argv[i + 1]).second) {
            std::cerr << "model_runner: invalid or duplicate argument '" << option << "'\n" << usage;
            return 2;
        }
        i += 2;
    }
    if (paths.count("--config") == 0 || paths.count("--trace") == 0) {
        std::cerr << "model_runner: --config and --trace are required\n" << usage;
        return 2;
    }
    std::uint64_t full_check_every = 1;
    if (paths.count("--full-check-every")) {
        const auto& text = paths.at("--full-check-every");
        std::size_t used = 0;
        try {
            if (text.empty() || text[0] < '0' || text[0] > '9') throw std::invalid_argument(text);
            full_check_every = std::stoull(text, &used);
        } catch (const std::exception&) {
            used = 0;
        }
        if (used != text.size() || full_check_every == 0) {
            std::cerr << "model_runner: --full-check-every needs a positive integer\n" << usage;
            return 2;
        }
    }
    const auto& config_path = paths.at("--config");
    const auto& trace_path = paths.at("--trace");
    try {
        const auto config = parse_file(config_path, [](std::istream& in) { return dgc::parse_config(in); });
        const auto records = parse_file(trace_path, [&](std::istream& in) { return dgc::parse_trace(in, config); });
        dgc::ReplayResult result;
        try {
            result = dgc::replay(config, records, full_check_every, cxl_traffic);
        } catch (const dgc::InputError& e) {
            throw dgc::InputError(trace_path + ": " + e.what());
        } catch (const dgc::ModelError& e) {
            throw dgc::ModelError(trace_path + ": " + e.what());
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
