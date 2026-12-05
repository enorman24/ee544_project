# The clock period is TABLE_CLOCK_NS from asic/table/table.mk: 20 ns by default,
# as step B's asic/constraints.tcl, so Genus sizes the lookup logic for area and
# the points' logic areas compare. Every table input and output is registered,
# so the I/O budgets only reach those registers.
create_clock -name clk -period $::env(TABLE_CLOCK_NS) [get_ports clk_i]
set_clock_uncertainty 0.100 [get_clocks clk]
set_input_delay  2.0 -max -clock [get_clocks clk] [remove_from_collection [all_inputs] [get_ports clk_i]]
set_output_delay 2.0 -max -clock [get_clocks clk] [all_outputs]
set_input_delay  0.0 -min -clock [get_clocks clk] [remove_from_collection [all_inputs] [get_ports clk_i]]
set_output_delay 0.0 -min -clock [get_clocks clk] [all_outputs]
