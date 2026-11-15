#pragma once

// dgc_cfg_sv: turns a validated flat configuration into the SystemVerilog
// package dgc_cfg_pkg, so RTL array sizes come from the one C++ config parser.
#include "dgc/config.hpp"

#include <ostream>
#include <string>
#include <vector>

namespace dgc {

// Writes dgc_cfg_pkg for an already validated config. sha256 must be 64
// lowercase hex digits; it is copied into the package, not recomputed. Throws
// InputError, before writing anything, for a config outside the RTL subset
// (docs/configuration.md, "RTL subset").
void write_cfg_package(std::ostream& out, const Config& config, const std::string& sha256);

// The command line, without argv[0]: --config PATH --sha256 HEX.
// Returns 0 on success, 1 for input or output errors, 2 for usage errors.
// Writes nothing to out unless the whole package was generated.
int run_cfg_sv(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

} // namespace dgc
