// dgc_cfg_sv --config PATH --sha256 HEX
// Prints the SystemVerilog package dgc_cfg_pkg for a flat configuration file.
// Exit 2 for usage errors, 1 for input or output errors; see cfg_sv.hpp.
#include "cfg_sv.hpp"

#include <iostream>

int main(int argc, char** argv) {
    return dgc::run_cfg_sv({argv + 1, argv + argc}, std::cout, std::cerr);
}
