# The clock period is DIR_SRAM_CLOCK_NS from asic/dir_sram/dir_sram.mk: 20 ns for
# area, the clock step B's designs meet (asic/constraints.tcl), and 2 ns for paths,
# where Genus shortens each path so they compare. The channels' far ends are
# registered, so each input and output gets a tenth of the cycle (2 ns at 20 ns,
# as step B) for the wire and the other block's logic.
set period $::env(DIR_SRAM_CLOCK_NS)
set io_delay [expr {$period / 10.0}]
create_clock -name clk -period $period [get_ports clk_i]
set_clock_uncertainty 0.100 [get_clocks clk]
set_input_delay  $io_delay -max -clock [get_clocks clk] [remove_from_collection [all_inputs] [get_ports clk_i]]
set_output_delay $io_delay -max -clock [get_clocks clk] [all_outputs]
set_input_delay  0.0 -min -clock [get_clocks clk] [remove_from_collection [all_inputs] [get_ports clk_i]]
set_output_delay 0.0 -min -clock [get_clocks clk] [all_outputs]
