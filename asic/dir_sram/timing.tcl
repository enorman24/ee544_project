# Run from a design's syn-rundir after `make syn` (asic/dir_sram/dir_sram.mk):
# reloads the mapped design and reports the paths apart. lookup.rpt starts at the
# macros' read data (decode, tag compare, way select, next state, to a register
# or an output); in2macro.rpt runs from the request inputs to the macros' address
# pins (arbiter, set index: an input path, whose budget is the input delay's
# assumption), to_macro_addr.rpt is the worst path to those pins from anywhere,
# in2reg.rpt the worst input-to-register path, and reg2reg.rpt the worst
# register-to-register path, macros counted as registers.
read_db pre_write_outputs
set macros [get_db insts -if {.base_cell.name == fakeram*}]
set addr_pins [get_db $macros .pins -if {.base_name == addr_in*}]
set inputs [remove_from_collection [all_inputs] [get_ports clk_i]]
report_timing -from $macros > reports/extra/lookup.rpt
report_timing -from $inputs -to $addr_pins > reports/extra/in2macro.rpt
report_timing -to $addr_pins > reports/extra/to_macro_addr.rpt
report_timing -from $inputs -to [all_registers] > reports/extra/in2reg.rpt
report_timing -from [all_registers] -to [all_registers] > reports/extra/reg2reg.rpt
quit
