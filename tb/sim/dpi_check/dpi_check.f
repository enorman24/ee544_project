# DPI adapter check under VCS. dgc_cfg_pkg.sv is generated and compiled before
# this list (see uses-model). Needs the 7-record test trace trace (the default
# SIM_TRACE); any config that replays it works.
rtl/common/dgc_pkg.sv
tb/dpi/dgc_dpi_pkg.sv
tb/sim/dpi_check/dpi_check_tb.sv
